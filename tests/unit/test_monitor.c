#include "monitor.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

struct Db {
    int dummy;
};

static pthread_mutex_t g_mock_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_expired_calls = 0;
static int g_successful_calls = 0;
static LqStatus g_first_scan_status = LQ_OK;
static RecoveryStats g_mock_stats = {0};
static int g_mock_sleep_ms = 0;

/* Mock implementation of M2's startup recovery (unused by monitor thread) */
LqStatus db_recover_on_startup(Db *db, RecoveryStats *out) {
    (void)db;
    (void)out;
    return LQ_OK;
}

/* Mock implementation of M2's periodic expired-job recovery */
LqStatus db_recover_expired(Db *db, RecoveryStats *out) {
    (void)db;
    pthread_mutex_lock(&g_mock_lock);
    int sleep_ms = g_mock_sleep_ms;
    g_expired_calls++;
    LqStatus rc = g_expired_calls == 1 ? g_first_scan_status : LQ_OK;
    if (rc == LQ_OK) {
        g_successful_calls++;
    }
    if (rc == LQ_OK && out != NULL) {
        *out = g_mock_stats;
    }
    pthread_mutex_unlock(&g_mock_lock);

    if (sleep_ms > 0) {
        const struct timespec delay = {
            .tv_sec = sleep_ms / 1000,
            .tv_nsec = (sleep_ms % 1000) * 1000000L,
        };
        nanosleep(&delay, NULL);
    }
    return rc;
}

int main(void) {
    struct Db fake_db = {0};

    /* 1. Invalid arguments for monitor_start */
    Monitor *m = (Monitor *)0x1;
    assert(monitor_start(NULL, &m) == LQ_ERR_INVALID);
    assert(m == NULL);
    assert(monitor_start(&fake_db, NULL) == LQ_ERR_INVALID);

    /* A failed scan must not prevent the next periodic scan from running. */
    g_expired_calls = 0;
    g_first_scan_status = LQ_ERR_DATABASE;
    g_mock_sleep_ms = 0;
    assert(monitor_start(&fake_db, &m) == LQ_OK && m != NULL);
    sleep(3);
    monitor_stop(m);
    int calls_after_stop = g_expired_calls;
    assert(calls_after_stop >= 2);
    assert(g_successful_calls == calls_after_stop - 1);
    sleep(1);
    assert(g_expired_calls == calls_after_stop);

    /* 3. Stop while a scan is in flight waits for completion before returning */
    g_expired_calls = 0;
    g_first_scan_status = LQ_OK;
    g_mock_sleep_ms = 500;
    assert(monitor_start(&fake_db, &m) == LQ_OK && m != NULL);
    const struct timespec during_scan = {.tv_sec = 1, .tv_nsec = 200000000L};
    nanosleep(&during_scan, NULL);
    monitor_stop(m);
    int calls_after_inflight = g_expired_calls;
    assert(calls_after_inflight >= 1);
    const struct timespec after_stop = {.tv_nsec = 200000000L};
    nanosleep(&after_stop, NULL);
    assert(g_expired_calls == calls_after_inflight);

    printf("ALL MONITOR UNIT TESTS PASSED!\n");
    return 0;
}
