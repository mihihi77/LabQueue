#!/usr/bin/env bash
# TC05: two workers polling for one pending job; exactly one may claim it.
# Evidence: Attempts is 1 for every job; also compare with the coordinator log and the JOB_ATTEMPTS table.
# NOT YET RUN against the real system.
source "$(dirname "$0")/lib.sh"
ROUNDS=${ROUNDS:-20}

start_coordinator
start_worker worker-01
start_worker worker-02

bad=0
for round in $(seq 1 "$ROUNDS"); do
    id=$(submit_job sleep --seconds 2) || exit 1
    wait_for_status "$id" COMPLETED 30 || bad=$((bad + 1))
    attempts=$(job_field "$id" Attempts)
    save_result it03.txt "round=$round job=$id attempts=$attempts"
    [ "$attempts" = 1 ] || bad=$((bad + 1))
done
check "all $ROUNDS jobs completed with exactly one attempt (no double claim)" [ "$bad" -eq 0 ]
finish
