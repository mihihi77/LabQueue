/*
 * Shared status codes and data structures used across the application.
 */

#ifndef LABQUEUE_MODELS_H
#define LABQUEUE_MODELS_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define LQ_ID_CAP           37
#define LQ_WORKER_ID_CAP    64
#define LQ_HOSTNAME_CAP     256
#define LQ_JOB_TYPE_CAP     32
#define LQ_PAYLOAD_CAP      2048
#define LQ_RESULT_CAP       1024
#define LQ_ERROR_CAP        256

typedef enum {
    LQ_OK = 0,
    LQ_NO_JOB = 1,
    LQ_IN_PROGRESS = 2,
    LQ_ERR_INVALID = -1,
    LQ_ERR_NETWORK = -2,
    LQ_ERR_DATABASE = -3,
    LQ_ERR_NOT_FOUND = -4,
    LQ_ERR_STALE = -5,
    LQ_ERR_TIMEOUT = -6,
    LQ_ERR_INTERNAL = -7,
    LQ_ERR_CONFLICT = -8
} LqStatus;

typedef enum {
    JOB_PENDING,
    JOB_RUNNING,
    JOB_COMPLETED,
    JOB_FAILED
} JobStatus;

typedef enum {
    WORKER_IDLE,
    WORKER_BUSY,
    WORKER_OFFLINE
} WorkerStatus;

typedef struct {
    char job_type[LQ_JOB_TYPE_CAP];
    char payload[LQ_PAYLOAD_CAP];
    unsigned int max_retries;
    unsigned int timeout_sec;
} JobSpec;

typedef struct {
    char worker_id[LQ_WORKER_ID_CAP];
    char session_id[LQ_ID_CAP];
} WorkerSession;

typedef struct {
    char job_id[LQ_ID_CAP];
    char attempt_id[LQ_ID_CAP];
    char worker_id[LQ_WORKER_ID_CAP];
    JobSpec spec;
    JobStatus status;
    unsigned int attempts;
    char result[LQ_RESULT_CAP];
    char error[LQ_ERROR_CAP];
} Job;

typedef struct {
    char worker_id[LQ_WORKER_ID_CAP];
    char hostname[LQ_HOSTNAME_CAP];
    WorkerStatus status;
    char current_job_id[LQ_ID_CAP];
    int64_t last_heartbeat;
} WorkerInfo;

typedef struct {
    bool success;
    int exit_code;
    char result[LQ_RESULT_CAP];
    char error[LQ_ERROR_CAP];
} ExecutionResult;

typedef struct {
    size_t workers_offline;
    size_t jobs_requeued;
    size_t jobs_failed;
} RecoveryStats;

#endif
