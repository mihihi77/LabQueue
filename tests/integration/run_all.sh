#!/usr/bin/env bash
# Runs the integration scripts in order. NOT YET RUN against the real system.
# Needs ./bin/coordinator, ./bin/worker and ./bin/client and a reachable Oracle database.
# LABQUEUE_DRY_RUN=1 prints the planned steps only (no result).
cd "$(dirname "$0")" || exit 1
export RESULTS_DIR=${RESULTS_DIR:-$PWD/results/$(date +%Y%m%d-%H%M%S)}
failed=0
for script in it01_submit_and_complete it02_concurrent_workers it03_atomic_assignment \
              it04_worker_crash_recovery it05_retry_limit it06_execution_timeout \
              it07_coordinator_restart it09_mvp_smoke; do
    echo "=== $script ==="
    bash "./$script.sh" || failed=$((failed + 1))
done
echo "performance benchmark is separate: bash ./it08_performance.sh"
[ "$failed" -eq 0 ]
