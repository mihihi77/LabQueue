<!--
Explains Member 1 checks, Oracle setup, and verification of the integrated MVP.
-->

# LabQueue build and test runbook

## 1. Test and publish the coordinator increment

Run commands from the repository root. The shell examples use Bash. Install a C17 compiler, GNU Make, pkg-config, the cJSON development library, and Python 3 for tests. On Ubuntu the packages are `build-essential`, `pkg-config`, `libcjson-dev`, and `python3`. Confirm cJSON with `pkg-config --cflags --libs libcjson`.

~~~bash
git switch feature/coordinator
make check-headers
make test CFLAGS='-std=c17 -Wall -Wextra -Wpedantic -Werror -g'
~~~

`make test` runs the transport, protocol, and mock coordinator suites. Use `make test-coordinator` to run the coordinator suite alone. It uses the real coordinator code with scripted dependencies and checks all nine routes, malformed input, frame limits, error replies, pagination, and the connection cap. Shutdown coverage includes termination during startup recovery, draining an accepted connection, and a second signal during monitor cleanup. It uses local sockets and no Oracle connection.

For a manual mock run, start the coordinator:

~~~bash
make bin/coordinator-mock
DB_USER=test DB_PASSWORD=placeholder DB_CONNECT_STRING=mock \
  ./bin/coordinator-mock --port 18080
~~~

In another terminal, send one request with Python:

~~~bash
python3 - <<'PY'
import socket

with socket.create_connection(("127.0.0.1", 18080), timeout=3) as connection:
    connection.sendall(b'{"type":"REGISTER","request_id":"manual-1","worker_id":"manual","hostname":"lab"}\n')
    with connection.makefile("r", encoding="utf-8") as reply:
        print(reply.readline().strip())
PY
~~~

Expect a correlated `ACK` and scripted session ID. Stop it with Ctrl+C. Keep listeners on a trusted network or restrict access to their ports.

Use `git status -sb` and `git log -3 --oneline` to review the branch. Publish committed work with `git push origin feature/coordinator`. If GitHub sign-in is available only in CLion, use **Git → Push** for that branch. Send the PR to `develop` for review. [CLion push instructions](https://www.jetbrains.com/help/clion/commit-and-push-changes.html)

## 2. Prepare Oracle and the merged checkout

After the required PRs land, run `git fetch origin`, `git switch develop`, and `git pull --ff-only origin develop` from a clean checkout. Record `git rev-parse --short HEAD`. The real startup path requires M2's database and scheduler and M4's startup recovery and monitor implementations. The complete MVP also needs the worker, tasks, and CLI.

1. Ask M2 for the Oracle host, listener port, service name, dedicated schema credentials, and tested ODPI-C and Instant Client versions. In SQL Developer create a **Basic** connection with that host, port, and **Service name**. Run `SELECT 1 FROM dual;` on the intended schema to verify it responds. [Oracle SQL Developer guide](https://docs.oracle.com/en/database/oracle/sql-developer/22.2/rptug/oracle-sql-developer-users-guide.pdf#page=326)
2. Have M2 initialize a fresh dedicated schema. Open the scripts in SQL Developer with the project connection selected. Check `SELECT USER FROM dual;`, then use **Run Script** on `sql/schema.sql` followed by `sql/indexes.sql`. Check the output for errors and verify that `JOBS`, `WORKERS`, and `JOB_ATTEMPTS` exist under the project user. Leave unrelated or shared schemas untouched.
3. Install the approved ODPI-C build and Oracle Instant Client on the coordinator host. Replace the paths below with the directories on that host. [ODPI-C install guide](https://oracle.github.io/odpi/doc/installation.html) · [Oracle Instant Client guide](https://docs.oracle.com/en/database/oracle/oracle-database/26/lacli/installing-oracle-instant-client.html)

~~~bash
ODPI_INCLUDE=/path/to/odpi/include
ODPI_LIB=/path/to/odpi/lib
ORACLE_CLIENT_LIB=/path/to/instantclient
test -r "$ODPI_INCLUDE/dpi.h"
export ODPI_CFLAGS="-I$ODPI_INCLUDE"
export ODPI_LIBS="-L$ODPI_LIB -lodpic"
export LD_LIBRARY_PATH="$ODPI_LIB:$ORACLE_CLIENT_LIB${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

read -r -p 'Schema username: ' DB_USER
read -r -s -p 'Schema password: ' DB_PASSWORD
printf '\n'
read -r -p 'Oracle connect string (host:port/service): ' DB_CONNECT_STRING
export DB_USER DB_PASSWORD DB_CONNECT_STRING

make poc-oracle
./bin/test_oracle
~~~

Use the actual connect string and schema credentials. The PoC must report `SELECT 1 FROM dual` returned `1` and exit successfully. If compilation cannot find `dpi.h`, check `ODPI_CFLAGS`. If a library fails to load at runtime, check the Instant Client and ODPI-C library paths. Use the team-provided connection details to troubleshoot listener, service, and login errors.

## 3. Build and smoke-test the real MVP

In the shell with the dependency paths and DB environment configured:

~~~bash
make clean
make check-headers
make all
make test
make poc-executor
./bin/test_executor
./bin/coordinator --port 8080
~~~

Use one coordinator per dedicated schema. For the first smoke test, run all processes on one Linux host.

| Check | Procedure | Passing observation |
|---|---|---|
| Submission | With no workers, run `./bin/client submit prime_count --limit 10`. Copy the returned ID into `./bin/client status JOB_ID`. | The job is `PENDING` with zero attempts and is visible in `./bin/client jobs`. |
| Worker execution | Start `./bin/worker --host 127.0.0.1 --port 8080 --id worker-01` in another terminal. Query the job and run `./bin/client workers`. | The job reaches `COMPLETED` with `{"count":4}` and the worker is listed. |
| Concurrent execution | Start another worker in a separate terminal with `--id worker-02`. Submit two `./bin/client submit sleep --seconds 20` jobs and query status during execution. | Both workers can be `BUSY` at once, with one active attempt per job and worker. |
| Heartbeats | Observe workers during the sleep jobs and again after both are idle for more than nine seconds. Check `last_heartbeat` in Oracle if needed. | Workers stay online and their heartbeat timestamps advance. |
| Pagination | Run `./bin/client jobs --offset 0 --limit 1`, repeat with offset 1, and run `./bin/client workers --limit 1`. | Page counts are bounded, results are readable, and worker replies omit session IDs. |

Use read-only queries to inspect the state during the run:

~~~sql
SELECT job_id, status, attempts, max_retries FROM jobs ORDER BY created_at, job_id;
SELECT worker_id, status, last_heartbeat FROM workers ORDER BY worker_id;
SELECT job_id, attempt_id, worker_id, attempt_number, status
FROM job_attempts ORDER BY job_id, attempt_number;
~~~

Stop the workers and restart the coordinator against the same schema. Query the first job again using its original job ID. Verify the completed result and attempt still match the evidence captured before restart. Start the workers again to obtain fresh sessions.

Run `make test-integration` after M5 publishes the executable `tests/integration/run_all.sh`. Use an initialized dedicated test schema and stop the manual smoke-test processes before launching the runner. Override its path with `INTEGRATION_RUNNER` if needed.

For slow RPCs, run `LABQUEUE_DB_TIMING=1 make test-integration`. The coordinator log records time waiting for an Oracle connection's mutex, time spent executing statements and fetching rows, and time spent committing or rolling back. All three durations are in milliseconds.

Use the [MVP handoffs](mvp-owner-handoffs.md) to review each module's acceptance evidence and agree on the SHA for the combined smoke run.

## 4. Record and verify system results

Record the SHA, Linux and dependency versions, test ID, expected and actual outcome, and supporting evidence. Stop the workers and coordinator with Ctrl+C when the smoke test is complete. Follow the [fault and recovery test plan](../PROJECT_SPEC.md#102-test-plan) for the Phase 4 run. Verify busy-worker crash and reassignment, stale reports, retry exhaustion, child timeouts, coordinator restart, database errors, and graceful shutdown on the same reviewed integration SHA.

For the worker-crash demo, run two workers in the isolated test environment and record their test process IDs. Submit a 20-second sleep task and use the worker list to identify the busy worker. Verify the matching PID with `ps` and terminate only that worker. Record the old attempt becoming `EXPIRED`, the other worker receiving a distinct attempt ID, and the final job result. Restart the terminated worker after it is `OFFLINE` and verify that registration gives it a fresh session.

After the 22 December feature freeze, use a fresh checkout to rehearse the build and demo. Bring the reviewed integration revision into `main` via PR and tag the verified release on 24 December. Confirm the official submission time for 25 December.
