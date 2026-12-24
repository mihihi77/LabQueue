#define _POSIX_C_SOURCE 200809L

#include "client_support.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config.h"
#include "protocol.h"

static const char *const JOB_TYPES[] = {"prime_count", "sleep", "fail"};

/* ------------------------------------------------------- argument checks */

ParseResult support_parse_unsigned(const char *text, unsigned long long max, unsigned long long *out)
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

int support_is_host_valid(const char *host)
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

int support_is_job_id_valid(const char *job_id)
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

int support_is_job_type_supported(const char *job_type)
{
    for (size_t i = 0; i < sizeof(JOB_TYPES) / sizeof(JOB_TYPES[0]); i++) {
        if (strcmp(job_type, JOB_TYPES[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

/* --------------------------------------------------------------- display */

/* Replaces control characters so server text cannot inject terminal escapes. */
void support_sanitize(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src[i] != '\0' && i + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
    }
    dst[i] = '\0';
}

void support_print_line(const char *label, const char *value)
{
    char text[DISPLAY_CAP];
    support_sanitize(text, sizeof(text), value);
    printf("%-14s%s\n", label, text);
}

/* List views show the first 8 characters followed by "..."; the full ID is
 * always shown by submit and status. */
void support_shorten_id(char *dst, size_t cap, const char *id)
{
    char clean[DISPLAY_CAP];
    support_sanitize(clean, sizeof(clean), id);
    if (strlen(clean) > 8) {
        snprintf(dst, cap, "%.8s...", clean);
    } else {
        snprintf(dst, cap, "%s", clean);
    }
}

void support_print_rule(size_t width)
{
    for (size_t i = 0; i < width; i++) {
        putchar('-');
    }
    putchar('\n');
}

const char *support_job_status_name(JobStatus status)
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

int support_parse_job_status(const char *text, JobStatus *out)
{
    static const JobStatus all[] = {JOB_PENDING, JOB_RUNNING, JOB_COMPLETED, JOB_FAILED};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        if (strcmp(text, support_job_status_name(all[i])) == 0) {
            *out = all[i];
            return 1;
        }
    }
    return 0;
}

void support_print_job_details(const Job *job)
{
    char number[32];
    const char *worker = (job->status == JOB_PENDING || job->worker_id[0] == '\0') ? "-" : job->worker_id;

    puts("JOB DETAILS");
    support_print_rule(40);
    support_print_line("Job ID:", job->job_id);
    support_print_line("Job type:", job->spec.job_type);
    support_print_line("Status:", support_job_status_name(job->status));
    support_print_line("Worker:", worker);
    snprintf(number, sizeof(number), "%u", job->attempts);
    support_print_line("Attempts:", number);
    snprintf(number, sizeof(number), "%u", job->spec.max_retries);
    support_print_line("Max retries:", number);
    if (job->status == JOB_COMPLETED && job->result[0] != '\0') {
        support_print_line("Result:", job->result);
    }
    if (job->status == JOB_FAILED) {
        support_print_line("Error:", job->error[0] != '\0' ? job->error : "-");
    }
    support_print_rule(40);
}

/* -------------------------------------------------------------- protocol */

static void next_request_id(char *out, size_t cap)
{
    static unsigned counter = 0;
    snprintf(out, cap, "req-%ld-%03u", (long)getpid(), ++counter);
}

/* Returns {"type": type, "request_id": id}; the caller owns the result. */
cJSON *support_new_request(const char *type, char *request_id, size_t cap)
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

LqStatus support_protocol_failure(const char *detail)
{
    fprintf(stderr, "error: protocol error: %s\n", detail);
    return LQ_ERR_INTERNAL;
}

/*
 * One request/response exchange. On LQ_OK, *reply is an ACK whose request_id
 * matches and the caller must cJSON_Delete it. A coordinator ERROR sets
 * server_error->occurred and returns its code without printing; network and
 * protocol failures are printed here.
 */
LqStatus support_exchange(const ClientConfig *config, cJSON *request, const char *request_id,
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
        return support_protocol_failure("invalid reply from coordinator");
    }

    const cJSON *type = cJSON_GetObjectItemCaseSensitive(answer, "type");
    const cJSON *reply_id = cJSON_GetObjectItemCaseSensitive(answer, "request_id");
    if (protocol_validate(answer) != LQ_OK || strcmp(reply_id->valuestring, request_id) != 0) {
        cJSON_Delete(answer);
        return support_protocol_failure("malformed reply or request_id mismatch");
    }

    if (strcmp(type->valuestring, "ERROR") == 0) {
        const cJSON *message = cJSON_GetObjectItemCaseSensitive(answer, "message");
        server_error->occurred = 1;
        if (cJSON_IsString(message) && message->valuestring != NULL) {
            snprintf(server_error->message, sizeof(server_error->message), "%s", message->valuestring);
        }
        status = status_from_code(cJSON_GetObjectItemCaseSensitive(answer, "code"));
        cJSON_Delete(answer);
        return status;
    }
    if (strcmp(type->valuestring, "ACK") != 0) {
        cJSON_Delete(answer);
        return support_protocol_failure("unexpected reply type");
    }
    *reply = answer;
    return LQ_OK;
}

void support_report_server_error(LqStatus status, const char *message)
{
    char text[DISPLAY_CAP];
    support_sanitize(text, sizeof(text), message[0] != '\0' ? message : "no message");
    fprintf(stderr, "error: coordinator returned error (code %d): %s\n", (int)status, text);
}

/* -------------------------------------------------- response field access */

unsigned int support_number_field(const cJSON *object, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (cJSON_IsNumber(item) && item->valuedouble >= 0 && item->valuedouble <= (double)UINT_MAX) {
        return (unsigned int)item->valuedouble;
    }
    return 0;
}

int support_copy_string_field(const cJSON *object, const char *name, char *dst, size_t cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (item == NULL || cJSON_IsNull(item)) {
        return 1;
    }
    if (!cJSON_IsString(item) || item->valuestring == NULL || strlen(item->valuestring) >= cap) {
        return 0;
    }
    snprintf(dst, cap, "%s", item->valuestring);
    return 1;
}

int support_has_string_field(const cJSON *object, const char *name, size_t cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    return cJSON_IsString(item) && item->valuestring != NULL && item->valuestring[0] != '\0' &&
           strlen(item->valuestring) < cap;
}

size_t support_column_width(const cJSON *array, const char *field, size_t minimum)
{
    size_t width = minimum;
    const cJSON *element = NULL;
    cJSON_ArrayForEach(element, array)
    {
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(element, field);
        if (cJSON_IsString(item) && item->valuestring != NULL && strlen(item->valuestring) + 2 > width) {
            width = strlen(item->valuestring) + 2;
        }
    }
    return width;
}

void support_field_text(const cJSON *object, const char *name, char *dst, size_t cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (cJSON_IsString(item) && item->valuestring != NULL && item->valuestring[0] != '\0') {
        support_sanitize(dst, cap, item->valuestring);
    } else {
        snprintf(dst, cap, "-");
    }
}

/*
 * Maps a job object to the shared Job structure. Identifiers, the job type and
 * the result must fit their buffers: anything longer is rejected as malformed
 * instead of being cut short, including the error message.
 */
static int support_read_uint_field(const cJSON *object, const char *name, unsigned int *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsNumber(item) || item->valuedouble < 0.0 ||
        item->valuedouble > (double)UINT_MAX ||
        item->valuedouble != (double)(unsigned int)item->valuedouble) {
        return 0;
    }
    *out = (unsigned int)item->valuedouble;
    return 1;
}

LqStatus support_parse_job(const cJSON *object, const char *fallback_id, Job *out)
{
    const cJSON *status = cJSON_GetObjectItemCaseSensitive(object, "status");
    const cJSON *payload = cJSON_GetObjectItemCaseSensitive(object, "payload");

    if (out == NULL || !cJSON_IsObject(object)) {
        return LQ_ERR_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    if (!cJSON_IsString(status) || status->valuestring == NULL ||
        !support_parse_job_status(status->valuestring, &out->status) ||
        !support_copy_string_field(object, "job_id", out->job_id, sizeof(out->job_id)) ||
        !support_copy_string_field(object, "attempt_id", out->attempt_id, sizeof(out->attempt_id)) ||
        !support_copy_string_field(object, "worker_id", out->worker_id, sizeof(out->worker_id)) ||
        !support_copy_string_field(object, "job_type", out->spec.job_type, sizeof(out->spec.job_type)) ||
        !support_copy_string_field(object, "result", out->result, sizeof(out->result)) ||
        !support_copy_string_field(object, "error", out->error, sizeof(out->error)) ||
        !support_read_uint_field(object, "attempts", &out->attempts) ||
        !support_read_uint_field(object, "max_retries", &out->spec.max_retries) ||
        !support_read_uint_field(object, "timeout_sec", &out->spec.timeout_sec) ||
        out->spec.job_type[0] == '\0' || out->spec.max_retries > MAX_RETRIES ||
        out->spec.timeout_sec == 0 || out->spec.timeout_sec > MAX_JOB_TIMEOUT_SEC ||
        !cJSON_IsObject(payload)) {
        return LQ_ERR_INTERNAL;
    }
    if (out->job_id[0] == '\0' && fallback_id != NULL &&
        strlen(fallback_id) < sizeof(out->job_id)) {
        snprintf(out->job_id, sizeof(out->job_id), "%s", fallback_id);
    }
    if (out->job_id[0] == '\0') {
        return LQ_ERR_INTERNAL;
    }

    char *compact_payload = cJSON_PrintUnformatted(payload);
    if (compact_payload == NULL || strlen(compact_payload) >= sizeof(out->spec.payload)) {
        cJSON_free(compact_payload);
        return LQ_ERR_INTERNAL;
    }
    snprintf(out->spec.payload, sizeof(out->spec.payload), "%s", compact_payload);
    cJSON_free(compact_payload);
    return LQ_OK;
}
