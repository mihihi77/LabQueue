#include "recovery.h"

#include <assert.h>
#include <stdio.h>

struct Db {
    int dummy;
};

static int g_startup_calls = 0;
static int g_expired_calls = 0;
static LqStatus g_mock_startup_rc = LQ_OK;
static LqStatus g_mock_expired_rc = LQ_OK;
static RecoveryStats g_mock_stats = {0};

/* Mock implementation of M2's startup recovery */
LqStatus db_recover_on_startup(Db *db, RecoveryStats *out) {
    (void)db;
    g_startup_calls++;
    if (g_mock_startup_rc == LQ_OK && out != NULL) {
        *out = g_mock_stats;
    }
    return g_mock_startup_rc;
}

/* Mock implementation of M2's periodic expired-job recovery */
LqStatus db_recover_expired(Db *db, RecoveryStats *out) {
    (void)db;
    g_expired_calls++;
    if (g_mock_expired_rc == LQ_OK && out != NULL) {
        *out = g_mock_stats;
    }
    return g_mock_expired_rc;
}

int main(void) {
    struct Db fake_db = {0};
    RecoveryStats stats = {0};

    /* 1. Invalid arguments must return LQ_ERR_INVALID */
    assert(recovery_on_startup(NULL, &stats) == LQ_ERR_INVALID);
    assert(recovery_on_startup(&fake_db, NULL) == LQ_ERR_INVALID);
    assert(recovery_scan(NULL, &stats) == LQ_ERR_INVALID);
    assert(recovery_scan(&fake_db, NULL) == LQ_ERR_INVALID);

    /* 2. recovery_on_startup success and error propagation */
    g_mock_stats.workers_offline = 1;
    g_mock_stats.jobs_requeued = 2;
    g_mock_stats.jobs_failed = 0;
    g_mock_startup_rc = LQ_OK;
    assert(recovery_on_startup(&fake_db, &stats) == LQ_OK);
    assert(g_startup_calls == 1 && g_expired_calls == 0);
    assert(stats.workers_offline == 1 && stats.jobs_requeued == 2 && stats.jobs_failed == 0);

    g_mock_startup_rc = LQ_ERR_INTERNAL;
    assert(recovery_on_startup(&fake_db, &stats) == LQ_ERR_INTERNAL);
    assert(g_startup_calls == 2 && g_expired_calls == 0);

    /* 3. recovery_scan success and error propagation */
    g_mock_stats.workers_offline = 2;
    g_mock_stats.jobs_requeued = 1;
    g_mock_stats.jobs_failed = 3;
    g_mock_expired_rc = LQ_OK;
    assert(recovery_scan(&fake_db, &stats) == LQ_OK);
    assert(g_expired_calls == 1);
    assert(stats.workers_offline == 2 && stats.jobs_requeued == 1 && stats.jobs_failed == 3);

    g_mock_expired_rc = LQ_ERR_INTERNAL;
    assert(recovery_scan(&fake_db, &stats) == LQ_ERR_INTERNAL);
    assert(g_expired_calls == 2);

    printf("ALL RECOVERY UNIT TESTS PASSED!\n");
    return 0;
}