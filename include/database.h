#ifndef LABQUEUE_DATABASE_H
#define LABQUEUE_DATABASE_H

#include <stddef.h>
#include "models.h"

typedef struct Db Db;

typedef struct {
    const char *username;
    const char *password;
    const char *connect_string;
} DbConfig;

LqStatus db_open(
    Db **out,
    const DbConfig *config
);

void db_close(Db *db);

LqStatus db_submit_job(
    Db *db,
    const JobSpec *spec,
    Job *out
);

LqStatus db_get_job(
    Db *db,
    const char *job_id,
    Job *out
);

LqStatus db_register_worker(
    Db *db,
    const char *worker_id,
    const char *hostname,
    WorkerSession *out
);

LqStatus db_update_heartbeat(
    Db *db,
    const WorkerSession *session
);

LqStatus db_complete_job(
    Db *db,
    const WorkerSession *session,
    const char *job_id,
    const char *attempt_id,
    const char *result
);

LqStatus db_fail_job(
    Db *db,
    const WorkerSession *session,
    const char *job_id,
    const char *attempt_id,
    const char *error
);

LqStatus db_recover_expired(
    Db *db,
    RecoveryStats *out
);

LqStatus db_recover_on_startup(
    Db *db,
    RecoveryStats *out
);

LqStatus db_list_jobs(
    Db *db,
    size_t offset,
    size_t limit,
    Job *out,
    size_t *count
);

LqStatus db_list_workers(
    Db *db,
    size_t offset,
    size_t limit,
    WorkerInfo *out,
    size_t *count
);

#endif
