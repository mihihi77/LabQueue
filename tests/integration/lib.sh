#!/usr/bin/env bash
# Shared helpers for the integration scripts.
#
# STATUS: prepared in Phase 2 and NOT YET RUN against the real coordinator/worker.
# LABQUEUE_DRY_RUN=1 only prints the planned steps; it checks the script flow and
# proves nothing about the system. Never report a test as passed from a dry run.
#
# Environment: BIN_DIR (default ./bin), LABQUEUE_HOST, LABQUEUE_PORT, RESULTS_DIR,
# COORDINATOR_ARGS, WORKER_ARGS, POLL_TIMEOUT_SEC, STARTUP_TIMEOUT_SEC.
set -u

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BIN_DIR=${BIN_DIR:-$ROOT/bin}
HOST=${LABQUEUE_HOST:-127.0.0.1}
PORT=${LABQUEUE_PORT:-8080}
DRY=${LABQUEUE_DRY_RUN:-0}
COORDINATOR_ARGS=${COORDINATOR_ARGS:---port $PORT}
WORKER_ARGS=${WORKER_ARGS:-}
RESULTS_DIR=${RESULTS_DIR:-$ROOT/tests/integration/results/$(date +%Y%m%d-%H%M%S)-$$}
FIXTURES=$ROOT/tests/integration/fixtures
SCRIPT_NAME=$(basename "${0:-script}" .sh)

CHECKS=0
FAILURES=0
COORD_PID=""
declare -A WORKER_PIDS=()

[ "$DRY" = 1 ] || mkdir -p "$RESULTS_DIR"   # a dry run must leave no result files behind

log() {
    if [ "$DRY" = 1 ]; then printf '%s [%s] %s\n' "$(date +%H:%M:%S)" "$SCRIPT_NAME" "$*"
    else printf '%s [%s] %s\n' "$(date +%H:%M:%S)" "$SCRIPT_NAME" "$*" | tee -a "$RESULTS_DIR/run.log"; fi
}
# save_result <file> <text...>: writes evidence only on real runs
save_result() { local f=$1; shift; [ "$DRY" = 1 ] || printf '%s\n' "$*" >>"$RESULTS_DIR/$f"; }
now() { date +%s.%N; }
elapsed() { awk -v a="$1" -v b="$2" 'BEGIN { printf "%.2f", b - a }'; }

client() { "$BIN_DIR/client" --host "$HOST" --port "$PORT" "$@"; }

# ---------------------------------------------------------------- processes
start_coordinator() {
    log "start coordinator: $BIN_DIR/coordinator $COORDINATOR_ARGS"
    [ "$DRY" = 1 ] && return 0
    # shellcheck disable=SC2086
    "$BIN_DIR/coordinator" $COORDINATOR_ARGS >>"$RESULTS_DIR/coordinator.log" 2>&1 &
    COORD_PID=$!
    local deadline=$((SECONDS + ${STARTUP_TIMEOUT_SEC:-30}))
    while kill -0 "$COORD_PID" 2>/dev/null; do
        if client workers --limit 1 >/dev/null 2>&1 && kill -0 "$COORD_PID" 2>/dev/null; then
            return 0
        fi
        [ "$SECONDS" -lt "$deadline" ] || break
        sleep 0.25
    done
    log "coordinator never answered the readiness check; see coordinator.log"
    exit 1
}

stop_coordinator() {
    log "stop coordinator (kill -${1:-TERM})"
    [ "$DRY" = 1 ] && return 0
    [ -n "$COORD_PID" ] && kill "-${1:-TERM}" "$COORD_PID" 2>/dev/null
    wait "$COORD_PID" 2>/dev/null
    COORD_PID=""
}

start_worker() {
    log "start worker $1: $BIN_DIR/worker --id $1 $WORKER_ARGS"
    [ "$DRY" = 1 ] && return 0
    # shellcheck disable=SC2086
    "$BIN_DIR/worker" --id "$1" $WORKER_ARGS >>"$RESULTS_DIR/worker-$1.log" 2>&1 &
    WORKER_PIDS[$1]=$!
    sleep 1
    kill -0 "${WORKER_PIDS[$1]}" 2>/dev/null || { log "worker $1 did not stay up; see worker-$1.log"; exit 1; }
}

kill_worker() { # id [signal]
    log "kill worker $1 (signal ${2:-KILL})"
    [ "$DRY" = 1 ] && return 0
    kill "-${2:-KILL}" "${WORKER_PIDS[$1]}" 2>/dev/null
    wait "${WORKER_PIDS[$1]}" 2>/dev/null
}

stop_all() {
    for id in "${!WORKER_PIDS[@]}"; do kill "${WORKER_PIDS[$id]}" 2>/dev/null; done
    [ -n "$COORD_PID" ] && kill "$COORD_PID" 2>/dev/null
    wait 2>/dev/null
    WORKER_PIDS=()
    COORD_PID=""
}
trap stop_all EXIT

# --------------------------------------------------------------- client use
# submit_job <client submit args...>  -> prints the job ID
submit_job() {
    if [ "$DRY" = 1 ]; then log "[dry-run] client submit $*" >&2; echo "DRYRUNJOBID"; return 0; fi
    local out id
    if ! out=$(client submit "$@"); then
        log "submission failed; see the client error above" >&2
        return 1
    fi
    id=$(printf '%s\n' "$out" | awk '/^Job ID:/ {print $3}')
    if [ -z "$id" ]; then
        log "submission succeeded without a job ID" >&2
        return 1
    fi
    printf '%s\n' "$id"
}

# job_field <job_id> <label>   e.g. job_field "$id" Status
job_field() {
    [ "$DRY" = 1 ] && { echo "DRY"; return 0; }
    local out
    out=$(client status "$1") || return
    printf '%s\n' "$out" | sed -n "s/^$2: *//p"
}

# wait_for_status <job_id> <status> [timeout_sec]  -> 0 when reached, 1 on timeout or a different final state
wait_for_status() {
    local id=$1 want=$2 timeout=${3:-${POLL_TIMEOUT_SEC:-60}} start current
    [ "$DRY" = 1 ] && { log "[dry-run] wait up to ${timeout}s for $id to be $want"; return 0; }
    start=$(now)
    while :; do
        current=$(job_field "$id" Status)
        [ "$current" = "$want" ] && return 0
        case "$current" in COMPLETED|FAILED) return 1 ;; esac
        awk -v a="$start" -v b="$(now)" -v t="$timeout" 'BEGIN { exit !(b - a > t) }' && return 1
        sleep 1
    done
}

# worker_status <worker_id>  -> IDLE | BUSY | OFFLINE
worker_status() {
    [ "$DRY" = 1 ] && { echo "DRY"; return 0; }
    client workers --limit 20 | awk -v id="$1" '$1 == id { print $3 }'
}

# --------------------------------------------------------------- assertions
contains_ci() { case "${1,,}" in *"${2,,}"*) return 0 ;; *) return 1 ;; esac; }
is_final_state() { [ "$1" = COMPLETED ] || [ "$1" = FAILED ]; }

check() { # <description> <command...>
    local description=$1
    shift
    CHECKS=$((CHECKS + 1))
    if [ "$DRY" = 1 ]; then log "[dry-run] would check: $description"; return 0; fi
    if "$@"; then log "PASS: $description"; else log "FAIL: $description"; FAILURES=$((FAILURES + 1)); fi
}

finish() {
    if [ "$DRY" = 1 ]; then
        log "DRY RUN finished: $CHECKS checks listed, NOTHING EXECUTED, no result"
        exit 0
    fi
    if [ "$FAILURES" -eq 0 ]; then log "RESULT: all $CHECKS checks passed"; exit 0; fi
    log "RESULT: $FAILURES of $CHECKS checks FAILED (evidence in $RESULTS_DIR)"
    exit 1
}
