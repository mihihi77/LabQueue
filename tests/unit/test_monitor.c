#include "monitor.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

struct Db {
    int dummy;
};

static pthread_mutex_t g_mock_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_expired_calls = 0;
static LqStatus g_mock_expired_rc = LQ_OK;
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
    LqStatus rc = g_mock_expired_rc;
    if (rc == LQ_OK && out != NULL) {
        *out = g_mock_stats;
    }
    pthread_mutex_unlock(&g_mock_lock);

    if (sleep_ms > 0) {
        usleep((useconds_t)sleep_ms * 1000);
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

    /* 2. Periodic thread runs with zero RPCs and stops cleanly */
    g_expired_calls = 0;
    g_mock_expired_rc = LQ_OK;
    g_mock_sleep_ms = 0;
    assert(monitor_start(&fake_db, &m) == LQ_OK && m != NULL);
    sleep(2);
    monitor_stop(m);
    int calls_after_stop = g_expired_calls;
    assert(calls_after_stop >= 1);
    sleep(1);
    assert(g_expired_calls == calls_after_stop);

    /* 3. Stop while a scan is in flight waits for completion before returning */
    g_expired_calls = 0;
    g_mock_sleep_ms = 300;
    assert(monitor_start(&fake_db, &m) == LQ_OK && m != NULL);
    usleep(1200 * 1000);
    monitor_stop(m);
    int calls_after_inflight = g_expired_calls;
    assert(calls_after_inflight >= 1);
    usleep(200 * 1000);
    assert(g_expired_calls == calls_after_inflight);

    printf("ALL MONITOR UNIT TESTS PASSED!\n");
    return 0;
}