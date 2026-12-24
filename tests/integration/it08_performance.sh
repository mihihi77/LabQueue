#!/usr/bin/env bash
# E01-E06: 12 jobs per trial, 1/2/4 workers, sleep and CPU-bound prime workloads.
# E07 is measured by it04_worker_crash_recovery.sh, not synthesized here.
set -u
RESULTS_DIR_OVERRIDE=${RESULTS_DIR:-}
if [[ -n "$RESULTS_DIR_OVERRIDE" && -e "$RESULTS_DIR_OVERRIDE" && "${LABQUEUE_DRY_RUN:-0}" != 1 ]]; then
    echo "Refusing to overwrite existing benchmark directory: $RESULTS_DIR_OVERRIDE" >&2
    exit 2
fi
source "$(dirname "$0")/lib.sh"
REPEATS=${REPEATS:-3}
JOBS=${JOBS:-12}
PRIME_LIMIT=${PRIME_LIMIT:-2000000}
MAX_TRIAL_SECONDS=${MAX_TRIAL_SECONDS:-600}
CSV="$RESULTS_DIR/benchmark.csv"

if ! [[ "$REPEATS" =~ ^[1-9][0-9]*$ && "$JOBS" =~ ^[1-9][0-9]*$ && "$PRIME_LIMIT" =~ ^[1-9][0-9]*$ ]]; then
    echo "REPEATS, JOBS, and PRIME_LIMIT must be positive integers" >&2
    exit 2
fi
if [[ "$DRY" != 1 ]]; then
    printf '%s\n' 'experiment,workers,workload,run,jobs,completed,failed,incomplete,makespan_s,throughput_jobs_per_s,completion_rate_pct,started_epoch,finished_epoch,prime_limit' >"$CSV"
    {
        echo "tested_sha=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)"
        echo "started_at=$(date --iso-8601=seconds)"
        echo "repeats=$REPEATS"
        echo "jobs_per_trial=$JOBS"
        echo "prime_limit=$PRIME_LIMIT"
        echo "max_trial_seconds=$MAX_TRIAL_SECONDS"
        echo "cpu=$(awk -F: '/model name/ {gsub(/^[ \t]+/, "", $2); print $2; exit}' /proc/cpuinfo 2>/dev/null)"
        echo "logical_cpus=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo unknown)"
        echo "memory_kb=$(awk '/MemTotal/ {print $2}' /proc/meminfo 2>/dev/null)"
        echo "db_connect_string=${DB_CONNECT_STRING:-unset}"
    } >"$RESULTS_DIR/benchmark_environment.txt"
fi

run_experiment() { # experiment workers workload submit args...
    local exp=$1 workers=$2 workload=$3; shift 3
    local worker run id t0 t1 completed failed incomplete terminal elapsed_s
    for run in $(seq 1 "$REPEATS"); do
        start_coordinator || return 1
        for worker in $(seq 1 "$workers"); do start_worker "worker-0$worker" || return 1; done
        ids=()
        t0=$(now)
        for _ in $(seq 1 "$JOBS"); do
            id=$(submit_job "$@") || { log "submission failed in $exp run $run"; stop_all; return 1; }
            [[ -n "$id" ]] || { log "submission returned an empty job ID"; stop_all; return 1; }
            ids+=("$id")
        done

        completed=0; failed=0; incomplete=$JOBS
        if [[ "$DRY" != 1 ]]; then
            local deadline
            deadline=$(awk -v n="$t0" -v d="$MAX_TRIAL_SECONDS" 'BEGIN {printf "%.9f",n+d}')
            while :; do
                completed=0; failed=0; terminal=0
                for id in "${ids[@]}"; do
                    case "$(job_field "$id" Status)" in
                        COMPLETED) completed=$((completed + 1)); terminal=$((terminal + 1));;
                        FAILED) failed=$((failed + 1)); terminal=$((terminal + 1));;
                    esac
                done
                incomplete=$((JOBS - terminal))
                [[ $incomplete -eq 0 ]] && break
                awk -v n="$(now)" -v d="$deadline" 'BEGIN {exit !(n >= d)}' && break
                sleep 0.5
            done
        fi
        t1=$(now)
        elapsed_s=$(elapsed "$t0" "$t1")
        if [[ "$DRY" == 1 ]]; then
            log "[dry-run] $exp run $run: $workers workers, $JOBS x $workload"
        else
            awk -v e="$exp" -v n="$workers" -v w="$workload" -v r="$run" \
                -v j="$JOBS" -v c="$completed" -v f="$failed" -v i="$incomplete" \
                -v a="$t0" -v b="$t1" -v l="$PRIME_LIMIT" \
                'BEGIN { m=b-a; rate=(m>0 ? c/m : 0); pct=(j>0 ? 100*c/j : 0);
                 printf "%s,%d,%s,%d,%d,%d,%d,%d,%.3f,%.6f,%.2f,%.6f,%.6f,%d\n",
                 e,n,w,r,j,c,f,i,m,rate,pct,a,b,l }' >>"$CSV"
            log "$exp run $run: completed=$completed failed=$failed incomplete=$incomplete makespan=${elapsed_s}s"
        fi
        stop_all
        [[ "$DRY" == 1 ]] || sleep 2
        if [[ "$DRY" != 1 && $incomplete -ne 0 ]]; then
            log "$exp run $run did not reach a terminal state; benchmark marked failed"
            return 1
        fi
        if [[ "$DRY" != 1 && $failed -ne 0 ]]; then
            log "$exp run $run contains FAILED jobs; benchmark marked failed"
            return 1
        fi
    done
}

run_experiment E01 1 sleep2 sleep --seconds 2 || exit 1
run_experiment E02 2 sleep2 sleep --seconds 2 || exit 1
run_experiment E03 4 sleep2 sleep --seconds 2 || exit 1
run_experiment E04 1 prime prime_count --limit "$PRIME_LIMIT" || exit 1
run_experiment E05 2 prime prime_count --limit "$PRIME_LIMIT" || exit 1
run_experiment E06 4 prime prime_count --limit "$PRIME_LIMIT" || exit 1

if [[ "$DRY" == 1 ]]; then
    log "DRY RUN: benchmark workload plan only; no measurements produced"
    exit 0
fi
log "raw results: $CSV"
log "summary: python3 tests/integration/summarize_benchmark.py $CSV"
check "benchmark CSV was written" test -s "$CSV"
