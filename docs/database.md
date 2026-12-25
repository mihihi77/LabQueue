# LabQueue | Oracle database and FIFO scheduling

The coordinator owns the database connection. Workers and clients use the coordinator protocol. The standalone C probe checks connectivity during setup.

**Phase 1 evidence.** The C probe returned 1 and exited with status 0. Oracle reported all seven application indexes as VALID. A single-session SQL test rejected a second running attempt for the same job, rejected a second running attempt for the same worker and allowed a retry after expiration. The test rolled back its rows. The scheduling and recovery transactions below describe the implementation plan. Concurrent execution and crash recovery still require integration tests.

## Phase 2 | Build and isolated Oracle tests

The public interfaces are unchanged. The coordinator calls scheduler_claim_job in src/coordinator/scheduler.c. Its private database helper owns the mutex, driver calls and transaction. Use a single Db instance per coordinator. Stop and join all users before calling db_close. If a commit or rollback fails, stop using that instance, reconnect and reconcile state. Do not blindly replay a submission after a lost acknowledgement.

The C layer checks byte capacities and numeric bounds. Member 3 validates task semantics before submission. Use retries 0–10 and execution timeouts 1–300 seconds. Pass explicit page limits 1–20 and offsets 0–1000000. Workers sort by worker_id. Read calls return caller-owned copies. WorkerInfo never contains the session ID. Older attempts remain in Oracle. An OFFLINE worker can rotate its session only after the active attempt is resolved.

From the repository root on Ubuntu, with the Phase 1 client and ODPI-C already installed:

```bash
bash tests/unit/run_database.sh --build-only
bash tests/unit/run_database.sh --local-test
```

The second command is for the private lab VM only. It requires Bash, OpenSSL, sudo access to Docker, the running labqueue-oracle container, a published IPv4 port 1521, FREEPDB1 and local SQL*Plus OS authentication in the container. The runner uses local SYSDBA only to create a randomly named LQ_TEST_ account with CREATE SESSION, CREATE TABLE and 32 MB quota. It reconnects as that account before executing the two existing SQL scripts. The password exists only for the runner. No tables are dropped. Each run retains its test schema and prints the name for inspection. Ask the lab owner to remove only those disposable accounts after review. Avoid repeated runs without cleanup.

For an existing isolated empty test schema whose name starts with LQ_TEST_, initialize the tables and indexes once and run `tests/unit/tc22_fault.sql` as the test user with `CREATE TRIGGER`. Export the three DB variables and LD_LIBRARY_PATH, build with --build-only and run ./bin/test_database. Never point the tests at a shared database.

The test covers empty pages, bad input, registration conflicts, heartbeat checks, FIFO ordering, stale completion, reconnect persistence, retry exhaustion, competing threads and lease expiration. The final stages deliberately wait about 20 seconds. Capture the process exit status and PASS lines, including the replay, lease race, and rollback checks, from the actual VM. These are expected outcomes pending an Oracle run.

## M2 and M4 recovery contract

M4 calls recovery_on_startup(db, &stats) once before starting handlers or the monitor. Forward it to db_recover_on_startup and abort startup on error. Never invoke startup recovery on a live coordinator. The monitor calls recovery_scan(db, &stats) which forwards to db_recover_expired. Wait outside the lock. Join the monitor and all handlers before db_close.

M2 owns all SQL. Use the same Db instance for scheduling, recovery and db_update_heartbeat. A heartbeat carries the worker and session IDs. Only Oracle supplies the time. Only the heartbeat path renews an existing valid lease. Reject stale reports. M4 must not lock Db again, change counters, set next_run_at or enqueue a second time.

One recovery transaction expires RUNNING attempts, marks affected workers OFFLINE and returns eligible jobs to PENDING without changing created_at or attempts. A replaced session is protected. Retain attempt history. Only claims increment attempts. When attempts >= 1 + max_retries the job becomes FAILED. Stats count committed transitions, including expired idle workers. Repeated scans should return zero when nothing else expires.

Tests 8–10 extend the existing isolated runner. They require the original test sequence and default timing. Verify on Oracle before integration. Full monitor and crash integration tests remain separate.

## Data model

![Oracle tables and relationships](diagrams/erd.png)

[PlantUML source](diagrams/erd.puml) · [Table definitions](../sql/schema.sql) · [Index definitions](../sql/indexes.sql)

| Table | Primary key | Purpose and constraints |
|---|---|---|
| JOBS | job_id | Stores the job type, serialized JSON payload, attempt count, timeout, result and latest error. States are PENDING, RUNNING, COMPLETED and FAILED. |
| WORKERS | worker_id | Stores the hostname, unique current session_id, registration time and last heartbeat. States are IDLE, BUSY and OFFLINE. |
| JOB_ATTEMPTS | attempt_id | Records each assignment, its session, number, lease and outcome. States are RUNNING, COMPLETED, FAILED and EXPIRED. |

Each attempt references one job through job_id and one worker through worker_id. Each parent can have zero or more attempts. The attempt retains the original session_id when the worker reconnects. A foreign key to the mutable current session would prevent that history from surviving session replacement.

Generate identifiers with LOWER(RAWTOHEX(SYS_GUID())) when creating jobs, sessions and attempts. Supply the IDs explicitly. The schema permits 36 characters for generated IDs and 63 for worker IDs. The coordinator validates JSON before storing it in the payload CLOB. Use bound parameters for data and Oracle time for lease comparisons.

## Local setup

Use an Ubuntu x86-64 VM with Docker Engine, GCC, Git and Make. Use a private VM network. The example IP belongs to the original lab VM. Replace it with the address from `ip -br addr` if necessary. For an existing installation, check `sudo docker ps -a` and start a stopped instance with `sudo docker start labqueue-oracle`. Skip creation if the container already exists.

### First installation only

Run these commands in Bash. Use distinct administrator and application passwords. Docker administrators can inspect container environment variables. Keep secrets out of Git and screenshots.

```bash
export DB_HOST=192.168.83.129
sudo docker volume create labqueue_data
sudo bash -c '
read -rsp "Admin password: " ORACLE_PASSWORD; echo
read -rsp "Application password: " APP_USER_PASSWORD; echo
export ORACLE_PASSWORD APP_USER_PASSWORD
docker run -d --name labqueue-oracle --restart unless-stopped \
  -p "$1:1521:1521" -v labqueue_data:/opt/oracle/oradata \
  -e ORACLE_PASSWORD -e APP_USER=labqueue -e APP_USER_PASSWORD \
  gvenzl/oracle-free:23-slim
' bash "$DB_HOST"
sudo docker logs -f labqueue-oracle
```

Wait for the readiness message and press Ctrl+C to leave the log view. The volume persists across restarts. Initialization variables apply to a new volume.

### Client and credentials

Install the [Oracle Instant Client Basic ZIP](https://www.oracle.com/database/technologies/instant-client/linux-x86-64-downloads.html) for Linux x86-64 under /opt/oracle. The lab used instantclient_23_26. Adjust IC for another release. On a fresh Ubuntu 26.04 VM, build ODPI-C once.

```bash
sudo apt update
sudo apt install -y build-essential git unzip libaio1t64
git clone https://github.com/oracle/odpi.git "$HOME/odpi"
make -C "$HOME/odpi"
```

Run from the repository root in each new Bash session. If libaio.so.1 is missing on this x86-64 VM, use the local compatibility link below.

```bash
IC=/opt/oracle/instantclient_23_26
mkdir -p "$HOME/labqueue-libs"
if [ -e /usr/lib/x86_64-linux-gnu/libaio.so.1t64 ] && [ ! -e "$HOME/labqueue-libs/libaio.so.1" ]; then
  ln -s /usr/lib/x86_64-linux-gnu/libaio.so.1t64 "$HOME/labqueue-libs/libaio.so.1"
fi
export LD_LIBRARY_PATH="$IC:$HOME/labqueue-libs:$HOME/odpi/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
ldd "$IC/libclntsh.so"
export DB_USER=labqueue
export DB_CONNECT_STRING=192.168.83.129:1521/FREEPDB1
read -rsp "Application password: " DB_PASSWORD; echo
export DB_PASSWORD
mkdir -p bin
gcc -std=c17 -Wall -Wextra -I"$HOME/odpi/include" tests/poc/test_oracle.c \
  -L"$HOME/odpi/lib" -lodpic -o bin/test_oracle && ./bin/test_oracle
echo $?
```

Resolve any missing libraries before running the probe. Expect SELECT 1 FROM dual to return 1 and the process to exit with 0. Run `unset DB_PASSWORD` when finished.

### Initialize a fresh schema

In SQL Developer, select Basic, the VM host, port 1521, service FREEPDB1 and user labqueue. Verify the target first.

```sql
SELECT USER, SYS_CONTEXT('USERENV','CON_NAME') FROM dual;
SELECT table_name FROM user_tables WHERE table_name IN ('JOBS','WORKERS','JOB_ATTEMPTS');
```

For an empty LabQueue schema, run sql/schema.sql then sql/indexes.sql with F5. The scripts create objects and are intended for one execution. Oracle DDL commits changes. If an object exists, inspect it before proceeding. Verify that this query returns seven VALID rows.

```sql
SELECT index_name, uniqueness, status FROM user_indexes
WHERE index_name IN ('UQ_ACTIVE_JOB_ATTEMPT','UQ_ACTIVE_WORKER_ATTEMPT',
  'IDX_JOBS_STATUS_CREATED','IDX_WORKERS_HEARTBEAT','IDX_ATTEMPTS_LEASE',
  'IDX_ATTEMPTS_JOB','IDX_ATTEMPTS_WORKER')
ORDER BY index_name;
```

## Assignment rules

Attempts and retry counts are nonnegative. Attempt numbers start at 1. Each (job_id, attempt_number) pair is unique. Execution timeouts must be positive. The default timeout is 30 seconds.

| Index | Role |
|---|---|
| uq_active_job_attempt | Unique job_id for RUNNING rows only |
| uq_active_worker_attempt | Unique worker_id for RUNNING rows only |
| idx_jobs_status_created | Find pending jobs by creation time |
| idx_workers_heartbeat | Find inactive workers by state and heartbeat |
| idx_attempts_lease | Find expired running leases |
| idx_attempts_job | Inspect job history |
| idx_attempts_worker | Inspect worker history |

The two unique indexes use CASE expressions. A row outside RUNNING contributes a null key, so historical attempts can coexist. These constraints protect stored assignments. A worker can still execute a job again after failure recovery. Tasks with external effects should be idempotent.

## Transaction design for the coordinator

Use one Oracle connection and one shared pthread_mutex_t inside the database module. Scheduler, recovery, registration, heartbeats and result processing all acquire the same mutex before using the connection. Disable autocommit. Keep the lock through commit or rollback and release it on every exit path. Send network responses after releasing the lock. Never hold it while a worker executes a job.

### FIFO claim

```text
lock the shared database mutex
begin transaction
    verify current worker_id and session_id, heartbeat freshness and IDLE state
    find the first PENDING job ordered by created_at ASC, job_id ASC
    if none, roll back, unlock and return LQ_NO_JOB
    use a fresh attempt_id and increment the job attempt count
    insert a RUNNING attempt with the new count, session and initial lease
    change the job from PENDING to RUNNING and the worker from IDLE to BUSY
    verify each expected row change
commit, unlock and return the assignment
```

Use conditional updates and check affected row counts. On a uniqueness conflict or unexpected row count, roll back the entire claim and return a conflict. On a database error, roll back and return LQ_ERR_DATABASE. If commit outcome is unknown, reconcile persisted state before assigning again.

### Heartbeats, results and retries

Default timings are configurable. Send heartbeats every 3 seconds during execution, detect inactivity after 9 seconds and scan every second. Renew only a valid current session and its matching unexpired lease. Keep the job execution timeout separate from heartbeat renewal.

Accept a report only for a live current session, a RUNNING job and its RUNNING attempt with the exact job, attempt, worker and session IDs and a lease later than the database time. Reject stale reports with LQ_ERR_STALE after rollback. Leave the current assignment unchanged.

- Success updates the attempt to COMPLETED with finished_at, saves the accepted result and completed_at on the COMPLETED job, and returns the matching worker to IDLE in one commit.
- A valid failure records FAILED, finished_at and the error on the attempt. Store the latest job error and return the live worker to IDLE. Requeue the job as PENDING if attempts < 1 + max_retries. Otherwise mark it FAILED and set completed_at. Commit together.
- Recovery rechecks the session and lease under the same lock. Mark an inactive worker OFFLINE, expire the affected RUNNING attempt and apply the same retry budget. Preserve a newer session. Commit each recovery unit and log the identifiers and outcome.
- On coordinator restart, reconcile unfinished assignments before accepting new claims. Invalidate obsolete sessions and recover abandoned attempts once. Leave terminal jobs unchanged. Coordinate restart and lease policy with Member 4.

With max_retries = 3, failures on attempts 1 through 3 allow another claim. A fourth failure ends the job. Never resubmit a job automatically after an ambiguous submission response.
