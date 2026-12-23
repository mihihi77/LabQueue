# LabQueue MVP handoffs for M2–M5

Each owner should open a PR against `develop` with the commit SHA, build and test commands, and actual results. M1 owns the shared Makefile, coordinator startup, and combined smoke check. The PRs should use the existing shared headers and wire contract in [`PROJECT_SPEC.md`](../PROJECT_SPEC.md) and [`protocol.md`](protocol.md).

## M2 · Nguyen Hoang Gia An · Oracle and scheduler

Bring forward the database work at `feature/database` tip `e9e74d1`. That tip implements the two DB recovery operations and its test binary compiled with ODPI-C. The live suite needs a run on the lab VM.

1. Verify the intended Oracle session with `SELECT USER FROM dual` and `SELECT 1 FROM dual`. Prepare an empty, dedicated `LQ_TEST_…` schema with the checked-in schema and indexes. Use separate disposable schemas for the database suite and combined smoke run so startup recovery in one run cannot affect the other.
2. Build the DB tests with `bash tests/unit/run_database.sh --build-only`. Run `./bin/test_database` with `DB_USER`, `DB_PASSWORD`, `DB_CONNECT_STRING`, and the ODPI-C and Oracle client library paths set for the isolated test schema. The VM-specific provisioning option is documented in [the database setup](database.md). Share connection details through the team's credential channel.
3. Preserve the `database.h` and `scheduler.h` signatures. Give M4 `db_recover_expired(Db *, RecoveryStats *)` for periodic scans and `db_recover_on_startup(Db *, RecoveryStats *)` for startup. Oracle owns transaction time, retry decisions, and lease transitions. The coordinator and monitor use the same `Db *`; return committed counters only after a successful recovery transaction.

**Must pass**

| Check | Passing observation |
|---|---|
| FIFO and competing claims | An idle worker gets the oldest eligible job. When two workers claim one pending job, one receives it and the other gets `LQ_NO_JOB`. |
| Report fencing | The current worker/session/attempt can complete or fail the job. A stale report returns `LQ_ERR_STALE` and leaves the current attempt intact. |
| Recovery and retry limit | A live lease is preserved. An expired attempt with remaining budget is requeued, an exhausted job is terminal, and repeated scans report only new transitions. |
| Oracle persistence and restart | The completed result is readable after reconnecting. Startup recovery expires unfinished attempts and leaves completed results intact. |
| Lab VM handoff | The full standalone DB suite exits 0 and its PASS output is attached. M1 can run the Oracle PoC against the dedicated smoke schema. |

## M3 · Linh Tran Gia · Worker and tasks

Bring forward the worker and task-owned files from `feature/worker` tip `acdbebf` onto a `develop`-based branch. Work from the shared models, config, and protocol headers. The executor produced the expected results for all three tasks in a combined build. The worker loop currently destroys its execution context and requests another job without reporting the previous result. It also has a heartbeat helper that the loop never calls.

1. Keep the registered `worker_id` and `session_id` for the worker process. After `ASSIGN_JOB`, keep the exact assigned `job_id` and `attempt_id`. Use a monotonic heartbeat deadline and call `heartbeat_send` every `HEARTBEAT_INTERVAL_SEC` (3 seconds) during both idle polling and child execution.
2. When the child finishes, send `JOB_COMPLETE` with a JSON-text `result` string or `JOB_FAILED` with a descriptive `error` string. Include `worker_id`, `session_id`, `job_id`, and `attempt_id` in both cases. Report executor start/poll errors as failures while the session remains valid. Wait for a correlated `ACK` before requesting another job.
3. On stale session, stale attempt, or ambiguous RPC failure, end the worker session locally. Stop heartbeats, cancel and reap any active child, and exit with a failure status. Use the same child cleanup path on controlled shutdown. Surface the configured expiration as `execution timeout` when the child exceeds its limit.
4. Keep task validation shared by the coordinator, worker, and CLI. The worker builds through `make worker` with cJSON and POSIX libraries and requires no Oracle credentials.

**Must pass**

| Check | Passing observation |
|---|---|
| Registration and idle polling | The mock sees `REGISTER`, `REQUEST_JOB`, and continued heartbeats through a sequence of `NO_JOB` replies. |
| Busy execution and success report | A mock assignment lasting more than one heartbeat period receives a heartbeat. `prime_count` at 10 reports `{"count":4}` with the assigned IDs. The next claim follows the report ACK. |
| Failure and timeout | The `fail` task sends `JOB_FAILED`. A short timeout on a longer sleep sends `JOB_FAILED` with `execution timeout` and the child is reaped. |
| Stale or uncertain reply | A stale heartbeat or dropped result ACK causes the worker to exit and reclaim its local child resources. The mock observes no further claim or heartbeat. |
| Combined smoke | Two workers take two sleep jobs at the same time, remain alive while busy, and persist both results through the coordinator. |

## M4 · Tram Ha Ngoc Bao · Monitor and recovery

The callback tests passed at `feature/recovery` tip `f0aa0b0`. The production coordinator needs a background monitor and the exact API below. The [M4 implementation contract](phase-2-owner-handoff.md#m4--implement-the-monitor-thread-and-recovery-wrappers) gives the call order, ownership rules, and mock cases.

- Expose `monitor_start(Db *, Monitor **)`, `monitor_stop(Monitor *)`, `recovery_scan(Db *, RecoveryStats *)`, and `recovery_on_startup(Db *, RecoveryStats *)` in self-contained public headers. Compile with the shared `database.h`.
- Run startup recovery synchronously via M2 before accepting traffic. Run the periodic scan from a single joinable thread at `MONITOR_INTERVAL_SEC`. Keep the timer wait outside DB locking. Pass through DB errors and report only committed recovery counts.
- Return a null output handle on monitor start failure. On stop, signal and wake the thread, let an in-flight DB call finish, then join before returning. The coordinator closes the DB after the join.

**Must pass**

| Check | Passing observation |
|---|---|
| Mock wrappers and startup | Each wrapper calls its matching DB function, forwards status and counters, and the coordinator refuses startup on a recovery error. |
| Periodic work | With zero live requests, the real monitor thread calls the mock expiry function on schedule and continues handling scan boundaries after a reported error. |
| Shutdown | Stop during a wait and during a scan. Both paths join cleanly, and the mock sees no DB calls after stop returns. |
| Production compile | `make check-headers` passes and the coordinator links with M2's real functions. |
| Combined restart | The coordinator starts against the existing schema and the completed job result remains visible. M2 and M4 jointly verify requeue and terminal failure on isolated Oracle data before claiming full fault tolerance. |

## M5 · Han Nguyen Xuan Minh · CLI and integration evidence

Port client-owned code, tests, and docs from `feature/client` tip `b26caba` to a branch based on `develop`. The current histories are unrelated. Use the shared headers and keep the root Makefile from `develop`. M1 has wired `client_support.c` and the default runner path. The [M5 implementation contract](phase-2-owner-handoff.md#m5--finish-the-cli-and-port-it-onto-develop) covers public C signatures and command behavior.

1. Keep the parsed payload as a cJSON object when building `SUBMIT_JOB`. Attach it to the request with `cJSON_AddItemToObject` and handle ownership on error. Shared validation rejects the current raw node before the client opens a TCP connection.
2. Use `protocol_rpc` and the real `task_validate`. Read the nested `ACK.job`, including `payload` and `timeout_sec`, into `Job`. For lists, use the shared page bounds and check that the response count matches the array length. Print a full job ID on successful submission. On uncertain submission, report the ambiguity and send each submission at most once.
3. Make `tests/integration/run_all.sh` executable in Git and include its helpers and fixtures. Check any hard-coded command flags against the actual binaries. Document the loopback mock and isolated Oracle commands, and record actual outcomes with the tested SHA.

**Must pass**

| Check | Passing observation |
|---|---|
| Normal build and tests | `make client` and the documented client tests run from a clean `develop`-based checkout with no forced test header and no Oracle SDK. |
| Production RPC to a loopback mock | Submit all three task types. The mock sees an object `payload` and the expected fields. Status, jobs, and workers use the correct request fields and can display valid replies. |
| Validation and paging | Prime limit 0 and 1, invalid timeouts, and invalid page bounds exit 2 without RPC. Prime limit 2 is accepted. Valid empty and populated pages show the expected counts. |
| Error paths | Server errors, malformed replies, and mismatched request IDs exit 1. A dropped submission reply emits the uncertain-outcome message and the test server counts exactly one submission. |
| Combined smoke and evidence | Submit a job with zero workers, observe its transition to `COMPLETED`, observe concurrent workers, and query the result after restart. Share evidence for the report and slide drafts. |

## M1 integration gate

Review the DB change and the M4 startup contract together. Bring in M3's worker and tasks, then the ported M5 files. Run `make check-headers`, `make test`, and `make all` with the documented ODPI-C flags on the candidate. Run the [Oracle smoke and restart checks](runbook.md#3-build-and-smoke-test-the-real-mvp) on that same revision. Record the SHA, the result of each check, and the job IDs and logs needed to reproduce it. Use observed results for the report and slides.

**Current evidence.** M1's transport, RPC, and mock coordinator tests passed with `-Werror`, including startup recovery and monitor-start failure cases. A temporary snapshot combining the current feature tips passed public header checks and linked the worker and client. Its real coordinator build still failed on the M4 monitor API, and the DB suite has a build result only. The Oracle smoke run is pending.
