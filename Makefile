# Client build. Shared modules (protocol, tasks) come from M1/M3.
CC      ?= gcc
CFLAGS  ?= -std=c17 -Wall -Wextra -Wpedantic -g
LDFLAGS ?= -pthread

# cJSON: system package (libcjson-dev) or a source checkout via CJSON_SRC.
ifdef CJSON_SRC
CJSON_CFLAGS := -I$(CJSON_SRC)
CJSON_OBJ    := bin/cJSON.o
CJSON_LIBS   := -lm
else
CJSON_CFLAGS := $(shell pkg-config --cflags libcjson 2>/dev/null)
CJSON_OBJ    :=
CJSON_LIBS   := $(shell pkg-config --libs libcjson 2>/dev/null || echo -lcjson) -lm
endif

CLIENT_SRC := src/client/main.c src/client/client_support.c
STUBS      := -Itests/stubs/include
# Real build: (protocol.c, network.c, tasks.c, ...).
SHARED_SRC ?=

.PHONY: all client test unit e2e clean
all: client

client: $(CJSON_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(CJSON_CFLAGS) -Iinclude -Isrc/client $(CLIENT_SRC) $(SHARED_SRC) $(CJSON_OBJ) -o bin/client $(LDFLAGS) $(CJSON_LIBS)

# --- Unit tests: client code + test-only mock protocol_rpc(), no network ---
UNIT_COMMON := tests/unit/mock_rpc.c tests/stubs/stub_validate.c src/client/client_support.c
UNIT_FLAGS  := $(CFLAGS) $(CJSON_CFLAGS) $(STUBS) -Iinclude -Isrc/client -Itests/unit

# main.c is compiled with main() renamed so the test programs can supply their own.
bin/client_main_for_test.o: src/client/main.c
	@mkdir -p bin
	$(CC) $(UNIT_FLAGS) -Dmain=client_program_main -c $< -o $@

bin/test_cli_arguments: tests/unit/test_cli_arguments.c bin/client_main_for_test.o $(UNIT_COMMON) $(CJSON_OBJ)
	$(CC) $(UNIT_FLAGS) $^ -o $@ $(LDFLAGS) $(CJSON_LIBS)

bin/test_client: tests/unit/test_client.c bin/client_main_for_test.o $(UNIT_COMMON) $(CJSON_OBJ)
	$(CC) $(UNIT_FLAGS) $^ -o $@ $(LDFLAGS) $(CJSON_LIBS)

unit: bin/test_cli_arguments bin/test_client
	./bin/test_cli_arguments
	./bin/test_client

# --- End-to-end tests: real client binary against a mock TCP coordinator ---
bin/client-test: $(CLIENT_SRC) tests/stubs/stub_validate.c tests/stubs/stub_rpc.c $(CJSON_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(CJSON_CFLAGS) $(STUBS) -Iinclude -Isrc/client $(CLIENT_SRC) tests/stubs/stub_validate.c tests/stubs/stub_rpc.c $(CJSON_OBJ) -o $@ $(LDFLAGS) $(CJSON_LIBS)

e2e: bin/client-test
	sh tests/test_client.sh bin/client-test

test: unit e2e

bin/cJSON.o: $(CJSON_SRC)/cJSON.c
	@mkdir -p bin
	$(CC) -std=c99 -O1 -c $< -o $@

clean:
	rm -rf bin
