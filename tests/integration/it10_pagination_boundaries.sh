#!/usr/bin/env bash
# TC23: production-RPC pagination boundaries for jobs and workers.
# Requires the dedicated Oracle schema. Jobs are left PENDING; no worker is needed
# until the worker-page checks below.
source "$(dirname "$0")/lib.sh"

shown_count() {
    local noun=$1 output=$2
    if [ "$noun" = workers ]; then
        printf '%s\n' "$output" | awk '
            /^Online on this page: / { online=$5 }
            /^Offline on this page: / { offline=$5 }
            END { if (online != "" && offline != "") print online + offline }
        '
    else
        printf '%s\n' "$output" | sed -n 's/^Showing \([0-9][0-9]*\) .*/\1/p' | tail -n 1
    fi
}

# Count the existing rows so this test remains valid when earlier integration
# tests have populated the same disposable schema. Jobs are ordered by creation
# time; the unique z-prefixed worker IDs are ordered after ordinary worker IDs.
count_rows() {
    local kind=$1 offset=0 count total=0 page
    while :; do
        page=$(client "$kind" --offset "$offset" --limit 20) || return 1
        if contains_ci "$page" "No $kind found"; then
            break
        fi
        count=$(shown_count "$kind" "$page")
        [[ "$count" =~ ^[0-9]+$ ]] || return 1
        total=$((total + count))
        [ "$count" -lt 20 ] && break
        offset=$((offset + count))
    done
    printf '%s\n' "$total"
}
expect_exit_2() {
    local rc
    "$@" >/dev/null 2>&1
    rc=$?
    [ "$rc" -eq 2 ]
}

fail_setup() {
    check "$1" false
    finish
}

start_coordinator
if [ "$DRY" = 1 ]; then
    check "jobs populated and empty page boundaries" true
    check "jobs invalid page bounds rejected before RPC" true
    check "workers populated and empty page boundaries" true
    check "workers invalid page bounds rejected before RPC" true
    finish
fi

baseline_jobs=$(count_rows jobs) || fail_setup "counted existing jobs"
for _ in $(seq 1 25); do
    id=$(submit_job prime_count --limit 10) || fail_setup "submitted pagination fixture jobs"
    [ -n "$id" ] || fail_setup "received pagination fixture job IDs"
done

page=$(client jobs --offset "$baseline_jobs" --limit 1)
check "jobs first test page returns exactly one row" [ "$(shown_count jobs "$page")" = 1 ]
page=$(client jobs --offset "$((baseline_jobs + 24))" --limit 1)
check "jobs final test page returns exactly one row" [ "$(shown_count jobs "$page")" = 1 ]
page=$(client jobs --offset "$((baseline_jobs + 25))" --limit 1)
check "jobs page beyond test rows is empty" contains_ci "$page" "No jobs found"
page=$(client jobs --offset "$baseline_jobs" --limit 20)
check "jobs maximum page returns twenty test rows" [ "$(shown_count jobs "$page")" = 20 ]
page=$(client jobs --offset 1000000 --limit 1)
check "jobs maximum valid offset returns an empty page" contains_ci "$page" "No jobs found"
check "jobs limit zero is rejected with exit 2" expect_exit_2 client jobs --limit 0
check "jobs limit above maximum is rejected with exit 2" expect_exit_2 client jobs --limit 21
check "jobs offset above maximum is rejected with exit 2" expect_exit_2 client jobs --offset 1000001

baseline_workers=$(count_rows workers) || fail_setup "counted existing workers"
worker_a="zzzzzzzz-it10-${BASHPID}-01"
worker_b="zzzzzzzz-it10-${BASHPID}-02"
start_worker "$worker_a"
start_worker "$worker_b"
page=$(client workers --offset "$baseline_workers" --limit 1)
check "workers first test page returns exactly one row" [ "$(shown_count workers "$page")" = 1 ]
page=$(client workers --offset "$((baseline_workers + 2))" --limit 1)
check "workers page beyond test rows is empty" contains_ci "$page" "No workers found"
page=$(client workers --offset "$baseline_workers" --limit 20)
check "workers page returns both test workers" [ "$(shown_count workers "$page")" = 2 ]
check "workers limit zero is rejected with exit 2" expect_exit_2 client workers --limit 0
check "workers limit above maximum is rejected with exit 2" expect_exit_2 client workers --limit 21
check "workers offset above maximum is rejected with exit 2" expect_exit_2 client workers --offset 1000001
finish
