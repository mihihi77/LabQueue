#include "database_internal.h"
#include "config.h"
#include <dpi.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <inttypes.h>
#include <time.h>

struct Db {
    Db *reader;
    dpiContext *context;
    dpiConn *connection;
    pthread_mutex_t mutex;
    bool unusable;
    bool trace_timing;
    /* Accessed only by the thread holding the connection mutex. */
    const char *operation;
    int64_t wait_started_ms;
    int64_t acquired_ms;
};

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool fits(const char *s, size_t cap)
{
    return s && *s && strnlen(s, cap) < cap;
}

static bool worker_name(const char *s)
{
    return fits(s, LQ_WORKER_ID_CAP) &&
        s[strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-")] == 0;
}

static bool valid_session(const WorkerSession *s)
{
    return s && worker_name(s->worker_id) && fits(s->session_id, LQ_ID_CAP);
}

static LqStatus driver_error(Db *db)
{
    dpiErrorInfo e = {0};
    dpiContext_getError(db->context, &e);
    switch (e.code) {
    case 20051: return LQ_ERR_STALE;
    case 20052: case 1: return LQ_ERR_CONFLICT;
    case 20053: return LQ_NO_JOB;
    default:
        fprintf(stderr, "LabQueue: database operation failed (%d)\n", (int)e.code);
        return LQ_ERR_DATABASE;
    }
}

void db_close(Db *db)
{
    if (!db) return;
    db_close(db->reader);
    if (db->connection) dpiConn_release(db->connection);
    if (db->context) dpiContext_destroy(db->context);
    pthread_mutex_destroy(&db->mutex);
    free(db);
}

static LqStatus open_connection(Db **out, const DbConfig *config)
{
    Db *db = calloc(1, sizeof *db);
    if (!db) return LQ_ERR_INTERNAL;
    const char *trace = getenv("LABQUEUE_DB_TIMING");
    db->trace_timing = trace && strcmp(trace, "1") == 0;
    if (pthread_mutex_init(&db->mutex, NULL)) {
        free(db);
        return LQ_ERR_INTERNAL;
    }
    dpiErrorInfo error = {0};
    dpiCommonCreateParams params;
    if (dpiContext_create(DPI_MAJOR_VERSION, DPI_MINOR_VERSION, &db->context, &error) < 0) {
        fprintf(stderr, "LabQueue: driver initialization failed (%d)\n", (int)error.code);
        db_close(db);
        return LQ_ERR_DATABASE;
    }
    if (dpiContext_initCommonCreateParams(db->context, &params) < 0) goto fail;
    params.createMode |= DPI_MODE_CREATE_THREADED;
    params.encoding = "UTF-8";
    params.nencoding = "UTF-8";
    if (dpiConn_create(db->context, config->username, strlen(config->username),
            config->password, strlen(config->password), config->connect_string,
            strlen(config->connect_string), &params, NULL, &db->connection) < 0) goto fail;
    *out = db;
    return LQ_OK;
fail:
    driver_error(db);
    db_close(db);
    return LQ_ERR_DATABASE;
}

LqStatus db_open(Db **out, const DbConfig *config)
{
    if (!out) return LQ_ERR_INVALID;
    *out = NULL;
    if (!config || !fits(config->username, 1024) ||
        !fits(config->password, 4096) || !fits(config->connect_string, 65536))
        return LQ_ERR_INVALID;

    Db *db = NULL;
    LqStatus status = open_connection(&db, config);
    if (status != LQ_OK) return status;
    /* Public queries see committed Oracle snapshots and can run while the
     * writer serializes claims, completion, heartbeats, and recovery. */
    status = open_connection(&db->reader, config);
    if (status != LQ_OK) {
        db_close(db);
        return status;
    }
    *out = db;
    return LQ_OK;
}

static LqStatus enter(Db *db, const char *operation)
{
    int64_t started = db->trace_timing ? monotonic_ms() : 0;
    if (pthread_mutex_lock(&db->mutex)) return LQ_ERR_INTERNAL;
    if (!db->unusable) {
        if (db->trace_timing) {
            db->operation = operation;
            db->wait_started_ms = started;
            db->acquired_ms = monotonic_ms();
        }
        return LQ_OK;
    }
    pthread_mutex_unlock(&db->mutex);
    return LQ_ERR_DATABASE;
}

static LqStatus leave(Db *db, LqStatus status, bool write)
{
    bool trace = db->trace_timing;
    const char *operation = trace ? db->operation : NULL;
    int64_t wait_ms = trace ? db->acquired_ms - db->wait_started_ms : 0;
    int64_t work_started = trace ? db->acquired_ms : 0;
    int64_t finish_started = trace ? monotonic_ms() : 0;
    if (status == LQ_OK && write) {
        if (dpiConn_commit(db->connection) < 0) {
            db->unusable = true;
            driver_error(db);
            dpiConn_rollback(db->connection);
            status = LQ_ERR_DATABASE;
        }
    /* Plain SELECTs don't open a write transaction. */
    } else if ((write || status != LQ_OK) && dpiConn_rollback(db->connection) < 0) {
        db->unusable = true;
        driver_error(db);
        status = LQ_ERR_DATABASE;
    }
    int64_t finished = trace ? monotonic_ms() : 0;
    if (pthread_mutex_unlock(&db->mutex)) return LQ_ERR_INTERNAL;
    if (trace) {
        fprintf(stderr, "[db_timing] op=%s status=%d wait_ms=%" PRId64
                " work_ms=%" PRId64 " transaction_end_ms=%" PRId64 "\n",
                operation, (int)status, wait_ms, finish_started - work_started,
                finished - finish_started);
    }
    return status;
}

/* All helpers below execute under the caller's mutex. */
typedef struct {
    const char *name;
    const char *text;
    int64_t number;
} Bind;
#define TEXT(k,v) {k,v,0}
#define NUM(k,v) {k,NULL,(int64_t)(v)}
#define END_BINDS {NULL,NULL,0}

static LqStatus execute(Db *db, const char *sql, const Bind *args, dpiStmt **query,
                        char *generated_id)
{
    dpiStmt *stmt = NULL;
    dpiVar *id_var = NULL;
    dpiData *id_data = NULL;
    uint32_t columns = 0;
    LqStatus status = LQ_OK;
    if (dpiConn_prepareStmt(db->connection, 0, sql, strlen(sql), NULL, 0, &stmt) < 0)
        return driver_error(db);
    for (const Bind *b = args; b && b->name; ++b) {
        dpiData value = {0};
        dpiNativeTypeNum type = DPI_NATIVE_TYPE_INT64;
        if (b->text) {
            dpiData_setBytes(&value, (char *)b->text, strlen(b->text));
            type = DPI_NATIVE_TYPE_BYTES;
        } else {
            dpiData_setInt64(&value, b->number);
        }
        if (dpiStmt_bindValueByName(stmt, b->name, strlen(b->name), type, &value) < 0)
            goto failed;
    }
    if (generated_id &&
        (dpiConn_newVar(db->connection, DPI_ORACLE_TYPE_VARCHAR, DPI_NATIVE_TYPE_BYTES,
                        1, LQ_ID_CAP, 1, 0, NULL, &id_var, &id_data) < 0 ||
         dpiStmt_bindByName(stmt, "new_id", sizeof "new_id" - 1, id_var) < 0))
        goto failed;
    if (dpiStmt_execute(stmt, DPI_MODE_EXEC_DEFAULT, &columns) < 0) goto failed;
    if (generated_id) {
        dpiBytes bytes = id_data->value.asBytes;
        if (id_data->isNull || bytes.length != 32 || memchr(bytes.ptr, 0, bytes.length)) {
            status = LQ_ERR_DATABASE;
        } else {
            memcpy(generated_id, bytes.ptr, bytes.length);
            generated_id[bytes.length] = 0;
        }
    }
    goto cleanup;
failed:
    status = driver_error(db);
cleanup:
    if (id_var && dpiVar_release(id_var) < 0 && status == LQ_OK)
        status = driver_error(db);
    if (query && status == LQ_OK) {
        *query = stmt;
    } else if (dpiStmt_release(stmt) < 0 && status == LQ_OK) {
        status = driver_error(db);
    }
    return status;
}

static LqStatus finish_query(dpiStmt *stmt, LqStatus rc)
{
    if (stmt && dpiStmt_release(stmt) < 0) return LQ_ERR_DATABASE;
    return rc;
}

static bool field(dpiStmt *stmt, unsigned pos, char *dst, size_t cap)
{
    dpiNativeTypeNum type;
    dpiData *v;
    dst[0] = 0;
    if (dpiStmt_getQueryValue(stmt, pos, &type, &v) < 0) return false;
    if (v->isNull) return true;
    if (type != DPI_NATIVE_TYPE_BYTES) return false;
    dpiBytes b = v->value.asBytes;
    if (b.length >= cap || (b.length && memchr(b.ptr, 0, b.length))) return false;
    if (b.length) memcpy(dst, b.ptr, b.length);
    dst[b.length] = 0;
    return true;
}

#define FIELD(s,n,d) field(s,n,d,sizeof(d))
static bool number(dpiStmt *s, unsigned pos, int64_t *out)
{
    char buf[32], *end;
    if (!FIELD(s, pos, buf) || !buf[0]) return false;
    errno = 0;
    long long value = strtoll(buf, &end, 10);
    if (errno || *end) return false;
    *out = value;
    return true;
}

/* Fetch bounded text with the row instead of reading each LOB over Oracle Net.
 * An oversized value produces a NUL marker that field() rejects. The byte
 * check in field() still applies to multibyte values within the character cap. */
#define STRINGIFY_VALUE(value) #value
#define STRINGIFY(value) STRINGIFY_VALUE(value)
#define BOUNDED_LOB(column, cap) \
    "CASE WHEN DBMS_LOB.GETLENGTH(" column ") >= " STRINGIFY(cap) \
    " THEN CHR(0) ELSE DBMS_LOB.SUBSTR(" column "," STRINGIFY(cap) ") END"
#define JOB_QUERY \
    "SELECT j.job_id,j.job_type," BOUNDED_LOB("j.payload", LQ_PAYLOAD_CAP) \
    ",j.status,TO_CHAR(j.attempts,'TM9')," \
    "TO_CHAR(j.max_retries,'TM9'),TO_CHAR(j.timeout_sec,'TM9')," \
    BOUNDED_LOB("j.result", LQ_RESULT_CAP) ",j.error_message," \
    "a.worker_id,a.attempt_id FROM jobs j LEFT JOIN job_attempts a ON a.job_id=j.job_id " \
    "AND a.attempt_number=j.attempts AND j.status <> 'PENDING' "

static bool read_job(dpiStmt *s, Job *j)
{
    char state[17];
    int64_t attempts, retries, timeout;
    *j = (Job){0};
    if (!FIELD(s,1,j->job_id) || !FIELD(s,2,j->spec.job_type) ||
        !FIELD(s,3,j->spec.payload) || !FIELD(s,4,state) ||
        !number(s,5,&attempts) || !number(s,6,&retries) || !number(s,7,&timeout) ||
        !FIELD(s,8,j->result) || !FIELD(s,9,j->error) ||
        !FIELD(s,10,j->worker_id) || !FIELD(s,11,j->attempt_id)) return false;
    if (attempts < 0 || attempts > UINT_MAX || retries < 0 || retries > MAX_RETRIES ||
        timeout < 1 || timeout > MAX_JOB_TIMEOUT_SEC) return false;
    j->attempts = (unsigned)attempts;
    j->spec.max_retries = (unsigned)retries;
    j->spec.timeout_sec = (unsigned)timeout;
    if (!strcmp(state,"PENDING")) j->status = JOB_PENDING;
    else if (!strcmp(state,"RUNNING")) j->status = JOB_RUNNING;
    else if (!strcmp(state,"COMPLETED")) j->status = JOB_COMPLETED;
    else if (!strcmp(state,"FAILED")) j->status = JOB_FAILED;
    else return false;
    return true;
}

static bool read_worker(dpiStmt *s, WorkerInfo *w)
{
    char state[17];
    *w = (WorkerInfo){0};
    if (!FIELD(s,1,w->worker_id) || !FIELD(s,2,w->hostname) || !FIELD(s,3,state) ||
        !FIELD(s,4,w->current_job_id) || !number(s,5,&w->last_heartbeat)) return false;
    if (!strcmp(state,"IDLE")) w->status = WORKER_IDLE;
    else if (!strcmp(state,"BUSY")) w->status = WORKER_BUSY;
    else if (!strcmp(state,"OFFLINE")) w->status = WORKER_OFFLINE;
    else return false;
    return true;
}

static LqStatus rows(Db *db, const char *sql, const Bind *args, Job *jobs,
                     WorkerInfo *workers, size_t limit, size_t *count)
{
    dpiStmt *s = NULL;
    LqStatus rc = execute(db, sql, args, &s, NULL);
    *count = 0;
    while (rc == LQ_OK && *count < limit) {
        int found;
        uint32_t index;
        if (dpiStmt_fetch(s, &found, &index) < 0) { rc = driver_error(db); break; }
        if (!found) break;
        if (!(jobs ? read_job(s, jobs + *count) : read_worker(s, workers + *count))) {
            rc = LQ_ERR_DATABASE;
            break;
        }
        ++*count;
    }
    return finish_query(s, rc);
}

static LqStatus one_job(Db *db, const char *sql, const Bind *args, Job *out)
{
    size_t n;
    LqStatus rc = rows(db, sql, args, out, NULL, 1, &n);
    return rc == LQ_OK && !n ? LQ_ERR_NOT_FOUND : rc;
}

LqStatus db_get_job(Db *db, const char *id, Job *out)
{
    if (!db || !out || !fits(id,LQ_ID_CAP)) return LQ_ERR_INVALID;
    db = db->reader;
    LqStatus rc = enter(db, __func__);
    if (rc != LQ_OK) return rc;
    Bind args[] = {TEXT("jid", id), END_BINDS};
    return leave(db, one_job(db, JOB_QUERY "WHERE j.job_id=:jid", args, out), false);
}

static LqStatus page(Db *db, size_t offset, size_t limit, Job *jobs,
                     WorkerInfo *workers, size_t *count)
{
    if (count) *count = 0;
    if (!db || !count || (!jobs && !workers) || offset > MAX_LIST_OFFSET ||
        !limit || limit > MAX_PAGE_SIZE) return LQ_ERR_INVALID;
    db = db->reader;
    LqStatus rc = enter(db, jobs ? "db_list_jobs" : "db_list_workers");
    if (rc != LQ_OK) return rc;
    Bind b[] = {NUM("skip_n",offset), NUM("take_n",limit), END_BINDS};
    const char *sql = jobs ?
        JOB_QUERY "ORDER BY j.created_at,j.job_id OFFSET :skip_n ROWS FETCH NEXT :take_n ROWS ONLY" :
        "SELECT w.worker_id,w.hostname,w.status,a.job_id,"
        "TO_CHAR(ROUND((CAST(SYS_EXTRACT_UTC(w.last_heartbeat) AS DATE)-DATE '1970-01-01')*86400),'TM9') "
        "FROM workers w LEFT JOIN job_attempts a ON a.worker_id=w.worker_id "
        "AND a.session_id=w.session_id AND a.status='RUNNING' "
        "ORDER BY w.worker_id OFFSET :skip_n ROWS FETCH NEXT :take_n ROWS ONLY";
    size_t n = 0;
    rc = leave(db, rows(db,sql,b,jobs,workers,limit,&n), false);
    if (rc == LQ_OK) *count = n;
    return rc;
}

LqStatus db_list_jobs(Db *db, size_t offset, size_t limit, Job *out, size_t *count)
{
    return page(db,offset,limit,out,NULL,count);
}

LqStatus db_list_workers(Db *db, size_t offset, size_t limit, WorkerInfo *out, size_t *count)
{
    return page(db,offset,limit,NULL,out,count);
}

LqStatus db_submit_job(Db *db, const JobSpec *spec, Job *out)
{
    if (!db || !spec || !out || !fits(spec->job_type,LQ_JOB_TYPE_CAP) ||
        !fits(spec->payload,LQ_PAYLOAD_CAP) || spec->max_retries > MAX_RETRIES ||
        !spec->timeout_sec || spec->timeout_sec > MAX_JOB_TIMEOUT_SEC) return LQ_ERR_INVALID;
    LqStatus rc = enter(db, __func__);
    if (rc != LQ_OK) return rc;
    Job job = {.status = JOB_PENDING, .spec = *spec};
    Bind b[] = {TEXT("kind",spec->job_type), TEXT("body_text",spec->payload),
                NUM("retries",spec->max_retries), NUM("seconds_n",spec->timeout_sec), END_BINDS};
    rc = execute(db,
        "BEGIN :new_id := LOWER(RAWTOHEX(SYS_GUID())); "
        "INSERT INTO jobs(job_id,job_type,payload,status,attempts,max_retries,timeout_sec,created_at) "
        "VALUES(:new_id,:kind,:body_text,'PENDING',0,:retries,:seconds_n,SYSTIMESTAMP); END;",
        b, NULL, job.job_id);
    rc = leave(db,rc,true);
    if (rc == LQ_OK) *out = job;
    return rc;
}

#define CHECK_ONE " IF SQL%ROWCOUNT <> 1 THEN raise_application_error(-20051,'stale'); END IF; "

LqStatus db_register_worker(Db *db, const char *id, const char *host, WorkerSession *out)
{
    if (!db || !worker_name(id) || !fits(host,LQ_HOSTNAME_CAP) || !out)
        return LQ_ERR_INVALID;
    LqStatus rc = enter(db, __func__);
    if (rc != LQ_OK) return rc;
    WorkerSession fresh = {0};
    strcpy(fresh.worker_id,id);
    Bind b[] = {TEXT("wid",id), TEXT("host_name",host), END_BINDS};
    rc = execute(db,
        "DECLARE n NUMBER; t TIMESTAMP WITH TIME ZONE := SYSTIMESTAMP; BEGIN :new_id := LOWER(RAWTOHEX(SYS_GUID())); "
        "SELECT COUNT(*) INTO n FROM job_attempts WHERE worker_id=:wid AND status='RUNNING'; "
        "IF n>0 THEN raise_application_error(-20052,'busy'); END IF; "
        "MERGE INTO workers w USING (SELECT :wid AS wid FROM dual) d ON (w.worker_id=d.wid) "
        "WHEN MATCHED THEN UPDATE SET w.session_id=:new_id,w.hostname=:host_name,"
        "w.status='IDLE',w.last_heartbeat=t,w.registered_at=t WHERE w.status='OFFLINE' "
        "WHEN NOT MATCHED THEN INSERT(worker_id,session_id,hostname,status,last_heartbeat,registered_at) "
        "VALUES(d.wid,:new_id,:host_name,'IDLE',t,t); "
        "IF SQL%ROWCOUNT<>1 THEN raise_application_error(-20052,'active'); END IF; END;", b, NULL, fresh.session_id);
    rc = leave(db,rc,true);
    if (rc == LQ_OK) *out = fresh;
    return rc;
}

/* Each block captures Oracle time once. The outer C transaction owns commit. */
#define SESSION_ARGS(s) TEXT("wid",(s)->worker_id), TEXT("sess",(s)->session_id), NUM("ttl",WORKER_TIMEOUT_SEC)
#define SESSION_BLOCK \
    "DECLARE t TIMESTAMP WITH TIME ZONE := SYSTIMESTAMP; " \
    "v_state workers.status%TYPE; v_job jobs.job_id%TYPE; v_attempt job_attempts.attempt_id%TYPE; " \
    "v_number jobs.attempts%TYPE; BEGIN " \
    "SELECT w.status,a.job_id,a.attempt_id INTO v_state,v_job,v_attempt FROM workers w " \
    "LEFT JOIN job_attempts a ON a.worker_id=w.worker_id AND a.status='RUNNING' " \
    "WHERE w.worker_id=:wid AND w.session_id=:sess AND w.status IN ('IDLE','BUSY') " \
    "AND t<w.last_heartbeat+NUMTODSINTERVAL(:ttl,'SECOND') " \
    "AND ((w.status='IDLE' AND a.attempt_id IS NULL) OR " \
    "(w.status='BUSY' AND a.session_id=:sess AND a.lease_expires_at>t)); "
#define END_SESSION " EXCEPTION WHEN NO_DATA_FOUND THEN raise_application_error(-20051,'expired'); END;"

LqStatus db_update_heartbeat(Db *db, const WorkerSession *session)
{
    if (!db || !valid_session(session)) return LQ_ERR_INVALID;
    LqStatus rc = enter(db, __func__);
    if (rc != LQ_OK) return rc;
    Bind b[] = {SESSION_ARGS(session), END_BINDS};
    rc = execute(db, SESSION_BLOCK
        "UPDATE workers SET last_heartbeat=t WHERE worker_id=:wid AND session_id=:sess; "
        CHECK_ONE
        "IF v_state='BUSY' THEN UPDATE job_attempts SET lease_expires_at=t+NUMTODSINTERVAL(:ttl,'SECOND') "
        "WHERE attempt_id=v_attempt AND status='RUNNING' AND session_id=:sess AND lease_expires_at>t; "
        CHECK_ONE " END IF; " END_SESSION, b, NULL, NULL);
    return leave(db,rc,true);
}

LqStatus db_claim_fifo(Db *db, const WorkerSession *session, Job *out)
{
    if (!db || !out || !valid_session(session)) return LQ_ERR_INVALID;
    LqStatus rc = enter(db, __func__);
    if (rc != LQ_OK) return rc;
    Job job;
    Bind claim_args[] = {SESSION_ARGS(session), END_BINDS};
    rc = execute(db, SESSION_BLOCK
        "IF v_state <> 'IDLE' THEN raise_application_error(-20052,'busy'); END IF; "
        "BEGIN SELECT job_id,attempts+1 INTO v_job,v_number FROM jobs "
        "WHERE status='PENDING' AND attempts<max_retries+1 "
        "ORDER BY created_at,job_id FETCH FIRST 1 ROW ONLY; "
        "EXCEPTION WHEN NO_DATA_FOUND THEN raise_application_error(-20053,'empty'); END; "
        "UPDATE jobs SET attempts=v_number,status='RUNNING',result=NULL,error_message=NULL,completed_at=NULL "
        "WHERE job_id=v_job AND status='PENDING' AND attempts=v_number-1 AND attempts<max_retries+1; "
        CHECK_ONE
        "INSERT INTO job_attempts(attempt_id,job_id,worker_id,session_id,attempt_number,status,started_at,lease_expires_at) "
        "VALUES(LOWER(RAWTOHEX(SYS_GUID())),v_job,:wid,:sess,v_number,'RUNNING',t,t+NUMTODSINTERVAL(:ttl,'SECOND')); "
        CHECK_ONE
        "UPDATE workers SET status='BUSY' WHERE worker_id=:wid AND session_id=:sess AND status='IDLE'; "
        CHECK_ONE END_SESSION, claim_args, NULL, NULL);
    if (rc == LQ_OK) {
        /* The index permits one RUNNING attempt per worker, and this connection
         * still owns the uncommitted claim. Read it before committing. */
        Bind job_args[] = {
            TEXT("wid", session->worker_id), TEXT("sess", session->session_id), END_BINDS
        };
        rc = one_job(db, JOB_QUERY
                     "WHERE a.worker_id=:wid AND a.session_id=:sess AND a.status='RUNNING'",
                     job_args, &job);
    }
    rc = leave(db,rc,true);
    if (rc == LQ_OK) *out = job;
    return rc;
}

static LqStatus report(Db *db, const WorkerSession *session, const char *jid,
                       const char *aid, const char *message, bool success)
{
    if (!db || !valid_session(session) || !fits(jid,LQ_ID_CAP) || !fits(aid,LQ_ID_CAP) ||
        !message || strnlen(message,success ? LQ_RESULT_CAP : LQ_ERROR_CAP) >=
        (success ? LQ_RESULT_CAP : LQ_ERROR_CAP)) return LQ_ERR_INVALID;
    LqStatus rc = enter(db, success ? "db_complete_job" : "db_fail_job");
    if (rc != LQ_OK) return rc;
    Bind b[] = {SESSION_ARGS(session), TEXT("jid",jid), TEXT("aid",aid),
                TEXT("msg_text",message), NUM("ok_n",success), END_BINDS};
    rc = execute(db, SESSION_BLOCK
        "IF v_state<>'BUSY' OR v_job<>:jid OR v_attempt<>:aid THEN "
        "raise_application_error(-20051,'wrong assignment'); END IF; "
        "UPDATE job_attempts SET status=CASE WHEN :ok_n=1 THEN 'COMPLETED' ELSE 'FAILED' END,"
        "finished_at=t,error_message=CASE WHEN :ok_n=0 THEN :msg_text END "
        "WHERE attempt_id=:aid AND job_id=:jid AND worker_id=:wid AND session_id=:sess "
        "AND status='RUNNING' AND lease_expires_at>t; "
        CHECK_ONE
        "IF :ok_n=1 THEN "
        "UPDATE jobs SET status='COMPLETED',completed_at=t,result=:msg_text,error_message=NULL "
        "WHERE job_id=:jid AND status='RUNNING'; "
        CHECK_ONE
        "ELSE UPDATE jobs SET status=CASE WHEN attempts<max_retries+1 THEN 'PENDING' ELSE 'FAILED' END,"
        "completed_at=CASE WHEN attempts>=max_retries+1 THEN t END,result=NULL,error_message=:msg_text "
        "WHERE job_id=:jid AND status='RUNNING'; "
        CHECK_ONE
        "END IF; UPDATE workers SET status='IDLE' WHERE worker_id=:wid AND session_id=:sess AND status='BUSY'; "
        CHECK_ONE END_SESSION, b, NULL, NULL);
    return leave(db,rc,true);
}

LqStatus db_complete_job(Db *db, const WorkerSession *s, const char *jid,
                         const char *aid, const char *result)
{
    return report(db,s,jid,aid,result,true);
}

LqStatus db_fail_job(Db *db, const WorkerSession *s, const char *jid,
                     const char *aid, const char *error)
{
    return report(db,s,jid,aid,error,false);
}

/* The mutex is held from before Oracle samples its clock until leave().
 * An attempt may outlive a worker session. Never evict its replacement. */
static const char recovery_sql[] =
    "DECLARE "
    "  t TIMESTAMP WITH TIME ZONE := SYSTIMESTAMP; "
    "  restarting NUMBER := :restart_flag; "
    "  cutoff TIMESTAMP WITH TIME ZONE := t - NUMTODSINTERVAL(:ttl,'SECOND'); "
    "  nw NUMBER := 0; nr NUMBER := 0; nf NUMBER := 0; ni NUMBER := 0; "
    "  reason VARCHAR2(100); "
    "  PROCEDURE settle(p_job jobs.job_id%TYPE, p_reason VARCHAR2) IS "
    "  BEGIN "
    "    UPDATE jobs SET status='PENDING', completed_at=NULL, error_message=p_reason "
    "    WHERE job_id=p_job AND status='RUNNING' AND attempts < 1+max_retries; "
    "    IF SQL%ROWCOUNT=1 THEN nr:=nr+1; RETURN; END IF; "
    "    UPDATE jobs SET status='FAILED', completed_at=t, error_message=p_reason "
    "    WHERE job_id=p_job AND status='RUNNING' AND attempts >= 1+max_retries; "
    "    IF SQL%ROWCOUNT=1 THEN nf:=nf+1; ELSE ni:=ni+1; END IF; "
    "  END settle; "
    "BEGIN "
    "  FOR r IN (SELECT a.attempt_id,a.job_id,a.worker_id,a.session_id, "
    "                   w.session_id AS current_sid,w.status AS worker_state, "
    "                   a.lease_expires_at "
    "            FROM job_attempts a LEFT JOIN workers w ON w.worker_id=a.worker_id "
    "            WHERE a.status='RUNNING' AND (restarting=1 OR a.lease_expires_at<=t "
    "            OR w.worker_id IS NULL OR w.status<>'BUSY' OR w.session_id<>a.session_id "
    "            OR w.last_heartbeat<=cutoff)) LOOP "
    "    IF r.current_sid IS NULL OR r.current_sid<>r.session_id OR r.worker_state<>'BUSY' THEN "
    "      ni:=ni+1; reason:='inconsistent worker session'; "
    "    ELSIF restarting=1 THEN reason:='coordinator restarted'; "
    "    ELSIF r.lease_expires_at<=t THEN reason:='assignment lease expired'; "
    "    ELSE reason:='worker heartbeat expired'; END IF; "
    "    UPDATE workers SET status='OFFLINE' WHERE worker_id=r.worker_id "
    "      AND session_id=r.session_id AND status<>'OFFLINE'; "
    "    nw:=nw+SQL%ROWCOUNT; "
    "    UPDATE job_attempts SET status='EXPIRED',finished_at=t,error_message=reason "
    "      WHERE attempt_id=r.attempt_id AND status='RUNNING'; "
    "    IF SQL%ROWCOUNT<>1 THEN raise_application_error(-20054,'attempt changed'); END IF; "
    "    settle(r.job_id,reason); "
    "  END LOOP; "
    "  UPDATE workers SET status='OFFLINE' WHERE status<>'OFFLINE' "
    "    AND (restarting=1 OR last_heartbeat<=cutoff); "
    "  nw:=nw+SQL%ROWCOUNT; "
    "  IF restarting=1 THEN "
    "    FOR j IN (SELECT job_id FROM jobs WHERE status='RUNNING') LOOP "
    "      ni:=ni+1; settle(j.job_id,'restart without active attempt'); "
    "    END LOOP; "
    "  END IF; "
    "  :offline_n:=nw; :retry_n:=nr; :failed_n:=nf; :issues_n:=ni; "
    "END;";

static LqStatus recover(Db *db, bool startup, RecoveryStats *out)
{
    if (!out) return LQ_ERR_INVALID;
    *out = (RecoveryStats){0};
    if (!db) return LQ_ERR_INVALID;
    LqStatus rc = enter(db, startup ? "db_recover_on_startup" : "db_recover_expired");
    if (rc != LQ_OK) return rc;

    dpiStmt *stmt = NULL;
    const char *names[] = {"offline_n", "retry_n", "failed_n", "issues_n"};
    dpiVar *vars[4] = {0};
    dpiData *data[4] = {0};
    size_t counts[4] = {0};
    dpiData flag = {0}, timeout = {0};
    dpiData_setInt64(&flag, startup ? 1 : 0);
    dpiData_setInt64(&timeout, WORKER_TIMEOUT_SEC);
    uint32_t columns = 0;
    if (dpiConn_prepareStmt(db->connection, 0, recovery_sql, sizeof recovery_sql - 1,
                            NULL, 0, &stmt) < 0 ||
        dpiStmt_bindValueByName(stmt, "restart_flag", 12, DPI_NATIVE_TYPE_INT64, &flag) < 0 ||
        dpiStmt_bindValueByName(stmt, "ttl", 3, DPI_NATIVE_TYPE_INT64, &timeout) < 0)
        goto failure;
    for (size_t i = 0; i < 4; ++i) {
        if (dpiConn_newVar(db->connection, DPI_ORACLE_TYPE_NUMBER, DPI_NATIVE_TYPE_INT64,
                           1, 0, 0, 0, NULL, &vars[i], &data[i]) < 0 ||
            dpiStmt_bindByName(stmt, names[i], strlen(names[i]), vars[i]) < 0)
            goto failure;
    }
    if (dpiStmt_execute(stmt, DPI_MODE_EXEC_DEFAULT, &columns) < 0) goto failure;
    for (size_t i = 0; i < 4; ++i) {
        if (data[i]->isNull || data[i]->value.asInt64 < 0 ||
            (uint64_t)data[i]->value.asInt64 > SIZE_MAX) {
            rc = LQ_ERR_DATABASE;
            goto cleanup;
        }
        counts[i] = (size_t)data[i]->value.asInt64;
    }
    goto cleanup;
failure:
    driver_error(db);
    rc = LQ_ERR_DATABASE;
cleanup:
    for (size_t i = 0; i < 4; ++i)
        if (vars[i] && dpiVar_release(vars[i]) < 0) rc = LQ_ERR_DATABASE;
    rc = leave(db, finish_query(stmt, rc), true);
    if (rc == LQ_OK) {
        out->workers_offline = counts[0];
        out->jobs_requeued = counts[1];
        out->jobs_failed = counts[2];
        if (counts[3])
            fprintf(stderr,"LabQueue: recovery observed %zu inconsistent rows\n", counts[3]);
    }
    return rc;
}

LqStatus db_recover_expired(Db *db, RecoveryStats *out)
{
    return recover(db, false, out);
}

LqStatus db_recover_on_startup(Db *db, RecoveryStats *out)
{
    return recover(db, true, out);
}
