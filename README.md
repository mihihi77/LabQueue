<!--
Starting point for setting up, building, and running LabQueue.
-->

# LabQueue

LabQueue is a C17 distributed job queue for Linux. A coordinator stores jobs and attempt history in Oracle. Workers pull jobs, execute predefined tasks in child processes, and report results over TCP. The client submits jobs and queries job and worker status.

## Development setup

The coordinator, TCP transport, and RPC validation are testable with scripted dependencies. The real application binaries require the teammate modules. See the [runbook](docs/runbook.md) for local tests, Oracle setup, and the MVP workflow, or the [merge handoff](docs/merge-handoff.md) for branch review. The [project specification](PROJECT_SPEC.md), [architecture](docs/architecture.md), and [protocol](docs/protocol.md) define the contracts.

- Use a C17 compiler, GNU Make, and cJSON development headers and library. The Makefile uses `pkg-config libcjson` when available. Set `CJSON_CFLAGS` and `CJSON_LIBS` for a custom installation.
- The coordinator and Oracle PoC additionally need ODPI-C and Oracle Instant Client. Set `ODPI_CFLAGS` and `ODPI_LIBS` if ODPI-C is outside the compiler's search paths. The worker, client, and executor PoC build independently of Oracle.
- `CC`, `CPPFLAGS`, `CFLAGS`, `LDFLAGS`, and `LDLIBS` are configurable through Make.

## Build and check

| Command | What it needs |
|---|---|
| `make check-headers` | cJSON and the public header dependencies. `server.h` and `registry.h` require Member 2's `database.h`. |
| `make poc-executor` | Member 3's `tests/poc/test_executor.c`. Run `./bin/test_executor` to execute the proof of concept. |
| `make poc-oracle` | Member 2's `tests/poc/test_oracle.c` and ODPI-C. Run `./bin/test_oracle` with the Oracle environment configured. |
| `make coordinator`, `make worker`, `make client` | The corresponding sources and their dependencies. `make all` builds all three binaries. |
| `make test` | Builds and runs transport, RPC, and coordinator mock tests using cJSON and Python 3. |
| `make test-coordinator` | Runs the standalone coordinator executable tests with scripted dependencies. |
| `make test-worker` | Builds the worker and checks the production executor, task results, and timeout reaping. Requires cJSON only. |
| `make test-integration` | All three binaries, the SQL scripts, an initialized dedicated test schema, the Oracle environment, and Member 5's executable `tests/integration/run_all.sh`. Override its path with `INTEGRATION_RUNNER`. |
| `make clean` | Removes the generated `bin/` and `build/` directories. |

## Run after integration

Initialize the dedicated project schema per Member 2's setup instructions. Export `DB_USER`, `DB_PASSWORD`, and `DB_CONNECT_STRING` in the coordinator's shell. [`.env.example`](.env.example) shows placeholders. Keep actual credentials in your environment or a local ignored `.env` file. The binaries read the environment.

Give the coordinator and worker separate terminals on a trusted lab network.

```sh
./bin/coordinator --port 8080
./bin/worker --host 127.0.0.1 --port 8080 --id worker-01
```

Use a third terminal to submit a job and inspect the queue.

```sh
./bin/client submit prime_count --limit 10
./bin/client jobs
./bin/client workers
```

Use one coordinator per schema. Recovery can repeat computation after a failure, up to the job's attempt limit. Availability depends on the coordinator and Oracle.
