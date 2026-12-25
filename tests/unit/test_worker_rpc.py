"""Run the production worker against a loopback coordinator with lost replies."""

import json
import socket
import subprocess
import sys
from contextlib import closing

SESSION = "1" * 32
JOB = "a" * 32
ATTEMPT = "b" * 32


def exchange(listener, expected, reply_type=None, **fields):
    peer, _ = listener.accept()
    with peer, peer.makefile("rb") as stream:
        peer.settimeout(3)
        request = json.loads(stream.readline())
        assert request["type"] == expected, request["type"]
        if reply_type:
            reply = dict(type=reply_type, request_id=request["request_id"], **fields)
            peer.sendall(json.dumps(reply).encode() + b"\n")


def check(executable, fault):
    with closing(socket.socket()) as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(8)
        port = str(listener.getsockname()[1])
        worker = subprocess.Popen([executable, "--port", port, "--id", "rpc-test-worker"])
        try:
            exchange(listener, "REGISTER", "ACK", session_id=SESSION)
            exchange(listener, "HEARTBEAT", "ACK")
            assignment = dict(job_id=JOB, attempt_id=ATTEMPT, attempts=1, max_retries=0,
                              timeout_sec=15, job_type="prime_count", payload={"limit":10})
            if fault == "REQUEST_JOB":
                exchange(listener, "REQUEST_JOB")
            elif fault == "HEARTBEAT":
                assignment.update(job_type="sleep", payload={"seconds":8})
                exchange(listener, "REQUEST_JOB", "ASSIGN_JOB", **assignment)
                exchange(listener, "HEARTBEAT")
            else:
                exchange(listener, "REQUEST_JOB", "ASSIGN_JOB", **assignment)
                exchange(listener, "JOB_COMPLETE")
            # The only allowed next RPC is a registration without the old session.
            exchange(listener, "REGISTER", "ERROR", code=-8, message="old session still active")
        finally:
            worker.terminate()
            try:
                assert worker.wait(timeout=4) == 0
            except subprocess.TimeoutExpired:
                worker.kill()
                worker.wait()
                raise


if __name__ == "__main__":
    for message in ("REQUEST_JOB", "HEARTBEAT", "JOB_COMPLETE"):
        check(sys.argv[1], message)
        print(f"PASS dropped {message} response retires the old session")
