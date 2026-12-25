#define _POSIX_C_SOURCE 200809L

#include <cJSON.h>
#include <errno.h>
#include <signal.h>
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

static volatile sig_atomic_t g_stop_requested = 0;

static void handle_signal(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static bool install_signal_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    return sigaction(SIGINT, &sa, NULL) == 0 && sigaction(SIGTERM, &sa, NULL) == 0;
}

static int64_t monotonic_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static void sleep_ms(unsigned int ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000U);
    ts.tv_nsec = (long)((ms % 1000U) * 1000000UL);
    while (!g_stop_requested && nanosleep(&ts, &ts) != 0 && errno == EINTR) {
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

/* protocol_rpc has already checked the response schema and request ID. */
static LqStatus response_status(const cJSON *response) {
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(response, "code");
    return cJSON_IsNumber(code) ? (LqStatus)code->valueint : LQ_OK;
}

static LqStatus register_session(const char *host, uint16_t port, const char *worker_id,
                                 const char *hostname, uint64_t *seq, WorkerSession *out_session) {
    char req_id[LQ_ID_CAP];
    make_request_id(req_id, sizeof(req_id), (*seq)++);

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

    st = response_status(reg_resp);
    if (st != LQ_OK) {
        cJSON_Delete(reg_resp);
        return st;
    }
    const cJSON *resp_type = cJSON_GetObjectItemCaseSensitive(reg_resp, "type");
    const cJSON *session_id = cJSON_GetObjectItemCaseSensitive(reg_resp, "session_id");
    if (!cJSON_IsString(resp_type) || strcmp(resp_type->valuestring, "ACK") != 0 ||
        !cJSON_IsString(session_id)) {
        cJSON_Delete(reg_resp);
        return LQ_ERR_INVALID;
    }

    memset(out_session, 0, sizeof(*out_session));
    snprintf(out_session->worker_id, LQ_WORKER_ID_CAP, "%s", worker_id);
    snprintf(out_session->session_id, LQ_ID_CAP, "%s", session_id->valuestring);
    cJSON_Delete(reg_resp);
    return LQ_OK;
}

static LqStatus report_result_once(const char *host, uint16_t port, const WorkerSession *session,
                                   const Job *job, const ExecutionResult *res, uint64_t *seq) {
    char req_id[LQ_ID_CAP];
    make_request_id(req_id, sizeof(req_id), (*seq)++);

    const char *msg_type = res->success ? "JOB_COMPLETE" : "JOB_FAILED";
    const char *body = res->success ? res->result :
        (res->error[0] != '\0' ? res->error : "execution failed");
    cJSON *req = cJSON_CreateObject();
    if (req == NULL ||
        !cJSON_AddStringToObject(req, "type", msg_type) ||
        !cJSON_AddStringToObject(req, "request_id", req_id) ||
        !cJSON_AddStringToObject(req, "worker_id", session->worker_id) ||
        !cJSON_AddStringToObject(req, "session_id", session->session_id) ||
        !cJSON_AddStringToObject(req, "job_id", job->job_id) ||
        !cJSON_AddStringToObject(req, "attempt_id", job->attempt_id) ||
        !cJSON_AddStringToObject(req, res->success ? "result" : "error", body)) {
        cJSON_Delete(req);
        return LQ_ERR_INTERNAL;
    }

    cJSON *resp = NULL;
    LqStatus st = protocol_rpc(host, port, req, &resp);
    cJSON_Delete(req);
    if (st == LQ_OK) {
        st = resp != NULL ? response_status(resp) : LQ_ERR_NETWORK;
    }
    cJSON_Delete(resp);
    if (st != LQ_OK) {
        fprintf(stderr, "%s unacknowledged job=%s attempt=%s status=%d\n",
                msg_type, job->job_id, job->attempt_id, (int)st);
    }
    return st;
}

static LqStatus heartbeat_due(const char *host, uint16_t port, const WorkerSession *session,
                             int64_t *next_heartbeat) {
    int64_t now_ms = monotonic_now_ms();
    if (now_ms < *next_heartbeat) {
        return LQ_OK;
    }
    *next_heartbeat = now_ms + (int64_t)HEARTBEAT_INTERVAL_SEC * 1000;
    return heartbeat_send(host, port, session);
}

static LqStatus execute_job(const char *host, uint16_t port, const WorkerSession *session,
                            const Job *job, int64_t *next_heartbeat, uint64_t *seq) {
    Execution *exec = NULL;
    ExecutionResult res = {0};
    LqStatus task_status = executor_start(job, &exec);
    if (task_status == LQ_OK) {
        while (!g_stop_requested) {
            LqStatus st = heartbeat_due(host, port, session, next_heartbeat);
            if (st != LQ_OK) {
                executor_destroy(exec);
                return st;
            }
            task_status = executor_poll(exec, &res);
            if (task_status != LQ_IN_PROGRESS) {
                break;
            }
            sleep_ms(50U);
        }
        executor_destroy(exec);
    }
    if (g_stop_requested) {
        return LQ_OK;
    }
    if (task_status != LQ_OK) {
        res.success = false;
        snprintf(res.error, sizeof(res.error), "executor error (%d)", (int)task_status);
    }
    return report_result_once(host, port, session, job, &res, seq);
}

static LqStatus run_session(const char *host, uint16_t port, const char *worker_id, uint64_t *seq) {
    char hostname[LQ_HOSTNAME_CAP];
    if (gethostname(hostname, sizeof(hostname)) != 0) {
        snprintf(hostname, sizeof(hostname), "worker-host");
    }
    hostname[sizeof(hostname) - 1] = '\0';

    WorkerSession session;
    LqStatus st = register_session(host, port, worker_id, hostname, seq, &session);
    if (st != LQ_OK) {
        return st;
    }

    int64_t next_heartbeat = 0;
    while (!g_stop_requested) {
        st = heartbeat_due(host, port, &session, &next_heartbeat);
        if (st != LQ_OK) {
            return st;
        }

        char req_id[LQ_ID_CAP];
        make_request_id(req_id, sizeof(req_id), (*seq)++);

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

        if (g_stop_requested) {
            if (resp != NULL) {
                cJSON_Delete(resp);
            }
            break;
        }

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

            st = execute_job(host, port, &session, &job, &next_heartbeat, seq);
            if (st != LQ_OK) {
                cJSON_Delete(resp);
                return st;
            }
        }

        cJSON_Delete(resp);
    }

    return LQ_OK;
}

LqStatus worker_run(const char *host, uint16_t port, const char *worker_id) {
    if (host == NULL || port == 0 || worker_id == NULL || worker_id[0] == '\0') {
        return LQ_ERR_INVALID;
    }
    g_stop_requested = 0;
    if (!install_signal_handlers()) {
        return LQ_ERR_INTERNAL;
    }

    uint64_t seq = 1;
    while (!g_stop_requested) {
        LqStatus st = run_session(host, port, worker_id, &seq);
        if (g_stop_requested) {
            break;
        }
        if (st != LQ_ERR_NETWORK && st != LQ_ERR_TIMEOUT && st != LQ_ERR_STALE &&
            st != LQ_ERR_NOT_FOUND && st != LQ_ERR_CONFLICT) {
            return st;
        }
        /* Registration may conflict until Oracle expires the previous lease. */
        fprintf(stderr, "Worker session ended (%d); retrying registration in 2s\n", (int)st);
        sleep_ms(2000U);
    }
    return LQ_OK;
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