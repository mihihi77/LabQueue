#!/usr/bin/env bash
# Combined M5 evidence: zero-worker queueing, completion, concurrent execution,
# idle and busy heartbeats, and querying a completed result after coordinator restart.
source "$(dirname "$0")/lib.sh"

heartbeat_acks() {
    if [ "$DRY" = 1 ]; then echo 0; return; fi
    awk -v worker_id="$1" '
        /event=HEARTBEAT outcome=ACK/ && index($0, " worker=" worker_id " ") { count++ }
        END { print count + 0 }
    ' "$RESULTS_DIR/coordinator.log"
}

check_heartbeats() {
    local state=$1 first_count second_count
    first_count=$(heartbeat_acks worker-01)
    second_count=$(heartbeat_acks worker-02)
    [ "$DRY" = 1 ] || sleep 5
    check "worker-01 heartbeat acknowledged while $state" \
        test "$(heartbeat_acks worker-01)" -gt "$first_count"
    check "worker-02 heartbeat acknowledged while $state" \
        test "$(heartbeat_acks worker-02)" -gt "$second_count"
}

start_coordinator
queued_id=$(submit_job prime_count --limit 10)
check "submission succeeds while zero workers are registered" test -n "$queued_id"
check "job remains PENDING with zero workers" [ "$(job_field "$queued_id" Status)" = PENDING ]
check "zero-worker job has not been attempted" [ "$(job_field "$queued_id" Attempts)" = 0 ]

start_worker worker-01
wait_for_status "$queued_id" COMPLETED 45
check "queued job completes after a worker registers" [ "$(job_field "$queued_id" Status)" = COMPLETED ]
check "prime_count result is {\"count\":4}" [ "$(job_field "$queued_id" Result)" = '{"count":4}' ]

start_worker worker-02
check_heartbeats idle

first=$(submit_job sleep --seconds 20)
second=$(submit_job sleep --seconds 20)
check "both concurrent jobs were accepted" bash -c '[ -n "$1" ] && [ -n "$2" ]' _ "$first" "$second"
both_observed=0
if [ "$DRY" != 1 ]; then
    for _ in $(seq 1 20); do
        running=0
        [ "$(job_field "$first" Status)" = RUNNING ] && running=$((running + 1))
        [ "$(job_field "$second" Status)" = RUNNING ] && running=$((running + 1))
        [ "$running" -eq 2 ] && { both_observed=1; break; }
        sleep 0.5
    done
fi
check "two jobs were observed RUNNING concurrently" [ "$both_observed" -eq 1 ]
check_heartbeats busy
check "both jobs remained RUNNING through busy heartbeat checks" bash -c \
    '[ "$1" = RUNNING ] && [ "$2" = RUNNING ]' _ \
    "$(job_field "$first" Status)" "$(job_field "$second" Status)"
wait_for_status "$first" COMPLETED 45
wait_for_status "$second" COMPLETED 45
check "both concurrent jobs completed" bash -c \
    '[ "$1" = COMPLETED ] && [ "$2" = COMPLETED ]' _ \
    "$(job_field "$first" Status)" "$(job_field "$second" Status)"

# Stop workers before restarting the coordinator; keep the completed database rows.
kill_worker worker-01 TERM
kill_worker worker-02 TERM
stop_coordinator KILL
start_coordinator
check "job is still COMPLETED after restart" \
    test "$(job_field "$queued_id" Status)" = COMPLETED
check "prime_count result survives restart" \
    test "$(job_field "$queued_id" Result)" = '{"count":4}'
finish
