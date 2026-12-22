/*
 * Starts the coordinator and orders database, recovery, monitor, and listener lifetimes.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "database.h"
#include "monitor.h"
#include "recovery.h"
#include "server.h"

static bool parse_port(const char *text, uint16_t *port)
{
    if (*text == '\0') {
        return false;
    }
    unsigned int value = 0;
    for (const char *p = text; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        value = value * 10 + (unsigned int)(*p - '0');
        if (value > UINT16_MAX) {
            return false;
        }
    }
    *port = (uint16_t)value;
    return value != 0;
}

static int fail(const char *operation, LqStatus status)
{
    fprintf(stderr, "coordinator: %s failed (status %d)\n", operation, status);
    return EXIT_FAILURE;
}

int main(int argc, char **argv)
{
    uint16_t port = DEFAULT_PORT;
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        puts("Usage: coordinator [--port PORT]");
        return EXIT_SUCCESS;
    }
    if (argc != 1 && (argc != 3 || strcmp(argv[1], "--port") != 0 || !parse_port(argv[2], &port))) {
        fputs("Usage: coordinator [--port PORT] (port must be between 1 and 65535)\n", stderr);
        return 2;
    }

    const DbConfig config = {
        .username = getenv("DB_USER"),
        .password = getenv("DB_PASSWORD"),
        .connect_string = getenv("DB_CONNECT_STRING"),
    };
    if (config.username == NULL || *config.username == '\0' ||
        config.password == NULL || *config.password == '\0' ||
        config.connect_string == NULL || *config.connect_string == '\0') {
        fputs("coordinator: set DB_USER, DB_PASSWORD, and DB_CONNECT_STRING\n", stderr);
        return EXIT_FAILURE;
    }

    Db *db = NULL;
    LqStatus status = db_open(&db, &config);
    if (status != LQ_OK) {
        return fail("opening the database", status);
    }
    RecoveryStats recovered = {0};
    status = recovery_on_startup(db, &recovered);
    if (status != LQ_OK) {
        db_close(db);
        return fail("startup recovery", status);
    }
    if (recovered.workers_offline || recovered.jobs_requeued || recovered.jobs_failed) {
        fprintf(stderr, "coordinator: startup recovery workers_offline=%zu jobs_requeued=%zu jobs_failed=%zu\n",
                recovered.workers_offline, recovered.jobs_requeued, recovered.jobs_failed);
    }
    Monitor *monitor = NULL;
    status = monitor_start(db, &monitor);
    if (status != LQ_OK) {
        db_close(db);
        return fail("starting the monitor", status);
    }

    status = server_run(db, port);
    monitor_stop(monitor);
    db_close(db);
    return status == LQ_OK ? EXIT_SUCCESS : fail("serving requests", status);
}
