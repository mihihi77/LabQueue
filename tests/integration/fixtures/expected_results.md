# Expected results (prepared in Phase 2, NOT YET RUN)

| Script | Expected final state |
|---|---|
| it01_submit_and_complete | Job PENDING with Worker `-` before a worker exists; after a worker starts it ends COMPLETED, Attempts 1, Result `{"count":N}` with N from `prime_counts.txt` |
| it02_concurrent_workers | 6 x `sleep 5` on 3 workers: at least 2 jobs RUNNING at the same time (3 expected), all COMPLETED, total time well under the 30 s a single worker needs |
| it03_atomic_assignment | 20 rounds with 2 polling workers: every job ends COMPLETED with Attempts exactly 1 |
| it04_worker_crash_recovery | After `kill -9` of the busy worker: it becomes OFFLINE (about 6 to 10 s), the job is reassigned to the other worker, Attempts 2, job ends COMPLETED |
| it05_retry_limit | `fail --retries 2` ends FAILED with Attempts 3 and an error message; `--retries 0` ends FAILED with Attempts 1 |
| it06_execution_timeout | `sleep 20 --timeout 5 --retries 0` ends FAILED after about 5 s (not 20 s) and the worker has no leftover child process |
| it07_coordinator_restart | Unfinished job survives the restart and reaches COMPLETED or FAILED; a COMPLETED job keeps its result after a restart |
| it08_performance | CSV of makespan per experiment E01 to E06 (3 runs each) and E07 crash timings; theoretical sleep makespans 24 s, 12 s, 6 s for 1, 2, 4 workers |

Timing bounds derived from config.h: worker timeout 9 s, monitor interval 1 s, job poll 1 s,
heartbeat 3 s, so crash detection is expected within about 6 to 10 s of the kill and
reassignment within about 11 s.
