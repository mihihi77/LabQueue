/*
 * Supplies scripted database, task, and recovery outcomes for coordinator tests.
 * The test executable links these doubles in place of the teammate modules.
 */

#undef NDEBUG
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#include "database.h"
#include "monitor.h"
#include "recovery.h"
#include "scheduler.h"
#include "tasks.h"

struct Db {
    bool recovered;
    bool monitoring;
    bool fail_recovery;
    bool fail_monitor;
    bool signal_during_recovery;
    bool signal_during_shutdown;
};
struct Monitor { Db *db; };

static Db mock_db;
static Monitor mock_monitor;
static const char job_id[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
static const char attempt_id[] = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
static const char session_id[] = "cccccccccccccccccccccccccccccccc";

LqStatus db_open(Db **out, const DbConfig *config)
{
    assert(config->username != NULL && config->password != NULL && config->connect_string != NULL);
    mock_db.fail_recovery = strcmp(config->connect_string, "mock-recovery-error") == 0;
    mock_db.fail_monitor = strcmp(config->connect_string, "mock-monitor-error") == 0;
    mock_db.signal_during_recovery = strcmp(config->connect_string, "mock-recovery-signal") == 0;
    mock_db.signal_during_shutdown = strcmp(config->connect_string, "mock-shutdown-signal") == 0;
    *out = &mock_db;
    return LQ_OK;
}

void db_close(Db *db)
{
    assert(db == &mock_db && !db->monitoring);
    if (db->signal_during_recovery || db->signal_during_shutdown) {
        fputs("mock: database closed\n", stderr);
    }
}

LqStatus recovery_on_startup(Db *db, RecoveryStats *out)
{
    assert(!db->monitoring);
    *out = (RecoveryStats){0};
    if (db->fail_recovery) {
        return LQ_ERR_DATABASE;
    }
    if (db->signal_during_recovery) {
        assert(raise(SIGTERM) == 0);
    }
    db->recovered = true;
    return LQ_OK;
}

LqStatus monitor_start(Db *db, Monitor **out)
{
    assert(db->recovered && !db->monitoring);
    assert(!db->signal_during_recovery);
    if (db->fail_monitor) {
        *out = NULL;
        return LQ_ERR_INTERNAL;
    }
    db->monitoring = true;
    mock_monitor.db = db;
    *out = &mock_monitor;
    return LQ_OK;
}

void monitor_stop(Monitor *monitor)
{
    assert(monitor == &mock_monitor && monitor->db->monitoring);
    if (monitor->db->signal_during_shutdown) {
        assert(raise(SIGINT) == 0);
    }
    monitor->db->monitoring = false;
}

LqStatus task_validate(const JobSpec *spec)
{
    return strcmp(spec->job_type, "fail") == 0 && strcmp(spec->payload, "{}") == 0 ?
        LQ_OK : LQ_ERR_INVALID;
}

static void sample_job(Job *out)
{
    *out = (Job){.status = JOB_PENDING, .spec = {.max_retries = 2, .timeout_sec = 30}};
    strcpy(out->job_id, job_id);
    strcpy(out->spec.job_type, "fail");
    strcpy(out->spec.payload, "{}");
}

LqStatus db_submit_job(Db *db, const JobSpec *spec, Job *out)
{
    assert(db->monitoring && task_validate(spec) == LQ_OK);
    if (spec->timeout_sec == 123) {
        return LQ_ERR_DATABASE;
    }
    sample_job(out);
    out->spec = *spec;
    return LQ_OK;
}

LqStatus db_get_job(Db *db, const char *id, Job *out)
{
    assert(db->monitoring);
    if (strcmp(id, job_id) != 0) {
        return LQ_ERR_NOT_FOUND;
    }
    sample_job(out);
    return LQ_OK;
}

LqStatus db_register_worker(Db *db, const char *worker_id, const char *hostname, WorkerSession *out)
{
    assert(db->monitoring && hostname[0] != '\0');
    if (strcmp(worker_id, "duplicate") == 0) {
        return LQ_ERR_CONFLICT;
    }
    strcpy(out->worker_id, worker_id);
    strcpy(out->session_id, session_id);
    return LQ_OK;
}

LqStatus db_update_heartbeat(Db *db, const WorkerSession *session)
{
    assert(db->monitoring);
    return strcmp(session->session_id, session_id) == 0 ? LQ_OK : LQ_ERR_STALE;
}

LqStatus scheduler_claim_job(Db *db, const WorkerSession *session, Job *out)
{
    LqStatus status = db_update_heartbeat(db, session);
    if (status != LQ_OK) {
        return status;
    }
    if (strcmp(session->worker_id, "empty") == 0) {
        return LQ_NO_JOB;
    }
    sample_job(out);
    strcpy(out->worker_id, session->worker_id);
    strcpy(out->attempt_id, attempt_id);
    out->status = JOB_RUNNING;
    out->attempts = 1;
    return LQ_OK;
}

LqStatus db_complete_job(Db *db, const WorkerSession *session, const char *jid, const char *aid,
                         const char *result)
{
    assert(strcmp(result, "{\"count\":4}") == 0);
    if (strcmp(session->worker_id, "db-error") == 0) {
        return LQ_ERR_DATABASE;
    }
    return db_update_heartbeat(db, session) == LQ_OK &&
           strcmp(jid, job_id) == 0 && strcmp(aid, attempt_id) == 0 ? LQ_OK : LQ_ERR_STALE;
}

LqStatus db_fail_job(Db *db, const WorkerSession *session, const char *jid, const char *aid,
                     const char *error)
{
    assert(strcmp(error, "scripted failure") == 0);
    return db_complete_job(db, session, jid, aid, "{\"count\":4}");
}

LqStatus db_list_jobs(Db *db, size_t offset, size_t limit, Job *out, size_t *count)
{
    assert(db->monitoring);
    *count = offset != 0 ? 0 : limit;
    for (size_t i = 0; i < *count; ++i) {
        sample_job(&out[i]);
        snprintf(out[i].job_id, sizeof(out[i].job_id), "%032zx", i + 1);
        out[i].status = JOB_COMPLETED;
        out[i].attempts = 1;
        strcpy(out[i].attempt_id, attempt_id);
        strcpy(out[i].worker_id, "worker-1");
        snprintf(out[i].spec.payload, sizeof(out[i].spec.payload), "{\"text\":\"%01800d\"}", 0);
        out[i].result[0] = '"';
        memset(out[i].result + 1, '\\', 1000);
        strcpy(out[i].result + 1001, "\"");
    }
    return LQ_OK;
}

LqStatus db_list_workers(Db *db, size_t offset, size_t limit, WorkerInfo *out, size_t *count)
{
    assert(db->monitoring && limit > 0);
    *count = offset == 0 ? 1 : 0;
    if (*count != 0) {
        out[0] = (WorkerInfo){.worker_id = "worker-1", .hostname = "lab-1", .status = WORKER_IDLE,
                              .last_heartbeat = INT64_C(1766000000)};
    }
    return LQ_OK;
}
