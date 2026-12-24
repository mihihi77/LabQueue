"""Fake coordinator for client tests (newline-delimited JSON over TCP).

Usage: mock_coordinator.py <port> <request_log>

Reply layout assumed by the client (to be confirmed with M1):
  SUBMIT_JOB   -> ACK {job_id}
  GET_STATUS   -> ACK {job: {...}}
  LIST_JOBS    -> ACK {jobs: [...], count}   (offset/limit honoured)
  LIST_WORKERS -> ACK {workers: [...], count}
  failure      -> ERROR {code, message}

Test hooks:
  GET_STATUS ffffffff... wrong request_id | eeeeeeee... not JSON | dddddddd... no reply
             cccccccc... job without status | 99999999... unexpected reply type
             bbbbbbbb... job whose worker_id contains an ESC byte
  SUBMIT_JOB timeout_sec 77 -> no reply | timeout_sec 78 -> ERROR code -3
"""
import json
import socketserver
import sys
import threading


def pad(prefix):
    return prefix + "0" * 24


JOB_A, JOB_B, JOB_C, JOB_D = pad("8a21f0c3"), pad("94e12ab0"), pad("72bcf1a0"), pad("681f00d1")
def make_job(job_id, job_type, status, worker_id, attempts, max_retries, payload,
             result="", error="", attempt_id=""):
    return {
        "job_id": job_id,
        "attempt_id": attempt_id,
        "worker_id": worker_id,
        "job_type": job_type,
        "payload": payload,
        "max_retries": max_retries,
        "timeout_sec": 30,
        "status": status,
        "attempts": attempts,
        "result": result,
        "error": error,
    }


ATTEMPT_A = pad("a1")
ATTEMPT_B = pad("b2")
ATTEMPT_D = pad("d4")
JOBS = [
    make_job(JOB_A, "prime_count", "COMPLETED", "worker-01", 1, 3,
             {"limit": 1000000}, "{\"count\":78498}", attempt_id=ATTEMPT_A),
    make_job(JOB_B, "sleep", "RUNNING", "worker-01", 1, 3,
             {"seconds": 20}, attempt_id=ATTEMPT_B),
    make_job(JOB_C, "fail", "PENDING", "", 2, 3, {}),
    make_job(JOB_D, "prime_count", "FAILED", "worker-02", 4, 3,
             {"limit": 100}, error="simulated failure", attempt_id=ATTEMPT_D),
]
WORKERS = [
    {"worker_id": "worker-01", "hostname": "lab-pc-01", "status": "BUSY", "current_job_id": JOB_B,
     "last_heartbeat": 1797000000},
    {"worker_id": "worker-02", "hostname": "lab-pc-02", "status": "IDLE", "current_job_id": "",
     "last_heartbeat": 1797000001},
    {"worker_id": "worker-03", "hostname": "lab-pc-03", "status": "OFFLINE", "current_job_id": "",
     "last_heartbeat": 1796999900},
]
LOCK = threading.Lock()
SUBMITTED = [0]


class Handler(socketserver.StreamRequestHandler):
    def send_obj(self, obj):
        self.wfile.write((json.dumps(obj, separators=(",", ":")) + "\n").encode())

    def handle(self):
        line = self.rfile.readline(70000)
        with LOCK, open(LOG, "a") as log:
            log.write(line.decode(errors="replace"))
        try:
            msg = json.loads(line)
            kind, rid = msg["type"], msg["request_id"]
            assert isinstance(kind, str) and isinstance(rid, str)
        except (ValueError, KeyError, TypeError, AssertionError):
            self.send_obj({"type": "ERROR", "request_id": "", "code": -1, "message": "malformed request"})
            return

        def ack(**fields):
            self.send_obj({"type": "ACK", "request_id": rid, **fields})

        def error(code, text):
            self.send_obj({"type": "ERROR", "request_id": rid, "code": code, "message": text})

        if kind == "SUBMIT_JOB":
            timeout = msg.get("timeout_sec")
            if timeout == 77:
                return
            if timeout == 78:
                error(-3, "database unavailable")
                return
            if msg.get("job_type") not in ("prime_count", "sleep", "fail") or not isinstance(msg.get("payload"), dict):
                error(-1, "invalid job")
                return
            with LOCK:
                SUBMITTED[0] += 1
                job_id = "%08x" % (0xA1000000 + SUBMITTED[0]) + "0" * 24
                JOBS.append(make_job(job_id, msg["job_type"], "PENDING", "", 0,
                                     msg.get("max_retries", 3), msg["payload"],
                                     attempt_id=""))
            ack(job_id=job_id)
        elif kind == "GET_STATUS":
            job_id = msg.get("job_id", "")
            match = [j for j in JOBS if j["job_id"] == job_id]
            if match:
                ack(job=match[0])
            elif job_id.startswith("ffffffff"):
                self.send_obj({"type": "ACK", "request_id": "req-wrong", "job": JOBS[0]})
            elif job_id.startswith("eeeeeeee"):
                self.wfile.write(b"this is not json\n")
            elif job_id.startswith("dddddddd"):
                return
            elif job_id.startswith("cccccccc"):
                ack(job={"job_id": job_id, "job_type": "sleep"})
            elif job_id.startswith("99999999"):
                self.send_obj({"type": "ASSIGN_JOB", "request_id": rid})
            elif job_id.startswith("bbbbbbbb"):
                ack(job={**JOBS[3], "job_id": job_id, "error": "worker-\x1b[31m01"})
            else:
                error(-4, "no such job")
        elif kind == "LIST_JOBS":
            offset, limit = msg.get("offset", 0), msg.get("limit", 20)
            page = JOBS[offset:offset + limit]
            ack(jobs=page, count=len(page))
        elif kind == "LIST_WORKERS":
            offset, limit = msg.get("offset", 0), msg.get("limit", 20)
            page = WORKERS[offset:offset + limit]
            ack(workers=page, count=len(page))
        else:
            error(-1, "unknown request type")


if __name__ == "__main__":
    LOG = sys.argv[2]
    socketserver.ThreadingTCPServer.allow_reuse_address = True
    with socketserver.ThreadingTCPServer(("127.0.0.1", int(sys.argv[1])), Handler) as server:
        server.serve_forever()
