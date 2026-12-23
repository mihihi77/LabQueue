#!/usr/bin/env bash
# Benchmark E01-E06 (1, 2 and 4 workers; 12 sleep jobs and 12 prime-counting jobs). E07 is it04.
# Writes results/benchmark.csv. Calibrate PRIME_LIMIT first so one job takes about 2 s on one worker.
# Record hardware, CPU cores, worker placement and database configuration with the results.
# NOT YET RUN against the real system.
source "$(dirname "$0")/lib.sh"
REPEATS=${REPEATS:-3}
JOBS=${JOBS:-12}
PRIME_LIMIT=${PRIME_LIMIT:-2000000}
CSV=$RESULTS_DIR/benchmark.csv
[ "$DRY" = 1 ] || echo "experiment,workers,workload,run,jobs,completed,makespan_s,throughput_jobs_per_s" >"$CSV"

run_experiment() { # <experiment> <workers> <workload> <submit args...>
    local exp=$1 workers=$2 workload=$3; shift 3
    local w run ids id t0 t1 completed
    for run in $(seq 1 "$REPEATS"); do
        start_coordinator
        for w in $(seq 1 "$workers"); do start_worker "worker-0$w"; done
        ids=()
        t0=$(now)
        for _ in $(seq 1 "$JOBS"); do ids+=("$(submit_job "$@")"); done
        completed=0
        if [ "$DRY" != 1 ]; then
            while :; do
                completed=0
                for id in "${ids[@]}"; do [ "$(job_field "$id" Status)" = COMPLETED ] && completed=$((completed + 1)); done
                [ "$completed" -eq "$JOBS" ] && break
                awk -v a="$t0" -v b="$(now)" 'BEGIN { exit !(b - a > 600) }' && break
                sleep 0.5
            done
        fi
        t1=$(now)
        if [ "$DRY" = 1 ]; then log "[dry-run] $exp run $run: $workers workers, $JOBS x $workload"; else
            awk -v e="$exp" -v n="$workers" -v w="$workload" -v r="$run" -v j="$JOBS" -v c="$completed" -v a="$t0" -v b="$t1" \
                'BEGIN { m = b - a; printf "%s,%d,%s,%d,%d,%d,%.2f,%.3f\n", e, n, w, r, j, c, m, (m > 0 ? c / m : 0) }' >>"$CSV"
        fi
        stop_all
        sleep 2
    done
}

run_experiment E01 1 sleep2 sleep --seconds 2
run_experiment E02 2 sleep2 sleep --seconds 2
run_experiment E03 4 sleep2 sleep --seconds 2
run_experiment E04 1 prime prime_count --limit "$PRIME_LIMIT"
run_experiment E05 2 prime prime_count --limit "$PRIME_LIMIT"
run_experiment E06 4 prime prime_count --limit "$PRIME_LIMIT"

log "raw results: $CSV (summarize with: python3 tests/integration/summarize_benchmark.py $CSV)"
check "benchmark CSV was written" test -s "$CSV"
finish
