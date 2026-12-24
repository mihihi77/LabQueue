#!/usr/bin/env bash
# Phase 4 integration suite: TC01-TC18 automation, Phase 3 MVP smoke, and TC23 pagination boundaries.
# Requires built coordinator/worker/client and a dedicated, disposable Oracle schema.
set -u
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$SCRIPT_DIR/../.." && pwd)
cd "$SCRIPT_DIR" || exit 1

DRY=${LABQUEUE_DRY_RUN:-0}
STAMP=$(date +%Y%m%d-%H%M%S)
RESULTS_DIR=${RESULTS_DIR:-"$SCRIPT_DIR/results/$STAMP"}
export RESULTS_DIR
SCRIPTS=(it01_submit_and_complete it02_concurrent_workers it03_atomic_assignment
         it04_worker_crash_recovery it05_retry_limit it06_execution_timeout
         it07_coordinator_restart it09_mvp_smoke it10_pagination_boundaries)

if [[ "$DRY" != 1 ]]; then
    mkdir -p "$RESULTS_DIR"
    SHA=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)
    {
        echo "tested_sha=$SHA"
        echo "started_at=$(date --iso-8601=seconds)"
        echo "command=make test-integration"
        echo "host=$(hostname)"
        echo "kernel=$(uname -sr)"
        echo "os=$(. /etc/os-release 2>/dev/null; echo "${PRETTY_NAME:-unknown}")"
        echo "cpu=$(awk -F: '/model name/ {gsub(/^[ \t]+/, "", $2); print $2; exit}' /proc/cpuinfo 2>/dev/null)"
        echo "logical_cpus=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo unknown)"
        echo "memory_kb=$(awk '/MemTotal/ {print $2}' /proc/meminfo 2>/dev/null)"
        echo "db_connect_string=${DB_CONNECT_STRING:-unset}"
        echo "labqueue_host=${LABQUEUE_HOST:-127.0.0.1}"
        echo "labqueue_port=${LABQUEUE_PORT:-8080}"
    } >"$RESULTS_DIR/environment.txt"
    printf 'test_id,command,exit_code,status,log\n' >"$RESULTS_DIR/test_results.csv"
fi

failed=0
for name in "${SCRIPTS[@]}"; do
    script="./$name.sh"
    echo "=== $name ==="
    if [[ "$DRY" == 1 ]]; then
        bash "$script" || failed=$((failed + 1))
        continue
    fi
    log_file="$RESULTS_DIR/$name.log"
    bash "$script" > >(tee "$log_file") 2>&1
    rc=$?
    if [[ $rc -eq 0 ]]; then status=PASS; else status=FAIL; failed=$((failed + 1)); fi
    printf '%s,"%s",%d,%s,"%s"\n' "$name" "bash $script" "$rc" "$status" "$log_file" >>"$RESULTS_DIR/test_results.csv"
done

if [[ "$DRY" == 1 ]]; then
    echo "DRY RUN: script flow only; no test result or evidence was produced."
    exit "$failed"
fi

{
    echo "finished_at=$(date --iso-8601=seconds)"
    echo "failed_scripts=$failed"
    echo "result_csv=$RESULTS_DIR/test_results.csv"
} >>"$RESULTS_DIR/environment.txt"
echo "Integration evidence: $RESULTS_DIR"
echo "Performance benchmark is separate: bash ./it08_performance.sh"
[[ $failed -eq 0 ]]
