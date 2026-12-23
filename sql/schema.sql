CREATE TABLE jobs (
    job_id VARCHAR2(36),
    job_type VARCHAR2(31) NOT NULL,
    payload CLOB,
    status VARCHAR2(16) DEFAULT 'PENDING' NOT NULL,
    attempts NUMBER(10) DEFAULT 0 NOT NULL,
    max_retries NUMBER(10) DEFAULT 3 NOT NULL,
    timeout_sec NUMBER(10) DEFAULT 30 NOT NULL,
    created_at TIMESTAMP WITH TIME ZONE DEFAULT SYSTIMESTAMP NOT NULL,
    completed_at TIMESTAMP WITH TIME ZONE,
    result CLOB,
    error_message VARCHAR2(255),
    CONSTRAINT pk_jobs PRIMARY KEY (job_id),
    CONSTRAINT chk_jobs_status CHECK (status IN ('PENDING','RUNNING','COMPLETED','FAILED')),
    CONSTRAINT chk_jobs_attempts CHECK (attempts >= 0),
    CONSTRAINT chk_jobs_retries CHECK (max_retries >= 0),
    CONSTRAINT chk_jobs_timeout CHECK (timeout_sec > 0)
);

CREATE TABLE workers (
    worker_id VARCHAR2(63),
    session_id VARCHAR2(36) NOT NULL,
    hostname VARCHAR2(255) NOT NULL,
    status VARCHAR2(16) DEFAULT 'IDLE' NOT NULL,
    last_heartbeat TIMESTAMP WITH TIME ZONE DEFAULT SYSTIMESTAMP NOT NULL,
    registered_at TIMESTAMP WITH TIME ZONE DEFAULT SYSTIMESTAMP NOT NULL,
    CONSTRAINT pk_workers PRIMARY KEY (worker_id),
    CONSTRAINT uq_workers_session UNIQUE (session_id),
    CONSTRAINT chk_workers_status CHECK (status IN ('IDLE','BUSY','OFFLINE'))
);

CREATE TABLE job_attempts (
    attempt_id VARCHAR2(36),
    job_id VARCHAR2(36) NOT NULL,
    worker_id VARCHAR2(63) NOT NULL,
    session_id VARCHAR2(36) NOT NULL,
    attempt_number NUMBER(10) NOT NULL,
    status VARCHAR2(16) DEFAULT 'RUNNING' NOT NULL,
    started_at TIMESTAMP WITH TIME ZONE DEFAULT SYSTIMESTAMP NOT NULL,
    lease_expires_at TIMESTAMP WITH TIME ZONE NOT NULL,
    finished_at TIMESTAMP WITH TIME ZONE,
    error_message VARCHAR2(255),
    CONSTRAINT pk_job_attempts PRIMARY KEY (attempt_id),
    CONSTRAINT fk_attempts_job FOREIGN KEY (job_id) REFERENCES jobs(job_id),
    CONSTRAINT fk_attempts_worker FOREIGN KEY (worker_id) REFERENCES workers(worker_id),
    CONSTRAINT uq_job_attempt_number UNIQUE (job_id, attempt_number),
    CONSTRAINT chk_attempts_number CHECK (attempt_number > 0),
    CONSTRAINT chk_attempts_status CHECK (status IN ('RUNNING','COMPLETED','FAILED','EXPIRED'))
);
