#!/usr/bin/env bash
# TC04: three workers execute six 5-second jobs concurrently.
# NOT YET RUN against the real system.
source "$(dirname "$0")/lib.sh"

start_coordinator
for w in worker-01 worker-02 worker-03; do start_worker "$w"; done

ids=()
t0=$(now)
for _ in 1 2 3 4 5 6; do
    id=$(submit_job sleep --seconds 5) || exit 1
    ids+=("$id")
done

max_running=0
all_done=0
while [ "$DRY" != 1 ]; do
    running=0; done_count=0
    for id in "${ids[@]}"; do
        case "$(job_field "$id" Status)" in RUNNING) running=$((running + 1)) ;; COMPLETED) done_count=$((done_count + 1)) ;; esac
    done
    [ "$running" -gt "$max_running" ] && max_running=$running
    [ "$done_count" -eq 6 ] && { all_done=1; break; }
    awk -v a="$t0" -v b="$(now)" 'BEGIN { exit !(b - a > 90) }' && break
    sleep 1
done
total=$(elapsed "$t0" "$(now)")
save_result it02.txt "max_concurrent_running=$max_running total_seconds=$total"

check "all six jobs completed" [ "$all_done" = 1 ]
check "at least two jobs ran at the same time (3 expected)" [ "$max_running" -ge 2 ]
check "total time under 25 s (a single worker needs 30 s)" awk -v t="$total" 'BEGIN { exit !(t < 25) }'
finish
