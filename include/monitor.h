#ifndef LABQUEUE_MONITOR_H
#define LABQUEUE_MONITOR_H

#include <stdint.h>
#include <stdbool.h>
#include <time.h>

#include "models.h"
#include "config.h"
#include "registry.h"
#include "heartbeat.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Mã trạng thái trả về cho các hàm trong module monitor.
 */
typedef enum {
    MONITOR_OK = 0,
    MONITOR_ERR_INVALID_ARG = -1,
    MONITOR_ERR_NOT_FOUND   = -2,
    MONITOR_ERR_INTERNAL    = -3
} MonitorStatus;

/**
 * @brief Callback được gọi khi phát hiện một Worker bị mất kết nối (timeout).
 * @param worker_id ID của Worker bị lỗi.
 * @param last_seen Thời điểm nhận heartbeat cuối cùng.
 * @param user_data Con trỏ ngữ cảnh do caller truyền vào (có thể NULL).
 */
typedef void (*WorkerTimeoutCallback)(const char *worker_id,
                                      time_t last_seen,
                                      void *user_data);

/**
 * @brief Cấu trúc cấu hình cho bộ giám sát Worker.
 */
typedef struct {
    int heartbeat_timeout_sec;   /* Ngưỡng thời gian coi Worker là chết */
    int check_interval_sec;      /* Chu kỳ quét kiểm tra */
    WorkerTimeoutCallback on_worker_timeout;
    void *user_data;             /* Caller sở hữu và giải phóng vùng nhớ này */
} MonitorConfig;

/**
 * @brief Khởi tạo module giám sát sức khỏe Worker.
 * @param registry Con trỏ tới WorkerRegistry (caller sở hữu, phải còn sống).
 * @param config   Cấu hình monitor (không được NULL).
 * @return MONITOR_OK nếu thành công, mã lỗi âm nếu thất bại.
 */
MonitorStatus monitor_init(WorkerRegistry *registry, const MonitorConfig *config);

/**
 * @brief Cập nhật dấu thời gian heartbeat mới nhất của một Worker.
 * @param worker_id ID của Worker (chuỗi kết thúc bằng '\0', caller sở hữu).
 * @param timestamp Thời điểm nhận heartbeat.
 * @return MONITOR_OK nếu cập nhật thành công, MONITOR_ERR_NOT_FOUND nếu không thấy Worker.
 */
MonitorStatus monitor_record_heartbeat(const char *worker_id, time_t timestamp);

/**
 * @brief Quét toàn bộ danh sách Worker để phát hiện các Worker quá hạn heartbeat.
 *        Với mỗi Worker quá hạn, hàm sẽ đánh dấu DEAD và gọi callback on_worker_timeout.
 * @param now Thời điểm hiện tại để so sánh.
 * @param out_dead_count [Out] Số lượng Worker mới bị phát hiện chết (có thể NULL).
 * @return MONITOR_OK nếu quét hoàn tất, mã lỗi âm nếu có lỗi.
 */
MonitorStatus monitor_check_timeouts(time_t now, int *out_dead_count);

/**
 * @brief Kiểm tra một Worker cụ thể còn sống hay không.
 * @param worker_id ID của Worker.
 * @param now       Thời điểm hiện tại.
 * @return true nếu Worker còn hoạt động, false nếu quá hạn hoặc không tồn tại.
 */
bool monitor_is_worker_alive(const char *worker_id, time_t now);

/**
 * @brief Dọn dẹp tài nguyên nội bộ của module monitor (không giải phóng registry/user_data).
 */
void monitor_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* LABQUEUE_MONITOR_H */