# Supported Job Types

All jobs use `JobSpec` (`job_type`, `payload`, `max_retries`, `timeout_sec`) with `payload` formatted as serialized JSON, and are validated via `task_validate` before execution via `task_execute`.

## 1. `prime_count`
- **Input parameter (`payload`):** `{"limit": 1000000}`
- **Validation:** `limit` must be an integer between `2` and `10,000,000`.
- **Result:** Count of prime numbers from `2` through `limit` (for `1000000`, `{"count": 78498}`).

## 2. `sleep`
- **Input parameter (`payload`):** `{"seconds": 10}`
- **Validation:** `seconds` must be an integer between `1` and `120`.
- **Result:** Actual requested sleep duration (`{"slept_seconds": 10}`).

## 3. `fail`
- **Input parameter (`payload`):** `{}`
- **Validation:** Empty payload object (`{}`).
- **Result:** Intentional execution failure with `success = false`, `exit_code = 1`, and `error = "intentional task failure"`.