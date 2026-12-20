#include "recovery.h"
#include "monitor.h"

#include <assert.h>
#include <stdio.h>

static int g_expired_calls = 0;
static int g_restart_calls = 0;
static int g_mock_rc = 0;

static int mock_recover_expired(int64_t now_sec) {
    (void)now_sec;
    g_expired_calls++;
    return g_mock_rc;
}

static int mock_recover_restart(int64_t now_sec) {
    (void)now_sec;
    g_restart_calls++;
    return g_mock_rc;
}

int main(void) {
    /* 1. Calling before initialization must return an error */
    assert(recovery_on_restart(10) == RECOVERY_ERR_NOT_INITIALIZED);
    assert(recovery_run_periodic(10) == RECOVERY_ERR_NOT_INITIALIZED);
    assert(monitor_check_timeouts(10) == MONITOR_ERR_NOT_INITIALIZED);

    /* 2. Invalid arguments */
    assert(recovery_init(NULL, mock_recover_restart) == RECOVERY_ERR_INVALID_ARG);
    assert(recovery_init(mock_recover_expired, NULL) == RECOVERY_ERR_INVALID_ARG);
    assert(monitor_init(0) == MONITOR_ERR_INVALID_ARG);
    assert(monitor_init(-5) == MONITOR_ERR_INVALID_ARG);

    /* 3. Successful initialization */
    assert(recovery_init(mock_recover_expired, mock_recover_restart) == RECOVERY_OK);
    assert(monitor_init(9) == MONITOR_OK); /* timeout/interval = 9s */

    /* 4. Test recovery_on_restart */
    assert(recovery_on_restart(10) == RECOVERY_OK);
    assert(g_restart_calls == 1);

    /* 5. Test monitor_check_timeouts with a 9-second interval */
    assert(monitor_check_timeouts(10) == MONITOR_OK);
    assert(g_expired_calls == 1);

    /* Less than 9s elapsed -> should not trigger again */
    assert(monitor_check_timeouts(15) == MONITOR_OK);
    assert(g_expired_calls == 1);

    /* Full 9s elapsed -> should trigger again */
    assert(monitor_check_timeouts(19) == MONITOR_OK);
    assert(g_expired_calls == 2);

    /* 6. Test error propagation from M2 */
    g_mock_rc = -1;
    assert(recovery_run_periodic(30) == RECOVERY_ERR_FAILED);
    assert(monitor_check_timeouts(30) == MONITOR_ERR_INTERNAL);

    printf("ALL RECOVERY & MONITOR TESTS PASSED!\n");
    return 0;
}