#include "recovery.h"

#include <stddef.h>

static M2RecoveryFn g_recover_expired_fn = NULL;
static M2RecoveryFn g_recover_restart_fn = NULL;

RecoveryStatus recovery_init(M2RecoveryFn recover_expired_fn,
                             M2RecoveryFn recover_restart_fn) {
    if (recover_expired_fn == NULL || recover_restart_fn == NULL) {
        return RECOVERY_ERR_INVALID_ARG;
    }

    g_recover_expired_fn = recover_expired_fn;
    g_recover_restart_fn = recover_restart_fn;
    return RECOVERY_OK;
}

RecoveryStatus recovery_on_restart(int64_t now_sec) {
    if (now_sec < 0) {
        return RECOVERY_ERR_INVALID_ARG;
    }
    if (g_recover_restart_fn == NULL) {
        return RECOVERY_ERR_NOT_INITIALIZED;
    }

    if (g_recover_restart_fn(now_sec) != 0) {
        return RECOVERY_ERR_FAILED;
    }

    return RECOVERY_OK;
}

RecoveryStatus recovery_run_periodic(int64_t now_sec) {
    if (now_sec < 0) {
        return RECOVERY_ERR_INVALID_ARG;
    }
    if (g_recover_expired_fn == NULL) {
        return RECOVERY_ERR_NOT_INITIALIZED;
    }

    if (g_recover_expired_fn(now_sec) != 0) {
        return RECOVERY_ERR_FAILED;
    }

    return RECOVERY_OK;
}