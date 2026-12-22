#define _POSIX_C_SOURCE 200809L

#include <cJSON.h>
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

static volatile sig_atomic_t g_shutdown_requested = 0;

static void handle_signal(int sig) {
    (void)sig;
    g_shutdown_requested = 1;
}

static void install_signal_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);
}

static int64_t monotonic_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return -1;
    }
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static void sleep_ms_interruptible(unsigned int ms) {
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000U);
    req.tv_nsec = (long)((ms % 1000U) * 1000000UL);
    while (!g_shutdown_requested && nanosleep(&req, &req) != 0) {
    }
}

static void make_request_id(char *buf, size_t cap, uint64_t seq) {
    snprintf(buf, cap, "req-%llu", (unsigned long long)seq);
}

static bool is_ack_reply(const cJSON *resp, const char *expected_req_id) {
    if (resp == NULL || expected_req_id == NULL) {
        return false;
    }
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(resp, "type");
    const cJSON *req_id = cJSON_GetObjectItemCaseSensitive(resp, "request_id");
    return cJSON_IsString(type) && strcmp(type->valuestring, "ACK") == 0 &&
           cJSON_IsString(req_id) && strcmp(req_id->valuestring, expected_req_id) == 0;
}

static bool is_stale_error(const cJSON *resp) {
    if (resp == NULL) {
        return false;
    }
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(resp, "type");
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(resp, "code");
    return cJSON_IsString(type) && strcmp(type->valuestring, "ERROR") == 0 &&
           cJSON_IsNumber(code) && (int)code->valuedouble == LQ_ERR_STALE;
}

static void cleanup_execution(Execution **exec) {
    if (exec == NULL || *exec == NULL) {
        return;
    }
    executor_cancel(*exec);
    executor_destroy(*exec);
    *exec = NULL;
}

static LqStatus maybe_heartbeat(const char *host,
                                uint16_t port,
                                const WorkerSession *session,
                                int64_t *next_hb_ms) {
    int64_t now = monotonic_now_ms();
    if (now < 0) {
        return LQ_ERR_INTERNAL;
    }
    if (now < *next_hb_ms) {
        return LQ_OK;
    }

    LqStatus st = heartbeat_send(host, port, session);
    *next_hb_ms = now + (int64_t)HEARTBEAT_INTERVAL_SEC * 1000LL;
    return st;
}

static LqStatus report_job_outcome(const char *host,
                                   uint16_t port,
                                   const WorkerSession *session,
                                   const Job *job,
                                   bool success,
                                   const char *result_json,
                                   const char *error_msg,
                                   uint64_t *seq) {
    char req_id[LQ_ID_CAP];
    make_request_id(req_id, sizeof(req_id), (*seq)++);

    cJSON *req = cJSON_CreateObject();
    if (req == NULL) {
        return LQ_ERR_INTERNAL;
    }

    cJSON_AddStringToObject(req, "type", success ? "JOB_COMPLETE" : "JOB_FAILED");
    cJSON_AddStringToObject(req, "request_id", req_id);
    cJSON_AddStringToObject(req, "worker_id", session->worker_id);
    cJSON_AddStringToObject(req, "session_id", session->session_id);
    cJSON_AddStringToObject(req, "job_id", job->job_id);
    cJSON_AddStringToObject(req, "attempt_id", job->attempt_id);

    if (success) {
        cJSON_AddStringToObject(req, "result", result_json != NULL ? result_json : "{}");
    } else {
        cJSON_AddStringToObject(req, "error",
                                (error_msg != NULL && error_msg[0] != '\0')
                                    ? error_msg
                                    : "execution failed");
    }

    cJSON *resp = NULL;
    LqStatus st = protocol_rpc(host, port, req, &resp);
    cJSON_Delete(req);

    if (st != LQ_OK || resp == NULL) {
        if (resp != NULL) {
            cJSON_Delete(resp);
        }
        return (st != LQ_OK) ? st : LQ_ERR_NETWORK;
    }

    if (is_stale_error(resp)) {
        cJSON_Delete(resp);
        return LQ_ERR_STALE;
    }

    bool ok = is_ack_reply(resp, req_id);
    cJSON_Delete(resp);
    return ok ? LQ_OK : LQ_ERR_INVALID;
}

static bool deserialize_job(const cJSON *resp, const char *worker_id, Job *out_job) {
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

    snprintf(out_job->worker_id, LQ_WORKER_ID_CAP, "%s", worker_id);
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

LqStatus worker_run(const char *host, uint16_t port, const char *worker_id) {
    if (host == NULL || port == 0 || worker_id == NULL || worker_id[0] == '\0') {
        return LQ_ERR_INVALID;
    }

    install_signal_handlers();

    char hostname[LQ_HOSTNAME_CAP];
    if (gethostname(hostname, sizeof(hostname)) != 0) {
        snprintf(hostname, sizeof(hostname), "worker-host");
    }
    hostname[sizeof(hostname) - 1] = '\0';

    uint64_t seq = 1;
    char req_id[LQ_ID_CAP];
    make_request_id(req_id, sizeof(req_id), seq++);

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
        cJSON_Delete(reg_resp);
        return LQ_ERR_INVALID;
    }

    WorkerSession session;
    memset(&session, 0, sizeof(session));
    snprintf(session.worker_id, LQ_WORKER_ID_CAP, "%s", worker_id);
    snprintf(session.session_id, LQ_ID_CAP, "%s", session_id->valuestring);
    cJSON_Delete(reg_resp);

    int64_t now_ms = monotonic_now_ms();
    if (now_ms < 0) {
        return LQ_ERR_INTERNAL;
    }
    int64_t next_hb_ms = now_ms + (int64_t)HEARTBEAT_INTERVAL_SEC * 1000LL;

    Execution *active_exec = NULL;
    LqStatus exit_status = LQ_OK;

    while (!g_shutdown_requested) {
        st = maybe_heartbeat(host, port, &session, &next_hb_ms);
        if (st != LQ_OK) {
            exit_status = st;
            break;
        }

        make_request_id(req_id, sizeof(req_id), seq++);
        cJSON *req_job = cJSON_CreateObject();
        if (req_job == NULL) {
            exit_status = LQ_ERR_INTERNAL;
            break;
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
            exit_status = (st != LQ_OK) ? st : LQ_ERR_NETWORK;
            break;
        }

        const cJSON *type_item = cJSON_GetObjectItemCaseSensitive(resp, "type");
        if (!cJSON_IsString(type_item)) {
            cJSON_Delete(resp);
            exit_status = LQ_ERR_INVALID;
            break;
        }

        if (strcmp(type_item->valuestring, "NO_JOB") == 0) {
            cJSON_Delete(resp);
            sleep_ms_interruptible(JOB_POLL_INTERVAL_SEC * 1000U);
            continue;
        }

        if (strcmp(type_item->valuestring, "ERROR") == 0) {
            const cJSON *code_item = cJSON_GetObjectItemCaseSensitive(resp, "code");
            exit_status = cJSON_IsNumber(code_item) ? (LqStatus)(int)code_item->valuedouble
                                                   : LQ_ERR_INVALID;
            cJSON_Delete(resp);
            break;
        }

        if (strcmp(type_item->valuestring, "ASSIGN_JOB") != 0) {
            cJSON_Delete(resp);
            exit_status = LQ_ERR_INVALID;
            break;
        }

        Job job;
        if (!deserialize_job(resp, session.worker_id, &job)) {
            cJSON_Delete(resp);
            exit_status = LQ_ERR_INVALID;
            break;
        }
        cJSON_Delete(resp);

        ExecutionResult res;
        memset(&res, 0, sizeof(res));
        bool report_success = false;
        char err_buf[LQ_ERROR_CAP];
        err_buf[0] = '\0';

        LqStatus start_st = executor_start(&job, &active_exec);
        if (start_st != LQ_OK) {
            snprintf(err_buf, sizeof(err_buf), "executor_start failed (%d)", (int)start_st);
        } else {
            int64_t job_start_ms = monotonic_now_ms();
            for (;;) {
                if (g_shutdown_requested) {
                    exit_status = LQ_OK;
                    goto cleanup;
                }

                st = maybe_heartbeat(host, port, &session, &next_hb_ms);
                if (st != LQ_OK) {
                    exit_status = st;
                    goto cleanup;
                }

                LqStatus poll_st = executor_poll(active_exec, &res);
                if (poll_st == LQ_IN_PROGRESS) {
                    int64_t now = monotonic_now_ms();
                    if (job.spec.timeout_sec > 0U && job_start_ms >= 0 && now >= 0 &&
                        (now - job_start_ms) >= (int64_t)job.spec.timeout_sec * 1000LL) {
                        cleanup_execution(&active_exec);
                        snprintf(err_buf, sizeof(err_buf), "execution timeout");
                        break;
                    }
                    sleep_ms_interruptible(50U);
                    continue;
                }

                if (poll_st != LQ_OK) {
                    snprintf(err_buf, sizeof(err_buf), "executor_poll failed (%d)", (int)poll_st);
                } else if (res.success) {
                    report_success = true;
                } else {
                    snprintf(err_buf, sizeof(err_buf), "%s",
                             res.error[0] != '\0' ? res.error : "execution failed");
                }
                executor_destroy(active_exec);
                active_exec = NULL;
                break;
            }
        }

        LqStatus report_st = report_job_outcome(host,
                                                port,
                                                &session,
                                                &job,
                                                report_success,
                                                res.result,
                                                err_buf,
                                                &seq);
        if (report_st != LQ_OK) {
            exit_status = report_st;
            break;
        }
    }

cleanup:
    cleanup_execution(&active_exec);
    return exit_status;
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
