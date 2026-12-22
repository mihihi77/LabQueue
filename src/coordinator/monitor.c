#include "monitor.h"
#include "recovery.h"

#include <stdbool.h>
#include <stdint.h>

static bool g_initialized = false;
static int g_check_interval_sec = 0;
static bool g_has_last_check = false;
static int64_t g_last_check_sec = 0;

MonitorStatus monitor_init(int check_interval_sec) {
    if (check_interval_sec <= 0) {
        return MONITOR_ERR_INVALID_ARG;
    }

    g_check_interval_sec = check_interval_sec;
    g_has_last_check = false;
    g_last_check_sec = 0;
    g_initialized = true;

    return MONITOR_OK;
}

MonitorStatus monitor_check_timeouts(int64_t now_sec) {
    if (!g_initialized) {
        return MONITOR_ERR_NOT_INITIALIZED;
    }
    if (now_sec < 0) {
        return MONITOR_ERR_INVALID_ARG;
    }

    if (g_has_last_check && (now_sec - g_last_check_sec) < g_check_interval_sec) {
        return MONITOR_OK;
    }

    RecoveryStatus rc = recovery_run_periodic(now_sec);
    if (rc != RECOVERY_OK) {
        return MONITOR_ERR_INTERNAL;
    }

    g_last_check_sec = now_sec;
    g_has_last_check = true;

    return MONITOR_OK;
}