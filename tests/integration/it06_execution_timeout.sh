#!/usr/bin/env bash
# TC11: a job that exceeds --timeout is terminated and reported as failed; no child process is left.
# NOT YET RUN against the real system.
source "$(dirname "$0")/lib.sh"

start_coordinator
start_worker worker-01

t0=$(now)
id=$(submit_job sleep --seconds 20 --timeout 5 --retries 0) || exit 1
wait_for_status "$id" FAILED 40
took=$(elapsed "$t0" "$(now)")
save_result it06.txt "timeout_job_seconds=$took"

check "job ended FAILED" [ "$(job_field "$id" Status)" = FAILED ]
check "failure came after about the 5 s limit, well before 20 s" awk -v t="$took" 'BEGIN { exit !(t >= 4 && t < 15) }'
check "error message mentions the timeout" contains_ci "$(job_field "$id" Error)" timeout
if [ "$DRY" != 1 ]; then children=$(pgrep -P "${WORKER_PIDS[worker-01]}" | wc -l); else children=0; fi
check "worker has no leftover child process" [ "$children" -eq 0 ]
finish
