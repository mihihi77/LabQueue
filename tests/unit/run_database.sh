#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
ODPI=${ODPI:-"$HOME/odpi"}
export LD_LIBRARY_PATH="$ODPI/lib:$HOME/labqueue-libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
mkdir -p bin
cc -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -g -pthread \
  -Iinclude -I"$ODPI/include" src/database/database.c src/coordinator/scheduler.c \
  tests/unit/test_database.c -L"$ODPI/lib" -lodpic -o bin/test_database
if [[ ${1:-} == --build-only ]]; then exit 0; fi
if [[ ${1:-} != --local-test ]]; then
    echo "Use --build-only or --local-test (creates a dedicated local Docker test schema)."
    exit 2
fi
container=labqueue-oracle
sudo -v
mapping=$(sudo docker port "$container" 1521/tcp | awk '
    /^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+:[0-9]+$/ && !found { print; found=1 }
')
[[ -n "$mapping" ]] || { echo "No IPv4 Docker port mapping for Oracle" >&2; exit 1; }
ip=${mapping%:*}
port=${mapping##*:}
if [[ "$ip" == "0.0.0.0" ]]; then ip=127.0.0.1; fi
export DB_CONNECT_STRING="$ip:$port/FREEPDB1"
export DB_USER="LQ_TEST_$(openssl rand -hex 6 | tr a-f A-F)"
DB_PASSWORD="Lq9$(openssl rand -hex 12)"
export DB_PASSWORD
echo "Creating isolated schema $DB_USER in local $container"
{
    cat <<SQL
WHENEVER OSERROR EXIT FAILURE
WHENEVER SQLERROR EXIT FAILURE ROLLBACK
SET ECHO OFF VERIFY OFF
ALTER SESSION SET CONTAINER = FREEPDB1;
CREATE USER $DB_USER IDENTIFIED BY "$DB_PASSWORD" DEFAULT TABLESPACE USERS QUOTA 32M ON USERS;
GRANT CREATE SESSION, CREATE TABLE, CREATE TRIGGER TO $DB_USER;
CONNECT $DB_USER/"$DB_PASSWORD"@//localhost:1521/FREEPDB1
SQL
    cat sql/schema.sql
    printf '\n'
    cat sql/indexes.sql

    printf '\n'
    cat tests/unit/tc22_fault.sql

    printf '\nEXIT SUCCESS\n'
} | sudo docker exec -i "$container" sqlplus -s -L '/ as sysdba'
echo "Isolated test schema: $DB_USER (retained for inspection)"
./bin/test_database
