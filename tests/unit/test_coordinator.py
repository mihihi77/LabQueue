"""
Exercises the coordinator executable over TCP with scripted test dependencies.
"""

from contextlib import ExitStack
import json
import os
import socket
import subprocess
import sys
import tempfile
import time


JOB = "a" * 32
ATTEMPT = "b" * 32
SESSION = "c" * 32
MAX_BODY = 65536
MAX_CONNECTIONS = 64


def frame(message_type, request_id, **fields):
    envelope = {"type": message_type, "request_id": request_id, **fields}
    return json.dumps(envelope, separators=(",", ":")).encode() + b"\n"


def connect(port):
    return socket.create_connection(("127.0.0.1", port), timeout=3)


def reply_from(peer):
    with peer.makefile("rb") as stream:
        line = stream.readline(MAX_BODY + 2)
    assert line.endswith(b"\n") and len(line) <= MAX_BODY + 1, line[:160]
    return json.loads(line)


def rpc(port, message_type, request_id, **fields):
    with connect(port) as peer:
        peer.sendall(frame(message_type, request_id, **fields))
        reply = reply_from(peer)
    assert reply["request_id"] == request_id, reply
    return reply


def expect(port, response_type, message_type, request_id, **fields):
    reply = rpc(port, message_type, request_id, **fields)
    assert reply["type"] == response_type, reply
    return reply


def wait_ready(proc, port):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise AssertionError("mock coordinator exited before listening")
        try:
            with connect(port):
                return
        except ConnectionRefusedError:
            time.sleep(0.02)
    raise AssertionError("mock coordinator did not listen")


def test_routes(port):
    worker = {"worker_id": "worker-1", "session_id": SESSION}
    spec = {"job_type": "fail", "payload": {}, "max_retries": 2, "timeout_sec": 30}
    assert expect(port, "ACK", "REGISTER", "register", worker_id="worker-1", hostname="lab-1")[
        "session_id"
    ] == SESSION
    assert expect(port, "ERROR", "REGISTER", "duplicate", worker_id="duplicate", hostname="lab-1")[
        "code"
    ] == -8
    assert expect(port, "ACK", "SUBMIT_JOB", "submit", **spec)["job_id"] == JOB
    assert expect(port, "ERROR", "SUBMIT_JOB", "invalid-task", **{**spec, "job_type": "unknown"})[
        "code"
    ] == -1
    assert expect(port, "ERROR", "SUBMIT_JOB", "db-error", **{**spec, "timeout_sec": 123})[
        "code"
    ] == -3
    assignment = expect(port, "ASSIGN_JOB", "REQUEST_JOB", "claim", **worker)
    assert assignment["job_id"] == JOB and assignment["attempt_id"] == ATTEMPT
    expect(port, "NO_JOB", "REQUEST_JOB", "empty", worker_id="empty", session_id=SESSION)
    expect(port, "ACK", "HEARTBEAT", "heartbeat", **worker)
    assert expect(port, "ERROR", "HEARTBEAT", "stale", worker_id="worker-1", session_id="old")[
        "code"
    ] == -5
    expect(
        port, "ACK", "JOB_COMPLETE", "complete", **worker, job_id=JOB, attempt_id=ATTEMPT,
        result='{"count":4}',
    )
    expect(
        port, "ACK", "JOB_FAILED", "failure", **worker, job_id=JOB, attempt_id=ATTEMPT,
        error="scripted failure",
    )
    for message_type, body in (
        ("JOB_COMPLETE", {"result": '{"count":4}'}),
        ("JOB_FAILED", {"error": "scripted failure"}),
    ):
        stale = expect(port, "ERROR", message_type, "stale-report", **worker,
                       job_id=JOB, attempt_id="superseded", **body)
        assert stale["code"] == -5, stale
        db_error = expect(port, "ERROR", message_type, "report-db-error",
                          worker_id="db-error", session_id=SESSION,
                          job_id=JOB, attempt_id=ATTEMPT, **body)
        assert db_error["code"] == -3, db_error
    job = expect(port, "ACK", "GET_STATUS", "query", job_id=JOB)["job"]
    assert job["status"] == "PENDING" and job["payload"] == {}
    assert expect(port, "ERROR", "GET_STATUS", "missing", job_id="missing")["code"] == -4
    jobs = expect(port, "ACK", "LIST_JOBS", "jobs", offset=0, limit=20)
    assert 0 < jobs["count"] == len(jobs["jobs"]) < 20
    assert all("result" in job and "job_id" in job for job in jobs["jobs"])
    assert expect(port, "ACK", "LIST_JOBS", "next", offset=20, limit=20)["jobs"] == []
    workers = expect(port, "ACK", "LIST_WORKERS", "workers", offset=0, limit=1)
    assert workers["count"] == 1 and "session_id" not in workers["workers"][0]


def test_bad_frames(port):
    cases = (
        (b"{broken}\n", None),
        (b" " * (MAX_BODY + 1) + b"\n", None),
        (b"{}\n{}\n", None),
        (b'{"type":"REGISTER","request_id":"a","request_id":"b"}\n', None),
        (frame("REGISTER", "wrong-field", worker_id=42, hostname="lab-1"), "wrong-field"),
        (frame("ACK", "reply-as-request"), "reply-as-request"),
    )
    for wire, request_id in cases:
        with connect(port) as peer:
            peer.sendall(wire)
            reply = reply_from(peer)
        assert reply["type"] == "ERROR" and reply["code"] == -1
        assert reply["request_id"] == request_id

    request = frame("HEARTBEAT", "fragmented", worker_id="worker-1", session_id=SESSION)
    with connect(port) as peer:
        peer.sendall(request[:7])
        time.sleep(0.025)
        peer.sendall(request[7:])
        assert reply_from(peer)["request_id"] == "fragmented"
    with connect(port) as peer:
        peer.sendall(b"{")
    expect(port, "ACK", "HEARTBEAT", "after-disconnect", worker_id="worker-1", session_id=SESSION)


def test_cap(port):
    with ExitStack() as sockets:
        holders = [sockets.enter_context(connect(port)) for _ in range(MAX_CONNECTIONS)]
        for holder in holders:
            holder.sendall(b"{")
        queued = sockets.enter_context(connect(port))
        queued.sendall(frame("HEARTBEAT", "queued", worker_id="worker-1", session_id=SESSION))
        queued.settimeout(0.15)
        try:
            received = queued.recv(1, socket.MSG_PEEK)
        except TimeoutError:
            pass
        else:
            raise AssertionError(f"connection beyond the handler cap replied early: {received!r}")
        holders[0].close()
        queued.settimeout(3)
        assert reply_from(queued)["request_id"] == "queued"


def test_draining(proc, port):
    request = frame("HEARTBEAT", "draining", worker_id="worker-1", session_id=SESSION)
    with connect(port) as held:
        held.sendall(request[:10])
        expect(port, "ACK", "HEARTBEAT", "accepted", worker_id="worker-1", session_id=SESSION)
        proc.terminate()
        deadline = time.monotonic() + 1
        while time.monotonic() < deadline:
            try:
                with connect(port):
                    pass
            except ConnectionRefusedError:
                break
            time.sleep(0.01)
        else:
            raise AssertionError("coordinator still accepts connections while draining")
        held.sendall(request[10:])
        assert reply_from(held)["request_id"] == "draining"
    assert proc.wait(timeout=4) == 0


def main(executable):
    env = {**os.environ, "DB_USER": "test", "DB_PASSWORD": "placeholder", "DB_CONNECT_STRING": "mock"}
    for port in ("0", "-1", "65536", "12tail"):
        assert subprocess.run([executable, "--port", port], env=env, capture_output=True).returncode == 2
    assert subprocess.run([executable, "--help"], env=env, capture_output=True).returncode == 0
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]
    for connect_string, diagnostic in (
        ("mock-recovery-error", b"startup recovery failed (status -3)"),
        ("mock-monitor-error", b"starting the monitor failed (status -7)"),
    ):
        result = subprocess.run(
            [executable, "--port", str(port)],
            env={**env, "DB_CONNECT_STRING": connect_string},
            capture_output=True,
            timeout=5,
        )
        assert result.returncode == 1 and diagnostic in result.stderr, result
    result = subprocess.run(
        [executable, "--port", str(port)],
        env={**env, "DB_CONNECT_STRING": "mock-recovery-signal"},
        capture_output=True,
        timeout=5,
    )
    assert result.returncode == 0 and b"mock: database closed" in result.stderr, result
    env["DB_CONNECT_STRING"] = "mock-shutdown-signal"
    with tempfile.TemporaryFile(mode="w+b") as logs:
        with subprocess.Popen([executable, "--port", str(port)], env=env, stderr=logs) as proc:
            try:
                wait_ready(proc, port)
                test_routes(port)
                test_bad_frames(port)
                test_cap(port)
                test_draining(proc, port)
            except BaseException:
                logs.seek(0)
                sys.stderr.write(logs.read().decode(errors="replace"))
                raise
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=4)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(timeout=2)
        logs.seek(0)
        output = logs.read().decode()
        assert "event=JOB_COMPLETE" in output and SESSION not in output
        assert "mock: database closed" in output
    print("Coordinator mock tests passed.")


if __name__ == "__main__":
    main(sys.argv[1])
