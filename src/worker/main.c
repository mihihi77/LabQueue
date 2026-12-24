#define _POSIX_C_SOURCE 200809L

#include <cJSON.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "config.h"
#include "executor.h"
#include "heartbeat.h"
#include "models.h"
#include "protocol.h"
#include "tasks.h"
#include "worker.h"

static void sleep_ms(unsigned int ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000U);
    ts.tv_nsec = (long)((ms % 1000U) * 1000000UL);
    while (nanosleep(&ts, &ts) != 0) {
    }
}

static void make_request_id(char *buf, size_t cap, uint64_t seq) {
    snprintf(buf, cap, "req-%llu", (unsigned long long)seq);
}

static bool deserialize_job(const cJSON *resp, Job *out_job) {
    if (resp == NULL || out_job == NULL) {
        return false;
    }

    memset(out_job, 0, sizeof(*out_job));

    const cJSON *job_id = cJSON_GetObjectItemCaseSensitive(resp, "job_id");
    const cJSON *attempt_id = cJSON_GetObjectItemCaseSensitive(resp, "attempt_id");
    const cJSON *attempts = cJSON_GetObjectItemCaseSensitive(resp, "attempts");
    const cJSON *job_type = cJSON_GetObjectItemCaseSensitive(resp, "job_type");
    const cJSON *payload = cJSON_GetObjectItemCaseSensitive(resp, "payload");
    const cJSON *max_retries = cJSON_GetObjectItemCaseSensitive(resp, "max_retries");
    const cJSON *timeout_sec = cJSON_GetObjectItemCaseSensitive(resp, "timeout_sec");

    if (!cJSON_IsString(job_id) || !cJSON_IsString(attempt_id) || !cJSON_IsString(job_type) ||
        !cJSON_IsObject(payload) || !cJSON_IsNumber(max_retries) || !cJSON_IsNumber(timeout_sec)) {
        return false;
    }

    snprintf(out_job->job_id, LQ_ID_CAP, "%s", job_id->valuestring);
    snprintf(out_job->attempt_id, LQ_ID_CAP, "%s", attempt_id->valuestring);
    snprintf(out_job->spec.job_type, LQ_JOB_TYPE_CAP, "%s", job_type->valuestring);

    char *printed = cJSON_PrintUnformatted(payload);
    if (printed == NULL) {
        return false;
    }
    snprintf(out_job->spec.payload, LQ_PAYLOAD_CAP, "%s", printed);
    free(printed);

    out_job->spec.max_retries = (unsigned int)max_retries->valuedouble;
    out_job->spec.timeout_sec = (unsigned int)timeout_sec->valuedouble;
    out_job->attempts = cJSON_IsNumber(attempts) ? (unsigned int)attempts->valuedouble : 1U;
    out_job->status = JOB_RUNNING;
    return true;
}

/* Keep heartbeats running while polling the child, without forking from a
 * multithreaded process. A failed heartbeat abandons the session safely. */
static LqStatus heartbeat_due(const char *host, uint16_t port,
                              const WorkerSession *session, int64_t *next) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return LQ_ERR_INTERNAL;
    int64_t ms = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
    if (ms < *next) return LQ_OK;
    LqStatus st = heartbeat_send(host, port, session);
    if (st == LQ_OK) *next = ms + HEARTBEAT_INTERVAL_SEC * 1000LL;
    return st;
}

static LqStatus report_job(const char *host, uint16_t port,
                           const WorkerSession *session, const Job *job,
                           const ExecutionResult *res, const char *req_id) {
    cJSON *req = cJSON_CreateObject();
    if (!req) return LQ_ERR_INTERNAL;
    if (!cJSON_AddStringToObject(req, "type", res->success ? "JOB_COMPLETE" : "JOB_FAILED") ||
        !cJSON_AddStringToObject(req, "request_id", req_id) ||
        !cJSON_AddStringToObject(req, "worker_id", session->worker_id) ||
        !cJSON_AddStringToObject(req, "session_id", session->session_id) ||
        !cJSON_AddStringToObject(req, "job_id", job->job_id) ||
        !cJSON_AddStringToObject(req, "attempt_id", job->attempt_id) ||
        !cJSON_AddStringToObject(req, res->success ? "result" : "error",
            res->success ? res->result : (res->error[0] ? res->error : "execution failed"))) {
        cJSON_Delete(req);
        return LQ_ERR_INTERNAL;
    }
    cJSON *resp = NULL;
    LqStatus st = protocol_rpc(host, port, req, &resp);
    cJSON_Delete(req);
    if (st == LQ_OK) {
        const cJSON *type = cJSON_GetObjectItemCaseSensitive(resp, "type");
        const cJSON *code = cJSON_GetObjectItemCaseSensitive(resp, "code");
        if (!cJSON_IsString(type) || strcmp(type->valuestring, "ACK") != 0) {
            st = cJSON_IsNumber(code) && code->valueint < 0 ?
                (LqStatus)code->valueint : LQ_ERR_INVALID;
        }
    }
    cJSON_Delete(resp);
    return st;
}

static LqStatus worker_session_run(const char *host, uint16_t port, const char *worker_id, uint64_t *sequence) {
    if (host == NULL || port == 0 || worker_id == NULL || worker_id[0] == '\0') {
        return LQ_ERR_INVALID;
    }

    char hostname[LQ_HOSTNAME_CAP];
    if (gethostname(hostname, sizeof(hostname)) != 0) {
        snprintf(hostname, sizeof(hostname), "worker-host");
    }
    hostname[sizeof(hostname) - 1] = '\0';

    char req_id[LQ_ID_CAP];
    make_request_id(req_id, sizeof(req_id), (*sequence)++);

    cJSON *reg_req = cJSON_CreateObject();
    if (reg_req == NULL) {
        return LQ_ERR_INTERNAL;
    }
    cJSON_AddStringToObject(reg_req, "type", "REGISTER");
    cJSON_AddStringToObject(reg_req, "request_id", req_id);
    cJSON_AddStringToObject(reg_req, "worker_id", worker_id);
    cJSON_AddStringToObject(reg_req, "hostname", hostname);

    cJSON *reg_resp = NULL;
    LqStatus st = protocol_rpc(host, port, reg_req, &reg_resp);
    cJSON_Delete(reg_req);

    if (st != LQ_OK || reg_resp == NULL) {
        if (reg_resp != NULL) {
            cJSON_Delete(reg_resp);
        }
        return (st != LQ_OK) ? st : LQ_ERR_NETWORK;
    }

    const cJSON *resp_type = cJSON_GetObjectItemCaseSensitive(reg_resp, "type");
    const cJSON *session_id = cJSON_GetObjectItemCaseSensitive(reg_resp, "session_id");
    if (!cJSON_IsString(resp_type) || strcmp(resp_type->valuestring, "ACK") != 0 ||
        !cJSON_IsString(session_id)) {
        const cJSON *code = cJSON_GetObjectItemCaseSensitive(reg_resp, "code");
        LqStatus err = cJSON_IsNumber(code) && code->valueint < 0 ?
            (LqStatus)code->valueint : LQ_ERR_INVALID;
        cJSON_Delete(reg_resp);
        return err;
    }

    WorkerSession session;
    memset(&session, 0, sizeof(session));
    snprintf(session.worker_id, LQ_WORKER_ID_CAP, "%s", worker_id);
    snprintf(session.session_id, LQ_ID_CAP, "%s", session_id->valuestring);
    cJSON_Delete(reg_resp);

    int64_t next_heartbeat = 0;
    for (;;) {
        st = heartbeat_due(host, port, &session, &next_heartbeat);
        if (st != LQ_OK) return st;
        make_request_id(req_id, sizeof(req_id), (*sequence)++);

        cJSON *req_job = cJSON_CreateObject();
        if (req_job == NULL) {
            return LQ_ERR_INTERNAL;
        }
        cJSON_AddStringToObject(req_job, "type", "REQUEST_JOB");
        cJSON_AddStringToObject(req_job, "request_id", req_id);
        cJSON_AddStringToObject(req_job, "worker_id", session.worker_id);
        cJSON_AddStringToObject(req_job, "session_id", session.session_id);

        cJSON *resp = NULL;
        st = protocol_rpc(host, port, req_job, &resp);
        cJSON_Delete(req_job);

        if (st != LQ_OK || resp == NULL) {
            if (resp != NULL) {
                cJSON_Delete(resp);
            }
            return (st != LQ_OK) ? st : LQ_ERR_NETWORK;
        }

        const cJSON *type_item = cJSON_GetObjectItemCaseSensitive(resp, "type");
        if (!cJSON_IsString(type_item)) {
            cJSON_Delete(resp);
            return LQ_ERR_INVALID;
        }

        if (strcmp(type_item->valuestring, "NO_JOB") == 0) {
            cJSON_Delete(resp);
            sleep_ms(JOB_POLL_INTERVAL_SEC * 1000U);
            continue;
        }

        if (strcmp(type_item->valuestring, "ERROR") == 0) {
            const cJSON *code_item = cJSON_GetObjectItemCaseSensitive(resp, "code");
            LqStatus err_status = LQ_ERR_INVALID;
            if (cJSON_IsNumber(code_item)) {
                err_status = (LqStatus)(int)code_item->valuedouble;
            }
            fprintf(stderr, "Coordinator error (%d)\n", (int)err_status);
            cJSON_Delete(resp);
            return err_status;
        }

        if (strcmp(type_item->valuestring, "ASSIGN_JOB") == 0) {
            Job job;
            if (!deserialize_job(resp, &job)) {
                cJSON_Delete(resp);
                return LQ_ERR_INVALID;
            }
            snprintf(job.worker_id, LQ_WORKER_ID_CAP, "%s", session.worker_id);

            Execution *exec = NULL;
            ExecutionResult res = {0};
            LqStatus run_st = executor_start(&job, &exec);
            if (run_st == LQ_OK) {
                for (;;) {
                    st = heartbeat_due(host, port, &session, &next_heartbeat);
                    if (st != LQ_OK) {
                        executor_destroy(exec);
                        cJSON_Delete(resp);
                        return st;
                    }
                    run_st = executor_poll(exec, &res);
                    if (run_st != LQ_IN_PROGRESS) break;
                    sleep_ms(50U);
                }
                executor_destroy(exec);
            }
            if (run_st != LQ_OK) {
                res.success = false;
                snprintf(res.error, sizeof(res.error), "executor error (%d)", (int)run_st);
            }
            make_request_id(req_id, sizeof(req_id), (*sequence)++);
            st = report_job(host, port, &session, &job, &res, req_id);
            if (st != LQ_OK) {
                fprintf(stderr, "Job report failed (%d)\n", (int)st);
                cJSON_Delete(resp);
                return st;
            }
        }

        cJSON_Delete(resp);
    }
}

LqStatus worker_run(const char *host, uint16_t port, const char *worker_id) {
    uint64_t sequence = 1;
    for (;;) {
        LqStatus st = worker_session_run(host, port, worker_id, &sequence);
        if (st != LQ_ERR_NETWORK && st != LQ_ERR_TIMEOUT &&
            st != LQ_ERR_STALE && st != LQ_ERR_CONFLICT &&
            st != LQ_ERR_NOT_FOUND) return st;
        fprintf(stderr, "Worker session lost (%d); registering again in 2s\n", (int)st);
        sleep_ms(2000U);
    }
}

int main(int argc, char **argv) {
    const char *host = DEFAULT_HOST;
    uint16_t port = DEFAULT_PORT;
    const char *worker_id = "worker-01";

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            host = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) {
            worker_id = argv[++i];
        }
    }

    LqStatus st = worker_run(host, port, worker_id);
    return (st == LQ_OK) ? EXIT_SUCCESS : EXIT_FAILURE;
}