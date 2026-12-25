#!/usr/bin/env bash
# TC10: a failing job stops after 1 + retries attempts.
# NOT YET RUN against the real system.
source "$(dirname "$0")/lib.sh"

start_coordinator
start_worker worker-01

id=$(submit_job fail --retries 2) || exit 1
wait_for_status "$id" FAILED 90
check "job ended FAILED" [ "$(job_field "$id" Status)" = FAILED ]
check "exactly three attempts (1 + 2 retries)" [ "$(job_field "$id" Attempts)" = 3 ]
check "latest error message is shown" [ -n "$(job_field "$id" Error)" ]

id0=$(submit_job fail --retries 0) || exit 1
wait_for_status "$id0" FAILED 60
check "--retries 0 gives a single attempt" [ "$(job_field "$id0" Attempts)" = 1 ]
finish
