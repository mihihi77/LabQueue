# Worker Execution Engine

## Overview
The worker runs as an independent Linux process and communicates exclusively with the coordinator over TCP. It does not connect directly to Oracle Database. Each worker executes one job at a time, while concurrent execution across the cluster comes from multiple independent worker processes.

## Verify the worker locally

Use a current `develop`-based checkout with a C17 compiler, GNU Make, pkg-config,
and cJSON development headers. On Ubuntu the build packages are
`build-essential pkg-config libcjson-dev`.

```sh
make worker
make test-worker
```

`make worker` builds `bin/worker`. `make test-worker` runs the real executor and
task code through fork and pipe. It checks prime counting, sleep, a task failure,
and timeout with child reaping. Both targets run without Oracle or a coordinator.

For a separate end-to-end check once the coordinator and CLI builds are ready,
use the dedicated schema described in the [runbook](runbook.md), then run
`bash tests/integration/it01_submit_and_complete.sh` and
`bash tests/integration/it02_concurrent_workers.sh` from the repository root.
The first script checks completion and the saved result. The second checks
concurrent execution. Heartbeat and result-reporting acceptance is specified
in the [M3 handoff](mvp-owner-handoffs.md#m3--linh-tran-gia--worker-and-tasks).

## Worker lifecycle contract
1. Connect to the coordinator at `host:port`.
2. Send a `REGISTER` request with `worker_id` and `hostname`.
3. Store the returned `session_id` in `WorkerSession`.
4. Periodically request jobs using `REQUEST_JOB` with `worker_id` and `session_id`.
5. When `ASSIGN_JOB` is received:
   - Launch a separate child process via `executor_start`.
   - Monitor child execution non-blockingly via `executor_poll` and `waitpid(pid, &status, WNOHANG)`.
   - Continue sending heartbeats via `heartbeat_send` every `HEARTBEAT_INTERVAL_SEC` (3 seconds).
   - Enforce execution timeout (`timeout_sec`) using `CLOCK_MONOTONIC`, calling `executor_cancel` and `executor_destroy` if exceeded or cancelled.
6. Report completion (`JOB_COMPLETE`) or failure (`JOB_FAILED`) to the coordinator.
7. Request the next job and repeat until shutdown.

If `heartbeat_send` or a coordinator response returns `LQ_ERR_STALE`, the worker must stop its current execution, clean up the child process, and never reuse the invalidated session ID.

## Child Process Execution and IPC
- Parent process: creates a pipe via `pipe()`, forks a child via `fork()`, closes the unused write end, reads child output non-blockingly, polls with `waitpid(..., WNOHANG)`, tracks timeouts with `CLOCK_MONOTONIC`, and reaps exited children to prevent zombies.
- Child process: closes the unused read end, runs the allowlisted task, writes the serialized result to the pipe, closes the write end, and exits with an appropriate status code.
