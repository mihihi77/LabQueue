#!/bin/sh
# End-to-end tests of ./bin/client against tests/mock_coordinator.py.
# Usage: sh tests/test_client.sh <client-binary>
CLIENT=${1:-bin/client-test}
DIR=$(cd "$(dirname "$0")" && pwd)
TMP=$(mktemp -d)
OUT=$TMP/out
ERR=$TMP/err
ALL=$TMP/all
PASS=0
FAIL=0
ESC=$(printf '\033')

free_port() { python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()'; }
PORT_A=$(free_port); PORT_B=$(free_port)
python3 "$DIR/mock_coordinator.py" "$PORT_A" "$TMP/log_a" & PID_A=$!
python3 "$DIR/mock_coordinator.py" "$PORT_B" "$TMP/log_b" & PID_B=$!
trap 'kill $PID_A $PID_B 2>/dev/null; rm -rf "$TMP"' EXIT
sleep 1
touch "$TMP/log_a" "$TMP/log_b"

ok()  { PASS=$((PASS + 1)); echo "ok   - $1"; }
bad() { FAIL=$((FAIL + 1)); echo "FAIL - $1"
        [ -s "$OUT" ] && sed 's/^/       out: /' "$OUT"; [ -s "$ERR" ] && sed 's/^/       err: /' "$ERR"; }

# run <port> <name> <exit> <pattern|-> args...   (--port injected; pattern searched in stdout+stderr)
run() {
    port=$1; name=$2; want=$3; pattern=$4; shift 4
    "$CLIENT" --port "$port" "$@" >"$OUT" 2>"$ERR"; got=$?
    cat "$OUT" "$ERR" >"$ALL"
    if [ "$got" -ne "$want" ]; then bad "$name (exit $got, wanted $want)"; return 1; fi
    if [ "$pattern" != "-" ] && ! grep -qF -- "$pattern" "$ALL"; then bad "$name (missing '$pattern')"; return 1; fi
    ok "$name"
}
# raw: no --port injection
raw() {
    name=$1; want=$2; pattern=$3; shift 3
    "$CLIENT" "$@" >"$OUT" 2>"$ERR"; got=$?
    cat "$OUT" "$ERR" >"$ALL"
    if [ "$got" -ne "$want" ]; then bad "$name (exit $got, wanted $want)"; return 1; fi
    if [ "$pattern" != "-" ] && ! grep -qF -- "$pattern" "$ALL"; then bad "$name (missing '$pattern')"; return 1; fi
    ok "$name"
}
same_out() { # name expected-file
    if diff -u "$2" "$OUT" >"$TMP/diff"; then ok "$1"; else bad "$1 (output differs)"; sed 's/^/       /' "$TMP/diff"; fi
}
in_log() { grep -qF -- "$2" "$1"; }
sent() { wc -l <"$1" | tr -d ' '; }
A=$PORT_A; B=$PORT_B
LOG_A=$TMP/log_a; LOG_B=$TMP/log_b

echo "== submit (server B) =="
cat >"$TMP/exp_submit" <<'X'
Job submitted successfully.

Job ID:       a1000001000000000000000000000000
Job type:     prime_count
Status:       PENDING
X
run $B "submit prime_count --limit 1000000" 0 - submit prime_count --limit 1000000 && same_out "submit output matches the Phase 2 example" "$TMP/exp_submit"
for frag in '"type":"SUBMIT_JOB"' '"request_id":"req-' '"job_type":"prime_count"' '"payload":{"limit":1000000}' '"max_retries":3' '"timeout_sec":30'; do
    in_log "$LOG_B" "$frag" && ok "request contains $frag" || bad "request missing $frag"
done
run $B "submit sleep --seconds 20" 0 "Job type:     sleep" submit sleep --seconds 20
in_log "$LOG_B" '"payload":{"seconds":20}' && ok "sleep payload sent" || bad "sleep payload"
run $B "submit fail --retries 2" 0 "Job type:     fail" submit fail --retries 2
in_log "$LOG_B" '"max_retries":2' && ok "--retries sent as max_retries" || bad "--retries not sent"
in_log "$LOG_B" '"payload":{}' && ok "fail payload is empty object" || bad "fail payload"
run $B "submit with --timeout 5" 0 - submit prime_count --limit 10 --timeout 5
in_log "$LOG_B" '"timeout_sec":5' && ok "--timeout sent as timeout_sec" || bad "--timeout not sent"
run $B "prime limit 0 rejected locally" 2 "job parameters rejected by validation" submit prime_count --limit 0
run $B "prime limit 1 rejected locally" 2 "job parameters rejected by validation" submit prime_count --limit 1
run $B "options accepted in any order" 0 - submit sleep --timeout 9 --seconds 1 --retries 0

echo "== submit validation: nothing may reach the network =="
before=$(sent "$LOG_B")
run $B "unsupported job type" 2 "unsupported job type" submit rm_rf
run $B "missing job type" 2 "requires a job type" submit
run $B "prime_count without --limit" 2 "missing required argument --limit" submit prime_count
run $B "sleep without --seconds" 2 "missing required argument --seconds" submit sleep
run $B "negative prime limit" 2 "must not be negative" submit prime_count --limit -5
run $B "non-numeric limit" 2 "expects a whole number" submit prime_count --limit abc
run $B "fractional limit" 2 "expects a whole number" submit prime_count --limit 1.5
run $B "huge limit" 2 "too large" submit prime_count --limit 999999999999999999999999
run $B "sleep seconds out of range" 2 "rejected by validation" submit sleep --seconds 99999
run $B "negative sleep seconds" 2 "must not be negative" submit sleep --seconds -1
run $B "--limit not valid for sleep" 2 "not valid for sleep" submit sleep --limit 5
run $B "--seconds not valid for prime_count" 2 "not valid for prime_count" submit prime_count --seconds 5
run $B "fail takes no --limit" 2 "takes no" submit fail --limit 5
run $B "duplicate option" 2 "more than once" submit prime_count --limit 5 --limit 6
run $B "option missing value" 2 "requires a value" submit prime_count --limit
run $B "unknown option" 2 "unknown option" submit prime_count --limit 5 --bogus 1
run $B "extra positional argument" 2 "unexpected argument" submit prime_count extra --limit 5
run $B "timeout 0" 2 "at least 1" submit fail --timeout 0
run $B "non-numeric retries" 2 "expects a whole number" submit fail --retries many
after=$(sent "$LOG_B")
[ "$before" -eq "$after" ] && ok "invalid input never reached the coordinator" || bad "invalid input was transmitted"

echo "== submit failures =="
before=$(sent "$LOG_B")
run $B "coordinator ERROR shows code and message" 1 "code -3): database unavailable" submit fail --timeout 78
run $B "no reply to submit -> exit 1, outcome unknown" 1 "submission outcome might be unknown" submit fail --timeout 77
after=$(sent "$LOG_B")
[ $((after - before)) -eq 2 ] && ok "no automatic retry of submissions (one request each)" || bad "submission was retried ($((after - before)) requests for 2 commands)"

echo "== status (server A) =="
cat >"$TMP/exp_status" <<'X'
JOB DETAILS
----------------------------------------
Job ID:       8a21f0c3000000000000000000000000
Job type:     prime_count
Status:       COMPLETED
Worker:       worker-01
Attempts:     1
Max retries:  3
Result:       {"count":78498}
----------------------------------------
X
run $A "status of completed job" 0 - status 8a21f0c3000000000000000000000000 && same_out "status output matches contract" "$TMP/exp_status"
run $A "running job shows its worker" 0 "Worker:       worker-01" status 94e12ab0000000000000000000000000
run $A "pending job shows no worker" 0 "Worker:       -" status 72bcf1a0000000000000000000000000
! grep -q "Result:" "$OUT" && ok "pending job shows no result" || bad "pending job shows a result"
run $A "failed job shows latest error" 0 "Error:        simulated failure" status 681f00d1000000000000000000000000
run $A "unknown job id" 1 "job not found" status 00000000000000000000000000000000
run $A "status without id" 2 "requires a job ID" status
run $A "status with two ids" 2 "unexpected argument" status 8a21f0c3 8a21f0c3
run $A "malformed job id rejected locally" 2 "not a valid job ID" status 'abc;rm -rf /'
run $A "overlong job id rejected locally" 2 "not a valid job ID" status 8a21f0c30000000000000000000000000000000000
run $A "mismatched request_id" 1 "network error" status ffffffff000000000000000000000000
run $A "reply that is not JSON" 1 "network error" status eeeeeeee000000000000000000000000
run $A "connection closed without reply" 1 "network error" status dddddddd000000000000000000000000
run $A "job reply missing status field" 1 "network error" status cccccccc000000000000000000000000
run $A "unexpected reply type" 1 "network error" status 99999999000000000000000000000000
run $A "terminal escape in server text" 0 "Error:        worker-?[31m01" status bbbbbbbb000000000000000000000000
! grep -q "$ESC" "$OUT" && ok "no raw ESC byte reaches the terminal" || bad "ESC byte printed"

echo "== jobs and workers (server A) =="
cat >"$TMP/exp_jobs" <<'X'
JOB ID       TYPE          STATUS       ATTEMPTS
------------------------------------------------
8a21f0c3...  prime_count   COMPLETED    1
94e12ab0...  sleep         RUNNING      1
72bcf1a0...  fail          PENDING      2
681f00d1...  prime_count   FAILED       4
------------------------------------------------
Showing 4 jobs.
X
run $A "jobs" 0 - jobs && same_out "jobs output matches the Phase 2 example" "$TMP/exp_jobs"
in_log "$LOG_A" '"type":"LIST_JOBS"' && in_log "$LOG_A" '"offset":0' && in_log "$LOG_A" '"limit":20' \
    && ok "jobs defaults: offset 0, limit 20" || bad "jobs default paging"
run $A "jobs --limit 2 shows a continuation hint" 0 "Use --offset 2." jobs --limit 2
run $A "jobs --offset 2 --limit 2" 0 "Showing 2 jobs." jobs --offset 2 --limit 2
run $A "jobs offset beyond the end" 0 "No jobs found." jobs --offset 100
run $A "jobs --limit 0 rejected" 2 "between 1 and 20" jobs --limit 0
run $A "jobs --limit 21 rejected" 2 "between 1 and 20" jobs --limit 21
run $A "jobs --offset -1 rejected" 2 "must not be negative" jobs --offset -1
run $A "jobs rejects unknown argument" 2 "unexpected argument" jobs everything
cat >"$TMP/exp_workers" <<'X'
WORKER ID    HOSTNAME     STATUS    CURRENT JOB
------------------------------------------------
worker-01    lab-pc-01    BUSY      94e12ab0...
worker-02    lab-pc-02    IDLE      -
worker-03    lab-pc-03    OFFLINE   -
------------------------------------------------
Online on this page: 2
Offline on this page: 1
X
run $A "workers" 0 - workers && same_out "workers output matches the Phase 2 example" "$TMP/exp_workers"
run $A "workers --offset 1 --limit 1" 0 "Online on this page: 1" workers --offset 1 --limit 1
in_log "$LOG_A" '"type":"LIST_WORKERS"' && ok "LIST_WORKERS request sent" || bad "LIST_WORKERS"

echo "== paging against 25+ jobs (server B) =="
i=0; while [ $i -lt 21 ]; do "$CLIENT" --port "$B" submit fail >/dev/null 2>&1; i=$((i + 1)); done
total=$(grep -c '"type":"SUBMIT_JOB"' "$LOG_B")
total=$((total - 2))   # the two requests that got no ACK (timeout 77, 78) did not create jobs
run $B "first page has 20 rows and a hint" 0 "Use --offset 20." jobs
grep -q "Showing 20 jobs." "$OUT" && ok "first page shows 20 jobs" || bad "first page size"
run $B "second page has the rest" 0 "Showing $((total + 4 - 20)) job" jobs --offset 20

echo "== global options and errors =="
raw "no command" 2 "missing command"
raw "unknown command" 2 "unknown command" frobnicate
raw "--help exits 0" 0 "Usage:" --help
raw "help command exits 0" 0 "Usage:" help
raw "port 0 rejected" 2 "invalid port" --port 0 jobs
raw "port 70000 rejected" 2 "invalid port" --port 70000 jobs
raw "port abc rejected" 2 "invalid port" --port abc jobs
raw "port -1 rejected" 2 "invalid port" --port -1 jobs
raw "--port without value" 2 "requires a value" --port
raw "invalid host rejected" 2 "invalid host" --host 'a b' jobs
raw "unknown global option" 2 "unknown option" --verbose jobs
raw "coordinator unavailable" 1 "cannot reach coordinator" --port 1 jobs
raw "coordinator unavailable (workers)" 1 "network error" --port 1 workers
raw "coordinator unavailable (status)" 1 "network error" --port 1 status 8a21f0c3
raw "coordinator unavailable (submit)" 1 "network error" --port 1 submit fail
raw "unreachable submit warns the outcome may be unknown" 1 "might be unknown" --port 1 submit fail

echo "---- $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
