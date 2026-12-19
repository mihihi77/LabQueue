CREATE UNIQUE INDEX uq_active_job_attempt ON job_attempts (
    CASE WHEN status = 'RUNNING' THEN job_id END
);
CREATE UNIQUE INDEX uq_active_worker_attempt ON job_attempts (
    CASE WHEN status = 'RUNNING' THEN worker_id END
);
CREATE INDEX idx_jobs_status_created ON jobs(status, created_at);
CREATE INDEX idx_workers_heartbeat ON workers(status, last_heartbeat);
CREATE INDEX idx_attempts_lease ON job_attempts(status, lease_expires_at);
CREATE INDEX idx_attempts_job ON job_attempts(job_id);
CREATE INDEX idx_attempts_worker ON job_attempts(worker_id);
