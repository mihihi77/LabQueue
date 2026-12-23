#
# Builds LabQueue binaries and provides header, unit, and integration checks.
#

CC ?= cc
CFLAGS ?= -std=c17 -Wall -Wextra -Wpedantic -g
PKG_CONFIG ?= pkg-config
CJSON_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags libcjson 2>/dev/null)
CJSON_LIBS ?= $(shell $(PKG_CONFIG) --libs libcjson 2>/dev/null || printf '%s\n' -lcjson)
ODPI_CFLAGS ?=
ODPI_LIBS ?= -lodpic

PROJECT_CPPFLAGS := -Iinclude -D_POSIX_C_SOURCE=200809L
THREAD_FLAGS := -pthread
PUBLIC_HEADERS := $(sort $(wildcard include/*.h))
COMMON_HEADERS := src/common/network_internal.h src/common/protocol_internal.h
COMMON_SOURCES := src/common/network.c src/common/protocol.c $(wildcard src/common/logger.c)
TASK_SOURCES := src/tasks/tasks.c src/tasks/prime.c src/tasks/sleep.c src/tasks/fail.c
COORDINATOR_CORE := src/coordinator/main.c src/coordinator/server.c \
    src/coordinator/registry.c src/coordinator/dispatch.c $(COMMON_SOURCES)
COORDINATOR_HEADERS := src/coordinator/dispatch.h $(COMMON_HEADERS)
DATABASE_HEADERS := src/database/database_internal.h
COORDINATOR_SOURCES := $(COORDINATOR_CORE) src/coordinator/scheduler.c src/coordinator/monitor.c \
    src/coordinator/recovery.c src/database/database.c $(TASK_SOURCES)
EXECUTOR_SOURCES := src/worker/executor.c $(TASK_SOURCES)
WORKER_SOURCES := src/worker/main.c src/worker/heartbeat.c $(COMMON_SOURCES) $(EXECUTOR_SOURCES)
CLIENT_SOURCES := src/client/main.c src/client/client_support.c $(COMMON_SOURCES) $(TASK_SOURCES)
CLIENT_HEADERS := src/client/client_support.h

UNIT_TESTS ?= bin/test_network bin/test_protocol
INTEGRATION_RUNNER ?= tests/integration/run_all.sh
PYTHON ?= python3
MOCK_CONTRACTS := tests/support/coordinator_contracts
MOCK_SOURCES := $(COORDINATOR_CORE) tests/support/mock_coordinator_dependencies.c

.PHONY: all coordinator worker client poc-oracle poc-executor check-headers test test-coordinator test-worker test-integration clean

all: coordinator worker client

coordinator: bin/coordinator
worker: bin/worker
client: bin/client
poc-oracle: bin/test_oracle
poc-executor: bin/test_executor

bin/coordinator: $(COORDINATOR_SOURCES) $(PUBLIC_HEADERS) $(COORDINATOR_HEADERS) $(DATABASE_HEADERS) | bin
	$(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CJSON_CFLAGS) $(ODPI_CFLAGS) $(CFLAGS) $(THREAD_FLAGS) $(LDFLAGS) $(COORDINATOR_SOURCES) -o $@ $(CJSON_LIBS) $(ODPI_LIBS) $(LDLIBS)

bin/worker: $(WORKER_SOURCES) $(PUBLIC_HEADERS) $(COMMON_HEADERS) | bin
	$(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CJSON_CFLAGS) $(CFLAGS) $(THREAD_FLAGS) $(LDFLAGS) $(WORKER_SOURCES) -o $@ $(CJSON_LIBS) $(LDLIBS)

bin/client: $(CLIENT_SOURCES) $(PUBLIC_HEADERS) $(COMMON_HEADERS) $(CLIENT_HEADERS) | bin
	$(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CJSON_CFLAGS) $(CFLAGS) $(LDFLAGS) $(CLIENT_SOURCES) -o $@ $(CJSON_LIBS) $(LDLIBS)

bin/test_oracle: tests/poc/test_oracle.c | bin
	$(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(ODPI_CFLAGS) $(CFLAGS) $(LDFLAGS) $< -o $@ $(ODPI_LIBS) $(LDLIBS)

bin/test_executor: tests/poc/test_executor.c | bin
	$(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $< -o $@ $(LDLIBS)

bin/test_worker_executor: tests/unit/test_worker_executor.c $(EXECUTOR_SOURCES) $(PUBLIC_HEADERS) | bin
	$(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CJSON_CFLAGS) $(CFLAGS) $(LDFLAGS) $(filter %.c,$^) -o $@ $(CJSON_LIBS) $(LDLIBS)

test-worker: bin/worker bin/test_worker_executor
	./bin/test_worker_executor

bin/test_network: tests/unit/test_network.c src/common/network.c \
    include/network.h include/config.h include/models.h $(COMMON_HEADERS) | bin
	$(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CJSON_CFLAGS) $(CFLAGS) $(THREAD_FLAGS) $(LDFLAGS) $(filter %.c,$^) -o $@ $(CJSON_LIBS) $(LDLIBS)

bin/test_protocol: tests/unit/test_protocol.c src/common/network.c src/common/protocol.c \
    include/network.h include/protocol.h include/config.h include/models.h $(COMMON_HEADERS) | bin
	$(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CJSON_CFLAGS) $(CFLAGS) $(THREAD_FLAGS) $(LDFLAGS) -Wl,--wrap=net_connect_until $(filter %.c,$^) -o $@ $(CJSON_LIBS) $(LDLIBS)

bin/coordinator-mock: $(MOCK_SOURCES) $(wildcard $(MOCK_CONTRACTS)/*.h) \
    include/config.h include/database.h include/models.h include/network.h include/protocol.h include/scheduler.h \
    include/registry.h include/server.h $(COORDINATOR_HEADERS) | bin
	$(CC) -I$(MOCK_CONTRACTS) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CJSON_CFLAGS) $(CFLAGS) $(THREAD_FLAGS) $(LDFLAGS) $(MOCK_SOURCES) -o $@ $(CJSON_LIBS) $(LDLIBS)

bin:
	mkdir -p $@

check-headers:
	@status=0; \
	for header in $(PUBLIC_HEADERS); do \
	    printf 'Checking %s\n' "$$header"; \
	    printf '#include "%s"\n_Static_assert(1, "header check");\n' "$${header##*/}" | \
	        $(CC) $(PROJECT_CPPFLAGS) $(CPPFLAGS) $(CJSON_CFLAGS) $(CFLAGS) -fsyntax-only -x c - || status=1; \
	done; \
	exit "$$status"

test: $(UNIT_TESTS) test-coordinator
	@if [ -z "$(strip $(UNIT_TESTS))" ]; then \
	    printf '%s\n' 'No unit tests are wired into this checkout.' >&2; \
	    exit 1; \
	fi; \
	set -e; \
	for unit_test in $(UNIT_TESTS); do "./$$unit_test"; done

test-coordinator: bin/coordinator-mock
	$(PYTHON) tests/unit/test_coordinator.py ./bin/coordinator-mock

test-integration: all
	@test -n "$$DB_USER" && test -n "$$DB_PASSWORD" && test -n "$$DB_CONNECT_STRING" || \
	    { printf '%s\n' 'Set the DB_* variables for the dedicated test schema.' >&2; exit 1; }
	@test -f sql/schema.sql && test -f sql/indexes.sql || \
	    { printf '%s\n' 'The schema and index scripts are required.' >&2; exit 1; }
	@test -x "$(INTEGRATION_RUNNER)" || \
	    { printf 'Integration runner must be executable: %s\n' "$(INTEGRATION_RUNNER)" >&2; exit 1; }
	"$(abspath $(INTEGRATION_RUNNER))"

clean:
	rm -rf -- bin build
