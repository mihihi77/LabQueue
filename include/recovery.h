#ifndef LABQUEUE_RECOVERY_H
#define LABQUEUE_RECOVERY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Status codes returned by the recovery module.
 */
typedef enum {
    RECOVERY_OK = 0,
    RECOVERY_ERR_INVALID_ARG = -1,
    RECOVERY_ERR_NOT_INITIALIZED = -2,
    RECOVERY_ERR_FAILED = -3
} RecoveryStatus;

/**
 * @brief Callback function signature for M2 recovery operations.
 *
 * M2 is responsible for updating Oracle tables, managing retry/attempts
 * limits, and requeuing jobs.
 */
typedef int (*M2RecoveryFn)(int64_t now_sec);

/**
 * @brief Initialize the recovery module with M2 recovery callbacks.
 *
 * @param recover_expired_fn Callback invoked periodically by the Monitor.
 * @param recover_restart_fn Callback invoked once on Coordinator restart.
 * @return RECOVERY_OK on success, or a negative RecoveryStatus on failure.
 */
RecoveryStatus recovery_init(M2RecoveryFn recover_expired_fn,
                             M2RecoveryFn recover_restart_fn);

/**
 * @brief Trigger recovery on Coordinator startup/restart via M2.
 *
 * @param now_sec Current timestamp in seconds.
 * @return RECOVERY_OK on success, or a negative RecoveryStatus on failure.
 */
RecoveryStatus recovery_on_restart(int64_t now_sec);

/**
 * @brief Trigger periodic recovery via M2 (called by Monitor).
 *
 * @param now_sec Current timestamp in seconds.
 * @return RECOVERY_OK on success, or a negative RecoveryStatus on failure.
 */
RecoveryStatus recovery_run_periodic(int64_t now_sec);

#ifdef __cplusplus
}
#endif

#endif /* LABQUEUE_RECOVERY_H */