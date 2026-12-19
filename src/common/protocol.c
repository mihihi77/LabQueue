/*
 * Validates LabQueue wire messages and performs a single TCP request and reply.
 * Checks the reply schema and request ID within one monotonic RPC deadline.
 */

#include "protocol_internal.h"

#include <errno.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

#include "config.h"
#include "network_internal.h"

typedef enum {
    MESSAGE_INVALID,
    MESSAGE_REGISTER,
    MESSAGE_SUBMIT_JOB,
    MESSAGE_REQUEST_JOB,
    MESSAGE_HEARTBEAT,
    MESSAGE_JOB_COMPLETE,
    MESSAGE_JOB_FAILED,
    MESSAGE_GET_STATUS,
    MESSAGE_LIST_JOBS,
    MESSAGE_LIST_WORKERS,
    MESSAGE_ACK,
    MESSAGE_ASSIGN_JOB,
    MESSAGE_NO_JOB,
    MESSAGE_ERROR,
    MESSAGE_ACK_EMPTY,
    MESSAGE_ACK_SESSION,
    MESSAGE_ACK_JOB_ID,
    MESSAGE_ACK_JOB,
    MESSAGE_ACK_JOBS,
    MESSAGE_ACK_WORKERS
} MessageKind;

static const char *const wire_types[] = {
    [MESSAGE_REGISTER] = "REGISTER",
    [MESSAGE_SUBMIT_JOB] = "SUBMIT_JOB",
    [MESSAGE_REQUEST_JOB] = "REQUEST_JOB",
    [MESSAGE_HEARTBEAT] = "HEARTBEAT",
    [MESSAGE_JOB_COMPLETE] = "JOB_COMPLETE",
    [MESSAGE_JOB_FAILED] = "JOB_FAILED",
    [MESSAGE_GET_STATUS] = "GET_STATUS",
    [MESSAGE_LIST_JOBS] = "LIST_JOBS",
    [MESSAGE_LIST_WORKERS] = "LIST_WORKERS",
    [MESSAGE_ACK] = "ACK",
    [MESSAGE_ASSIGN_JOB] = "ASSIGN_JOB",
    [MESSAGE_NO_JOB] = "NO_JOB",
    [MESSAGE_ERROR] = "ERROR",
};

typedef struct {
    const char *name;
    bool (*validate)(const cJSON *value);
} Field;

#define FIELDS(...) ((const Field[]){__VA_ARGS__, {NULL, NULL}})
#define JOB_SPEC_FIELDS \
    {"job_type", valid_job_type}, {"payload", valid_payload}, \
    {"max_retries", valid_retries}, {"timeout_sec", valid_timeout}
#define SESSION_FIELDS {"worker_id", valid_worker_id}, {"session_id", valid_opaque_id}

static const cJSON *item(const cJSON *object, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static bool matches_fields(const cJSON *object, bool envelope, const Field *fields)
{
    if (!cJSON_IsObject(object)) {
        return false;
    }
    int count = envelope ? 2 : 0;
    for (const Field *field = fields; field->name != NULL; ++field) {
        if (!field->validate(item(object, field->name))) {
            return false;
        }
        ++count;
    }
    /* With every required name present, any extra key also catches duplicates. */
    return cJSON_GetArraySize(object) == count;
}

static bool bounded_string(const cJSON *value, size_t capacity, bool allow_empty)
{
    return cJSON_IsString(value) && value->valuestring != NULL &&
           (allow_empty || value->valuestring[0] != '\0') &&
           strnlen(value->valuestring, capacity) < capacity;
}

static bool valid_request_id(const cJSON *value)
{
    if (!bounded_string(value, LQ_ID_CAP, false)) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)value->valuestring; *p != '\0'; ++p) {
        if (*p > 0x7f) {
            return false;
        }
    }
    return true;
}

const char *protocol_request_id(const cJSON *message)
{
    if (!cJSON_IsObject(message)) {
        return NULL;
    }
    const cJSON *id = NULL;
    for (const cJSON *field = message->child; field != NULL; field = field->next) {
        if (field->string != NULL && strcmp(field->string, "request_id") == 0) {
            if (id != NULL) {
                return NULL;
            }
            id = field;
        }
    }
    return valid_request_id(id) ? id->valuestring : NULL;
}

static bool valid_opaque_id(const cJSON *value)
{
    return bounded_string(value, LQ_ID_CAP, false);
}

static bool valid_optional_id(const cJSON *value)
{
    return bounded_string(value, LQ_ID_CAP, true);
}

static bool valid_worker_id(const cJSON *value)
{
    if (!bounded_string(value, LQ_WORKER_ID_CAP, false)) {
        return false;
    }
    for (const char *p = value->valuestring; *p != '\0'; ++p) {
        if (!(('a' <= *p && *p <= 'z') || ('A' <= *p && *p <= 'Z') ||
              ('0' <= *p && *p <= '9') || *p == '_' || *p == '.' || *p == '-')) {
            return false;
        }
    }
    return true;
}

static bool valid_optional_worker_id(const cJSON *value)
{
    return bounded_string(value, LQ_WORKER_ID_CAP, true) &&
           (value->valuestring[0] == '\0' || valid_worker_id(value));
}

static bool valid_hostname(const cJSON *value)
{
    return bounded_string(value, LQ_HOSTNAME_CAP, false);
}

static bool valid_job_type(const cJSON *value)
{
    return bounded_string(value, LQ_JOB_TYPE_CAP, false);
}

static bool valid_result(const cJSON *value)
{
    return bounded_string(value, LQ_RESULT_CAP, true);
}

static bool valid_error(const cJSON *value)
{
    return bounded_string(value, LQ_ERROR_CAP, true);
}

static bool valid_error_message(const cJSON *value)
{
    return bounded_string(value, LQ_ERROR_CAP, false);
}

static bool integer_between(const cJSON *value, int lower, int upper)
{
    return cJSON_IsNumber(value) && value->valuedouble >= lower &&
           value->valuedouble <= upper && value->valuedouble == (double)(int)value->valuedouble;
}

static bool valid_error_code(const cJSON *value)
{
    return integer_between(value, LQ_ERR_CONFLICT, LQ_ERR_INVALID);
}

static bool valid_retries(const cJSON *value)
{
    return integer_between(value, 0, MAX_RETRIES);
}

static bool valid_timeout(const cJSON *value)
{
    return integer_between(value, 1, MAX_JOB_TIMEOUT_SEC);
}

static bool valid_attempts(const cJSON *value)
{
    return integer_between(value, 0, MAX_RETRIES + 1);
}

static bool valid_offset(const cJSON *value)
{
    return integer_between(value, 0, MAX_LIST_OFFSET);
}

static bool valid_limit(const cJSON *value)
{
    return integer_between(value, 1, MAX_PAGE_SIZE);
}

static bool valid_count(const cJSON *value)
{
    return integer_between(value, 0, MAX_PAGE_SIZE);
}

static bool valid_epoch(const cJSON *value)
{
    if (!cJSON_IsNumber(value)) {
        return false;
    }
    double seconds = value->valuedouble;
    return seconds >= -0x1p63 && seconds < 0x1p63 && seconds == (double)(int64_t)seconds;
}

static bool valid_payload_tree(const cJSON *value)
{
    if (cJSON_IsNumber(value) && !isfinite(value->valuedouble)) {
        return false;
    }
    if (cJSON_IsObject(value)) {
        /* Message objects have fixed schemas, but task payloads have arbitrary keys. */
        for (const cJSON *entry = value->child; entry != NULL; entry = entry->next) {
            if (entry->string == NULL) {
                return false;
            }
            for (const cJSON *next = entry->next; next != NULL; next = next->next) {
                if (next->string == NULL || strcmp(entry->string, next->string) == 0) {
                    return false;
                }
            }
        }
    }
    if (cJSON_IsObject(value) || cJSON_IsArray(value)) {
        for (const cJSON *entry = value->child; entry != NULL; entry = entry->next) {
            if (!valid_payload_tree(entry)) {
                return false;
            }
        }
    }
    return !cJSON_IsRaw(value);
}

static bool valid_payload(const cJSON *value)
{
    /* Include the printer's extra capacity while enforcing the C payload limit. */
    char compact[LQ_PAYLOAD_CAP + 5];
    return cJSON_IsObject(value) &&
           cJSON_PrintPreallocated((cJSON *)value, compact, sizeof(compact), false) &&
           strlen(compact) < LQ_PAYLOAD_CAP && valid_payload_tree(value);
}

static bool string_is(const cJSON *value, const char *expected)
{
    return cJSON_IsString(value) && value->valuestring != NULL &&
           strcmp(value->valuestring, expected) == 0;
}

static bool valid_job_status(const cJSON *value)
{
    return string_is(value, "PENDING") || string_is(value, "RUNNING") ||
           string_is(value, "COMPLETED") || string_is(value, "FAILED");
}

static bool valid_worker_status(const cJSON *value)
{
    return string_is(value, "IDLE") || string_is(value, "BUSY") || string_is(value, "OFFLINE");
}

static bool valid_job(const cJSON *value)
{
    if (!matches_fields(value, false, FIELDS(
            {"job_id", valid_opaque_id}, {"attempt_id", valid_optional_id},
            {"worker_id", valid_optional_worker_id}, JOB_SPEC_FIELDS, {"status", valid_job_status},
            {"attempts", valid_attempts}, {"result", valid_result}, {"error", valid_error}))) {
        return false;
    }
    int attempts = item(value, "attempts")->valueint;
    if (attempts > 1 + item(value, "max_retries")->valueint) {
        return false;
    }
    const cJSON *status = item(value, "status");
    bool has_attempt = item(value, "attempt_id")->valuestring[0] != '\0';
    bool has_worker = item(value, "worker_id")->valuestring[0] != '\0';
    if (string_is(status, "PENDING")) {
        return !has_attempt && !has_worker;
    }
    if (string_is(status, "RUNNING")) {
        return has_attempt && has_worker && attempts > 0;
    }
    return has_attempt == has_worker;
}

static bool valid_worker(const cJSON *value)
{
    if (!matches_fields(value, false, FIELDS(
            {"worker_id", valid_worker_id}, {"hostname", valid_hostname}, {"status", valid_worker_status},
            {"current_job_id", valid_optional_id}, {"last_heartbeat", valid_epoch}))) {
        return false;
    }
    bool has_job = item(value, "current_job_id")->valuestring[0] != '\0';
    return has_job == string_is(item(value, "status"), "BUSY");
}

static bool valid_page(const cJSON *array, bool (*validate_entry)(const cJSON *))
{
    if (!cJSON_IsArray(array) || cJSON_GetArraySize(array) > MAX_PAGE_SIZE) {
        return false;
    }
    for (const cJSON *entry = array->child; entry != NULL; entry = entry->next) {
        if (!validate_entry(entry)) {
            return false;
        }
    }
    return true;
}

static bool valid_jobs(const cJSON *value)
{
    return valid_page(value, valid_job);
}

static bool valid_workers(const cJSON *value)
{
    return valid_page(value, valid_worker);
}

static MessageKind ack_kind(const cJSON *message)
{
    if (cJSON_GetArraySize(message) == 2) {
        return MESSAGE_ACK_EMPTY;
    }
    if (matches_fields(message, true, FIELDS({"session_id", valid_opaque_id}))) {
        return MESSAGE_ACK_SESSION;
    }
    if (matches_fields(message, true, FIELDS({"job_id", valid_opaque_id}))) {
        return MESSAGE_ACK_JOB_ID;
    }
    if (matches_fields(message, true, FIELDS({"job", valid_job}))) {
        return MESSAGE_ACK_JOB;
    }
    const cJSON *count = item(message, "count");
    if (matches_fields(message, true, FIELDS({"jobs", valid_jobs}, {"count", valid_count})) &&
        count->valueint == cJSON_GetArraySize(item(message, "jobs"))) {
        return MESSAGE_ACK_JOBS;
    }
    if (matches_fields(message, true, FIELDS({"workers", valid_workers}, {"count", valid_count})) &&
        count->valueint == cJSON_GetArraySize(item(message, "workers"))) {
        return MESSAGE_ACK_WORKERS;
    }
    return MESSAGE_INVALID;
}

static MessageKind wire_kind(const cJSON *message)
{
    const cJSON *type = item(message, "type");
    for (size_t i = 1; i < sizeof(wire_types) / sizeof(wire_types[0]); ++i) {
        if (string_is(type, wire_types[i])) {
            return (MessageKind)i;
        }
    }
    return MESSAGE_INVALID;
}

static MessageKind validated_kind(const cJSON *message)
{
    if (!cJSON_IsObject(message)) {
        return MESSAGE_INVALID;
    }
    MessageKind kind = wire_kind(message);
    const cJSON *request_id = item(message, "request_id");
    if (!valid_request_id(request_id) && !(kind == MESSAGE_ERROR && cJSON_IsNull(request_id))) {
        return MESSAGE_INVALID;
    }

    bool valid;
    switch (kind) {
    case MESSAGE_REGISTER:
        valid = matches_fields(message, true, FIELDS(
            {"worker_id", valid_worker_id}, {"hostname", valid_hostname}));
        break;
    case MESSAGE_SUBMIT_JOB:
        valid = matches_fields(message, true, FIELDS(JOB_SPEC_FIELDS));
        break;
    case MESSAGE_REQUEST_JOB:
    case MESSAGE_HEARTBEAT:
        valid = matches_fields(message, true, FIELDS(SESSION_FIELDS));
        break;
    case MESSAGE_JOB_COMPLETE:
        valid = matches_fields(message, true, FIELDS(
            SESSION_FIELDS, {"job_id", valid_opaque_id}, {"attempt_id", valid_opaque_id},
            {"result", valid_result}));
        break;
    case MESSAGE_JOB_FAILED:
        valid = matches_fields(message, true, FIELDS(
            SESSION_FIELDS, {"job_id", valid_opaque_id}, {"attempt_id", valid_opaque_id},
            {"error", valid_error}));
        break;
    case MESSAGE_GET_STATUS:
        valid = matches_fields(message, true, FIELDS({"job_id", valid_opaque_id}));
        break;
    case MESSAGE_LIST_JOBS:
    case MESSAGE_LIST_WORKERS:
        valid = matches_fields(message, true, FIELDS({"offset", valid_offset}, {"limit", valid_limit}));
        break;
    case MESSAGE_ACK:
        return ack_kind(message);
    case MESSAGE_ASSIGN_JOB:
        if (matches_fields(message, true, FIELDS(JOB_SPEC_FIELDS, {"job_id", valid_opaque_id},
                {"attempt_id", valid_opaque_id}, {"attempts", valid_attempts})) &&
            integer_between(item(message, "attempts"), 1, item(message, "max_retries")->valueint + 1)) {
            return kind;
        }
        return MESSAGE_INVALID;
    case MESSAGE_NO_JOB:
        return cJSON_GetArraySize(message) == 2 ? kind : MESSAGE_INVALID;
    case MESSAGE_ERROR:
        valid = matches_fields(message, true, FIELDS({"code", valid_error_code}, {"message", valid_error_message}));
        break;
    default:
        return MESSAGE_INVALID;
    }

    return valid ? kind : MESSAGE_INVALID;
}

LqStatus protocol_validate(const cJSON *message)
{
    return validated_kind(message) == MESSAGE_INVALID ? LQ_ERR_INVALID : LQ_OK;
}

static bool expected_reply(MessageKind request_kind, MessageKind reply_kind)
{
    if (reply_kind == MESSAGE_ERROR) {
        return true;
    }
    switch (request_kind) {
    case MESSAGE_REGISTER:
        return reply_kind == MESSAGE_ACK_SESSION;
    case MESSAGE_SUBMIT_JOB:
        return reply_kind == MESSAGE_ACK_JOB_ID;
    case MESSAGE_REQUEST_JOB:
        return reply_kind == MESSAGE_ASSIGN_JOB || reply_kind == MESSAGE_NO_JOB;
    case MESSAGE_HEARTBEAT:
    case MESSAGE_JOB_COMPLETE:
    case MESSAGE_JOB_FAILED:
        return reply_kind == MESSAGE_ACK_EMPTY;
    case MESSAGE_GET_STATUS:
        return reply_kind == MESSAGE_ACK_JOB;
    case MESSAGE_LIST_JOBS:
        return reply_kind == MESSAGE_ACK_JOBS;
    case MESSAGE_LIST_WORKERS:
        return reply_kind == MESSAGE_ACK_WORKERS;
    default:
        return false;
    }
}

static bool valid_reply(const cJSON *request, MessageKind request_kind, const cJSON *reply)
{
    MessageKind reply_kind = validated_kind(reply);
    const cJSON *reply_id = item(reply, "request_id");
    if (!expected_reply(request_kind, reply_kind) ||
        !string_is(reply_id, item(request, "request_id")->valuestring)) {
        return false;
    }
    if (reply_kind == MESSAGE_ACK_JOBS || reply_kind == MESSAGE_ACK_WORKERS) {
        return item(reply, "count")->valueint <= item(request, "limit")->valueint;
    }
    if (reply_kind == MESSAGE_ACK_JOB) {
        return string_is(item(item(reply, "job"), "job_id"), item(request, "job_id")->valuestring);
    }
    return true;
}

LqStatus protocol_rpc(const char *host, uint16_t port, const cJSON *request, cJSON **response)
{
    if (response == NULL) {
        return LQ_ERR_INVALID;
    }
    *response = NULL;
    if (host == NULL || host[0] == '\0' || port == 0) {
        return LQ_ERR_INVALID;
    }

    int64_t deadline = net_start_deadline();
    if (deadline < 0) {
        return LQ_ERR_INTERNAL;
    }
    MessageKind request_kind = validated_kind(request);
    if (request_kind < MESSAGE_REGISTER || request_kind > MESSAGE_LIST_WORKERS) {
        return LQ_ERR_INVALID;
    }

    int fd = net_connect_until(host, port, deadline);
    if (fd < 0) {
        return errno == ETIMEDOUT ? LQ_ERR_TIMEOUT : LQ_ERR_NETWORK;
    }

    cJSON *reply = NULL;
    LqStatus status = net_send_json_until(fd, request, deadline);
    if (status == LQ_OK) {
        status = net_recv_json_until(fd, &reply, deadline);
        if (status == LQ_ERR_INVALID || (status == LQ_OK && !valid_reply(request, request_kind, reply))) {
            status = LQ_ERR_NETWORK;
        }
    }
    close(fd);

    if (status == LQ_OK) {
        int remaining = net_remaining_ms(deadline);
        if (remaining > 0) {
            *response = reply;
            return LQ_OK;
        }
        status = remaining == 0 ? LQ_ERR_TIMEOUT : LQ_ERR_INTERNAL;
    }
    cJSON_Delete(reply);
    return status;
}
