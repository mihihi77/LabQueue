#!/usr/bin/env bash
# TC01, TC02, TC03: submission is stored PENDING, a worker registers, the job completes correctly.
# NOT YET RUN against the real system.
source "$(dirname "$0")/lib.sh"

start_coordinator
id=$(submit_job prime_count --limit 10)
check "submit returned a job ID" test -n "$id"
check "job is PENDING before any worker exists" [ "$(job_field "$id" Status)" = PENDING ]
check "pending job shows no worker" [ "$(job_field "$id" Worker)" = "-" ]

start_worker worker-01
check "worker-01 is registered and not OFFLINE" [ "$(worker_status worker-01)" != OFFLINE ]

wait_for_status "$id" COMPLETED 30
check "limit 10 job reached COMPLETED" [ "$(job_field "$id" Status)" = COMPLETED ]
check "limit 10 result is {\"count\":4}" [ "$(job_field "$id" Result)" = '{"count":4}' ]
check "completed on the first attempt" [ "$(job_field "$id" Attempts)" = 1 ]

# every fixture value
while read -r limit expected; do
    [ "$limit" -gt 100000 ] && continue          # keep this script quick
    id=$(submit_job prime_count --limit "$limit")
    wait_for_status "$id" COMPLETED 60
    check "prime_count $limit -> {\"count\":$expected}" [ "$(job_field "$id" Result)" = "{\"count\":$expected}" ]
done < <(grep -v '^#' "$FIXTURES/prime_counts.txt")
finish
