# LabQueue client, branch feature/client

Phase 2 deliverables: `src/client/main.c` (public API, argument parsing, `main`),
`src/client/client_support.c/.h` (private helpers), `include/client.h`, unit tests,
mock-based client tests, initial integration scripts, `docs/cli.md`.

## Build and test (no database or coordinator needed)

```
make test CJSON_SRC=/path/to/cJSON   # unit + e2e; omit CJSON_SRC if libcjson-dev is installed
make unit CJSON_SRC=...              # tests/unit: test_cli_arguments.c, test_client.c (mock protocol_rpc)
make e2e  CJSON_SRC=...              # real client binary against tests/mock_coordinator.py over TCP
```

Run with AddressSanitizer to check that every cJSON object is freed:

```
make test CJSON_SRC=... CFLAGS="-std=c17 -Wall -Wextra -Wpedantic -g -fsanitize=address,undefined" \
          LDFLAGS="-pthread -fsanitize=address,undefined"
```

The tests link against stand-ins in `tests/stubs/` for the shared headers (`models.h`,
`config.h`), `protocol_validate`, `task_validate` and (e2e only) `protocol_rpc`. The real
modules from M1 and M3 replace them; the stand-ins are not part of the product.

## Real build

```
make client SHARED_SRC="<  .c files>"
./bin/client --help
```

The client uses only `protocol_rpc`, `protocol_validate` (M1), `task_validate` (M3),
`models.h` and `config.h`.

## Integration tests (prepared, NOT YET RUN)

`tests/integration/` holds scripts for submit/complete, concurrent workers, atomic
assignment, worker-crash recovery, retry limit, timeout, coordinator restart and the
1/2/4-worker benchmark. They have only been syntax-checked, dry-run (which executes
nothing) and their helper functions exercised against the mock coordinator. They must
not be reported as passed until they have run against the real coordinator, workers
and Oracle database (`bash tests/integration/run_all.sh`).
