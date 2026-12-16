#define _POSIX_C_SOURCE 200809L

#include "client.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cJSON.h"
#include "config.h"
#include "protocol.h"
#include "tasks.h"

#define CLIENT_EXIT_OK     0
#define CLIENT_EXIT_ERROR  1
#define CLIENT_EXIT_USAGE  2

#define REQUEST_ID_CAP     48
#define DISPLAY_CAP        (LQ_RESULT_CAP + 16)
#define SHORT_ID_LENGTH    8
#define MAX_PORT           65535
#define MAX_JOB_ID_LENGTH  (LQ_ID_CAP - 1)
#define MAX_COLUMN_TEXT    40

static const char *const JOB_TYPES[] = {"prime_count", "sleep", "fail"};

typedef enum {
    PARSE_OK,
    PARSE_NOT_NUMBER,
    PARSE_NEGATIVE,
    PARSE_TOO_LARGE
} ParseResult;

/* usage */

static void print_usage(FILE *stream)
{
    fputs("Usage: ./bin/client [global-options] <command> [command-options]\n"
          "\n"
          "Global options:\n"
          "  --host <host>     Coordinator hostname or IP address (default " DEFAULT_HOST ")\n"
          "  --port <port>     Coordinator port (default " "8080" ")\n"
          "  --help            Display usage information\n"
          "\n"
          "Commands:\n"
          "  submit prime_count --limit <number>   Submit prime-counting task\n"
          "  submit sleep --seconds <number>       Submit long-running test task\n"
          "  submit fail                           Submit intentional failure task\n"
          "  status <job_id>                       Retrieve individual job details\n"
          "  jobs [--offset <n>] [--limit <n>]     List submitted jobs\n"
          "  workers [--offset <n>] [--limit <n>]  List worker nodes\n"
          "  help                                  Display available commands\n"
          "\n"
          "Submission options (all submit commands):\n"
          "  --retries <n>     Maximum retries after the initial attempt (default 3)\n"
          "  --timeout <sec>   Maximum execution time in seconds (default 30)\n"
          "\n"
          "List commands default to --offset 0 and --limit 20.\n"
          "Exit codes: 0 success, 1 network/server/execution error, 2 invalid arguments.\n",
          stream);
}

static int usage_error(const char *format, ...)
{
    va_list args;
    fputs("error: ", stderr);
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputs("\n\n", stderr);
    print_usage(stderr);
    return CLIENT_EXIT_USAGE;
}

/* input checking */

static ParseResult parse_unsigned(const char *text, unsigned long long max, unsigned long long *out)
{
    const char *digits = text;
    int negative = 0;

    if (text == NULL || text[0] == '\0') {
        return PARSE_NOT_NUMBER;
    }
    if (text[0] == '-') {
        negative = 1;
        digits++;
        if (digits[0] == '\0') {
            return PARSE_NOT_NUMBER;
        }
    }
    for (const char *p = digits; *p != '\0'; p++) {
        if (!isdigit((unsigned char)*p)) {
            return PARSE_NOT_NUMBER;
        }
    }
    if (negative) {
        return PARSE_NEGATIVE;
    }
    errno = 0;
    unsigned long long value = strtoull(digits, NULL, 10);
    if (errno == ERANGE || value > max) {
        return PARSE_TOO_LARGE;
    }
    *out = value;
    return PARSE_OK;
}

static int parse_option_number(const char *option, const char *text, unsigned long long max,
                               unsigned long long *out)
{
    switch (parse_unsigned(text, max, out)) {
    case PARSE_OK:
        return 0;
    case PARSE_NEGATIVE:
        return usage_error("option %s must not be negative (got '%s')", option, text);
    case PARSE_TOO_LARGE:
        return usage_error("option %s is too large (maximum %llu)", option, max);
    default:
        return usage_error("option %s expects a whole number (got '%s')", option, text);
    }
}

static int is_host_valid(const char *host)
{
    size_t length = strlen(host);
    if (length == 0 || length >= LQ_HOSTNAME_CAP || host[0] == '-') {
        return 0;
    }
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)host[i];
        if (!isalnum(c) && c != '.' && c != '-' && c != '_' && c != ':') {
            return 0;
        }
    }
    return 1;
}

static int is_job_id_valid(const char *job_id)
{
    size_t length = strlen(job_id);
    if (length == 0 || length > MAX_JOB_ID_LENGTH) {
        return 0;
    }
    for (size_t i = 0; i < length; i++) {
        if (!isxdigit((unsigned char)job_id[i]) && job_id[i] != '-') {
            return 0;
        }
    }
    return 1;
}

static int is_job_type_supported(const char *job_type)
{
    for (size_t i = 0; i < sizeof(JOB_TYPES) / sizeof(JOB_TYPES[0]); i++) {
        if (strcmp(job_type, JOB_TYPES[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

/* display */

static void sanitize(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src[i] != '\0' && i + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
    }
    dst[i] = '\0';
}

static void print_line(const char *label, const char *value)
{
    char text[DISPLAY_CAP];
    sanitize(text, sizeof(text), value);
    printf("%-14s%s\n", label, text);
}

static void shorten_id(char *dst, size_t cap, const char *id)
{
    char clean[DISPLAY_CAP];
    sanitize(clean, sizeof(clean), id);
    if (strlen(clean) > SHORT_ID_LENGTH) {
        snprintf(dst, cap, "%.*s...", SHORT_ID_LENGTH, clean);
    } else {
        snprintf(dst, cap, "%s", clean);
    }
}

static void print_rule(size_t width)
{
    for (size_t i = 0; i < width; i++) {
        putchar('-');
    }
    putchar('\n');
}

static const char *job_status_name(JobStatus status)
{
    switch (status) {
    case JOB_PENDING:
        return "PENDING";
    case JOB_RUNNING:
        return "RUNNING";
    case JOB_COMPLETED:
        return "COMPLETED";
    case JOB_FAILED:
        return "FAILED";
    }
    return "UNKNOWN";
}

static int parse_job_status(const char *text, JobStatus *out)
{
    static const JobStatus all[] = {JOB_PENDING, JOB_RUNNING, JOB_COMPLETED, JOB_FAILED};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        if (strcmp(text, job_status_name(all[i])) == 0) {
            *out = all[i];
            return 1;
        }
    }
    return 0;
}

static void print_job_details(const Job *job)
{
    char number[32];

    puts("JOB DETAILS");
    print_rule(40);
    print_line("Job ID:", job->job_id);
    print_line("Job type:", job->spec.job_type);
    print_line("Status:", job_status_name(job->status));
    print_line("Worker:", (job->status == JOB_PENDING || job->worker_id[0] == '\0') ? "-" : job->worker_id);
    snprintf(number, sizeof(number), "%u", job->attempts);
    print_line("Attempts:", number);
    snprintf(number, sizeof(number), "%u", job->spec.max_retries);
    print_line("Max retries:", number);
    if (job->status == JOB_COMPLETED && job->result[0] != '\0') {
        print_line("Result:", job->result);
    }
    if (job->status == JOB_FAILED) {
        print_line("Error:", job->error[0] != '\0' ? job->error : "-");
    }
    print_rule(40);
}

/* protocol */

static void next_request_id(char *out, size_t cap)
{
    static unsigned counter = 0;
    snprintf(out, cap, "req-%ld-%03u", (long)getpid(), ++counter);
}

/* Returns {"type": type, "request_id": id}; the caller owns the result. */
static cJSON *new_request(const char *type, char *request_id, size_t cap)
{
    cJSON *request = cJSON_CreateObject();
    if (request == NULL) {
        return NULL;
    }
    next_request_id(request_id, cap);
    if (cJSON_AddStringToObject(request, "type", type) == NULL ||
        cJSON_AddStringToObject(request, "request_id", request_id) == NULL) {
        cJSON_Delete(request);
        return NULL;
    }
    return request;
}

static LqStatus status_from_code(const cJSON *code)
{
    if (cJSON_IsNumber(code)) {
        int value = code->valueint;
        if (value >= LQ_ERR_CONFLICT && value <= LQ_ERR_INVALID) {
            return (LqStatus)value;
        }
    }
    return LQ_ERR_INTERNAL;
}

static void copy_string_field(const cJSON *object, const char *name, char *dst, size_t cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (cJSON_IsString(item) && item->valuestring != NULL) {
        snprintf(dst, cap, "%s", item->valuestring);
    }
}

static unsigned int number_field(const cJSON *object, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (cJSON_IsNumber(item) && item->valuedouble >= 0 && item->valuedouble <= (double)UINT_MAX) {
        return (unsigned int)item->valuedouble;
    }
    return 0;
}

static LqStatus protocol_failure(const char *detail)
{
    fprintf(stderr, "error: protocol error: %s\n", detail);
    return LQ_ERR_INTERNAL;
}

typedef struct {
    int occurred;
    char message[LQ_ERROR_CAP];
} ServerError;

/*
 * Performs one request/response exchange. On LQ_OK, the reply is an ACK with the
 * matching request_id and the caller must cJSON_Delete it. When the coordinator
 * answers ERROR, its status code is returned, server_error->occurred is set and its
 * text is copied; the caller decides how to report it. Network and protocol are also reported here.
 */
static LqStatus exchange(const ClientConfig *config, cJSON *request, const char *request_id,
                         cJSON **reply, ServerError *server_error)
{
    cJSON *answer = NULL;
    *reply = NULL;
    server_error->occurred = 0;
    server_error->message[0] = '\0';

    if (protocol_validate(request) != LQ_OK) {
        fprintf(stderr, "error: internal error: request failed validation\n");
        return LQ_ERR_INTERNAL;
    }

    LqStatus status = protocol_rpc(config->host, config->port, request, &answer);
    if (status != LQ_OK || answer == NULL) {
        cJSON_Delete(answer);
        if (status == LQ_ERR_TIMEOUT) {
            fprintf(stderr, "error: network error: coordinator at %s:%u did not respond in time\n",
                    config->host, (unsigned)config->port);
            return LQ_ERR_TIMEOUT;
        }
        if (status == LQ_ERR_NETWORK || status == LQ_OK) {
            fprintf(stderr, "error: network error: cannot reach coordinator at %s:%u\n",
                    config->host, (unsigned)config->port);
            return LQ_ERR_NETWORK;
        }
        return protocol_failure("invalid reply from coordinator");
    }

    const cJSON *type = cJSON_GetObjectItemCaseSensitive(answer, "type");
    const cJSON *reply_id = cJSON_GetObjectItemCaseSensitive(answer, "request_id");
    if (protocol_validate(answer) != LQ_OK || strcmp(reply_id->valuestring, request_id) != 0) {
        cJSON_Delete(answer);
        return protocol_failure("malformed reply or request_id mismatch");
    }

    if (strcmp(type->valuestring, "ERROR") == 0) {
        server_error->occurred = 1;
        copy_string_field(answer, "message", server_error->message, sizeof(server_error->message));
        status = status_from_code(cJSON_GetObjectItemCaseSensitive(answer, "code"));
        cJSON_Delete(answer);
        return status;
    }
    if (strcmp(type->valuestring, "ACK") != 0) {
        cJSON_Delete(answer);
        return protocol_failure("unexpected reply type");
    }
    *reply = answer;
    return LQ_OK;
}

static void report_server_error(LqStatus status, const char *message)
{
    char text[DISPLAY_CAP];
    sanitize(text, sizeof(text), message[0] != '\0' ? message : "no message");
    fprintf(stderr, "error: coordinator returned error (code %d): %s\n", (int)status, text);
}

static LqStatus parse_job(const cJSON *object, const char *fallback_id, Job *out)
{
    const cJSON *status = cJSON_GetObjectItemCaseSensitive(object, "status");

    memset(out, 0, sizeof(*out));
    if (!cJSON_IsObject(object) || !cJSON_IsString(status) || status->valuestring == NULL ||
        !parse_job_status(status->valuestring, &out->status)) {
        return LQ_ERR_INTERNAL;
    }
    copy_string_field(object, "job_id", out->job_id, sizeof(out->job_id));
    if (out->job_id[0] == '\0') {
        snprintf(out->job_id, sizeof(out->job_id), "%s", fallback_id);
    }
    copy_string_field(object, "attempt_id", out->attempt_id, sizeof(out->attempt_id));
    copy_string_field(object, "worker_id", out->worker_id, sizeof(out->worker_id));
    copy_string_field(object, "job_type", out->spec.job_type, sizeof(out->spec.job_type));
    copy_string_field(object, "result", out->result, sizeof(out->result));
    copy_string_field(object, "error", out->error, sizeof(out->error));
    out->attempts = number_field(object, "attempts");
    out->spec.max_retries = number_field(object, "max_retries");
    return LQ_OK;
}

/* public client */

LqStatus client_submit(const ClientConfig *config, const JobSpec *spec, char job_id[LQ_ID_CAP])
{
    char request_id[REQUEST_ID_CAP];
    ServerError server_error;
    cJSON *reply = NULL;

    if (config == NULL || spec == NULL || job_id == NULL) {
        return LQ_ERR_INVALID;
    }
    if (!is_job_type_supported(spec->job_type) || task_validate(spec) != LQ_OK) {
        fprintf(stderr, "error: job parameters rejected by validation\n");
        return LQ_ERR_INVALID;
    }

    cJSON *payload = cJSON_Parse(spec->payload);
    if (!cJSON_IsObject(payload)) {
        cJSON_Delete(payload);
        fprintf(stderr, "error: job payload is not a JSON object\n");
        return LQ_ERR_INVALID;
    }
    cJSON_Delete(payload);

    cJSON *request = new_request("SUBMIT_JOB", request_id, sizeof(request_id));
    if (request == NULL || cJSON_AddStringToObject(request, "job_type", spec->job_type) == NULL ||
        cJSON_AddRawToObject(request, "payload", spec->payload) == NULL ||
        cJSON_AddNumberToObject(request, "max_retries", (double)spec->max_retries) == NULL ||
        cJSON_AddNumberToObject(request, "timeout_sec", (double)spec->timeout_sec) == NULL) {
        cJSON_Delete(request);
        fprintf(stderr, "error: out of memory\n");
        return LQ_ERR_INTERNAL;
    }

    LqStatus status = exchange(config, request, request_id, &reply, &server_error);
    cJSON_Delete(request);
    if (status != LQ_OK) {
        if (server_error.occurred) {
            report_server_error(status, server_error.message);
        }
        return status;
    }

    const cJSON *id = cJSON_GetObjectItemCaseSensitive(reply, "job_id");
    if (!cJSON_IsString(id) || id->valuestring == NULL || id->valuestring[0] == '\0' ||
        strlen(id->valuestring) >= LQ_ID_CAP) {
        cJSON_Delete(reply);
        return protocol_failure("ACK is missing a valid job_id");
    }
    snprintf(job_id, LQ_ID_CAP, "%s", id->valuestring);
    cJSON_Delete(reply);
    return LQ_OK;
}

LqStatus client_get_status(const ClientConfig *config, const char *job_id, Job *out)
{
    char request_id[REQUEST_ID_CAP];
    ServerError server_error;
    cJSON *reply = NULL;

    if (config == NULL || job_id == NULL || out == NULL || !is_job_id_valid(job_id)) {
        return LQ_ERR_INVALID;
    }
    cJSON *request = new_request("GET_STATUS", request_id, sizeof(request_id));
    if (request == NULL || cJSON_AddStringToObject(request, "job_id", job_id) == NULL) {
        cJSON_Delete(request);
        fprintf(stderr, "error: out of memory\n");
        return LQ_ERR_INTERNAL;
    }

    LqStatus status = exchange(config, request, request_id, &reply, &server_error);
    cJSON_Delete(request);
    if (status != LQ_OK) {
        if (server_error.occurred && status == LQ_ERR_NOT_FOUND) {
            fprintf(stderr, "error: job not found: %s\n", job_id);
        } else if (server_error.occurred) {
            report_server_error(status, server_error.message);
        }
        return status;
    }

    const cJSON *job = cJSON_GetObjectItemCaseSensitive(reply, "job");
    if (!cJSON_IsObject(job)) {
        job = reply;
    }
    status = parse_job(job, job_id, out);
    cJSON_Delete(reply);
    if (status != LQ_OK) {
        return protocol_failure("reply does not contain a valid job");
    }
    return LQ_OK;
}

static int all_elements_are_objects(const cJSON *array)
{
    const cJSON *element = NULL;
    cJSON_ArrayForEach(element, array)
    {
        if (!cJSON_IsObject(element)) {
            return 0;
        }
    }
    return 1;
}

static size_t column_width(const cJSON *array, const char *field, size_t minimum)
{
    size_t width = minimum;
    const cJSON *element = NULL;
    cJSON_ArrayForEach(element, array)
    {
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(element, field);
        if (cJSON_IsString(item) && item->valuestring != NULL) {
            size_t length = strlen(item->valuestring);
            if (length > MAX_COLUMN_TEXT) {
                length = MAX_COLUMN_TEXT;
            }
            if (length + 2 > width) {
                width = length + 2;
            }
        }
    }
    return width;
}

static void field_text(const cJSON *object, const char *name, char *dst, size_t cap)
{
    char raw[DISPLAY_CAP] = "-";
    copy_string_field(object, name, raw, sizeof(raw));
    if (raw[0] == '\0') {
        snprintf(raw, sizeof(raw), "-");
    }
    sanitize(dst, cap, raw);
    if (strlen(dst) > MAX_COLUMN_TEXT) {
        dst[MAX_COLUMN_TEXT] = '\0';
    }
}

/* Sends a LIST_* request with paging; on LQ_OK *reply holds the ACK. */
static LqStatus list_request(const ClientConfig *config, const char *type, size_t offset, size_t limit,
                             const char *array_name, cJSON **reply, const cJSON **array)
{
    char request_id[REQUEST_ID_CAP];
    ServerError server_error;

    *reply = NULL;
    if (config == NULL || limit == 0 || limit > MAX_PAGE_SIZE) {
        return LQ_ERR_INVALID;
    }
    cJSON *request = new_request(type, request_id, sizeof(request_id));
    if (request == NULL || cJSON_AddNumberToObject(request, "offset", (double)offset) == NULL ||
        cJSON_AddNumberToObject(request, "limit", (double)limit) == NULL) {
        cJSON_Delete(request);
        fprintf(stderr, "error: out of memory\n");
        return LQ_ERR_INTERNAL;
    }

    LqStatus status = exchange(config, request, request_id, reply, &server_error);
    cJSON_Delete(request);
    if (status != LQ_OK) {
        if (server_error.occurred) {
            report_server_error(status, server_error.message);
        }
        return status;
    }

    *array = cJSON_GetObjectItemCaseSensitive(*reply, array_name);
    if (!cJSON_IsArray(*array) || !all_elements_are_objects(*array)) {
        cJSON_Delete(*reply);
        *reply = NULL;
        return protocol_failure("reply does not contain the expected list");
    }
    return LQ_OK;
}

LqStatus client_list_jobs(const ClientConfig *config, size_t offset, size_t limit)
{
    cJSON *reply = NULL;
    const cJSON *jobs = NULL;

    LqStatus status = list_request(config, "LIST_JOBS", offset, limit, "jobs", &reply, &jobs);
    if (status != LQ_OK) {
        return status;
    }

    size_t type_width = column_width(jobs, "job_type", 14);
    size_t count = 0;
    const cJSON *job = NULL;

    printf("%-13s%-*s%-13s%s\n", "JOB ID", (int)type_width, "TYPE", "STATUS", "ATTEMPTS");
    print_rule(48);
    cJSON_ArrayForEach(job, jobs)
    {
        char id[DISPLAY_CAP], type[DISPLAY_CAP], state[DISPLAY_CAP], raw_id[DISPLAY_CAP] = "-";
        char attempts[32];

        copy_string_field(job, "job_id", raw_id, sizeof(raw_id));
        shorten_id(id, sizeof(id), raw_id[0] != '\0' ? raw_id : "-");
        field_text(job, "job_type", type, sizeof(type));
        field_text(job, "status", state, sizeof(state));
        snprintf(attempts, sizeof(attempts), "%u", number_field(job, "attempts"));
        printf("%-13s%-*s%-13s%s\n", id, (int)type_width, type, state, attempts);
        count++;
    }
    print_rule(48);
    printf("Showing %zu job%s.\n", count, count == 1 ? "" : "s");
    if (count == limit) {
        printf("More jobs may exist. Use --offset %zu.\n", offset + limit);
    }
    cJSON_Delete(reply);
    return LQ_OK;
}

LqStatus client_list_workers(const ClientConfig *config, size_t offset, size_t limit)
{
    cJSON *reply = NULL;
    const cJSON *workers = NULL;

    LqStatus status = list_request(config, "LIST_WORKERS", offset, limit, "workers", &reply, &workers);
    if (status != LQ_OK) {
        return status;
    }

    size_t id_width = column_width(workers, "worker_id", 13);
    size_t host_width = column_width(workers, "hostname", 13);
    size_t count = 0, online = 0, offline = 0;
    const cJSON *worker = NULL;

    printf("%-*s%-*s%-10s%s\n", (int)id_width, "WORKER ID", (int)host_width, "HOSTNAME", "STATUS",
           "CURRENT JOB");
    print_rule(50);
    cJSON_ArrayForEach(worker, workers)
    {
        char id[DISPLAY_CAP], host[DISPLAY_CAP], state[DISPLAY_CAP], current[DISPLAY_CAP];
        char raw_status[DISPLAY_CAP] = "";
        char raw_job[DISPLAY_CAP] = "";

        field_text(worker, "worker_id", id, sizeof(id));
        field_text(worker, "hostname", host, sizeof(host));
        field_text(worker, "status", state, sizeof(state));
        copy_string_field(worker, "status", raw_status, sizeof(raw_status));
        copy_string_field(worker, "current_job_id", raw_job, sizeof(raw_job));
        if (strcmp(raw_status, "BUSY") == 0 && raw_job[0] != '\0') {
            shorten_id(current, sizeof(current), raw_job);
        } else {
            snprintf(current, sizeof(current), "-");
        }
        if (strcmp(raw_status, "IDLE") == 0 || strcmp(raw_status, "BUSY") == 0) {
            online++;
        } else if (strcmp(raw_status, "OFFLINE") == 0) {
            offline++;
        }
        printf("%-*s%-*s%-10s%s\n", (int)id_width, id, (int)host_width, host, state, current);
        count++;
    }
    print_rule(50);
    printf("Online (this page): %zu\n", online);
    printf("Offline (this page): %zu\n", offline);
    if (count == limit) {
        printf("More workers may exist. Use --offset %zu.\n", offset + limit);
    }
    cJSON_Delete(reply);
    return LQ_OK;
}

/* CLI dispatcher */

typedef struct {
    const char *name;
    int seen;
    unsigned long long value;
    unsigned long long max;
} NumericOption;

static int parse_numeric_options(int argc, char **argv, int first, NumericOption *options, size_t count,
                                 const char *command)
{
    for (int i = first; i < argc; i++) {
        NumericOption *match = NULL;

        if (strcmp(argv[i], "--help") == 0) {
            print_usage(stdout);
            return CLIENT_EXIT_OK;
        }
        for (size_t k = 0; k < count; k++) {
            if (strcmp(argv[i], options[k].name) == 0) {
                match = &options[k];
            }
        }
        if (match == NULL) {
            if (argv[i][0] == '-') {
                return usage_error("unknown option '%s' for %s", argv[i], command);
            }
            return usage_error("unexpected argument '%s' for %s", argv[i], command);
        }
        if (match->seen) {
            return usage_error("option %s given more than once", match->name);
        }
        if (i + 1 >= argc) {
            return usage_error("option %s requires a value", match->name);
        }
        int code = parse_option_number(match->name, argv[i + 1], match->max, &match->value);
        if (code != 0) {
            return code;
        }
        match->seen = 1;
        i++;
    }
    return -1;
}

static int run_submit(const ClientConfig *config, int argc, char **argv)
{
    if (argc < 1) {
        return usage_error("submit requires a job type (prime_count, sleep or fail)");
    }
    if (strcmp(argv[0], "--help") == 0) {
        print_usage(stdout);
        return CLIENT_EXIT_OK;
    }
    const char *job_type = argv[0];
    if (!is_job_type_supported(job_type)) {
        return usage_error("unsupported job type '%s'", job_type);
    }

    NumericOption limit = {"--limit", 0, 0, ULLONG_MAX};
    NumericOption seconds = {"--seconds", 0, 0, ULLONG_MAX};
    NumericOption retries = {"--retries", 0, DEFAULT_MAX_RETRIES, UINT_MAX};
    NumericOption timeout = {"--timeout", 0, DEFAULT_JOB_TIMEOUT_SEC, UINT_MAX};
    NumericOption options[] = {limit, seconds, retries, timeout};

    int code = parse_numeric_options(argc, argv, 1, options, 4, "submit");
    if (code >= 0) {
        return code;
    }
    limit = options[0];
    seconds = options[1];
    retries = options[2];
    timeout = options[3];

    int is_prime = strcmp(job_type, "prime_count") == 0;
    int is_sleep = strcmp(job_type, "sleep") == 0;
    if (is_prime && seconds.seen) {
        return usage_error("option --seconds is not valid for prime_count");
    }
    if (is_sleep && limit.seen) {
        return usage_error("option --limit is not valid for sleep");
    }
    if (!is_prime && !is_sleep && (limit.seen || seconds.seen)) {
        return usage_error("job type fail takes no --limit or --seconds");
    }
    if (is_prime && !limit.seen) {
        return usage_error("missing required argument --limit <number> for prime_count");
    }
    if (is_sleep && !seconds.seen) {
        return usage_error("missing required argument --seconds <number> for sleep");
    }
    if (timeout.value < 1) {
        return usage_error("option --timeout must be at least 1 second");
    }

    JobSpec spec;
    memset(&spec, 0, sizeof(spec));
    snprintf(spec.job_type, sizeof(spec.job_type), "%s", job_type);
    if (is_prime) {
        snprintf(spec.payload, sizeof(spec.payload), "{\"limit\":%llu}", limit.value);
    } else if (is_sleep) {
        snprintf(spec.payload, sizeof(spec.payload), "{\"seconds\":%llu}", seconds.value);
    } else {
        snprintf(spec.payload, sizeof(spec.payload), "{}");
    }
    spec.max_retries = (unsigned int)retries.value;
    spec.timeout_sec = (unsigned int)timeout.value;

    if (task_validate(&spec) != LQ_OK) {
        return usage_error("job parameters rejected by validation (check the value ranges for %s)", job_type);
    }

    char job_id[LQ_ID_CAP];
    if (client_submit(config, &spec, job_id) != LQ_OK) {
        return CLIENT_EXIT_ERROR;
    }
    printf("Job submitted successfully.\n\n");
    print_line("Job ID:", job_id);
    print_line("Job type:", spec.job_type);
    print_line("Status:", "PENDING");
    printf("%-14s%u\n", "Max retries:", spec.max_retries);
    printf("%-14s%u seconds\n", "Timeout:", spec.timeout_sec);
    return CLIENT_EXIT_OK;
}

static int run_status(const ClientConfig *config, int argc, char **argv)
{
    if (argc >= 1 && strcmp(argv[0], "--help") == 0) {
        print_usage(stdout);
        return CLIENT_EXIT_OK;
    }
    if (argc < 1) {
        return usage_error("status requires a job ID");
    }
    if (argc > 1) {
        return usage_error("unexpected argument '%s' for status", argv[1]);
    }
    if (!is_job_id_valid(argv[0])) {
        return usage_error("'%s' is not a valid job ID", argv[0]);
    }

    Job job;
    if (client_get_status(config, argv[0], &job) != LQ_OK) {
        return CLIENT_EXIT_ERROR;
    }
    print_job_details(&job);
    return CLIENT_EXIT_OK;
}

static int run_list(const ClientConfig *config, int argc, char **argv, int is_jobs)
{
    const char *command = is_jobs ? "jobs" : "workers";
    NumericOption options[] = {
        {"--offset", 0, 0, (unsigned long long)SIZE_MAX},
        {"--limit", 0, MAX_PAGE_SIZE, (unsigned long long)SIZE_MAX},
    };

    int code = parse_numeric_options(argc, argv, 0, options, 2, command);
    if (code >= 0) {
        return code;
    }
    if (options[1].value < 1 || options[1].value > MAX_PAGE_SIZE) {
        return usage_error("option --limit must be between 1 and %d", MAX_PAGE_SIZE);
    }

    size_t offset = (size_t)options[0].value;
    size_t limit = (size_t)options[1].value;
    LqStatus status = is_jobs ? client_list_jobs(config, offset, limit)
                              : client_list_workers(config, offset, limit);
    return status == LQ_OK ? CLIENT_EXIT_OK : CLIENT_EXIT_ERROR;
}

int client_run(int argc, char **argv)
{
    ClientConfig config;
    int index = 1;

    memset(&config, 0, sizeof(config));
    snprintf(config.host, sizeof(config.host), "%s", DEFAULT_HOST);
    config.port = DEFAULT_PORT;

    while (index < argc && argv[index][0] == '-') {
        const char *option = argv[index];

        if (strcmp(option, "--help") == 0) {
            print_usage(stdout);
            return CLIENT_EXIT_OK;
        }
        if (strcmp(option, "--host") == 0 || strcmp(option, "--port") == 0) {
            if (index + 1 >= argc) {
                return usage_error("option %s requires a value", option);
            }
            const char *value = argv[index + 1];
            if (strcmp(option, "--host") == 0) {
                if (!is_host_valid(value)) {
                    return usage_error("invalid host '%s'", value);
                }
                snprintf(config.host, sizeof(config.host), "%s", value);
            } else {
                unsigned long long port = 0;
                if (parse_unsigned(value, MAX_PORT, &port) != PARSE_OK || port < 1) {
                    return usage_error("invalid port '%s' (use 1 to %d)", value, MAX_PORT);
                }
                config.port = (uint16_t)port;
            }
            index += 2;
            continue;
        }
        return usage_error("unknown option '%s'", option);
    }

    if (index >= argc) {
        return usage_error("missing command");
    }
    const char *command = argv[index++];
    int rest_count = argc - index;
    char **rest = argv + index;

    if (strcmp(command, "help") == 0) {
        print_usage(stdout);
        return CLIENT_EXIT_OK;
    }
    if (strcmp(command, "submit") == 0) {
        return run_submit(&config, rest_count, rest);
    }
    if (strcmp(command, "status") == 0) {
        return run_status(&config, rest_count, rest);
    }
    if (strcmp(command, "jobs") == 0) {
        return run_list(&config, rest_count, rest, 1);
    }
    if (strcmp(command, "workers") == 0) {
        return run_list(&config, rest_count, rest, 0);
    }
    return usage_error("unknown command '%s'", command);
}