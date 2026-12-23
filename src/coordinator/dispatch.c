/*
 * Routes validated requests to the owning modules and encodes their replies.
 */

#include "dispatch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../common/protocol_internal.h"
#include "config.h"
#include "registry.h"
#include "scheduler.h"
#include "tasks.h"

typedef struct {
    Db *db;
    const cJSON *message;
    const char *id;
} Request;

static const cJSON *get(const cJSON *message, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(message, key);
}

static const char *text(const cJSON *message, const char *key)
{
    const cJSON *value = get(message, key);
    return cJSON_IsString(value) ? value->valuestring : NULL;
}

static cJSON *envelope(const char *type, const char *id)
{
    cJSON *reply = cJSON_CreateObject();
    if (reply == NULL) {
        return NULL;
    }
    if (cJSON_AddStringToObject(reply, "type", type) == NULL ||
        (id != NULL ? cJSON_AddStringToObject(reply, "request_id", id) :
                      cJSON_AddNullToObject(reply, "request_id")) == NULL) {
        cJSON_Delete(reply);
        return NULL;
    }
    return reply;
}

cJSON *coordinator_error(const char *request_id, LqStatus status)
{
    const char *reason;
    switch (status) {
    case LQ_ERR_INVALID: reason = "invalid request or parameters"; break;
    case LQ_ERR_NETWORK: reason = "connection error"; break;
    case LQ_ERR_DATABASE: reason = "database operation failed"; break;
    case LQ_ERR_NOT_FOUND: reason = "job not found"; break;
    case LQ_ERR_STALE: reason = "stale session or attempt"; break;
    case LQ_ERR_TIMEOUT: reason = "operation timed out"; break;
    case LQ_ERR_CONFLICT: reason = "worker session or assignment conflict"; break;
    default: status = LQ_ERR_INTERNAL; reason = "coordinator operation failed"; break;
    }
    cJSON *reply = envelope("ERROR", request_id);
    if (reply != NULL && cJSON_AddNumberToObject(reply, "code", status) != NULL &&
        cJSON_AddStringToObject(reply, "message", reason) != NULL) {
        return reply;
    }
    cJSON_Delete(reply);
    return NULL;
}

static cJSON *ack(const Request *request, LqStatus status)
{
    return status == LQ_OK ? envelope("ACK", request->id) : coordinator_error(request->id, status);
}

static cJSON *ack_id(const Request *request, LqStatus status, const char *name, const char *id)
{
    cJSON *reply = ack(request, status);
    if (status == LQ_OK && reply != NULL && cJSON_AddStringToObject(reply, name, id) == NULL) {
        cJSON_Delete(reply);
        return NULL;
    }
    return reply;
}

static WorkerSession worker_session(const cJSON *request)
{
    WorkerSession session = {0};
    /* protocol_validate has already checked both string capacities. */
    strcpy(session.worker_id, text(request, "worker_id"));
    strcpy(session.session_id, text(request, "session_id"));
    return session;
}

static cJSON *handle_register(const Request *request)
{
    WorkerSession session = {0};
    LqStatus status = registry_register(request->db, text(request->message, "worker_id"),
                                        text(request->message, "hostname"), &session);
    return ack_id(request, status, "session_id", session.session_id);
}

static cJSON *handle_submit(const Request *request)
{
    JobSpec spec = {0};
    strcpy(spec.job_type, text(request->message, "job_type"));
    spec.max_retries = (unsigned int)get(request->message, "max_retries")->valueint;
    spec.timeout_sec = (unsigned int)get(request->message, "timeout_sec")->valueint;
    char *payload = cJSON_PrintUnformatted(get(request->message, "payload"));
    if (payload == NULL) {
        return coordinator_error(request->id, LQ_ERR_INTERNAL);
    }
    size_t length = strlen(payload);
    if (length >= sizeof(spec.payload)) {
        cJSON_free(payload);
        return coordinator_error(request->id, LQ_ERR_INVALID);
    }
    memcpy(spec.payload, payload, length + 1);
    cJSON_free(payload);

    Job job = {0};
    LqStatus status = task_validate(&spec);
    if (status == LQ_OK) {
        status = db_submit_job(request->db, &spec, &job);
    }
    return ack_id(request, status, "job_id", job.job_id);
}

static bool add_job_fields(cJSON *object, const Job *job)
{
    size_t length = strnlen(job->spec.payload, sizeof(job->spec.payload));
    if (length == sizeof(job->spec.payload)) {
        return false;
    }
    cJSON *payload = cJSON_ParseWithLengthOpts(job->spec.payload, length + 1, NULL, true);
    if (!cJSON_IsObject(payload) || !cJSON_AddItemToObject(object, "payload", payload)) {
        cJSON_Delete(payload);
        return false;
    }
    return cJSON_AddStringToObject(object, "job_id", job->job_id) != NULL &&
           cJSON_AddStringToObject(object, "attempt_id", job->attempt_id) != NULL &&
           cJSON_AddStringToObject(object, "job_type", job->spec.job_type) != NULL &&
           cJSON_AddNumberToObject(object, "attempts", job->attempts) != NULL &&
           cJSON_AddNumberToObject(object, "max_retries", job->spec.max_retries) != NULL &&
           cJSON_AddNumberToObject(object, "timeout_sec", job->spec.timeout_sec) != NULL;
}

static cJSON *handle_claim(const Request *request)
{
    WorkerSession session = worker_session(request->message);
    Job job = {0};
    LqStatus status = scheduler_claim_job(request->db, &session, &job);
    if (status == LQ_NO_JOB) {
        return envelope("NO_JOB", request->id);
    }
    if (status != LQ_OK) {
        return coordinator_error(request->id, status);
    }

    cJSON *reply = envelope("ASSIGN_JOB", request->id);
    if (reply != NULL && add_job_fields(reply, &job)) {
        return reply;
    }
    /* A committed assignment with no reply must expire through normal recovery. */
    cJSON_Delete(reply);
    return NULL;
}

static cJSON *handle_heartbeat(const Request *request)
{
    WorkerSession session = worker_session(request->message);
    return ack(request, db_update_heartbeat(request->db, &session));
}

static cJSON *handle_complete(const Request *request)
{
    const cJSON *message = request->message;
    WorkerSession session = worker_session(message);
    return ack(request, db_complete_job(request->db, &session, text(message, "job_id"),
                                        text(message, "attempt_id"), text(message, "result")));
}

static cJSON *handle_failure(const Request *request)
{
    const cJSON *message = request->message;
    WorkerSession session = worker_session(message);
    return ack(request, db_fail_job(request->db, &session, text(message, "job_id"),
                                    text(message, "attempt_id"), text(message, "error")));
}

static const char *job_status(JobStatus status)
{
    switch (status) {
    case JOB_PENDING: return "PENDING";
    case JOB_RUNNING: return "RUNNING";
    case JOB_COMPLETED: return "COMPLETED";
    case JOB_FAILED: return "FAILED";
    }
    return NULL;
}

static const char *worker_status(WorkerStatus status)
{
    switch (status) {
    case WORKER_IDLE: return "IDLE";
    case WORKER_BUSY: return "BUSY";
    case WORKER_OFFLINE: return "OFFLINE";
    }
    return NULL;
}

static cJSON *job_object(const Job *job)
{
    const char *status = job_status(job->status);
    cJSON *object = cJSON_CreateObject();
    if (object != NULL && status != NULL && add_job_fields(object, job) &&
        cJSON_AddStringToObject(object, "worker_id", job->worker_id) != NULL &&
        cJSON_AddStringToObject(object, "status", status) != NULL &&
        cJSON_AddStringToObject(object, "result", job->result) != NULL &&
        cJSON_AddStringToObject(object, "error", job->error) != NULL) {
        return object;
    }
    cJSON_Delete(object);
    return NULL;
}

static cJSON *worker_object(const WorkerInfo *worker)
{
    const char *status = worker_status(worker->status);
    cJSON *object = cJSON_CreateObject();
    if (object != NULL && status != NULL &&
        cJSON_AddStringToObject(object, "worker_id", worker->worker_id) != NULL &&
        cJSON_AddStringToObject(object, "hostname", worker->hostname) != NULL &&
        cJSON_AddStringToObject(object, "status", status) != NULL &&
        cJSON_AddStringToObject(object, "current_job_id", worker->current_job_id) != NULL &&
        cJSON_AddNumberToObject(object, "last_heartbeat", (double)worker->last_heartbeat) != NULL) {
        return object;
    }
    cJSON_Delete(object);
    return NULL;
}

static cJSON *handle_get_status(const Request *request)
{
    Job job = {0};
    LqStatus status = db_get_job(request->db, text(request->message, "job_id"), &job);
    if (status != LQ_OK) {
        return coordinator_error(request->id, status);
    }
    cJSON *reply = envelope("ACK", request->id);
    cJSON *object = job_object(&job);
    if (reply != NULL && object != NULL && cJSON_AddItemToObject(reply, "job", object)) {
        return reply;
    }
    cJSON_Delete(object);
    cJSON_Delete(reply);
    return coordinator_error(request->id, LQ_ERR_INTERNAL);
}

static cJSON *build_page(const Request *request, const char *key, const Job *jobs,
                         const WorkerInfo *workers, size_t count)
{
    cJSON *reply = envelope("ACK", request->id);
    if (reply == NULL) {
        return NULL;
    }
    cJSON *array = cJSON_AddArrayToObject(reply, key);
    cJSON *reply_count = cJSON_AddNumberToObject(reply, "count", 0);
    char *frame = malloc(MAX_MESSAGE_SIZE + 1 + 5);
    if (array == NULL || reply_count == NULL || frame == NULL) {
        free(frame);
        cJSON_Delete(reply);
        return coordinator_error(request->id, LQ_ERR_INTERNAL);
    }

    for (size_t i = 0; i < count; ++i) {
        cJSON *object = jobs != NULL ? job_object(&jobs[i]) : worker_object(&workers[i]);
        if (object == NULL || !cJSON_AddItemToArray(array, object)) {
            cJSON_Delete(object);
            free(frame);
            cJSON_Delete(reply);
            return coordinator_error(request->id, LQ_ERR_INTERNAL);
        }
        cJSON_SetNumberValue(reply_count, (double)(i + 1));
        if (!cJSON_PrintPreallocated(reply, frame, MAX_MESSAGE_SIZE + 1 + 5, false) ||
            strlen(frame) > MAX_MESSAGE_SIZE) {
            cJSON_Delete(cJSON_DetachItemViaPointer(array, object));
            cJSON_SetNumberValue(reply_count, (double)i);
            break;
        }
    }
    free(frame);
    return reply;
}

static cJSON *handle_list_jobs(const Request *request)
{
    Job jobs[MAX_PAGE_SIZE];
    size_t offset = (size_t)get(request->message, "offset")->valueint;
    size_t limit = (size_t)get(request->message, "limit")->valueint;
    size_t count = 0;
    LqStatus status = db_list_jobs(request->db, offset, limit, jobs, &count);
    if (status != LQ_OK || count > limit) {
        return coordinator_error(request->id, status == LQ_OK ? LQ_ERR_INTERNAL : status);
    }
    return build_page(request, "jobs", jobs, NULL, count);
}

static cJSON *handle_list_workers(const Request *request)
{
    WorkerInfo workers[MAX_PAGE_SIZE];
    size_t offset = (size_t)get(request->message, "offset")->valueint;
    size_t limit = (size_t)get(request->message, "limit")->valueint;
    size_t count = 0;
    LqStatus status = db_list_workers(request->db, offset, limit, workers, &count);
    if (status != LQ_OK || count > limit) {
        return coordinator_error(request->id, status == LQ_OK ? LQ_ERR_INTERNAL : status);
    }
    return build_page(request, "workers", NULL, workers, count);
}

static void safe_id(const char *value, char out[LQ_WORKER_ID_CAP])
{
    size_t i = 0;
    if (value != NULL) {
        while (i + 1 < LQ_WORKER_ID_CAP && value[i] != '\0') {
            unsigned char byte = (unsigned char)value[i];
            out[i++] = byte > ' ' && byte < 0x7f ? (char)byte : '?';
        }
    }
    out[i] = '\0';
}

static void log_reply(const char *event, const cJSON *request, const cJSON *reply)
{
    time_t now = time(NULL);
    struct tm utc;
    char time_text[sizeof("2000-01-01T00:00:00Z")] = "-";
    if (gmtime_r(&now, &utc) != NULL) {
        (void)strftime(time_text, sizeof(time_text), "%Y-%m-%dT%H:%M:%SZ", &utc);
    }
    char worker[LQ_WORKER_ID_CAP], job[LQ_WORKER_ID_CAP], attempt[LQ_WORKER_ID_CAP];
    const char *job_id = text(reply, "job_id");
    const char *attempt_id = text(reply, "attempt_id");
    safe_id(text(request, "worker_id"), worker);
    safe_id(job_id != NULL ? job_id : text(request, "job_id"), job);
    safe_id(attempt_id != NULL ? attempt_id : text(request, "attempt_id"), attempt);
    const char *outcome = text(reply, "type");
    const cJSON *code = get(reply, "code");
    const cJSON *number = get(reply, "attempts");
    const char *reason = text(reply, "message");
    fprintf(stderr, "[%s] %s event=%s outcome=%s code=%d job=%s attempt=%s attempt_number=%d worker=%s reason=%s\n",
            outcome == NULL || code != NULL ? "WARN" : "INFO", time_text, event,
            outcome != NULL ? outcome : "NO_REPLY", code != NULL ? code->valueint : 0,
            job, attempt, number != NULL ? number->valueint : 0, worker, reason != NULL ? reason : "-");
}

cJSON *coordinator_dispatch(Db *db, const cJSON *request)
{
    static const struct {
        const char *type;
        cJSON *(*handle)(const Request *request);
    } routes[] = {
        {"REGISTER", handle_register}, {"SUBMIT_JOB", handle_submit},
        {"REQUEST_JOB", handle_claim}, {"HEARTBEAT", handle_heartbeat},
        {"JOB_COMPLETE", handle_complete}, {"JOB_FAILED", handle_failure},
        {"GET_STATUS", handle_get_status}, {"LIST_JOBS", handle_list_jobs},
        {"LIST_WORKERS", handle_list_workers},
    };
    const char *id = protocol_request_id(request);
    if (id != NULL && protocol_validate(request) == LQ_OK) {
        const char *type = text(request, "type");
        for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
            if (strcmp(routes[i].type, type) != 0) {
                continue;
            }
            Request context = {.db = db, .message = request, .id = id};
            cJSON *reply = routes[i].handle(&context);
            if (reply != NULL && protocol_validate(reply) != LQ_OK) {
                /* A mutation may already have committed. A missing reply preserves ambiguity. */
                cJSON_Delete(reply);
                reply = NULL;
            }
            log_reply(routes[i].type, request, reply);
            return reply;
        }
    }
    cJSON *reply = coordinator_error(id, LQ_ERR_INVALID);
    log_reply("invalid_request", NULL, reply);
    return reply;
}
