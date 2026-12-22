# LabQueue Phase 2 handoff for M4 and M5

This handoff covers the open monitor and CLI work found while reviewing `develop` at `9ece1a8`, recovery at `f0aa0b0`, and client at `b26caba`. Phase 2 closes when each core module works independently or against a documented mock. The exact interfaces and phase criteria are in [`PROJECT_SPEC.md` §§4.3, 4.4 and 12](../PROJECT_SPEC.md).

| Owner | Branch | Deliverable |
|---|---|---|
| **Member 4 (M4)** | `feature/recovery` | A monitor thread and recovery wrappers that use the database API, with mock tests |
| **Member 5 (M5)** | `feature/client` | A buildable CLI that submits and queries through shared RPC, with tests against a mock coordinator |

## M4 · Implement the monitor thread and recovery wrappers

The unit test at `f0aa0b0` passed on its own branch. It manually calls `monitor_check_timeouts` and verifies callback timing and error propagation. The current sources expose `monitor_init`, `monitor_check_timeouts`, `recovery_on_restart`, and `recovery_run_periodic`. The [coordinator entry point](../src/coordinator/main.c) expects a different API and failed to compile with those sources. The branch needs a background thread that scans independently of incoming traffic.

### Public C contract

Use the following declarations in `include/monitor.h` with `database.h`.

```c
typedef struct Monitor Monitor;

LqStatus monitor_start(Db *db, Monitor **out);
void monitor_stop(Monitor *monitor);
```

Use the following declarations in `include/recovery.h` with `database.h`.

```c
LqStatus recovery_scan(Db *db, RecoveryStats *out);
LqStatus recovery_on_startup(Db *db, RecoveryStats *out);
```

- **Startup and shutdown.** Use the same borrowed `Db *` as the request handlers. The coordinator opens it, calls `recovery_on_startup` synchronously, starts the monitor, then enters `server_run`. A startup recovery or monitor-start failure aborts before serving traffic. On shutdown the server drains its handlers, `monitor_stop` joins the monitor, and the coordinator closes `Db`.
- **`monitor_start`.** Validate arguments and initialize a provided `*out` to `NULL` before allocation. Return `LQ_ERR_INVALID` for invalid arguments and `LQ_ERR_INTERNAL` for allocation or thread initialization errors. Clean up partially initialized resources. Return `LQ_OK` with an opaque handle after the thread starts.
- **Monitor loop.** Use `MONITOR_INTERVAL_SEC` from `config.h` (currently 1 second). Schedule with a monotonic clock. Keep the wait outside the DB mutex and keep scans serial. Synchronize the stop signal and arrange for it to wake the thread during a wait. Log database errors and committed recovery counts when useful, without logging session IDs. Handle a failed scan at the scan boundary and leave DB lifecycle decisions to the coordinator.
- **`monitor_stop`.** Signal, wake, join, then release the monitor context. After the function returns, the thread has stopped using `Db`. A scan already inside a DB operation must return before the join completes.
- **Recovery wrappers.** Forward `recovery_scan(db, out)` to `db_recover_expired(db, out)` and `recovery_on_startup(db, out)` to `db_recover_on_startup(db, out)`. Pass through the returned `LqStatus`. Interpret `workers_offline`, `jobs_requeued`, and `jobs_failed` as committed counts on `LQ_OK`.

M2 owns Oracle time, DB locking, transactions, session and lease expiry, and retry decisions. The database tip `e9e74d1` contains both recovery functions. A scan delegates once to the matching DB function. M2 marks expired attempts and handles requeue or terminal failure using the `1 + max_retries` budget. The monitor controls when that transaction runs.

### Implementation and acceptance

1. Update `include/monitor.h`, `include/recovery.h`, `src/coordinator/monitor.c`, and `src/coordinator/recovery.c`. Keep thread state private to each monitor instance and use the agreed headers when compiling against `develop`.
2. Update `tests/unit/test_recovery_monitor.c` to link the real monitor and recovery sources against a mock implementation of the two `db_recover_*` functions. Use the public `database.h` for both production and test builds. Put a repeatable mock test command in the PR.
3. Record the following mock and compile results on the proposed branch.

| Case | Expected result |
|---|---|
| Call `recovery_on_startup` with a mock success and then a mock DB error | It calls only the startup function and forwards the corresponding stats or status. |
| Call `recovery_scan` with mock requeue and retry-exhausted outcomes | It calls only the expired function and returns the supplied counts. The mock covers delegation and error handling. |
| Start the monitor with a mock DB and send zero RPCs | The thread runs periodic scans using the configured cadence. An observed error produces an error report without a tight loop or a successful count. |
| Stop while waiting, then stop a fresh monitor with a scan in flight | The waiting thread wakes and joins. The active scan finishes before shutdown returns. The call count remains stable after each join. |
| Pass invalid start arguments or exercise a start failure | The status matches the failure and a supplied output handle is `NULL`. |
| Compile against the coordinator's production headers | The four signatures match and `make check-headers` passes on the candidate checkout. |

Coordinate with M2 for the separate isolated Oracle run that proves expiration, retry limits, stale-attempt fencing, and restart recovery under real transactions. Attach the mock results under the SHA that produced them.

## M5 · Finish the CLI and port it onto develop

Plain `make test` at `b26caba` failed because the branch's empty `include/models.h` is picked up by `client.h`. Forcing the test models header let 398 unit assertions and 91 mock TCP checks pass on that branch. In the temporary combined build, the real shared RPC handled status and list commands. It rejected a valid submission before connecting because the CLI inserted `payload` with `cJSON_AddRawToObject`, while shared validation requires a cJSON object. The shared Makefile also needs `src/client/client_support.c`.

### Public C contract

Use the following declarations in `include/client.h` with the shared `models.h`.

```c
typedef struct {
    char host[LQ_HOSTNAME_CAP];
    uint16_t port;
} ClientConfig;

int client_run(int argc, char **argv);
LqStatus client_submit(const ClientConfig *config, const JobSpec *spec,
                       char job_id[LQ_ID_CAP]);
LqStatus client_get_status(const ClientConfig *config, const char *job_id,
                           Job *out);
LqStatus client_list_jobs(const ClientConfig *config, size_t offset, size_t limit);
LqStatus client_list_workers(const ClientConfig *config, size_t offset, size_t limit);
```

### CLI and wire contract

The shared [protocol documentation](protocol.md) defines the request and reply schemas. All commands use M1's `protocol_rpc` for the TCP exchange and correlation. Submission uses M3's `task_validate`. Send all required fields, including defaults, and keep each ASCII `request_id` at 1–36 bytes. Copy output into caller-owned buffers and free request and reply JSON trees on every path.

| Command | Inputs | Successful behavior |
|---|---|---|
| `submit prime_count --limit N` | Integer 2–10,000,000. Payload is `{"limit":N}`. | Send one `SUBMIT_JOB`. Print the full `job_id` from the correlated `ACK`. |
| `submit sleep --seconds N` | Integer 1–120. Payload is `{"seconds":N}`. | Same `SUBMIT_JOB` flow. |
| `submit fail` | Empty object `{}`. | Same `SUBMIT_JOB` flow. |
| `status JOB_ID` | Accept the full ID printed by a successful submission. | Read the nested `ACK.job`, populate `Job` and its `JobSpec`, then display the job status, worker, attempt count, and available result or error. |
| `jobs` and `workers` | Optional `--offset` 0–1,000,000 and `--limit` 1–20. Defaults are 0 and 20. | Read `ACK.jobs` or `ACK.workers` and the corresponding `count`. Count equals the number of rows returned. Show empty pages and format any continuation using the rows returned. |
| `help` and `--help` | No RPC needed. | Print usage and exit 0. |

- **Connection and submission defaults.** Host `127.0.0.1`, port `8080` (valid range 1–65535), retries 3 (valid 0–10), timeout 30 seconds (valid 1–300). Encode `max_retries` and `timeout_sec` as JSON numbers and `payload` as a nested object. Use the shared config constants.
- **Status mapping.** Populate `job_id`, `attempt_id`, `worker_id`, status, attempts, result, error, and all fields in `JobSpec`. This includes compact JSON text for `JobSpec.payload` and the numeric `timeout_sec`, which the current parser omits. Reject values that exceed the shared byte capacities.
- **Errors and exit codes.** Exit 2 before RPC on invalid arguments. Exit 1 on a server error, transport failure, or malformed/mismatched response. Exit 0 for a successful query of a job in state `FAILED`. Write normal output to stdout and diagnostics to stderr. For an uncertain submission, report that the outcome may be unknown and direct the user to inspect `jobs`. Send a given submission at most once.

### Implementation and acceptance

1. Start a PR branch from `develop` and port the client-owned header, source, tests, and docs from `b26caba`. The current client branch and `develop` have no common ancestor. Use `develop`'s shared models, config, transport, and protocol files. Coordinate with M1 to add `client_support.c` to `CLIENT_SOURCES` in the root Makefile and with M3 to include the real task validator.
2. Reuse the parsed cJSON payload object and attach it to the request with `cJSON_AddItemToObject`. The request owns the object once insertion succeeds. If insertion fails, the caller still owns the payload. Verify ownership on intermediate failures too. Keep the shared/schema validation in the request path.
3. Update fixtures to match the shared schema and task bounds. The current mock accepts prime limit 0. Exercise the lower bound at 2 and require exit 2 with zero RPCs for 0 and 1. Keep the fast parser tests and add or update a mock TCP test that links the production protocol source and task validator.
4. Record the following build and mock results on the proposed branch.

| Case | Expected result |
|---|---|
| Run `make client` and the documented client test command from a fresh checkout | Both work with the shared headers and normal build flags. The client links cJSON and the shared application code without Oracle. |
| Submit each task through shared RPC to a loopback mock | The server sees the expected object and default or explicit values exactly once. The CLI prints the full returned ID and exits 0. |
| Exercise missing, repeated, negative, fractional, or out-of-range options | Exit 2. The mock sees zero requests for each rejected invocation. |
| Query nested status for pending, running, completed, and failed jobs | The API returns the full struct, including payload and timeout. The CLI shows the expected state and exits 0. An unknown ID returns `LQ_ERR_NOT_FOUND` and exits 1. |
| Query populated and empty pages and use explicit pagination | The mock sees the encoded offset and limit. The printed row counts are correct. Wrong-shaped or count-mismatched replies exit 1. |
| Drop the reply after recording a submission, return a server error, or send a reply for a different request | Exit 1 and send no second submission. The dropped-reply case includes the uncertain-outcome message. |

Attach the client test output with the SHA in the PR. Real end-to-end worker, client, and Oracle testing is the Phase 3 integration gate.
