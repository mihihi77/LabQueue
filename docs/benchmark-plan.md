# Benchmark plan

Goal: measure how throughput and completion time change with the number of workers,
and how quickly the system recovers from a worker crash.

## Experiments

Run the same workload with one, two and four workers.

| Experiment | Workers | Number of jobs | Workload |
|---|---|---|---|
| E01 | 1 | 12 | Sleep 2 seconds |
| E02 | 2 | 12 | Sleep 2 seconds |
| E03 | 4 | 12 | Sleep 2 seconds |
| E04 | 1 | 12 | Prime counting |
| E05 | 2 | 12 | Prime counting |
| E06 | 4 | 12 | Prime counting |
| E07 | 2 | 1 | Sleep task with worker crash |

## Workloads

- **Sleep (E01 to E03):** `./bin/client submit sleep --seconds 2`, 12 independent jobs.
  Shows concurrent execution of waiting tasks.
- **Prime counting (E04 to E06):** `./bin/client submit prime_count --limit <L>`,
  12 jobs, the same `L` in all three experiments. Shows CPU-bound parallelism.
  Calibrate `L` first: choose a value where one job takes about 2 s on one worker
  (so it is comparable with the sleep workload), by running single jobs and reading
  the time. Record `L`.
- **E07:** `./bin/client submit sleep --seconds 20`, kill the worker that claimed it
  (see the fault-injection test in the test plan).

Do not use the sleep speedup alone as evidence of improved computational performance:
sleeping jobs need no CPU, so only the prime-counting result shows CPU parallelism.

## Performance metrics

| Metric | Formula / definition |
|---|---|
| Makespan | Time from first job submission to final job completion |
| Throughput | Completed jobs / total execution time |
| Speedup | Single-worker execution time / multi-worker execution time |
| Parallel efficiency | Speedup / number of workers |
| Failure detection latency | Failure detection time - crash time |
| Reassignment latency | New assignment time - crash time |
| Completion rate | Completed jobs / submitted jobs x 100% |

## Theoretical baseline (sleep, 12 jobs x 2 s, ignoring overhead)

| Workers | Theoretical makespan | Throughput |
|---|---|---|
| 1 | 24 s | 0.5 jobs/s |
| 2 | 12 s | 1.0 jobs/s |
| 4 | 6 s | 2.0 jobs/s |

This is a baseline only. Real measurements include scheduling, polling (1 s job poll),
networking and database overhead, so makespans will be longer.

## Results tables (empty)

Sleep workload (E01 to E03):

| Workers | Makespan (s) | Throughput (jobs/s) | Speedup | Efficiency |
|---|---|---|---|---|
| 1 | TBD | TBD | 1.00 | 100% |
| 2 | TBD | TBD | TBD | TBD |
| 4 | TBD | TBD | TBD | TBD |

Prime-counting workload (E04 to E06), limit `L` = TBD:

| Workers | Makespan (s) | Throughput (jobs/s) | Speedup | Efficiency |
|---|---|---|---|---|
| 1 | TBD | TBD | 1.00 | 100% |
| 2 | TBD | TBD | TBD | TBD |
| 4 | TBD | TBD | TBD | TBD |

Raw runs (repeat each experiment at least three times if time permits; report the
median and the range):

| Experiment | Run | Makespan (s) | Completed / submitted |
|---|---|---|---|
| E01 | 1 | TBD | TBD |
| E01 | 2 | TBD | TBD |
| E01 | 3 | TBD | TBD |
| (repeat for E02 to E06) | | | |

Crash experiment (E07):

| Run | Crash time | Detection latency (s) | Reassignment latency (s) | Completed? |
|---|---|---|---|---|
| 1 | TBD | TBD | TBD | TBD |

## Procedure

1. Start the coordinator, then exactly N workers; wait until `./bin/client workers` shows all N as IDLE.
2. Submit the 12 jobs back to back from one script; record the start time just before the first submit.
3. Poll `./bin/client jobs` every 0.5 s until no job is PENDING or RUNNING; record the end time.
4. Check that all 12 jobs are COMPLETED (completion rate 100%), then compute the metrics.
5. Reset between runs (clean job table or note the first job ID) and wait for workers to be IDLE.

Measurement limits: the end time has about 0.5 s resolution (polling), and client
commands add process start-up time. If M2 adds submission and completion timestamps
to the database, use those instead.

## Record during experiments

| Item | Value |
|---|---|
| Hardware / VM model | |
| CPU model and number of cores | |
| Memory | |
| Worker placement (same host or separate hosts) | |
| Coordinator and database placement | |
| Database configuration (version, location, pool size) | |
| Config values (heartbeat, timeout, poll interval) | 3 s, 9 s, 1 s unless changed |
| Prime limit `L` | |
| Date and git commit | |

With fewer CPU cores than workers, E05 and E06 cannot reach linear speedup; record
the core count so the result can be interpreted correctly.
