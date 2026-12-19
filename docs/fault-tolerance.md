# Fault Tolerance & Recovery Policy

## 1. Failure Detection & Monitoring
- Coordinator runs a periodic monitoring loop (`monitor_check_timeouts()`) at the configured `check_interval_sec` interval.
- Member 4 does **not** directly update heartbeat timestamps or renew job leases.
- On each monitoring cycle, the Monitor delegates failure recovery to the recovery function provided by **M2 (Database / Scheduler)**.

## 2. Job Lifecycle
- Job states: `PENDING` -> `RUNNING` -> (`COMPLETED` | `PENDING` | `FAILED`).
- The `RETRY_WAIT` state and `next_run_at` scheduling field are removed from Member 4's scope.
- **M2** owns all Oracle table updates, retry/attempt counter increments, and job requeuing.

## 3. Coordinator Restart Recovery
- When the Coordinator starts or restarts, it calls the recovery function provided by **M2** to restore unfinished jobs and keep system state consistent.

## 4. Pseudocode

### Algorithm 1: Periodic Monitoring
```text
function monitor_check_timeouts(now):
    if (now - last_recovery_check) >= check_interval_sec:
        m2_recover_expired_jobs(now)
        last_recovery_check = now

function on_coordinator_restart():
    m2_recover_on_restart() 
```