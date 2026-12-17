#ifndef LABQUEUE_RECOVERY_H
#define LABQUEUE_RECOVERY_H

#include <stdint.h>
#include <stdbool.h>
#include <time.h>

#include "models.h"
#include "config.h"
#include "database.h"
#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Mã trạng thái trả về cho các hàm trong module recovery.
 */
typedef enum {
    RECOVERY_OK = 0,
    RECOVERY_ERR_INVALID_ARG = -1,
    RECOVERY_ERR_DB          = -2,
    RECOVERY_ERR_SCHEDULER   = -3,
    RECOVERY_ERR_NOT_FOUND   = -4
} RecoveryStatus;

/**
 * @brief Cấu hình chính sách thử lại (retry) và thời gian thuê (lease).
 */
typedef struct {
    int default_lease_sec;      /* Thời gian thuê mặc định cho mỗi job (giây) */
    int max_retries;            /* Số lần retry tối đa trước khi đánh dấu FAILED */
    int base_backoff_sec;       /* Thời gian chờ cơ bản cho exponential backoff */
    int max_backoff_sec;        /* Thời gian chờ tối đa giữa các lần retry */
} RecoveryConfig;

/**
 * @brief Khởi tạo module phục hồi lỗi.
 * @param db        Con trỏ giao tiếp cơ sở dữ liệu (caller sở hữu).
 * @param scheduler Con trỏ bộ lập lịch job (caller sở hữu).
 * @param config    Cấu hình retry & lease (không được NULL).
 * @return RECOVERY_OK nếu thành công, mã lỗi âm nếu thất bại.
 */
RecoveryStatus recovery_init(Database *db,
                             Scheduler *scheduler,
                             const RecoveryConfig *config);

/**
 * @brief Cấp phát hoặc gia hạn lease cho một job đang chạy trên Worker.
 * @param job_id    ID của job.
 * @param worker_id ID của Worker đang giữ job.
 * @param now       Thời điểm hiện tại.
 * @param out_lease_until [Out] Thời điểm hết hạn lease mới (có thể NULL).
 * @return RECOVERY_OK nếu thành công, mã lỗi âm nếu thất bại.
 */
RecoveryStatus recovery_renew_lease(int64_t job_id,
                                    const char *worker_id,
                                    time_t now,
                                    time_t *out_lease_until);

/**
 * @brief Xử lý khi một Worker bị phát hiện chết (thường được gọi từ callback của monitor).
 *        Tìm tất cả job đang chạy trên Worker đó và quyết định retry hoặc đánh dấu FAILED.
 * @param worker_id ID của Worker bị lỗi.
 * @param now       Thời điểm hiện tại.
 * @param out_requeued_count [Out] Số job được đưa lại vào hàng đợi (có thể NULL).
 * @param out_failed_count   [Out] Số job vượt quá max_retries và bị đánh dấu FAILED (có thể NULL).
 * @return RECOVERY_OK nếu xử lý thành công, mã lỗi âm nếu có lỗi.
 */
RecoveryStatus recovery_handle_worker_failure(const char *worker_id,
                                              time_t now,
                                              int *out_requeued_count,
                                              int *out_failed_count);

/**
 * @brief Quét các job bị hết hạn lease (lease timeout) và thực hiện thu hồi / retry.
 * @param now Thời điểm hiện tại.
 * @param out_recovered_count [Out] Tổng số job đã được xử lý (có thể NULL).
 * @return RECOVERY_OK nếu quét thành công, mã lỗi âm nếu có lỗi.
 */
RecoveryStatus recovery_check_expired_leases(time_t now, int *out_recovered_count);

/**
 * @brief Tính thời gian chờ (backoff) trước lần thử lại tiếp theo.
 * @param retry_count Số lần đã retry hiện tại (bắt đầu từ 0).
 * @return Số giây cần chờ trước khi xếp lại job vào hàng đợi.
 */
int recovery_compute_backoff_sec(int retry_count);

/**
 * @brief Dọn dẹp tài nguyên nội bộ của module recovery (không giải phóng db/scheduler).
 */
void recovery_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* LABQUEUE_RECOVERY_H */