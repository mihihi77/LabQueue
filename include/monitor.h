#ifndef LABQUEUE_MONITOR_H
#define LABQUEUE_MONITOR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Status codes returned by the monitor module.
 */
typedef enum {
    MONITOR_OK = 0,
    MONITOR_ERR_INVALID_ARG = -1,
    MONITOR_ERR_NOT_INITIALIZED = -2,
    MONITOR_ERR_INTERNAL = -3
} MonitorStatus;

/**
 * @brief Initialize the monitor module with the periodic check interval.
 *
 * Member 4 does not update heartbeat timestamps or renew job leases.
 * The monitor only triggers the recovery function provided by M2.
 *
 * @param check_interval_sec Interval in seconds between recovery checks.
 * @return MONITOR_OK on success, or a negative MonitorStatus on failure.
 */
MonitorStatus monitor_init(int check_interval_sec);

/**
 * @brief Run one monitoring tick.
 *
 * If the configured interval has elapsed since the last check, this function
 * invokes recovery_run_periodic(now_sec) which delegates to M2.
 *
 * @param now_sec Current timestamp in seconds.
 * @return MONITOR_OK on success, or a negative MonitorStatus on failure.
 */
MonitorStatus monitor_check_timeouts(int64_t now_sec);

#ifdef __cplusplus
}
#endif

#endif /* LABQUEUE_MONITOR_H */