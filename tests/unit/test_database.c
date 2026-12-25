#include "database.h"
#include "scheduler.h"
#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#condition); exit(1); } } while (0)
#define EXPECT(call,expected) do { LqStatus got_ = (call); if (got_ != (expected)) { \
    fprintf(stderr,"FAIL line %d: %s returned %d, expected %d\n", \
        __LINE__,#call,got_,(expected)); exit(1); } } while (0)

static bool guid(const char *id)
{
    return strlen(id)==32 && strspn(id,"0123456789abcdef")==32;
}

typedef struct {
    Db *db;
    WorkerSession session;
    pthread_barrier_t *start;
    LqStatus status;
    Job job;
} Claim;

static void *claim(void *arg)
{
    Claim *c = arg;
    pthread_barrier_wait(c->start);
    c->status = scheduler_claim_job(c->db,&c->session,&c->job);
    return NULL;
}


typedef struct {
    Db *db;
    WorkerSession session;
    Job job;
    pthread_barrier_t *start;
    LqStatus status;
    RecoveryStats stats;
} CompletionRace;

static void *race_complete(void *arg)
{
    CompletionRace *r = arg;
    pthread_barrier_wait(r->start);
    r->status = db_complete_job(
        r->db, &r->session,
        r->job.job_id, r->job.attempt_id,
        "{\"race\":true}");
    return NULL;
}

static void *race_recover(void *arg)
{
    CompletionRace *r = arg;
    pthread_barrier_wait(r->start);
    r->status = db_recover_expired(r->db, &r->stats);
    return NULL;
}

int main(void)
{
    Db *db = NULL;
    DbConfig cfg = {getenv("DB_USER"),getenv("DB_PASSWORD"),getenv("DB_CONNECT_STRING")};
    CHECK(cfg.username && !strncmp(cfg.username,"LQ_TEST_",8));
    EXPECT(db_open(&db,NULL),LQ_ERR_INVALID);
    CHECK(!db);
    EXPECT(db_open(&db,&cfg),LQ_OK);
    Job jobs[MAX_PAGE_SIZE], a, b, run, current;
    WorkerInfo workers[MAX_PAGE_SIZE];
    WorkerSession w1,w2,other;
    size_t n;
    EXPECT(db_list_jobs(db,0,20,jobs,&n),LQ_OK);
    CHECK(n==0);
    EXPECT(db_list_workers(db,0,20,workers,&n),LQ_OK);
    CHECK(n==0);
    EXPECT(db_get_job(db,"00000000000000000000000000000000",&a),LQ_ERR_NOT_FOUND);
    EXPECT(db_list_jobs(db,0,21,jobs,&n),LQ_ERR_INVALID);
    CHECK(n==0);
    EXPECT(db_list_workers(db,1000001,1,workers,&n),LQ_ERR_INVALID);
    CHECK(n==0);
    EXPECT(db_list_jobs(db,0,0,jobs,&n),LQ_ERR_INVALID);
    JobSpec spec = {.job_type="sleep",.payload="{\"seconds\":1}",.timeout_sec=0,.max_retries=1};
    EXPECT(db_submit_job(db,&spec,&a),LQ_ERR_INVALID);
    spec.timeout_sec=30;
    spec.max_retries=11;
    EXPECT(db_submit_job(db,&spec,&a),LQ_ERR_INVALID);
    spec.max_retries=1;
    puts("PASS 1 - open, empty pages and invalid inputs");
    EXPECT(db_register_worker(db,"bad id","vm",&w1),LQ_ERR_INVALID);
    EXPECT(db_register_worker(db,"worker-a","vm-a",&w1),LQ_OK);
    CHECK(guid(w1.session_id));
    EXPECT(db_register_worker(db,"worker-a","other",&other),LQ_ERR_CONFLICT);
    EXPECT(db_register_worker(db,"worker-b","vm-b",&w2),LQ_OK);
    CHECK(strcmp(w1.session_id,w2.session_id));
    other=w1;
    strcpy(other.session_id,w2.session_id);
    EXPECT(db_update_heartbeat(db,&other),LQ_ERR_STALE);
    EXPECT(db_update_heartbeat(db,&w1),LQ_OK);
    EXPECT(scheduler_claim_job(db,&w1,&run),LQ_NO_JOB);
    puts("PASS 2 - registration, conflict, stale session and empty queue");

    /* Fill the byte capacity with JSON containing a UTF-8 character. */
    const char payload_prefix[] = "{\"seconds\":1,\"note\":\"";
    const char payload_suffix[] = "\xc3\xa9\"}";
    size_t prefix_len = sizeof payload_prefix - 1;
    size_t suffix_offset = sizeof spec.payload - sizeof payload_suffix;
    memcpy(spec.payload, payload_prefix, prefix_len);
    memset(spec.payload + prefix_len, 'a', suffix_offset - prefix_len);
    memcpy(spec.payload + suffix_offset, payload_suffix, sizeof payload_suffix);
    EXPECT(db_submit_job(db,&spec,&a),LQ_OK);
    CHECK(guid(a.job_id) && a.status==JOB_PENDING && !a.attempts);
    EXPECT(db_get_job(db,a.job_id,&current),LQ_OK);
    CHECK(!strcmp(current.spec.payload,spec.payload) && !current.worker_id[0]);
    strcpy(spec.job_type,"fail");
    strcpy(spec.payload,"{}");
    EXPECT(db_submit_job(db,&spec,&b),LQ_OK);
    EXPECT(db_list_jobs(db,1,1,jobs,&n),LQ_OK);
    CHECK(n==1 && !strcmp(jobs[0].job_id,b.job_id));
    EXPECT(scheduler_claim_job(db,&w1,&run),LQ_OK);
    CHECK(!strcmp(run.job_id,a.job_id) && run.status==JOB_RUNNING &&
          guid(run.attempt_id) && run.attempts==1 &&
          !strcmp(run.spec.payload,a.spec.payload));
    EXPECT(scheduler_claim_job(db,&w1,&current),LQ_ERR_CONFLICT);
    EXPECT(db_update_heartbeat(db,&w1),LQ_OK);
    EXPECT(db_list_workers(db,0,1,workers,&n),LQ_OK);
    CHECK(n==1 && workers[0].status==WORKER_BUSY && workers[0].last_heartbeat>0 &&
          !strcmp(workers[0].current_job_id,a.job_id));
    EXPECT(db_complete_job(db,&w2,a.job_id,run.attempt_id,"{}"),LQ_ERR_STALE);
    EXPECT(db_complete_job(db,&w1,a.job_id,b.job_id,"{}"),LQ_ERR_STALE);
    EXPECT(db_complete_job(db,&w1,a.job_id,run.attempt_id,"{\"slept_seconds\":1}"),LQ_OK);
    EXPECT(db_fail_job(db,&w1,a.job_id,run.attempt_id,"late"),LQ_ERR_STALE);
    db_close(db);
    EXPECT(db_open(&db,&cfg),LQ_OK);
    EXPECT(db_get_job(db,a.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_COMPLETED && !strcmp(current.result,"{\"slept_seconds\":1}") &&
          !strcmp(current.attempt_id,run.attempt_id));
    puts("PASS 3 - FIFO, busy worker, fenced completion and persistence after reconnect");

    /* TC20: database-level committed result replay. */
    EXPECT(db_complete_job(db,&w1,a.job_id,
          run.attempt_id,"{\"overwritten\":true}"),LQ_ERR_STALE);

    EXPECT(db_get_job(db,a.job_id,&current),LQ_OK);

    CHECK(current.status==JOB_COMPLETED &&
          current.attempts==1 &&
          !strcmp(current.result,"{\"slept_seconds\":1}") &&
          !strcmp(current.attempt_id,run.attempt_id));

    puts("PASS TC20 (DB-level) - committed result preserved after replay");


    EXPECT(scheduler_claim_job(db,&w1,&run),LQ_OK);
    CHECK(!strcmp(b.job_id,run.job_id));
    EXPECT(db_fail_job(db,&w1,b.job_id,run.attempt_id,"first failure"),LQ_OK);
    EXPECT(db_get_job(db,b.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_PENDING && !current.attempt_id[0] && !current.worker_id[0] &&
          !strcmp(current.error,"first failure"));
    EXPECT(scheduler_claim_job(db,&w1,&current),LQ_OK);
    CHECK(current.attempts==2 && !current.error[0] && strcmp(current.attempt_id,run.attempt_id));
    EXPECT(db_complete_job(db,&w1,b.job_id,run.attempt_id,"{}"),LQ_ERR_STALE);
    EXPECT(db_fail_job(db,&w1,b.job_id,current.attempt_id,"worker's error"),LQ_OK);
    EXPECT(db_get_job(db,b.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_FAILED && current.attempts==2 && !strcmp(current.error,"worker's error"));
    puts("PASS 4 - retry, stale attempt and terminal failure");

    EXPECT(db_update_heartbeat(db,&w1),LQ_OK);
    EXPECT(db_update_heartbeat(db,&w2),LQ_OK);
    EXPECT(db_submit_job(db,&spec,&a),LQ_OK);
    pthread_barrier_t start;
    CHECK(!pthread_barrier_init(&start,NULL,2));
    Claim c[2]={{.db=db,.session=w1,.start=&start},{.db=db,.session=w2,.start=&start}};
    pthread_t threads[2];
    for (int i=0;i<2;i++) CHECK(!pthread_create(&threads[i],NULL,claim,&c[i]));
    for (int i=0;i<2;i++) CHECK(!pthread_join(threads[i],NULL));
    pthread_barrier_destroy(&start);
    int win=c[0].status==LQ_OK ? 0 : 1;
    CHECK(c[win].status==LQ_OK && c[1-win].status==LQ_NO_JOB);
    CHECK(!strcmp(a.job_id,c[win].job.job_id));
    puts("PASS 5 - two threads, one eligible job, one assignment");
    WorkerSession *owner=&c[win].session;
    sleep(WORKER_TIMEOUT_SEC/2+1);
    EXPECT(db_update_heartbeat(db,owner),LQ_OK);
    sleep(WORKER_TIMEOUT_SEC/2+1);
    EXPECT(db_update_heartbeat(db,owner),LQ_OK);
    puts("PASS 6 - heartbeat renewed lease beyond original deadline");
    sleep(WORKER_TIMEOUT_SEC+1);
    EXPECT(db_update_heartbeat(db,owner),LQ_ERR_STALE);
    EXPECT(db_complete_job(db,owner,a.job_id,c[win].job.attempt_id,"{}"),LQ_ERR_STALE);
    EXPECT(db_register_worker(db,owner->worker_id,"vm",&other),LQ_ERR_CONFLICT);
    EXPECT(scheduler_claim_job(db,owner,&current),LQ_ERR_STALE);
    puts("PASS TC12 - expired session claim rejected before recovery");
    puts("PASS 7 - expired lease rejects late heartbeat and result");
    RecoveryStats stats;
    WorkerSession fresh;
    Job later;
    EXPECT(db_submit_job(db,&spec,&later),LQ_OK);
    EXPECT(db_recover_expired(db,&stats),LQ_OK);
    CHECK(stats.workers_offline==2 && stats.jobs_requeued==1 && !stats.jobs_failed);
    EXPECT(db_get_job(db,a.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_PENDING && current.attempts==1 && !current.attempt_id[0]);
    EXPECT(db_recover_expired(db,&stats),LQ_OK);
    CHECK(!stats.workers_offline && !stats.jobs_requeued && !stats.jobs_failed);
    puts("PASS 8 - expired idle and busy workers, idempotent recovery");

    EXPECT(db_register_worker(db,owner->worker_id,"vm-new",&fresh),LQ_OK);
    CHECK(strcmp(owner->session_id,fresh.session_id));
    EXPECT(db_update_heartbeat(db,owner),LQ_ERR_STALE);
    EXPECT(scheduler_claim_job(db,&fresh,&run),LQ_OK);
    CHECK(!strcmp(run.job_id,a.job_id) && run.attempts==2 &&
          strcmp(run.attempt_id,c[win].job.attempt_id));
    EXPECT(db_complete_job(db,owner,a.job_id,c[win].job.attempt_id,"{}"),LQ_ERR_STALE);
    EXPECT(db_recover_expired(db,&stats),LQ_OK);
    CHECK(!stats.workers_offline && !stats.jobs_requeued && !stats.jobs_failed);
    EXPECT(scheduler_claim_job(db,owner,&current),LQ_ERR_STALE);
    EXPECT(db_complete_job(db,owner,a.job_id,run.attempt_id,"{}"),LQ_ERR_STALE);
    EXPECT(db_complete_job(db,&fresh,a.job_id,c[win].job.attempt_id,"{}"),LQ_ERR_STALE);
    EXPECT(db_get_job(db,a.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_RUNNING &&
          current.attempts==2 &&
          !strcmp(current.attempt_id,run.attempt_id));
    puts("PASS TC17/TC24 - old session and attempt fenced");
    puts("PASS 9 - original FIFO, rotated session, old result rejected");

    db_close(db);
    EXPECT(db_open(&db,&cfg),LQ_OK);
    EXPECT(db_recover_on_startup(db,&stats),LQ_OK);
    CHECK(stats.workers_offline==1 && !stats.jobs_requeued && stats.jobs_failed==1);
    EXPECT(db_get_job(db,a.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_FAILED && current.attempts==2);
    EXPECT(db_update_heartbeat(db,&fresh),LQ_ERR_STALE);
    EXPECT(db_get_job(db,later.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_PENDING && !current.attempts);
    EXPECT(db_recover_on_startup(db,&stats),LQ_OK);
    CHECK(!stats.workers_offline && !stats.jobs_requeued && !stats.jobs_failed);
    puts("PASS 10 - restart, retry exhaustion and repeated startup");

    /* TC21: concurrent completion and expired recovery. */
    WorkerSession racer;
    Job race_job;

    EXPECT(db_register_worker(db,"worker-race","vm",&racer),LQ_OK);
    EXPECT(scheduler_claim_job(db,&racer,&race_job),LQ_OK);
    CHECK(!strcmp(race_job.job_id,later.job_id));

    CHECK(!pthread_barrier_init(&start,NULL,2));

    CompletionRace complete = {
        .db=db, .session=racer,
        .job=race_job, .start=&start
    };

    CompletionRace recovery = {
        .db=db, .start=&start
    };

    CHECK(!pthread_create(&threads[0],NULL,race_complete,&complete));
    CHECK(!pthread_create(&threads[1],NULL,race_recover,&recovery));

    CHECK(!pthread_join(threads[0],NULL));
    CHECK(!pthread_join(threads[1],NULL));
    CHECK(!pthread_barrier_destroy(&start));

    CHECK(complete.status==LQ_OK);
    CHECK(recovery.status==LQ_OK);
    CHECK(!recovery.stats.jobs_requeued &&
          !recovery.stats.jobs_failed);

    EXPECT(db_get_job(db,race_job.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_COMPLETED &&
          current.attempts==1 &&
          !strcmp(current.result,"{\"race\":true}") &&
          !strcmp(current.attempt_id,race_job.attempt_id));

    puts("PASS TC21A - concurrent completion and recovery with valid lease");

    /* Expired lease: recovery must win regardless of thread order. */
    EXPECT(db_update_heartbeat(db,&racer),LQ_OK);
    EXPECT(db_submit_job(db,&spec,&race_job),LQ_OK);
    EXPECT(scheduler_claim_job(db,&racer,&race_job),LQ_OK);

    sleep(WORKER_TIMEOUT_SEC+1);

    CHECK(!pthread_barrier_init(&start,NULL,2));

    complete.job=race_job;
    recovery.stats=(RecoveryStats){0};

    CHECK(!pthread_create(&threads[0],NULL,race_complete,&complete));
    CHECK(!pthread_create(&threads[1],NULL,race_recover,&recovery));

    CHECK(!pthread_join(threads[0],NULL));
    CHECK(!pthread_join(threads[1],NULL));
    CHECK(!pthread_barrier_destroy(&start));

    CHECK(complete.status==LQ_ERR_STALE);
    CHECK(recovery.status==LQ_OK);
    CHECK(recovery.stats.workers_offline==1 &&
          recovery.stats.jobs_requeued==1 &&
          !recovery.stats.jobs_failed);

    EXPECT(db_get_job(db,race_job.job_id,&current),LQ_OK);
    CHECK(current.status==JOB_PENDING &&
          current.attempts==1 &&
          !current.attempt_id[0] &&
          !current.worker_id[0] &&
          !current.result[0]);

    puts("PASS TC21B - expired completion cannot overwrite recovery");

    /* TC22: Oracle error during completion must roll back. */
    WorkerSession fault_worker;
    Job fault_job;

    EXPECT(db_register_worker(db,"worker-fault","vm",
           &fault_worker),LQ_OK);

    EXPECT(scheduler_claim_job(db,&fault_worker,
           &fault_job),LQ_OK);

    CHECK(!strcmp(fault_job.job_id,race_job.job_id));
    CHECK(fault_job.attempts==2);

    EXPECT(db_complete_job(db,&fault_worker,
           fault_job.job_id,fault_job.attempt_id,
           "{\"tc22_fault\":true}"),LQ_ERR_DATABASE);

    EXPECT(db_get_job(db,fault_job.job_id,&current),LQ_OK);

    CHECK(current.status==JOB_RUNNING &&
          current.attempts==2 &&
          !strcmp(current.attempt_id,fault_job.attempt_id) &&
          !strcmp(current.worker_id,fault_worker.worker_id) &&
          !current.result[0]);

    EXPECT(db_list_workers(db,0,20,workers,&n),LQ_OK);

    bool found_fault_worker=false;

    for (size_t i=0;i<n;i++) {
        if (!strcmp(workers[i].worker_id,
                    fault_worker.worker_id)) {
            CHECK(workers[i].status==WORKER_BUSY &&
                  !strcmp(workers[i].current_job_id,
                          fault_job.job_id));
            found_fault_worker=true;
        }
    }

    CHECK(found_fault_worker);

    EXPECT(db_update_heartbeat(db,&fault_worker),LQ_OK);

    EXPECT(db_complete_job(db,&fault_worker,
           fault_job.job_id,fault_job.attempt_id,
           "{\"tc22_recovered\":true}"),LQ_OK);

    EXPECT(db_get_job(db,fault_job.job_id,&current),LQ_OK);

    CHECK(current.status==JOB_COMPLETED &&
          current.attempts==2 &&
          !strcmp(current.result,"{\"tc22_recovered\":true}") &&
          !strcmp(current.attempt_id,fault_job.attempt_id));

    puts("PASS TC22 - Oracle error, rollback and successful retry");


    db_close(db);
    puts("ALL DATABASE AND RECOVERY TESTS PASSED");
    return 0;
}
