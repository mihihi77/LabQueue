# Fault Tolerance & Recovery Policy

## 1. Failure Detection (Heartbeat Monitoring)
- Mỗi Worker định kỳ gửi gói tin heartbeat về Coordinator (theo cấu hình `heartbeat_interval_sec`).
- Coordinator chạy hàm `monitor_check_timeouts()` theo chu kỳ `check_interval_sec`.
- Nếu `now - worker.last_seen > heartbeat_timeout_sec`, Worker được đánh dấu `DEAD` và kích hoạt callback `on_worker_timeout(worker_id, last_seen)`.

## 2. Job Lifecycle & Lease Management
- Trạng thái Job: `PENDING` → `RUNNING` → (`COMPLETED` | `FAILED` | `RETRY_WAIT`).
- Khi Coordinator gán job cho Worker, job được cấp một thời gian thuê (`lease_until = now + default_lease_sec`).
- Worker cần gia hạn lease định kỳ qua `recovery_renew_lease()` nếu job chạy lâu.

## 3. Retry Policy (Exponential Backoff)
- Khi Worker chết hoặc job hết hạn lease:
  - Nếu `retry_count < max_retries`: tăng `retry_count`, tính thời gian chờ bằng Exponential Backoff:
    `backoff = min(base_backoff_sec * 2^(retry_count - 1), max_backoff_sec)`
    sau đó chuyển job về trạng thái `PENDING` (hoặc `RETRY_WAIT`) và đưa lại vào Scheduler.
  - Nếu `retry_count >= max_retries`: đánh dấu job là `FAILED`.

## 4. Pseudocode

### Algorithm 1: Worker Timeout Detection
```text
function monitor_check_timeouts(now):
    dead_count = 0
    for each worker in registry:
        if worker.status == ACTIVE and (now - worker.last_seen > heartbeat_timeout_sec):
            worker.status = DEAD
            dead_count += 1
            on_worker_timeout(worker.id, worker.last_seen)
    return dead_count

```

### Algorithm 2: Worker Failure & Lease Recovery
```text
function recovery_handle_worker_failure(worker_id, now):
    jobs = db.get_running_jobs_by_worker(worker_id)
    for each job in jobs:
        if job.retry_count < max_retries:
            delay = min(base_backoff_sec * (2 ^ job.retry_count), max_backoff_sec)
            job.retry_count += 1
            job.status = PENDING
            job.next_run_at = now + delay
            db.update_job(job)
            scheduler.enqueue(job)
        else:
            job.status = FAILED
            db.update_job(job)
```