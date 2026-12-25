#!/usr/bin/env bash
# TC13, TC16: persisted jobs survive a coordinator restart.
# NOT YET RUN against the real system.
source "$(dirname "$0")/lib.sh"

start_coordinator
start_worker worker-01

done_id=$(submit_job prime_count --limit 1000) || exit 1
wait_for_status "$done_id" COMPLETED 30
before=$(job_field "$done_id" Result)

running_id=$(submit_job sleep --seconds 20) || exit 1
sleep 5
stop_coordinator KILL
start_coordinator

check "completed job keeps its result after the restart" [ "$(job_field "$done_id" Result)" = "$before" ]
check "completed result is {\"count\":168}" [ "$before" = '{"count":168}' ]
check "unfinished job still exists after the restart" [ -n "$(job_field "$running_id" Status)" ]

POLL_TIMEOUT_SEC=120
if wait_for_status "$running_id" COMPLETED; then final=COMPLETED; else final=$(job_field "$running_id" Status); fi
check "unfinished job reached a final state (COMPLETED expected, FAILED if retries ran out)" is_final_state "$final"
log "final state of the interrupted job: $final"
finish
