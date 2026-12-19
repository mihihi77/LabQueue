#ifndef LABQUEUE_CLIENT_H
#define LABQUEUE_CLIENT_H

#include "models.h"

typedef struct {
    char host[LQ_HOSTNAME_CAP];
    uint16_t port;
} ClientConfig;

/*
 * Main CLI entry point and command dispatcher.
 * Returns the process exit code: 0 success, 1 network/server/execution error,
 * 2 invalid command-line arguments.
 */
int client_run(
    int argc,
    char **argv
);

/*
 * Validates spec (task_validate), sends SUBMIT_JOB through protocol_rpc and,
 * on ACK, copies the generated job ID into job_id. Never retries automatically
 * after an ambiguous network failure.
 */
LqStatus client_submit(
    const ClientConfig *config,
    const JobSpec *spec,
    char job_id[LQ_ID_CAP]
);

/* Sends GET_STATUS for job_id and fills *out. LQ_ERR_NOT_FOUND if unknown. */
LqStatus client_get_status(
    const ClientConfig *config,
    const char *job_id,
    Job *out
);

/* Requests one page of jobs (LIST_JOBS) and prints it to stdout. */
LqStatus client_list_jobs(
    const ClientConfig *config,
    size_t offset,
    size_t limit
);

/* Requests one page of workers (LIST_WORKERS) and prints it to stdout. */
LqStatus client_list_workers(
    const ClientConfig *config,
    size_t offset,
    size_t limit
);

#endif
