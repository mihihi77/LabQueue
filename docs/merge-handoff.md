<!--
Records branch findings and the checks owners need before merging into develop.
-->

# LabQueue merge handoff

Review baseline for 19 December 2026. Rerun these checks against the PR tip and attach the exact SHA, environment, and actual results to the PR.

## Owner checks

### M1 · feature/coordinator

- Publish the transport commit and review the listener, registry, dispatch, and startup wiring. Run `make test` and verify malformed framing, the 64-handler cap, and shutdown draining. Review this increment before the database PR because the database branch already contains the coordinator scaffold.
- Run the real coordinator once M2 and M4 provide their production dependencies. Report that result separately from the mock test.

### M2 · feature/database · 2d3934b

- Reconcile `sql/schema.sql` with §6.1 or review the differences with affected owners. Check byte-length semantics, `payload NOT NULL`, retry and timeout upper bounds, and the attempt budget constraint.
- Run the Phase 2 DB suite on an isolated schema and attach actual results for FIFO and concurrent claims, fencing, retry limits, and persistent queries. The branch records Phase 1 Oracle evidence. The Phase 2 suite's outcomes remain pending in its docs.
- Implement the declared `db_recover_expired` and `db_recover_on_startup` functions when integrating M4. Keep the agreed database and scheduler signatures and all Oracle writes within M2's layer.

### M3 · feature/worker · a31241e

- Publish the worker and task sources and remove the tracked `.idea/` files from the PR. The current branch contributes headers, docs, and the IPC PoC. The PoC previously returned `5050` and child exit status `0`.
- Build without Oracle. Verify the task bounds, `ASSIGN_JOB` and `NO_JOB` handling, idle and busy heartbeats, and child cleanup on timeout or ambiguous replies. Attach the worker and executor test output.

### M4 · feature/recovery · 9fb9605

- Align the draft headers with §4.3. Compiling them with the other modules failed on `WorkerRegistry`, `Database`, and `Scheduler`. The coordinator calls `monitor_start(Db *, Monitor **)`, `monitor_stop(Monitor *)`, and `recovery_on_startup(Db *, RecoveryStats *)`. Periodic recovery uses `recovery_scan(Db *, RecoveryStats *)`.
- Run the standalone header check and lifecycle tests. Verify startup ordering, stale-session rejection, and expiration transactions with M2. Keep persisted state changes in M2's functions.

### M5 · feature/client · 50b3814

- Port the owned work onto a branch based on `develop`. Git refused the current branch because the histories are unrelated. Keep declarations and `ClientConfig` in a self-contained `client.h` and the implementation in `src/client/main.c`. The current header includes itself.
- Validate nested `GET_STATUS`, including payload and timeout, and verify pagination, exit codes, and uncertain submission outcomes. Build without Oracle. Add TC19–TC25 to the plan and publish the executable integration runner.

## Integration gate

The temporary coordinator, database, and worker merge produced no Git conflicts and compiled eleven headers. The current recovery headers failed that check when included. The current client branch could not merge directly. This workstation lacks ODPI-C headers for the live build.

Use PRs targeting `develop` with a teammate review. Review shared API, schema, and wire changes with the affected owners. On the candidate checkout, run `make check-headers` and `make test`. Once the actual modules and Oracle schema are ready, record the full build, [MVP smoke test](runbook.md), and Phase 4 fault tests against the integration SHA.
