# Test plan

Phase 1 defines the tests; Actual result, Status and Evidence stay empty until they are run.

## Environment and conventions

- 1 coordinator, up to 4 workers, 1 Oracle Database, 1 client, all on the lab network.
- Commands: `./bin/coordinator --port 8080`, `./bin/worker --id <id>`, `./bin/client ...`.
- Configuration under test: heartbeat 3 s, worker timeout 9 s, monitor interval 1 s,
  job poll 1 s, default retries 3, default job timeout 30 s.
- Database evidence uses the tables in the ER diagram: JOBS, WORKERS, JOB_ATTEMPTS.
- "nc" tests send one JSON line followed by a newline to the coordinator port.
- Evidence means: client output, coordinator log lines and database rows, each with a timestamp.
- Status values: Not run, Pass, Fail, Blocked.

## Functional and integration tests

### TC01 Job submission
- **Objective:** A submitted job is stored as PENDING before any assignment.
- **Preconditions:** Coordinator and database running; no worker running.
- **Procedure:** 1) `./bin/client submit prime_count --limit 1000000`. 2) `./bin/client status <job_id>`. 3) Query the JOBS row and JOB_ATTEMPTS rows for the job.
- **Expected result:** Client prints the success block with Status PENDING; status shows Attempts 0 and Worker `-`; JOBS row is PENDING; no JOB_ATTEMPTS row exists.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC02 Worker registration
- **Objective:** A worker registers and receives a session.
- **Preconditions:** Coordinator running.
- **Procedure:** 1) `./bin/worker --id worker-01`. 2) `./bin/client workers`. 3) Query the WORKERS row.
- **Expected result:** worker-01 listed as IDLE; the WORKERS row has a non-empty session_id and a recent last_heartbeat.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC03 Job execution
- **Objective:** A job runs end to end with a correct result.
- **Preconditions:** One idle worker.
- **Procedure:** 1) `./bin/client submit prime_count --limit 10`. 2) Run `./bin/client status <job_id>` every second until the status changes from RUNNING.
- **Expected result:** Status COMPLETED, Attempts 1, Result `{"count":4}`.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC04 Multiple workers
- **Objective:** Several workers execute jobs concurrently.
- **Preconditions:** Three idle workers.
- **Procedure:** 1) Submit six jobs: `./bin/client submit sleep --seconds 5` (repeat six times). 2) Run `./bin/client jobs` and `./bin/client workers` every second until done.
- **Expected result:** Three jobs are RUNNING at the same time on three different workers; all six reach COMPLETED in about 10 to 12 s instead of 30 s.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC05 Atomic assignment
- **Objective:** A pending job is claimed by exactly one worker.
- **Preconditions:** Two workers polling; no jobs pending.
- **Procedure:** 1) Submit one `sleep --seconds 5` job. 2) Query JOB_ATTEMPTS for the job. 3) Repeat 20 times with fresh jobs.
- **Expected result:** In every run exactly one active attempt exists and Attempts is 1; only one worker shows BUSY for that job.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC06 Heartbeat monitoring
- **Objective:** A healthy idle worker is not declared dead.
- **Preconditions:** One idle worker.
- **Procedure:** 1) Start the worker. 2) Run `./bin/client workers` every 5 s for 60 s. 3) Sample WORKERS.last_heartbeat during that time.
- **Expected result:** Worker stays IDLE and never OFFLINE; last_heartbeat advances about every 3 s.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC07 Long-running job
- **Objective:** Heartbeats continue while a job executes.
- **Preconditions:** One idle worker.
- **Procedure:** 1) `./bin/client submit sleep --seconds 20`. 2) Run `./bin/client workers` every 3 s for 25 s.
- **Expected result:** Worker is BUSY with the job shown as current job for the whole run, never OFFLINE; job ends COMPLETED with Attempts 1.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC08 Worker crash
- **Objective:** A crashed worker is detected and its unfinished job is recovered. (Detailed procedure: see Fault-injection test.)
- **Preconditions:** Two workers; one sleep job RUNNING on worker-01.
- **Procedure:** 1) `kill -9 <worker-01 pid>`. 2) Run `./bin/client workers` and `./bin/client jobs` every second.
- **Expected result:** worker-01 becomes OFFLINE within about 10 s of the kill; its attempt is marked EXPIRED; the job returns to PENDING.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC09 Job reassignment
- **Objective:** A recovered job is run again by another worker.
- **Preconditions:** As TC08, with worker-02 idle.
- **Procedure:** Continue TC08 until the job finishes; query JOB_ATTEMPTS.
- **Expected result:** The job gets a new attempt ID and is assigned to worker-02; Attempts is 2; the job ends COMPLETED; the old attempt stays EXPIRED.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC10 Retry limit
- **Objective:** A failing job stops after the retry limit.
- **Preconditions:** One idle worker.
- **Procedure:** 1) `./bin/client submit fail --retries 2`. 2) Poll `./bin/client status <job_id>`. 3) Count JOB_ATTEMPTS rows.
- **Expected result:** Job becomes FAILED after exactly three attempts (Attempts 3); status shows the latest error message; three attempt rows with distinct attempt IDs.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC11 Execution timeout
- **Objective:** A job that exceeds its time limit has its child process terminated.
- **Preconditions:** One idle worker.
- **Procedure:** 1) `./bin/client submit sleep --seconds 20 --timeout 5 --retries 0`. 2) After 8 s run `pgrep -af sleep` on the worker host. 3) `./bin/client status <job_id>`.
- **Expected result:** Failure is reported after about 5 s; the job is FAILED with an error message mentioning the timeout; no child process is left running.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC12 Stale completion
- **Objective:** A result from an expired attempt is rejected.
- **Preconditions:** TC09 finished; the expired attempt ID and old worker session ID are known (from JOB_ATTEMPTS).
- **Procedure:** Send with nc: `{"type":"JOB_COMPLETE","request_id":"req-900","worker_id":"worker-01","session_id":"<old>","job_id":"<id>","attempt_id":"<expired>","result":"{\"count\":1}"}`.
- **Expected result:** Coordinator replies ERROR with code -5 (LQ_ERR_STALE); the stored result and job state are unchanged.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC13 Coordinator restart
- **Objective:** Persisted unfinished jobs survive a coordinator restart.
- **Preconditions:** One worker; one `sleep --seconds 20` job RUNNING.
- **Procedure:** 1) Kill the coordinator after 5 s. 2) Restart it. 3) Run `./bin/client jobs` and `./bin/client workers`.
- **Expected result:** The job is still listed; recovery on startup requeues or resumes it; it reaches COMPLETED or FAILED and is never lost or duplicated as a second job.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC14 Invalid request
- **Objective:** Malformed input never crashes the coordinator or the client.
- **Preconditions:** Coordinator running.
- **Procedure:** 1) nc a line of invalid JSON. 2) nc a valid JSON message with a missing `type`. 3) nc a message over 64 KiB. 4) Then run `./bin/client jobs`. 5) Point the client at a mock server that replies with garbage, then with a wrong `request_id`, then with a wrong type.
- **Expected result:** Coordinator answers ERROR (code -1) and keeps serving; step 4 works; the client prints `Protocol error` and exits 1 without crashing.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC15 Duplicate worker registration
- **Objective:** An active worker ID cannot be registered twice.
- **Preconditions:** worker-01 running and IDLE.
- **Procedure:** Start a second `./bin/worker --id worker-01`; run `./bin/client workers`.
- **Expected result:** Second registration is rejected (code -8, LQ_ERR_CONFLICT); worker-01 keeps its original session and stays IDLE.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC16 Database persistence
- **Objective:** A completed result survives a coordinator restart.
- **Preconditions:** One COMPLETED job with a known result.
- **Procedure:** Restart the coordinator; run `./bin/client status <job_id>`.
- **Expected result:** Still COMPLETED with the same result and attempt count.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC17 Expired heartbeat
- **Objective:** A heartbeat from an expired session is rejected.
- **Preconditions:** worker-01 killed and marked OFFLINE; its old session ID is known.
- **Procedure:** nc: `{"type":"HEARTBEAT","request_id":"req-901","worker_id":"worker-01","session_id":"<old>"}`.
- **Expected result:** Coordinator rejects it with an ERROR; worker-01 stays OFFLINE.
- **Actual result:** / **Status:** Not run / **Evidence:**

### TC18 Resource cleanup
- **Objective:** Repeated job execution leaves no zombies or leaks.
- **Preconditions:** Two workers; baseline open-file counts recorded (`ls /proc/<pid>/fd | wc -l` for coordinator and workers).
- **Procedure:** 1) Submit 50 mixed jobs (prime_count, sleep 1, fail). 2) Wait until none are PENDING or RUNNING. 3) `ps -eo pid,ppid,stat,cmd | grep ' Z'`. 4) Re-count open files.
- **Expected result:** No zombie processes, no leftover child processes, open-file counts back near baseline.
- **Actual result:** / **Status:** Not run / **Evidence:**

## Additional client tests (no coordinator needed unless stated)

Same fields apply; Actual result, Status and Evidence are blank. Exit code is checked every time.

| ID | Name | Procedure | Expected |
|---|---|---|---|
| CT01 | Unknown command | `./bin/client frobnicate` | Error and usage, exit 2 |
| CT02 | Missing argument | `submit prime_count`; `status` | Missing-argument error, exit 2 |
| CT03 | Negative prime limit | `submit prime_count --limit -5` | Rejected, nothing sent, exit 2 |
| CT04 | Sleep out of range | `submit sleep --seconds -1` and a value above M3's maximum | Rejected, exit 2 |
| CT05 | Unsupported job type | `submit rm_rf` | Rejected, exit 2 |
| CT06 | Invalid port | `--port 0`, `--port 70000`, `--port abc` | Rejected, exit 2 |
| CT07 | Coordinator unavailable | Stop coordinator; `./bin/client jobs` | Network error message, exit 1 |
| CT08 | Unknown job ID | `status 00000000000000000000000000000000` (coordinator running) | `Job not found`, exit 1 |
| CT09 | Paging | With 25+ jobs: `jobs`, `jobs --offset 20`, `jobs --limit 0` | First page 20 rows plus hint; second page rest; limit 0 rejected, exit 2 |
| CT10 | Bad job ID format | `status 'x;rm -rf /'` | Rejected, nothing sent, exit 2 |
| CT11 | No automatic submit retry | Drop the reply to SUBMIT_JOB (mock); count requests | Exactly one request sent, exit 1 |
| CT12 | Terminal-escape reply | Mock server returns text containing ESC bytes | Output shows replaced characters |

## Fault-injection test: unfinished job survives a worker crash

Implements TC08 and TC09 and the benchmark experiment E07.

**Environment:** 1 coordinator, 2 workers, 1 Oracle Database, 1 client.

```
# Terminal 1
./bin/coordinator --port 8080
# Terminal 2
./bin/worker --id worker-01
# Terminal 3
./bin/worker --id worker-02
# Terminal 4
./bin/client submit sleep --seconds 20
./bin/client workers
./bin/client jobs
```

Identify which worker holds the job (BUSY with the current job), then kill it:

```
kill -9 <worker_pid>
./bin/client workers
./bin/client jobs
```

**Expected log sequence:**

```
[INFO] Job J001 assigned to worker-01.
[WARN] Worker-01 heartbeat expired.
[RECOVERY] Attempt A001 marked EXPIRED.
[RECOVERY] Job J001 returned to PENDING.
[INFO] Job J001 assigned to worker-02.
[INFO] Job J001 completed successfully.
```

**Record** (one row per run):

| Time of worker termination | Failure detected | Job requeued | Job reassigned | Job completed |
|---|---|---|---|---|
| | | | | |

**Expected timing** (derived from config.h; a prediction to check, not a requirement):
the last heartbeat is 0 to 3 s before the kill and the timeout is 9 s, so expiry falls
6 to 9 s after the kill; the 1 s monitor adds up to 1 s (detection about 6 to 10 s);
the 1 s job poll adds up to 1 s more (reassignment about 7 to 11 s).

**Also check:** the killed worker's `sleep` child may keep running after `kill -9`;
note it, since duplicate execution is allowed during recovery. Evidence is the
coordinator log and JOB_ATTEMPTS history (attempt IDs, worker IDs, statuses).

This is a planned Phase 4 experiment and does not need to run today.

## Dependencies on other members

- TC12, TC14, TC17 need raw message injection (nc or a small script); no member owns it yet.
- Timing evidence needs timestamps in logs; the ER diagram has none on JOBS or JOB_ATTEMPTS (see benchmark plan).

## Automation status (Phase 2)

| Tests | Automated by | Status |
|---|---|---|
| CT01 to CT12 (client-only checks) | `tests/unit/*.c` (mock `protocol_rpc`) and `tests/test_client.sh` (mock TCP coordinator) | Run and passing against the mocks only |
| TC01, TC02, TC03 | `tests/integration/it01_submit_and_complete.sh` | Prepared, not run |
| TC04 | `it02_concurrent_workers.sh` | Prepared, not run |
| TC05 | `it03_atomic_assignment.sh` | Prepared, not run |
| TC08, TC09 (and E07) | `it04_worker_crash_recovery.sh` | Prepared, not run |
| TC10 | `it05_retry_limit.sh` | Prepared, not run |
| TC11, TC18 (child cleanup part) | `it06_execution_timeout.sh` | Prepared, not run |
| TC13, TC16 | `it07_coordinator_restart.sh` | Prepared, not run |
| Benchmarks E01 to E06 | `it08_performance.sh`, `summarize_benchmark.py` | Prepared, not run |
| TC06, TC07, TC12, TC14 (coordinator side), TC15, TC17, TC18 (zombies, descriptors) | Manual procedures above; need raw message injection | Not automated |

Passing mock-based tests says nothing about the real coordinator: no TC result above may
be recorded as Pass until it has run against the real system.

## Phase 4 coverage additions (TC19–TC25)

These cases close the Phase 4 gaps identified in the M5 handoff. They cross module
boundaries; coordinate execution with the named owners. Do not mark a case Pass from
a dry run, mock-only test, or an expected log sequence. Record the tested SHA,
environment, command, exit code, timestamped logs, and relevant database rows.

| ID | Coverage / owners | Procedure | Expected result | Current result |
|---|---|---|---|---|
| TC19 | Stale replies and expired sessions (M2/M3/M4) | After a worker session expires and its attempt is recovered, replay a heartbeat and a `JOB_COMPLETE` for the old session/attempt using the captured IDs. | Both stale operations are rejected (`LQ_ERR_STALE` where applicable); worker remains OFFLINE; current job state/result and newer attempt remain unchanged. | Pending — requires isolated Oracle + raw message injection |
| TC20 | Dropped assignment reply (M1/M3/M4) | Use a fault-injection TCP proxy to forward `ASSIGN_JOB` to a worker, then drop the coordinator reply. Observe worker session and attempt state, then inspect job history. | Worker follows the agreed ambiguous-RPC policy (ends the uncertain session and does not execute an unacknowledged assignment); no second active attempt is created. Confirm exact policy with M3/M4 before marking Pass. | Pending — requires fault proxy and owner agreement |
| TC21 | Dropped completion reply (M1/M2/M3) | Forward `JOB_COMPLETE` to the coordinator and drop its reply. Observe worker behavior, then query job and attempt history after recovery/reconnect. | No duplicate completion or conflicting active attempt; the persisted terminal result is retained, or the documented retry/recovery path converges without losing the job. Confirm exact policy with M2/M3. | Pending — requires fault proxy + Oracle |
| TC22 | Oracle errors (M2/M1) | In an isolated test schema, inject a controlled database failure for a request (for example, revoke a test-only required privilege or use an invalid test object); issue a client request, then restore the schema. | Coordinator reports a database error without crashing; transaction is rolled back; subsequent healthy request succeeds. Preserve Oracle error and coordinator logs. | Pending — requires dedicated schema and M2 |
| TC23 | Pagination boundaries (M5/M2) | Run `tests/integration/it10_pagination_boundaries.sh` against the production RPC and isolated Oracle schema. | Jobs and workers return correct populated/empty pages; maximum valid offset and page size work; limit 0, limit above maximum, and offset above maximum exit 2. | Pending — script added; live run required |
| TC24 | Worker re-registration (M2/M3/M4) | Register a worker, expire/mark its session OFFLINE, then start a process with the same worker ID. Also attempt duplicate registration while the original session is active. | OFFLINE worker can re-register with a new session; active duplicate is rejected; old session remains fenced and cannot heartbeat or complete work. | Pending — requires isolated Oracle |
| TC25 | Graceful shutdown (M1/M4/M2) | Send SIGTERM while idle, while a request handler is active, and while monitor recovery scan is in flight. Restart and query persisted state. | Listener stops accepting new work; active handlers drain; monitor joins before DB close; no hang/crash; persisted jobs remain queryable. | Pending — coordinate M1/M2/M4 |

### TC01–TC25 evidence status

`tests/integration/tc_matrix.csv` is the run ledger. Its initial statuses are Pending
because this checkout does not contain verified Phase 4 live-run evidence. Update each
row only after executing the corresponding test against the intended environment.
Record Fail separately from Blocked; include the results-directory artifact path.
