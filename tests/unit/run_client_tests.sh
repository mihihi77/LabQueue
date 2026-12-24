#!/usr/bin/env bash
# Build and run the client parser/API unit tests with a mocked protocol_rpc().
set -euo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$ROOT"

CC=${CC:-cc}
CFLAGS=${CFLAGS:--std=c17 -Wall -Wextra -Wpedantic -g}
PKG_CONFIG=${PKG_CONFIG:-pkg-config}
CJSON_CFLAGS=${CJSON_CFLAGS:-$($PKG_CONFIG --cflags libcjson 2>/dev/null || true)}
CJSON_LIBS=${CJSON_LIBS:-$($PKG_CONFIG --libs libcjson 2>/dev/null || printf '%s' '-lcjson')}

mkdir -p bin
# Rename the CLI main() so each unit-test executable can provide its own main().
$CC $CFLAGS $CJSON_CFLAGS -Iinclude -Isrc/client -Itests/unit \
    -Dmain=client_program_main -c src/client/main.c -o bin/client_main_for_test.o

COMMON=(tests/unit/mock_rpc.c tests/stubs/stub_validate.c src/client/client_support.c)
for test_source in tests/unit/test_cli_arguments.c tests/unit/test_client.c; do
    test_name=$(basename "$test_source" .c)
    $CC $CFLAGS $CJSON_CFLAGS -Iinclude -Isrc/client -Itests/unit \
        "$test_source" bin/client_main_for_test.o "${COMMON[@]}" \
        -o "bin/$test_name" -pthread $CJSON_LIBS -lm
    "bin/$test_name"
done
