# Client and MVP integration verification

This guide covers the M5 client checks and the real-system evidence requested for
integration. Run commands from the repository root. The client loopback tests do
not need Oracle; the coordinator/worker smoke tests do.

## 1. Clean client build and loopback mock (no Oracle)

Install a C17 compiler, GNU Make, Python 3, pkg-config, and cJSON development
headers/library. On Ubuntu:

```bash
sudo apt-get update
sudo apt-get install build-essential pkg-config libcjson-dev python3
```

From a clean checkout based on `develop`:

```bash
make clean
make client
bash tests/unit/run_client_tests.sh
sh tests/test_client.sh bin/client
```

The fast unit tests exercise CLI parsing and the public client API with a mocked RPC.
The TCP mock test starts its own loopback TCP servers and verifies all three submission
payloads, the default and explicit fields, status and list requests, local validation
(no RPC for invalid values), pagination, malformed/server replies, mismatched request
IDs, and the dropped-reply case. The dropped-reply assertion checks that only one
submission was sent and that the CLI reports the uncertain outcome. The prime-count
lower bounds 0 and 1 must exit 2 without reaching the mock; 2 is the accepted lower
bound.

## 2. Isolated Oracle-backed integration

Do not run these tests against a shared, production, or teammate-owned schema. Ask the
database owner for a dedicated disposable test schema and its connection details.
Initialize that schema with `sql/schema.sql` followed by `sql/indexes.sql` using
SQL Developer or the approved SQL client. Verify the connected schema with
`SELECT USER FROM dual;` and verify the expected `JOBS`, `WORKERS`, and
`JOB_ATTEMPTS` tables before testing.

The coordinator requires Oracle/ODPI-C. Set the paths for the installed ODPI-C and
Oracle Instant Client on the coordinator host, then export the dedicated schema
credentials (do not commit them):

```bash
export ODPI_CFLAGS='-I/path/to/odpi/include'
export ODPI_LIBS='-L/path/to/odpi/lib -lodpic'
export LD_LIBRARY_PATH='/path/to/odpi/lib:/path/to/instantclient'
read -r -p 'Test schema username: ' DB_USER
read -r -s -p 'Test schema password: ' DB_PASSWORD; printf '\n'
read -r -p 'Test schema connect string: ' DB_CONNECT_STRING
export DB_USER DB_PASSWORD DB_CONNECT_STRING
```

Build and run the integration suite only after confirming that no manual coordinator
or worker is already using the test port/schema:

```bash
make clean
make all
make test-integration
```

`make test-integration` checks the database environment and schema scripts, requires
`tests/integration/run_all.sh` to have its executable bit set, then runs the scenarios.
The runner records logs and result files under `tests/integration/results/` (or the
`RESULTS_DIR` you provide). The combined `it09_mvp_smoke.sh` specifically checks that
a job remains pending with zero workers, completes after a worker joins, two workers
execute separate jobs concurrently, and both workers send acknowledged heartbeats
while idle and while those jobs run. It also checks that the completed result is
still queryable after a coordinator restart.

To run the combined smoke by itself after `make all`:

```bash
bash tests/integration/it09_mvp_smoke.sh
```

A dry run is only a script-flow check, not system evidence:

```bash
LABQUEUE_DRY_RUN=1 bash tests/integration/run_all.sh
```

## 3. Evidence record (complete only after a real run)

Do not mark a scenario passed based on a dry run or a mock. Attach the raw output and
result directory to the PR/report. Record the exact commit SHA used for the run:

| Evidence | Actual result | Tested commit SHA | Artifact |
|---|---|---|---|
| `make clean && make client` | Attempted here; blocked because this environment has no `cJSON.h` / cJSON development package | Not available (zip has no `.git` metadata) | Build output: missing `cJSON.h` |
| `bash tests/unit/run_client_tests.sh` | Not run; requires cJSON development headers/library | Not available | Run in the clean checkout |
| `sh tests/test_client.sh bin/client` | Not run; requires a successfully built client binary | Not available | Full stdout/stderr |
| Shell/Python syntax checks | Passed for client test runner, integration shell scripts, mock server, and benchmark summarizer | Not available | Local verification |
| `LABQUEUE_DRY_RUN=1 bash tests/integration/run_all.sh` | Passed script-flow check; dry run executed no coordinator, worker, database, or assertions | Not available | Explicit dry-run log; not acceptance evidence |
| `make all && make test-integration` | Requires isolated Oracle/ODPI-C environment; not run here | Not available | `tests/integration/results/...` |
| `it09_mvp_smoke.sh` | Requires isolated Oracle/ODPI-C environment; not run here | Not available | Smoke logs and result files |

Capture the SHA with `git rev-parse HEAD` immediately before running the tests. The
source ZIP used for this update contains no `.git` directory, so no commit SHA can be
truthfully recorded from this working copy. Keep the actual checkout SHA with the test
output; do not substitute a later commit's SHA.
