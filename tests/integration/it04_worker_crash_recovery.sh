#!/usr/bin/env bash
# TC08, TC09 and benchmark E07: kill the worker that holds a job; the job must be reassigned and finish.
# Records the five timestamps required by the fault-injection plan in results/it04_timeline.csv.
# NOT YET RUN against the real system.
source "$(dirname "$0")/lib.sh"

start_coordinator
start_worker worker-01
start_worker worker-02

id=$(submit_job sleep --seconds 20) || exit 1
victim=""
for _ in $(seq 1 15); do
    [ "$DRY" = 1 ] && { victim=worker-01; break; }
    if [ "$(job_field "$id" Status)" = RUNNING ]; then
        case "$(job_field "$id" Worker)" in
            worker-01) victim=worker-01; break ;;
            worker-02) victim=worker-02; break ;;
        esac
    fi
    sleep 1
done
check "a worker claimed the job" test -n "$victim"
[ -n "$victim" ] || finish

t_kill=$(now)
kill_worker "$victim" KILL

t_detect=""; t_requeue=""; t_reassign=""; t_done=""
result_worker=""
result_attempts=0
if [ "$DRY" != 1 ]; then
    deadline=$(awk -v n="$t_kill" 'BEGIN { printf "%.9f", n + 120 }')
    while awk -v n="$(now)" -v d="$deadline" 'BEGIN { exit !(n < d) }'; do
        [ -z "$t_detect" ] && [ "$(worker_status "$victim")" = OFFLINE ] && t_detect=$(now)
        if snapshot=$(client status "$id"); then
            status=$(sed -n 's/^Status: *//p' <<<"$snapshot")
            attempts=$(sed -n 's/^Attempts: *//p' <<<"$snapshot")
            worker=$(sed -n 's/^Worker: *//p' <<<"$snapshot")
            [ -z "$t_requeue" ] && [ -n "$t_detect" ] && [ "$status" = PENDING ] && t_requeue=$(now)
            [ -z "$t_reassign" ] && [ "$status" = RUNNING ] && [ -n "$worker" ] &&
                [ "$worker" != "$victim" ] && [ "${attempts:-0}" -ge 2 ] && t_reassign=$(now)
            if [ "$status" = COMPLETED ]; then
                result_attempts=${attempts:-0}
                result_worker=$worker
                t_done=$(now)
                break
            fi
        fi
        sleep 0.5
    done
fi
if [ "$DRY" != 1 ]; then
    {
        echo "event,epoch_seconds,seconds_after_kill"
        printf 'worker_killed,%s,0.000\n' "$t_kill"
        for pair in "failure_detected:$t_detect" "job_requeued:$t_requeue" \
                    "job_reassigned:$t_reassign" "job_completed:$t_done"; do
            name=${pair%%:*}; value=${pair#*:}
            if [ -n "$value" ]; then
                printf '%s,%s,%s\n' "$name" "$value" "$(elapsed "$t_kill" "$value")"
            else
                printf '%s,not_observed,not_observed\n' "$name"
            fi
        done
    } >"$RESULTS_DIR/it04_timeline.csv"
fi

check "crashed worker was marked OFFLINE" [ -n "$t_detect" ]
check "failure detected within 15 s of the crash (about 6 to 10 s expected)" \
    awk -v d="$t_detect" -v k="$t_kill" 'BEGIN { exit !(d != "" && d - k <= 15) }'
check "job was assigned again (Attempts >= 2)" [ "$result_attempts" -ge 2 ]
check "job finished COMPLETED after the crash" [ -n "$t_done" ]
check "job was finished by the other worker" bash -c     '[ -n "$1" ] && [ "$1" != "$2" ]' _ "$result_worker" "$victim"
log "timeline written to $RESULTS_DIR/it04_timeline.csv; also keep coordinator.log and the attempt history as evidence"
finish
