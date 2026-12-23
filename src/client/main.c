#define _POSIX_C_SOURCE 200809L

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "client.h"
#include "client_support.h"
#include "config.h"
#include "protocol.h"
#include "tasks.h"

#define STRINGIFY_VALUE(x) #x
#define STRINGIFY(x) STRINGIFY_VALUE(x)
#define MAX_PORT 65535

/* ------------------------------------------------------------------ usage */

static void print_usage(FILE *stream)
{
    fputs("Usage: ./bin/client [global-options] <command> [command-options]\n"
          "\n"
          "Global options:\n"
          "  --host <host>     Coordinator hostname or IP address (default " DEFAULT_HOST ")\n"
          "  --port <port>     Coordinator port (default " STRINGIFY(DEFAULT_PORT) ")\n"
          "  --help            Display help information\n"
          "\n"
          "Commands:\n"
          "  submit prime_count --limit <N>   Submit prime-counting task\n"
          "  submit sleep --seconds <N>       Submit long-running test task\n"
          "  submit fail                      Submit intentional failure task\n"
          "  status <job_id>                  Retrieve individual job details\n"
          "  jobs [--offset <N>] [--limit <N>]     List submitted jobs\n"
          "  workers [--offset <N>] [--limit <N>]  List worker nodes\n"
          "  help                             Display available commands\n"
          "\n"
          "Submission options (all submit commands):\n"
          "  --retries <N>     Maximum retries after the initial attempt (default " STRINGIFY(DEFAULT_MAX_RETRIES) ")\n"
          "  --timeout <sec>   Maximum execution time in seconds (default " STRINGIFY(DEFAULT_JOB_TIMEOUT_SEC) ")\n"
          "\n"
          "List commands default to --offset 0 and --limit " STRINGIFY(MAX_PAGE_SIZE) ".\n"
          "Exit codes: 0 success, 1 network/protocol/server error, 2 invalid arguments.\n",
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

/* ------------------------------------------------------- public: submit */

LqStatus client_submit(const ClientConfig *config, const JobSpec *spec, char job_id[LQ_ID_CAP])
{
    char request_id[REQUEST_ID_CAP];
    ServerError server_error;
    cJSON *reply = NULL;

    if (config == NULL || spec == NULL || job_id == NULL) {
        return LQ_ERR_INVALID;
    }
    if (!support_is_job_type_supported(spec->job_type) || task_validate(spec) != LQ_OK) {
        fprintf(stderr, "error: job parameters rejected by validation\n");
        return LQ_ERR_INVALID;
    }

    cJSON *payload = cJSON_Parse(spec->payload);
    if (!cJSON_IsObject(payload)) {
        cJSON_Delete(payload);
        fprintf(stderr, "error: job payload is not a JSON object\n");
        return LQ_ERR_INVALID;
    }

    cJSON *request = support_new_request("SUBMIT_JOB", request_id, sizeof(request_id));
    if (request == NULL || cJSON_AddStringToObject(request, "job_type", spec->job_type) == NULL ||
        cJSON_AddNumberToObject(request, "max_retries", (double)spec->max_retries) == NULL ||
        cJSON_AddNumberToObject(request, "timeout_sec", (double)spec->timeout_sec) == NULL) {
        cJSON_Delete(request);
        cJSON_Delete(payload);
        fprintf(stderr, "error: out of memory\n");
        return LQ_ERR_INTERNAL;
    }

    /* The request takes ownership only after AddItemToObject succeeds. */
    if (!cJSON_AddItemToObject(request, "payload", payload)) {
        cJSON_Delete(payload);
        cJSON_Delete(request);
        fprintf(stderr, "error: out of memory\n");
        return LQ_ERR_INTERNAL;
    }

    LqStatus status = support_exchange(config, request, request_id, &reply, &server_error);
    cJSON_Delete(request);
    if (status != LQ_OK) {
        if (server_error.occurred) {
            support_report_server_error(status, server_error.message);
        } else {
            /* The request may have reached the coordinator before the failure. */
            fprintf(stderr, "note: the submission outcome might be unknown. Check './bin/client jobs' "
                            "before submitting again; the client never resubmits automatically.\n");
        }
        return status;
    }

    const cJSON *id = cJSON_GetObjectItemCaseSensitive(reply, "job_id");
    if (!cJSON_IsString(id) || id->valuestring == NULL || id->valuestring[0] == '\0' ||
        strlen(id->valuestring) >= LQ_ID_CAP) {
        cJSON_Delete(reply);
        fprintf(stderr, "note: the job may have been created; check './bin/client jobs' before submitting again.\n");
        return support_protocol_failure("ACK is missing a valid job_id");
    }
    snprintf(job_id, LQ_ID_CAP, "%s", id->valuestring);
    cJSON_Delete(reply);
    return LQ_OK;
}

/* --------------------------------------------------- public: get status */

LqStatus client_get_status(const ClientConfig *config, const char *job_id, Job *out)
{
    char request_id[REQUEST_ID_CAP];
    ServerError server_error;
    cJSON *reply = NULL;

    if (config == NULL || job_id == NULL || out == NULL || !support_is_job_id_valid(job_id)) {
        return LQ_ERR_INVALID;
    }
    cJSON *request = support_new_request("GET_STATUS", request_id, sizeof(request_id));
    if (request == NULL || cJSON_AddStringToObject(request, "job_id", job_id) == NULL) {
        cJSON_Delete(request);
        fprintf(stderr, "error: out of memory\n");
        return LQ_ERR_INTERNAL;
    }

    LqStatus status = support_exchange(config, request, request_id, &reply, &server_error);
    cJSON_Delete(request);
    if (status != LQ_OK) {
        if (server_error.occurred && status == LQ_ERR_NOT_FOUND) {
            fprintf(stderr, "error: job not found: %s\n", job_id);
        } else if (server_error.occurred) {
            support_report_server_error(status, server_error.message);
        }
        return status;
    }

    /* The job may be nested under "job" or sit at the top level of the ACK. */
    const cJSON *job = cJSON_GetObjectItemCaseSensitive(reply, "job");
    if (!cJSON_IsObject(job)) {
        job = reply;
    }
    status = support_parse_job(job, job_id, out);
    cJSON_Delete(reply);
    if (status != LQ_OK) {
        return support_protocol_failure("reply does not contain a valid job");
    }
    return LQ_OK;
}

/* ------------------------------------------------------ public: listings */

static int is_job_entry_valid(const cJSON *entry)
{
    JobStatus status;
    const cJSON *state = cJSON_GetObjectItemCaseSensitive(entry, "status");
    const cJSON *attempts = cJSON_GetObjectItemCaseSensitive(entry, "attempts");

    return cJSON_IsObject(entry) && support_has_string_field(entry, "job_id", LQ_ID_CAP) &&
           support_has_string_field(entry, "job_type", LQ_JOB_TYPE_CAP) && cJSON_IsString(state) &&
           state->valuestring != NULL && support_parse_job_status(state->valuestring, &status) &&
           cJSON_IsNumber(attempts) && attempts->valuedouble >= 0;
}

static int is_worker_entry_valid(const cJSON *entry)
{
    const cJSON *state = cJSON_GetObjectItemCaseSensitive(entry, "status");
    char current[LQ_ID_CAP];

    if (!cJSON_IsObject(entry) || !support_has_string_field(entry, "worker_id", LQ_WORKER_ID_CAP) ||
        !support_has_string_field(entry, "hostname", LQ_HOSTNAME_CAP) || !cJSON_IsString(state) ||
        state->valuestring == NULL || !support_copy_string_field(entry, "current_job_id", current, sizeof(current))) {
        return 0;
    }
    return strcmp(state->valuestring, "IDLE") == 0 || strcmp(state->valuestring, "BUSY") == 0 ||
           strcmp(state->valuestring, "OFFLINE") == 0;
}

/*
 * Sends a paged LIST_* request. On LQ_OK, *reply holds the ACK and *array its
 * validated array; every entry passed entry_valid and "count" was present.
 */
static LqStatus list_request(const ClientConfig *config, const char *type, size_t offset, size_t limit,
                             const char *array_name, int (*entry_valid)(const cJSON *), cJSON **reply,
                             const cJSON **array)
{
    char request_id[REQUEST_ID_CAP];
    ServerError server_error;

    *reply = NULL;
    if (config == NULL || limit == 0 || limit > MAX_PAGE_SIZE) {
        return LQ_ERR_INVALID;
    }
    cJSON *request = support_new_request(type, request_id, sizeof(request_id));
    if (request == NULL || cJSON_AddNumberToObject(request, "offset", (double)offset) == NULL ||
        cJSON_AddNumberToObject(request, "limit", (double)limit) == NULL) {
        cJSON_Delete(request);
        fprintf(stderr, "error: out of memory\n");
        return LQ_ERR_INTERNAL;
    }

    LqStatus status = support_exchange(config, request, request_id, reply, &server_error);
    cJSON_Delete(request);
    if (status != LQ_OK) {
        if (server_error.occurred) {
            support_report_server_error(status, server_error.message);
        }
        return status;
    }

    const cJSON *count = cJSON_GetObjectItemCaseSensitive(*reply, "count");
    *array = cJSON_GetObjectItemCaseSensitive(*reply, array_name);
    int valid = cJSON_IsArray(*array) && cJSON_IsNumber(count) && count->valuedouble >= 0;
    const cJSON *entry = NULL;
    if (valid) {
        cJSON_ArrayForEach(entry, *array)
        {
            if (!entry_valid(entry)) {
                valid = 0;
                break;
            }
        }
    }
    if (!valid) {
        cJSON_Delete(*reply);
        *reply = NULL;
        return support_protocol_failure("reply does not contain a valid list and count");
    }
    if (count->valuedouble != (double)cJSON_GetArraySize(*array)) {
        cJSON_Delete(*reply);
        *reply = NULL;
        *array = NULL;
        return support_protocol_failure("list count does not match the number of returned rows");
    }
    return LQ_OK;
}

LqStatus client_list_jobs(const ClientConfig *config, size_t offset, size_t limit)
{
    cJSON *reply = NULL;
    const cJSON *jobs = NULL;

    LqStatus status = list_request(config, "LIST_JOBS", offset, limit, "jobs", is_job_entry_valid, &reply, &jobs);
    if (status != LQ_OK) {
        return status;
    }

    size_t count = (size_t)cJSON_GetArraySize(jobs);
    if (count == 0) {
        puts("No jobs found.");
        cJSON_Delete(reply);
        return LQ_OK;
    }

    size_t type_width = support_column_width(jobs, "job_type", 14);
    const cJSON *job = NULL;

    printf("%-13s%-*s%-13s%s\n", "JOB ID", (int)type_width, "TYPE", "STATUS", "ATTEMPTS");
    support_print_rule(48);
    cJSON_ArrayForEach(job, jobs)
    {
        char id[DISPLAY_CAP], type[DISPLAY_CAP], state[DISPLAY_CAP];
        const cJSON *raw_id = cJSON_GetObjectItemCaseSensitive(job, "job_id");

        support_shorten_id(id, sizeof(id), raw_id->valuestring);
        support_field_text(job, "job_type", type, sizeof(type));
        support_field_text(job, "status", state, sizeof(state));
        printf("%-13s%-*s%-13s%u\n", id, (int)type_width, type, state, support_number_field(job, "attempts"));
    }
    support_print_rule(48);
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

    LqStatus status =
        list_request(config, "LIST_WORKERS", offset, limit, "workers", is_worker_entry_valid, &reply, &workers);
    if (status != LQ_OK) {
        return status;
    }

    size_t count = (size_t)cJSON_GetArraySize(workers);
    if (count == 0) {
        puts("No workers found.");
        cJSON_Delete(reply);
        return LQ_OK;
    }

    size_t id_width = support_column_width(workers, "worker_id", 13);
    size_t host_width = support_column_width(workers, "hostname", 13);
    size_t online = 0, offline = 0;
    const cJSON *worker = NULL;

    printf("%-*s%-*s%-10s%s\n", (int)id_width, "WORKER ID", (int)host_width, "HOSTNAME", "STATUS", "CURRENT JOB");
    support_print_rule(48);
    cJSON_ArrayForEach(worker, workers)
    {
        char id[DISPLAY_CAP], host[DISPLAY_CAP], state[DISPLAY_CAP], current[DISPLAY_CAP];
        const char *raw_status = cJSON_GetObjectItemCaseSensitive(worker, "status")->valuestring;
        const cJSON *raw_job = cJSON_GetObjectItemCaseSensitive(worker, "current_job_id");

        support_field_text(worker, "worker_id", id, sizeof(id));
        support_field_text(worker, "hostname", host, sizeof(host));
        support_field_text(worker, "status", state, sizeof(state));
        if (strcmp(raw_status, "BUSY") == 0 && cJSON_IsString(raw_job) && raw_job->valuestring[0] != '\0') {
            support_shorten_id(current, sizeof(current), raw_job->valuestring);
        } else {
            snprintf(current, sizeof(current), "-");
        }
        if (strcmp(raw_status, "OFFLINE") == 0) {
            offline++;
        } else {
            online++;
        }
        printf("%-*s%-*s%-10s%s\n", (int)id_width, id, (int)host_width, host, state, current);
    }
    support_print_rule(48);
    printf("Online on this page: %zu\n", online);
    printf("Offline on this page: %zu\n", offline);
    if (count == limit) {
        printf("More workers may exist. Use --offset %zu.\n", offset + limit);
    }
    cJSON_Delete(reply);
    return LQ_OK;
}

/* ----------------------------------------------------- command-line parser */

typedef struct {
    const char *name;
    int seen;
    unsigned long long value;
    unsigned long long max;
} NumericOption;

static int parse_option_number(const char *option, const char *text, unsigned long long max,
                               unsigned long long *out)
{
    switch (support_parse_unsigned(text, max, out)) {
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

/* Parses "--name value" pairs from argv[first..argc). Returns -1 to continue, or an exit code. */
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
    if (!support_is_job_type_supported(job_type)) {
        return usage_error("unsupported job type '%s'", job_type);
    }

    NumericOption options[] = {
        {"--limit", 0, 0, ULLONG_MAX},
        {"--seconds", 0, 0, ULLONG_MAX},
        {"--retries", 0, DEFAULT_MAX_RETRIES, UINT_MAX},
        {"--timeout", 0, DEFAULT_JOB_TIMEOUT_SEC, UINT_MAX},
    };
    int code = parse_numeric_options(argc, argv, 1, options, 4, "submit");
    if (code >= 0) {
        return code;
    }
    const NumericOption *limit = &options[0], *seconds = &options[1];
    const NumericOption *retries = &options[2], *timeout = &options[3];

    int is_prime = strcmp(job_type, "prime_count") == 0;
    int is_sleep = strcmp(job_type, "sleep") == 0;
    if (is_prime && seconds->seen) {
        return usage_error("option --seconds is not valid for prime_count");
    }
    if (is_sleep && limit->seen) {
        return usage_error("option --limit is not valid for sleep");
    }
    if (!is_prime && !is_sleep && (limit->seen || seconds->seen)) {
        return usage_error("job type fail takes no --limit or --seconds");
    }
    if (is_prime && !limit->seen) {
        return usage_error("missing required argument --limit <N> for prime_count");
    }
    if (is_sleep && !seconds->seen) {
        return usage_error("missing required argument --seconds <N> for sleep");
    }
    if (timeout->value < 1) {
        return usage_error("option --timeout must be at least 1 second");
    }

    JobSpec spec;
    memset(&spec, 0, sizeof(spec));
    snprintf(spec.job_type, sizeof(spec.job_type), "%s", job_type);
    if (is_prime) {
        snprintf(spec.payload, sizeof(spec.payload), "{\"limit\":%llu}", limit->value);
    } else if (is_sleep) {
        snprintf(spec.payload, sizeof(spec.payload), "{\"seconds\":%llu}", seconds->value);
    } else {
        snprintf(spec.payload, sizeof(spec.payload), "{}");
    }
    spec.max_retries = (unsigned int)retries->value;
    spec.timeout_sec = (unsigned int)timeout->value;

    if (task_validate(&spec) != LQ_OK) {
        return usage_error("job parameters rejected by validation (check the value ranges for %s)", job_type);
    }

    char job_id[LQ_ID_CAP];
    if (client_submit(config, &spec, job_id) != LQ_OK) {
        return CLIENT_EXIT_ERROR;
    }
    printf("Job submitted successfully.\n\n");
    support_print_line("Job ID:", job_id);
    support_print_line("Job type:", spec.job_type);
    support_print_line("Status:", "PENDING");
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
    if (!support_is_job_id_valid(argv[0])) {
        return usage_error("'%s' is not a valid job ID", argv[0]);
    }

    Job job;
    if (client_get_status(config, argv[0], &job) != LQ_OK) {
        return CLIENT_EXIT_ERROR;
    }
    support_print_job_details(&job);
    return CLIENT_EXIT_OK;
}

static int run_list(const ClientConfig *config, int argc, char **argv, int is_jobs)
{
    NumericOption options[] = {
        {"--offset", 0, 0, (unsigned long long)SIZE_MAX},
        {"--limit", 0, MAX_PAGE_SIZE, (unsigned long long)SIZE_MAX},
    };

    int code = parse_numeric_options(argc, argv, 0, options, 2, is_jobs ? "jobs" : "workers");
    if (code >= 0) {
        return code;
    }
    if (options[1].value < 1 || options[1].value > MAX_PAGE_SIZE) {
        return usage_error("option --limit must be between 1 and %d", MAX_PAGE_SIZE);
    }

    size_t offset = (size_t)options[0].value;
    size_t limit = (size_t)options[1].value;
    LqStatus status = is_jobs ? client_list_jobs(config, offset, limit) : client_list_workers(config, offset, limit);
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
        if (strcmp(option, "--host") != 0 && strcmp(option, "--port") != 0) {
            return usage_error("unknown option '%s'", option);
        }
        if (index + 1 >= argc) {
            return usage_error("option %s requires a value", option);
        }
        const char *value = argv[index + 1];
        if (strcmp(option, "--host") == 0) {
            if (!support_is_host_valid(value)) {
                return usage_error("invalid host '%s'", value);
            }
            snprintf(config.host, sizeof(config.host), "%s", value);
        } else {
            unsigned long long port = 0;
            if (support_parse_unsigned(value, MAX_PORT, &port) != PARSE_OK || port < 1) {
                return usage_error("invalid port '%s' (use 1 to %d)", value, MAX_PORT);
            }
            config.port = (uint16_t)port;
        }
        index += 2;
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

int main(int argc, char **argv)
{
    return client_run(argc, argv);
}
