# Benchmark plan and evidence

## Required experiments

Run E01–E06 on the same commit, host/VM, Oracle schema configuration, and workload
settings. Use exactly 12 jobs per trial and repeat each experiment three times unless
the team records a different trial count.

| Experiment | Workers | Jobs | Workload |
|---|---:|---:|---|
| E01 | 1 | 12 | Sleep 2 seconds |
| E02 | 2 | 12 | Sleep 2 seconds |
| E03 | 4 | 12 | Sleep 2 seconds |
| E04 | 1 | 12 | Prime counting, calibrated limit L |
| E05 | 2 | 12 | Prime counting, same limit L |
| E06 | 4 | 12 | Prime counting, same limit L |
| E07 | 2 | 1 | Sleep task with worker crash; measured by `it04_worker_crash_recovery.sh` |

## Workloads and calibration

- E01–E03: submit 12 independent `sleep --seconds 2` jobs.
- E04–E06: submit 12 `prime_count --limit L` jobs. Calibrate L on one worker so a
  single job takes approximately two seconds. Use the identical L for E04, E05,
  and E06. Record L in the environment file and raw CSV.
- E07: submit `sleep --seconds 20`, kill the worker that owns the running attempt,
  and measure failure detection and reassignment from the actual run. Do not copy
  expected timing estimates into the results.

Do not interpret sleep speedup as CPU speedup: sleep jobs mostly wait. Prime-counting
results are the CPU-bound comparison.

## Metrics

| Metric | Calculation |
|---|---|
| Makespan | Last terminal job observation minus time immediately before first submission |
| Throughput | Completed jobs / makespan |
| Completion rate | Completed jobs / submitted jobs × 100% |
| Speedup | Median one-worker makespan / median N-worker makespan |
| Parallel efficiency | Speedup / N |
| Failure detection latency | Time worker is observed OFFLINE − worker kill time |
| Reassignment latency | Time job is observed RUNNING on a different worker − worker kill time |

`it08_performance.sh` records every raw trial in `benchmark.csv`, including failed and
incomplete counts, completion rate, epoch timestamps, prime limit, and makespan.
The summary script reports medians and ranges and excludes failed/incomplete trials
from speedup calculations; those trials remain visible in the raw CSV and summary.

## Run procedure

1. Start from a clean checkout/build of the tested SHA. Export credentials for a
   dedicated, disposable Oracle schema; never use production credentials.
2. Ensure the schema is initialized and coordinator/worker/client binaries are built.
3. Calibrate `PRIME_LIMIT` and record hardware, CPU core count, memory, OS, worker
   placement, DB version/location/pool settings, and relevant config values.
4. Run E01–E06 using the same environment and SHA:
   `RESULTS_DIR=tests/integration/results/bench-<unique-run> PRIME_LIMIT=<L> REPEATS=3 bash tests/integration/it08_performance.sh`
5. Run E07 separately through `it04_worker_crash_recovery.sh` as part of
   `make test-integration`; retain `it04_timeline.csv`, coordinator log, worker logs,
   and JOB_ATTEMPTS evidence. If the job reassigns too quickly to observe PENDING,
   record `not_observed`; do not invent a requeue timestamp.
6. Summarize:
   `python3 tests/integration/summarize_benchmark.py <results-dir>/benchmark.csv`
7. Preserve every trial CSV and original log. Never overwrite an earlier results
   directory; use a fresh unique directory for each run.

## Results

No benchmark measurements are included in this plan. Populate the report only from
the generated CSVs and actual E07 timeline. If a trial fails or does not finish,
retain it and report it; do not silently discard it.

## Environment record

`it08_performance.sh` automatically records the tested SHA, timestamp, repeat count,
job count, prime limit, CPU model/count, memory, and DB connect-string identifier
(not credentials). Add manually: VM/hardware model, OS image, Oracle version and
placement, worker placement, DB pool configuration, and any non-default heartbeat,
worker-timeout, monitor, or job-poll settings.
