<!--
Project-wide implementation contract, module ownership, and phase deadlines.
-->

# LabQueue — Project Specification and Implementation Contract

**Full project title:** Fault-Tolerant Distributed Job Queue for Lab Workers  
**Course:** Operating Systems, Vietnamese-German University (VGU)  
**Team:** 5 members  
**Final submission:** 25 December 2026 (official submission hour to be confirmed)  
**Specification revision:** 1.0 — 17 December 2026  
**Status:** Proposed consolidated contract; implementation and environment readiness are not yet verified.

## 0. Instructions for Codex and other contributors

This document is the project-wide source of truth for the planned implementation. Place it at the root of the Git repository as `PROJECT_SPEC.md`. Read it before modifying any source file.

- Inspect the actual repository, existing headers, SQL scripts, README, Makefile and applicable AGENTS.md before coding. Preserve working implementations and do not overwrite teammates' work. This specification describes the target, not the current state of the repository.
- Identify the requested member role and phase. Work only on the requested module and its owned files. Do not implement the whole application or change another member's files unless explicitly asked.
- If an existing public contract differs from this specification, report the conflicting signatures/behavior and propose the smallest compatible resolution before changing it. All affected owners must agree on incompatible changes.
- In Phase 1, create headers, designs and the two prescribed proofs of concept. Production implementation starts in Phase 2. Do not claim a phase is complete without its exit criteria.
- Use the exact interfaces, protocol, state transitions and limits below. Prefer a small, testable solution to a framework rewrite.
- Give clear file-by-file changes, tests performed, known limitations, and unresolved prerequisites. Never fabricate test results or benchmark values.
- Never commit database credentials, local environment files, binaries, core dumps or secrets. Do not run destructive SQL against shared/course databases without explicit authorization.
- The team has selected C and Oracle for this plan. Confirm any lecturer requirements, permitted dependencies and actual Oracle connection details with the team. If Oracle is inaccessible, keep the database abstraction, prototype with a clearly labeled mock for local development, report the blocker, and obtain approval before changing the final storage technology.

## 1. Problem, objectives and scope

A computer laboratory has multiple worker processes or computers available to execute computational jobs submitted by users. A central coordinator maintains a persistent queue, assigns jobs to available workers, and receives their results. Worker processes, connections, and the coordinator can fail independently.

The goal is to demonstrate process management, IPC, network sockets, multithreading, scheduling, synchronization, failure detection and recovery in C. The project is not an operating-system kernel or a general remote shell.

### Functional requirements

| ID | Required behavior |
|---|---|
| FR01 | A CLI client submits a predefined computational task with validated parameters. |
| FR02 | Each accepted job has a persistent, unique ID and starts in PENDING state. |
| FR03 | Multiple workers register, receive independent session IDs and request jobs. |
| FR04 | The scheduler assigns pending jobs in FIFO order, transactionally, with at most one active attempt per job and worker. |
| FR05 | Each worker executes jobs in a separate child process and collects its result via a pipe. Multiple workers execute jobs concurrently. |
| FR06 | Workers send periodic heartbeats while idle and busy. |
| FR07 | The coordinator detects expired sessions/leases and requeues unfinished jobs while retries remain. |
| FR08 | Each failed or timed-out attempt is recorded; retry limits are enforced. |
| FR09 | Only the current valid session and attempt can commit a result or failure. Old attempts cannot overwrite newer results. |
| FR10 | The client queries individual jobs, paginated jobs and paginated workers. |
| FR11 | Jobs, results and attempt history survive a coordinator restart; unfinished attempts are recovered before serving traffic. |
| FR12 | System events are logged and failure recovery is reproducibly testable. |

### Nonfunctional requirements

- Linux, C17, no arbitrary code/shell command execution from submitted jobs.
- Correctness: atomic assignment, transactional state transitions, bounded inputs, thread-safe database access, resource cleanup.
- Reliability: no acknowledged submission is lost solely because a worker or coordinator process crashes, assuming Oracle committed successfully and remains durable.
- Delivery semantics: bounded-retry, at-least-once-style execution; duplicate actual computation is possible during failure recovery. This is NOT a guarantee that every job executes or succeeds. A job can exhaust attempts even when a worker crashes before starting computation.
- Portability target: GNU/Linux on typical student machines (Arch or Ubuntu). Document tested dependencies and versions.
- Security: trusted isolated lab network only; session IDs distinguish incarnations, not authenticated identities. No production-grade authentication or encryption.
- Observability: job ID, attempt ID, worker ID, timestamp and outcome in logs where applicable; never log passwords or full session tokens.
- Time to recover: with a 9-second inactivity threshold and 1-second monitor period, expiration should ordinarily be observed within roughly 9–10 seconds after the last successful heartbeat, plus scheduling/database latency. Measure this; do not promise a hard upper bound.
- Out of scope: GUI/ncurses unless time remains, priority scheduling, job cancellation API, coordinator replication/leader election, TLS, arbitrary remote commands, heterogeneous resource scheduling, distributed transactions across database servers.

## 2. Architecture and technology

| Layer | Choice |
|---|---|
| Application language | C17 (GCC or Clang), POSIX interfaces on Linux |
| Networking | TCP sockets; compact UTF-8 JSON terminated by LF |
| JSON library | cJSON |
| Coordinator concurrency | pthreads; bounded concurrent connections; separate monitor thread |
| Scheduling | Pull-based FIFO, one active job per worker |
| Worker execution | fork(), pipe(), waitpid(), signals; optional dedicated task executable via exec() |
| Timekeeping | Oracle SYSTIMESTAMP for persisted leases; CLOCK_MONOTONIC for process durations |
| Database | Oracle Database; SQL Developer for DDL and inspection |
| Native database driver | ODPI-C preferred (Oracle Instant Client required); OCI if agreed |
| Build and tests | Makefile, shell integration scripts, C unit tests; GDB/ASan/UBSan where compatible |
| Version control | GitHub, main/develop/feature branches |
| UI | CLI (three main executables: coordinator, worker, client) |

```mermaid
flowchart TD
    U[Client CLI] -->|TCP JSON RPC| C[Coordinator]
    W1[Worker 1] <-->|TCP JSON RPC| C
    W2[Worker 2] <-->|TCP JSON RPC| C
    WN[Worker N] <-->|TCP JSON RPC| C
    C --> N[Network request handlers]
    N --> S[Scheduler and registry]
    C --> M[Failure monitor thread]
    S --> D[Serialized database access]
    M --> D
    D -->|ODPI-C or OCI| O[(Oracle Database)]
    W1 --> P1[Child process]
    W2 --> P2[Child process]
    WN --> PN[Child process]
```

- Only the coordinator connects to Oracle. Clients and workers do not need Oracle credentials or libraries.
- Oracle is the authoritative source of job, session, lease and worker state. Avoid maintaining conflicting permanent state in an in-memory registry.
- The coordinator is one server process plus concurrent handler threads and a monitor thread. A bounded thread-per-connection implementation is adequate; a thread pool is optional.
- For the MVP, each RPC opens one TCP connection, sends exactly one request, receives exactly one response, then closes. No unsolicited server messages; workers pull assignments.
- Deploy all executables on one Linux host initially. Demonstrate workers on separate machines if feasible, using the coordinator's reachable lab IP and a firewall limited to the trusted network.
- Only one coordinator may operate against the project schema at a time; the database is a single point of failure. Restart recovery does not provide uninterrupted availability during an outage.

## 3. Repository structure and file ownership

```text
labqueue/
├── PROJECT_SPEC.md                 # M1
├── README.md                       # M1 initially, M5 final usage sections
├── Makefile                        # M1
├── .gitignore                      # M1
├── .env.example                    # M1, M2 reviews DB keys
├── include/
│   ├── models.h                    # M1
│   ├── config.h                    # M1
│   ├── protocol.h                  # M1
│   ├── network.h                   # M1
│   ├── server.h                    # M1
│   ├── registry.h                  # M1
│   ├── database.h                  # M2
│   ├── scheduler.h                 # M2
│   ├── worker.h                    # M3
│   ├── executor.h                  # M3
│   ├── heartbeat.h                 # M3
│   ├── tasks.h                     # M3
│   ├── monitor.h                   # M4
│   ├── recovery.h                  # M4
│   └── client.h                    # M5
├── src/
│   ├── coordinator/
│   │   ├── main.c                  # M1
│   │   ├── server.c                # M1
│   │   ├── registry.c              # M1
│   │   ├── scheduler.c             # M2
│   │   ├── monitor.c               # M4
│   │   └── recovery.c              # M4
│   ├── common/
│   │   ├── network.c               # M1
│   │   ├── protocol.c              # M1
│   │   └── logger.c                # M1 (optional helper)
│   ├── database/
│   │   └── database.c              # M2
│   ├── worker/
│   │   ├── main.c                  # M3
│   │   ├── executor.c              # M3
│   │   └── heartbeat.c             # M3
│   ├── tasks/
│   │   ├── tasks.c                 # M3, shared validation/dispatch
│   │   ├── prime.c                 # M3
│   │   ├── sleep.c                 # M3
│   │   └── fail.c                  # M3
│   └── client/
│       └── main.c                  # M5
├── sql/
│   ├── schema.sql                  # M2
│   └── indexes.sql                 # M2
├── tests/
│   ├── poc/
│   │   ├── test_oracle.c           # M2
│   │   └── test_executor.c         # M3
│   ├── unit/                      # subsystem owners
│   ├── integration/               # M5
│   └── fault_injection/            # M4 + M5
├── docs/
│   ├── architecture.md             # M1
│   ├── protocol.md                 # M1
│   ├── database.md                 # M2
│   ├── worker.md                   # M3
│   ├── job-types.md                # M3
│   ├── fault-tolerance.md           # M4
│   ├── cli.md                      # M5
│   ├── test-plan.md                # M5
│   ├── benchmark-plan.md           # M5
│   └── diagrams/                   # ERD M2; lifecycle/recovery M4
├── bin/                            # generated, ignored
└── build/                          # generated, ignored
```

File paths are target conventions. Do not rename existing equivalent files unilaterally. Empty directories may contain .gitkeep until they contain tracked source files.

| Member | Role | Branch |
|---|---|---|
| M1 | Project lead, shared models/protocol/network, coordinator, integration | feature/coordinator |
| M2 | Database and transactional scheduler | feature/database |
| M3 | Worker execution, child process and tasks, heartbeat sender | feature/worker |
| M4 | Failure monitor, recovery policy and failure testing | feature/recovery |
| M5 | CLI, integration testing, benchmarks and user documentation | feature/client |

Ownership rules: each member maintains their assigned files. All may include public headers. Public signature, schema or wire-protocol changes require approval by affected members. M1 reviews shared files, M2 owns every Oracle state mutation, M4 defines the recovery policy, and M5 verifies behavior independently.

## 4. Shared code contracts

### 4.1 models.h (M1)

```c
#ifndef LABQUEUE_MODELS_H
#define LABQUEUE_MODELS_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define LQ_ID_CAP           37
#define LQ_WORKER_ID_CAP    64
#define LQ_HOSTNAME_CAP     256
#define LQ_JOB_TYPE_CAP     32
#define LQ_PAYLOAD_CAP      2048
#define LQ_RESULT_CAP       1024
#define LQ_ERROR_CAP        256

typedef enum {
    LQ_OK = 0,
    LQ_NO_JOB = 1,
    LQ_IN_PROGRESS = 2,
    LQ_ERR_INVALID = -1,
    LQ_ERR_NETWORK = -2,
    LQ_ERR_DATABASE = -3,
    LQ_ERR_NOT_FOUND = -4,
    LQ_ERR_STALE = -5,
    LQ_ERR_TIMEOUT = -6,
    LQ_ERR_INTERNAL = -7,
    LQ_ERR_CONFLICT = -8
} LqStatus;

typedef enum {
    JOB_PENDING,
    JOB_RUNNING,
    JOB_COMPLETED,
    JOB_FAILED
} JobStatus;

typedef enum {
    WORKER_IDLE,
    WORKER_BUSY,
    WORKER_OFFLINE
} WorkerStatus;

typedef struct {
    char job_type[LQ_JOB_TYPE_CAP];
    char payload[LQ_PAYLOAD_CAP];
    unsigned int max_retries;
    unsigned int timeout_sec;
} JobSpec;

typedef struct {
    char worker_id[LQ_WORKER_ID_CAP];
    char session_id[LQ_ID_CAP];
} WorkerSession;

typedef struct {
    char job_id[LQ_ID_CAP];
    char attempt_id[LQ_ID_CAP];
    char worker_id[LQ_WORKER_ID_CAP];
    JobSpec spec;
    JobStatus status;
    unsigned int attempts;
    char result[LQ_RESULT_CAP];
    char error[LQ_ERROR_CAP];
} Job;

typedef struct {
    char worker_id[LQ_WORKER_ID_CAP];
    char hostname[LQ_HOSTNAME_CAP];
    WorkerStatus status;
    char current_job_id[LQ_ID_CAP];
    int64_t last_heartbeat;
} WorkerInfo;

typedef struct {
    bool success;
    int exit_code;
    char result[LQ_RESULT_CAP];
    char error[LQ_ERROR_CAP];
} ExecutionResult;

typedef struct {
    size_t workers_offline;
    size_t jobs_requeued;
    size_t jobs_failed;
} RecoveryStats;

#endif
```

String capacities include the terminating NUL and describe bytes, not characters. Zero-initialize structs. No truncation of IDs, payloads or results: reject oversize values. Job IDs, attempt IDs and session IDs are opaque strings, generated by the coordinator/database as lowercase 32-character hexadecimal Oracle RAWTOHEX(SYS_GUID()) values; buffers also accommodate UUID strings if a future team decision changes generation. A worker ID is a case-sensitive ASCII identifier of 1–63 bytes using letters, numbers, underscores, periods and hyphens. Request IDs are client-generated correlation strings of 1–36 ASCII bytes. They are not idempotency keys.

### 4.2 config.h (M1)

```c
#ifndef LABQUEUE_CONFIG_H
#define LABQUEUE_CONFIG_H

#define DEFAULT_HOST "127.0.0.1"
#define DEFAULT_PORT 8080
#define HEARTBEAT_INTERVAL_SEC 3
#define WORKER_TIMEOUT_SEC 9
#define MONITOR_INTERVAL_SEC 1
#define JOB_POLL_INTERVAL_SEC 1
#define DEFAULT_MAX_RETRIES 3
#define DEFAULT_JOB_TIMEOUT_SEC 30
#define MAX_MESSAGE_SIZE 65536
#define MAX_PAGE_SIZE 20
#define MAX_CONNECTIONS 64
#define NETWORK_TIMEOUT_SEC 2

/* Clarified input bounds for the MVP. */
#define MAX_RETRIES 10
#define MAX_JOB_TIMEOUT_SEC 300
#define MAX_LIST_OFFSET 1000000

#endif
```

Host and port are configurable via CLI. Job retries and timeout are supplied per job, with defaults above. Heartbeat, monitor and connection timings may be configured centrally at build time; do not let worker and coordinator disagree on defaults. Validate positive intervals and a worker timeout longer than the heartbeat interval plus ordinary RPC delays.

### 4.3 Public API table (exact signatures)

Each header has unique include guards and includes the required dependency headers. cJSON inclusion must use the same include path/build flags in all modules. Opaque types expose no internal driver or thread implementation.

| File | Signature / declaration | Owner |
|---|---|---|
| network.h | `int net_connect(const char *host, uint16_t port);` | M1 |
| network.h | `LqStatus net_send_json(int fd, const cJSON *message);` | M1 |
| network.h | `LqStatus net_recv_json(int fd, cJSON **out);` | M1 |
| protocol.h | `LqStatus protocol_validate(const cJSON *message);` | M1 |
| protocol.h | `LqStatus protocol_rpc(const char *host, uint16_t port, const cJSON *request, cJSON **response);` | M1 |
| server.h | `LqStatus server_run(Db *db, uint16_t port);` | M1 |
| registry.h | `LqStatus registry_register(Db *db, const char *worker_id, const char *hostname, WorkerSession *out);` | M1 |
| database.h | `typedef struct Db Db;` | M2 |
| database.h | `typedef struct { const char *username; const char *password; const char *connect_string; } DbConfig;` | M2 |
| database.h | `LqStatus db_open(Db **out, const DbConfig *config);` | M2 |
| database.h | `void db_close(Db *db);` | M2 |
| database.h | `LqStatus db_submit_job(Db *db, const JobSpec *spec, Job *out);` | M2 |
| database.h | `LqStatus db_get_job(Db *db, const char *job_id, Job *out);` | M2 |
| database.h | `LqStatus db_register_worker(Db *db, const char *worker_id, const char *hostname, WorkerSession *out);` | M2 |
| database.h | `LqStatus db_update_heartbeat(Db *db, const WorkerSession *session);` | M2 |
| database.h | `LqStatus db_complete_job(Db *db, const WorkerSession *session, const char *job_id, const char *attempt_id, const char *result);` | M2 |
| database.h | `LqStatus db_fail_job(Db *db, const WorkerSession *session, const char *job_id, const char *attempt_id, const char *error);` | M2 |
| database.h | `LqStatus db_recover_expired(Db *db, RecoveryStats *out);` | M2 |
| database.h | `LqStatus db_recover_on_startup(Db *db, RecoveryStats *out);` | M2 |
| database.h | `LqStatus db_list_jobs(Db *db, size_t offset, size_t limit, Job *out, size_t *count);` | M2 |
| database.h | `LqStatus db_list_workers(Db *db, size_t offset, size_t limit, WorkerInfo *out, size_t *count);` | M2 |
| scheduler.h | `LqStatus scheduler_claim_job(Db *db, const WorkerSession *session, Job *out);` | M2 |
| worker.h | `LqStatus worker_run(const char *host, uint16_t port, const char *worker_id);` | M3 |
| executor.h | `typedef struct Execution Execution;` | M3 |
| executor.h | `LqStatus executor_start(const Job *job, Execution **out);` | M3 |
| executor.h | `LqStatus executor_poll(Execution *execution, ExecutionResult *out);` | M3 |
| executor.h | `void executor_cancel(Execution *execution);` | M3 |
| executor.h | `void executor_destroy(Execution *execution);` | M3 |
| heartbeat.h | `LqStatus heartbeat_send(const char *host, uint16_t port, const WorkerSession *session);` | M3 |
| tasks.h | `LqStatus task_validate(const JobSpec *spec);` | M3 |
| tasks.h | `LqStatus task_execute(const JobSpec *spec, ExecutionResult *out);` | M3 |
| monitor.h | `typedef struct Monitor Monitor;` | M4 |
| monitor.h | `LqStatus monitor_start(Db *db, Monitor **out);` | M4 |
| monitor.h | `void monitor_stop(Monitor *monitor);` | M4 |
| recovery.h | `LqStatus recovery_scan(Db *db, RecoveryStats *out);` | M4 |
| recovery.h | `LqStatus recovery_on_startup(Db *db, RecoveryStats *out);` | M4 |
| client.h | `typedef struct { char host[LQ_HOSTNAME_CAP]; uint16_t port; } ClientConfig;` | M5 |
| client.h | `int client_run(int argc, char **argv);` | M5 |
| client.h | `LqStatus client_submit(const ClientConfig *config, const JobSpec *spec, char job_id[LQ_ID_CAP]);` | M5 |
| client.h | `LqStatus client_get_status(const ClientConfig *config, const char *job_id, Job *out);` | M5 |
| client.h | `LqStatus client_list_jobs(const ClientConfig *config, size_t offset, size_t limit);` | M5 |
| client.h | `LqStatus client_list_workers(const ClientConfig *config, size_t offset, size_t limit);` | M5 |

Dependencies: models.h is standalone. network.h and protocol.h include models.h and cJSON; database.h includes models.h; scheduler.h, server.h, registry.h, monitor.h and recovery.h include database.h; worker.h, executor.h, heartbeat.h, tasks.h and client.h include models.h. Private helpers may be added by their owning module. M2 may implement the scheduler wrapper on top of a private DB claim function; avoid duplicate locks.

### 4.4 Return values, ownership and lifecycle

- LQ_OK means the requested operation succeeded; DB mutations have committed before success is returned. LQ_NO_JOB is a normal scheduler outcome. LQ_IN_PROGRESS is a normal executor poll result.
- LQ_ERR_INVALID: malformed arguments, unsupported or out-of-range inputs; LQ_ERR_NETWORK: transport or invalid remote response; LQ_ERR_DATABASE: Oracle failure; LQ_ERR_NOT_FOUND: unknown job; LQ_ERR_STALE: invalid/expired session or attempt; LQ_ERR_TIMEOUT: bounded transport timeout; LQ_ERR_INTERNAL: local infrastructure failure; LQ_ERR_CONFLICT: active worker ID or a BUSY worker requesting another job.
- net_connect returns a valid connected FD (>=0) or -1 with errno. Caller closes it. Other functions must not close caller-owned sockets except protocol_rpc, which owns its entire connection.
- net_recv_json and protocol_rpc initialize output to NULL; on success they transfer an allocated cJSON object to the caller, which calls cJSON_Delete. protocol_rpc returns LQ_OK for a well-formed response including server ERROR or NO_JOB; caller validates type and maps server error code. No response object on transport/parse failure.
- Input pointers are borrowed for the duration of the call; no transfer. Output structs are caller-allocated. On non-success do not use the output, except explicitly documented return cases. List arrays hold at least limit elements; count is actual returned count, zero on failure. Strings and structs never borrow unowned driver buffers.
- db_open, executor_start and monitor_start allocate opaque contexts, set output pointer NULL on failure, and clean up partial initialization. Their matching close/destroy/stop functions release resources once. Document any additional lifecycle restrictions.
- executor_poll returns LQ_IN_PROGRESS if still running, LQ_OK with ExecutionResult when the child terminates or is timed out, negative only for executor infrastructure failures. Task failure is indicated by success=false, not a transport/database error.
- executor_cancel terminates/reaps a live child; executor_destroy also ensures any still-running child is cleaned up before freeing. Completion must not leave zombie processes or leaked FDs.
- Db is shared by coordinator handlers and monitor. db_close is called only after accepting stops and all threads using Db have joined. monitor_stop joins its own thread and does not close Db.
- Shared C coding style: snake_case filenames/functions/variables, PascalCase type names, UPPER_CASE macros, four spaces, check system/library call results, use safe bounded formatting, avoid mutable globals, and clean resources on every error path.

## 5. TCP/JSON protocol

### 5.1 Transport

One request and one response per TCP connection. Use compact JSON UTF-8, followed by exactly LF (newline). Maximum serialized JSON body is 65,536 bytes excluding delimiter. Read until LF with a capped buffer, reject overflow/embedded NUL/trailing non-JSON text, handle partial sends/receives and EINTR, and do not treat recv() boundaries as messages. Close after one response; pipelining and persistent sessions on a socket are not supported. Multiple coalesced frames are a protocol violation (never dispatch additional requests). LF inside JSON strings must be escaped.

Use bounded connect/read/write operations. For a numeric lab IP or localhost, a monotonic end-to-end socket deadline of about NETWORK_TIMEOUT_SEC per RPC is the target; use nonblocking connect, poll, SO_ERROR, and deadline-aware send/recv loops. DNS resolution may not share this deadline; prefer numeric IPs during testing. Prevent SIGPIPE from terminating a process (e.g., MSG_NOSIGNAL). Accepted connections have read/write deadlines and bounded handler count. Close descriptors on all exits. For malformed inputs with an identifiable valid request_id, send ERROR; when impossible, send ERROR with request_id null if safe, otherwise close. Never invent a corresponding ID.

Use case-sensitive cJSON lookups; reject duplicate object keys, nonfinite or non-integral numbers where integer required, incorrect types, NUL escapes that would truncate C strings, and oversized fields. Do not use cJSON_GetErrorPtr in concurrent handlers or change global JSON allocation/locale settings during operation.

### 5.2 Request and response schemas

Every valid message is a JSON object with a type and request_id. Responses echo the request_id exactly. Use uppercase message type and status strings.

| Request type | Required fields in addition to type, request_id | Success response |
|---|---|---|
| REGISTER | worker_id:string, hostname:string | ACK + session_id |
| SUBMIT_JOB | job_type:string, payload:object, max_retries:integer 0..10, timeout_sec:integer 1..300 | ACK + job_id |
| REQUEST_JOB | worker_id, session_id | ASSIGN_JOB + assignment fields OR NO_JOB |
| HEARTBEAT | worker_id, session_id | ACK |
| JOB_COMPLETE | worker_id, session_id, job_id, attempt_id, result:string | ACK |
| JOB_FAILED | worker_id, session_id, job_id, attempt_id, error:string | ACK |
| GET_STATUS | job_id | ACK + job:object |
| LIST_JOBS | offset:integer 0..1000000, limit:integer 1..20 | ACK + jobs:array, count:integer |
| LIST_WORKERS | offset:integer 0..1000000, limit:integer 1..20 | ACK + workers:array, count:integer |

Optional input defaults are applied by the CLI before encoding; wire messages carry all required fields. All IDs are strings. Requests containing unknown type or unexpected fields are rejected. Client verifies correlated ID and expected response type/schema.

Server error:
```json
{"type":"ERROR","request_id":"req-001","code":-1,"message":"invalid job parameters"}
```

Registration:
```json
{"type":"REGISTER","request_id":"req-001","worker_id":"worker-01","hostname":"lab-pc-01"}
{"type":"ACK","request_id":"req-001","session_id":"11111111111111111111111111111111"}
```

Submission:
```json
{"type":"SUBMIT_JOB","request_id":"req-002","job_type":"prime_count","payload":{"limit":1000000},"max_retries":3,"timeout_sec":30}
{"type":"ACK","request_id":"req-002","job_id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}
```

Assignment:
```json
{"type":"REQUEST_JOB","request_id":"req-003","worker_id":"worker-01","session_id":"11111111111111111111111111111111"}
{"type":"ASSIGN_JOB","request_id":"req-003","job_id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","attempt_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","job_type":"prime_count","payload":{"limit":1000000},"attempts":1,"max_retries":3,"timeout_sec":30}
```

Empty queue:
```json
{"type":"NO_JOB","request_id":"req-003"}
```

Heartbeat:
```json
{"type":"HEARTBEAT","request_id":"req-004","worker_id":"worker-01","session_id":"11111111111111111111111111111111"}
{"type":"ACK","request_id":"req-004"}
```

Completion:
```json
{"type":"JOB_COMPLETE","request_id":"req-005","worker_id":"worker-01","session_id":"11111111111111111111111111111111","job_id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","attempt_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","result":"{\"count\":78498}"}
{"type":"ACK","request_id":"req-005"}
```

Failure:
```json
{"type":"JOB_FAILED","request_id":"req-006","worker_id":"worker-01","session_id":"11111111111111111111111111111111","job_id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","attempt_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","error":"intentional task failure"}
```

A stale completion/failure or heartbeat returns ERROR with code -5. Unknown job query returns -4. Conflicting active registration or BUSY claim returns -8. General worker result ACK is identical to heartbeat ACK.

### 5.3 Query output serialization

`GET_STATUS` ACK includes a job object with these fields:

```json
{
  "type":"ACK",
  "request_id":"req-007",
  "job":{
    "job_id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    "attempt_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
    "worker_id":"worker-01",
    "job_type":"prime_count",
    "payload":{"limit":1000000},
    "status":"COMPLETED",
    "attempts":1,
    "max_retries":3,
    "timeout_sec":30,
    "result":"{\"count\":78498}",
    "error":""
  }
}
```

Pending jobs show empty worker_id and attempt_id (no active assignment). Running jobs show the active attempt; terminal jobs may show the latest attempt and its worker for history. Empty result/error strings represent absent fields. Result is always JSON text encoded as a JSON string, not a nested object; payload is always an object on the wire and compact serialized JSON inside JobSpec.payload.

LIST_JOBS returns the same job objects in jobs[]; count is the length of this page. LIST_WORKERS returns workers[] objects with worker_id, hostname, status, current_job_id (empty if no active job), last_heartbeat (integer Unix epoch seconds, UTC). Do not expose session IDs on query endpoints. Sort jobs by created_at ascending then job_id; workers by worker_id ascending. Pagination is not a snapshot across concurrent changes. Stop at page size and body size; return fewer than limit if needed to fit MAX_MESSAGE_SIZE. Do not truncate objects.

### 5.4 Ambiguous network outcomes

A request ID correlates a reply; the MVP does not implement durable deduplication. Never transparently resend SUBMIT_JOB after an uncertain response; tell the user submission outcome is unknown and inspect existing jobs. For workers, conservatively terminate the current session locally (stop heartbeats; cancel/reap child; exit nonzero) on an ambiguous REGISTER, REQUEST_JOB, HEARTBEAT, JOB_COMPLETE or JOB_FAILED RPC failure or failed commit response. If a claim committed but its reply was lost, that session will expire and its undispatched attempt is recovered; a worker must not keep renewing a lease for an assignment it did not receive. If a completion committed but its reply was lost, the completed result remains durable. Stale session/attempt responses similarly stop local work. Restart with the same worker ID only after recovery marks the old session OFFLINE. Automatic reconnection is optional; no silent duplicate submissions or assignments.

## 6. Oracle database design (M2)

Oracle SQL Developer is a client, not the database server. A real Oracle Database instance, schema privileges and Oracle Client libraries are required. Use a dedicated project schema. Read environment variables DB_USER, DB_PASSWORD and DB_CONNECT_STRING in coordinator main and build DbConfig. Example connect string: localhost:1521/FREEPDB1; actual service/host depend on the team's instance. Do not hardcode credentials. .env.example contains placeholders; document how to export them safely.

### 6.1 Schema target

Use the following DDL as the canonical starting point in sql/schema.sql and verify on the team's Oracle version. Fixed-size C-compatible data use byte length semantics; CLOB payload/result enforce the C byte capacities in the application and require explicit bounded driver reads. All ID foreign keys refer to immutable identities, not rotating sessions. Database NULL maps to empty C strings for absent values.

```sql
CREATE TABLE jobs (
    job_id VARCHAR2(36 BYTE) PRIMARY KEY,
    job_type VARCHAR2(31 BYTE) NOT NULL,
    payload CLOB NOT NULL,
    status VARCHAR2(16 BYTE) DEFAULT 'PENDING' NOT NULL,
    attempts NUMBER(10,0) DEFAULT 0 NOT NULL,
    max_retries NUMBER(10,0) DEFAULT 3 NOT NULL,
    timeout_sec NUMBER(10,0) DEFAULT 30 NOT NULL,
    created_at TIMESTAMP WITH TIME ZONE DEFAULT SYSTIMESTAMP NOT NULL,
    completed_at TIMESTAMP WITH TIME ZONE,
    result CLOB,
    error_message VARCHAR2(255 BYTE),
    CONSTRAINT ck_jobs_status CHECK (status IN ('PENDING','RUNNING','COMPLETED','FAILED')),
    CONSTRAINT ck_jobs_attempts CHECK (attempts >= 0 AND attempts <= max_retries + 1),
    CONSTRAINT ck_jobs_retries CHECK (max_retries BETWEEN 0 AND 10),
    CONSTRAINT ck_jobs_timeout CHECK (timeout_sec BETWEEN 1 AND 300)
);

CREATE TABLE workers (
    worker_id VARCHAR2(63 BYTE) PRIMARY KEY,
    session_id VARCHAR2(36 BYTE) NOT NULL UNIQUE,
    hostname VARCHAR2(255 BYTE) NOT NULL,
    status VARCHAR2(16 BYTE) DEFAULT 'IDLE' NOT NULL,
    last_heartbeat TIMESTAMP WITH TIME ZONE DEFAULT SYSTIMESTAMP NOT NULL,
    registered_at TIMESTAMP WITH TIME ZONE DEFAULT SYSTIMESTAMP NOT NULL,
    CONSTRAINT ck_workers_status CHECK (status IN ('IDLE','BUSY','OFFLINE'))
);

CREATE TABLE job_attempts (
    attempt_id VARCHAR2(36 BYTE) PRIMARY KEY,
    job_id VARCHAR2(36 BYTE) NOT NULL REFERENCES jobs(job_id),
    worker_id VARCHAR2(63 BYTE) NOT NULL REFERENCES workers(worker_id),
    session_id VARCHAR2(36 BYTE) NOT NULL,
    attempt_number NUMBER(10,0) NOT NULL,
    status VARCHAR2(16 BYTE) NOT NULL,
    started_at TIMESTAMP WITH TIME ZONE DEFAULT SYSTIMESTAMP NOT NULL,
    lease_expires_at TIMESTAMP WITH TIME ZONE NOT NULL,
    finished_at TIMESTAMP WITH TIME ZONE,
    error_message VARCHAR2(255 BYTE),
    CONSTRAINT uq_job_attempt_num UNIQUE (job_id, attempt_number),
    CONSTRAINT ck_attempt_number CHECK (attempt_number >= 1),
    CONSTRAINT ck_attempt_status CHECK (status IN ('RUNNING','COMPLETED','FAILED','EXPIRED'))
);
```

sql/indexes.sql:
```sql
CREATE UNIQUE INDEX uq_active_job_attempt
ON job_attempts (CASE WHEN status = 'RUNNING' THEN job_id END);

CREATE UNIQUE INDEX uq_active_worker_attempt
ON job_attempts (CASE WHEN status = 'RUNNING' THEN worker_id END);

CREATE INDEX ix_pending_jobs ON jobs (status, created_at, job_id);
CREATE INDEX ix_worker_heartbeat ON workers (status, last_heartbeat);
CREATE INDEX ix_attempt_lease ON job_attempts (status, lease_expires_at);
CREATE INDEX ix_attempt_worker ON job_attempts (worker_id);
```

The unique (job_id, attempt_number) constraint already provides a job_id-leading index. Conditional unique indexes enforce one active attempt per job and worker. A session ID is retained in workers when offline for diagnostics, but its offline state makes it invalid; registration rotates it. Historical attempt session IDs are not a foreign key to workers.session_id because it changes.

```mermaid
erDiagram
    JOBS ||--o{ JOB_ATTEMPTS : has
    WORKERS ||--o{ JOB_ATTEMPTS : executes
    JOBS {
        string job_id PK
        string job_type
        string status
        int attempts
        int max_retries
        int timeout_sec
        string payload
        string result
    }
    WORKERS {
        string worker_id PK
        string session_id UK
        string hostname
        string status
        timestamp last_heartbeat
    }
    JOB_ATTEMPTS {
        string attempt_id PK
        string job_id FK
        string worker_id FK
        string session_id
        int attempt_number
        string status
        timestamp lease_expires_at
    }
```

### 6.2 Persistence and transaction rules

- MVP uses one ODPI-C connection in private Db protected by a single mutex. Initialize driver in its supported threaded mode as appropriate; serialize all driver operations, statements, fetches, and each complete transaction. No public method calls another locking public method while holding this nonrecursive mutex. Private helpers may assume it is held. Do not hold the lock during network sends or monitor sleeps.
- No DML auto-commit between steps of multi-table transactions. Use bind variables, check errors and affected row counts, copy data safely, commit once after success, rollback on any failure. Release statements and LOB handles. If commit outcome is ambiguous, report database error and do not claim rollback certainly undid it; stop/reconnect safely rather than reusing an uncertain transaction state.
- Acknowledgments are sent only after successful commit. Database errors are safely mapped to LQ_ERR_DATABASE and logged without credentials. The schema is initialized explicitly by M2 via SQL Developer; coordinator startup does not drop/recreate tables.
- Use database time (SYSTIMESTAMP) for session expiration and lease comparisons. Capture database time within the transaction, after acquiring the lock. Set/renew lease as current DB time plus 9 seconds; expire when current time >= deadline. Use NUMTODSINTERVAL for seconds. Query epochs consistently in UTC.
- Worker validity: status IDLE or BUSY, matching session ID, database time strictly earlier than last_heartbeat + timeout; for an active attempt also require matching session and unexpired lease.
- All normal status and recovery changes commit through M2's database functions. M1 registry is a thin wrapper, and M4 never directly edits Oracle tables.
- A single coordinator and exclusively managed project schema are required for the in-process mutex design. If adding multiple coordinator processes or pooled writers, redesign transaction locking; the current plan is not safe for that unsupported deployment.

### 6.3 Required database operations

**db_submit_job:** validate spec, generate unique ID, insert PENDING, attempts=0, commit, return full Job. Acknowledge only after commit.

**db_register_worker:** if worker_id does not exist, create IDLE session with fresh session_id and heartbeat; if OFFLINE, rotate session_id, update hostname/timestamp and mark IDLE. Reject any non-OFFLINE row with LQ_ERR_CONFLICT, including expired sessions not yet recovered. No active attempt may remain for a newly registered worker.

**db_update_heartbeat:** verify current session and expiration before renewing. Reject an already expired session or active lease even if monitor has not yet scanned it. Update worker timestamp and active attempt lease in the same transaction. Do not extend the independent worker-side execution timeout.

**scheduler_claim_job:** validate registered session and worker IDLE. A BUSY worker gets LQ_ERR_CONFLICT. Select oldest eligible PENDING job by created_at, job_id. If none, return LQ_NO_JOB (release transaction/lock cleanly). Atomically generate attempt_id, increment jobs.attempts, insert RUNNING attempt, set job RUNNING and worker BUSY, initialize lease, commit, and return Job. Clear old job result/error when starting a new attempt; preserve prior attempt rows. An assignment is not sent until commit succeeds.

**db_complete_job:** verify session, lease, job/attempt identity and RUNNING states in the same transaction. Mark attempt COMPLETED and finished_at, job COMPLETED with result and completed_at, worker IDLE. Clear error. Reject stale completion without mutating newer assignment.

**db_fail_job:** same validation as completion; mark attempt FAILED, record reason/finished_at, mark worker IDLE. If attempts < 1 + max_retries set job PENDING; else terminal FAILED with completed_at. Store most recent error. Commit all changes together.

**db_recover_expired:** find expired non-OFFLINE workers and RUNNING attempts with expired leases. In one serialized transaction, mark affected workers OFFLINE, mark associated RUNNING attempts EXPIRED, and requeue jobs with remaining retry budget or mark FAILED. Record reason, terminal completed_at where relevant, and RecoveryStats. Handle expired idle workers with no job. Repeated scans are idempotent; only RUNNING attempts transition. Recover a still-RUNNING attempt that has expired even if the session row is inconsistent; log invariant violations and ensure fencing. No worker is assigned directly by recovery.

**db_recover_on_startup:** before accepting requests, invalidate all previous sessions by marking workers OFFLINE, expire all remaining RUNNING attempts, requeue or fail their jobs, and commit. Preserve completed jobs and historical attempts. Abort coordinator startup if recovery cannot commit. The new server cannot continue old sessions.

**db_get_job/db_list_jobs/db_list_workers:** use read queries through the same mutex; derive current/last attempt via indexed joins. PENDING responses have no current worker or attempt. Do not expose session IDs. Nulls and CLOBs must be converted to bounded, NUL-terminated C strings. Use stable pagination order and integer count. Read operations do not leave locks or transactions active.

## 7. Coordinator module (M1)

### Phase 1 files

Initialize repo, branches, directory structure, .gitignore, Makefile, .env.example, README and shared headers (models/config/network/protocol/server/registry); write architecture and protocol docs. Provide exact shared interfaces above, not production implementations yet.

### Implementation

1. main parses --port (default 8080), validates 1..65535, loads DB env, opens Db, runs recovery_on_startup, starts monitor, then starts server. Shutdown stops acceptance, drains/joins request handlers, stops/joins monitor, then closes Db.
2. server_run creates TCP listener with socket(), sets SO_REUSEADDR, bind(), listen(), accepts client sockets, and dispatches one bounded handler per connection. Ensure at most MAX_CONNECTIONS concurrent live handlers. Use signal-safe shutdown notification (sigaction handler sets a volatile sig_atomic_t flag or uses self-pipe). No pthread joins or unsafe logging in signal handlers.
3. Each handler reads one bounded message, validates, dispatches, generates matching response, sends it, frees JSON and closes socket. Protect shared handler counters with mutex/consistent ownership. Client disconnect is not itself proof of worker death because RPC connections are short-lived.
4. Request routing:

| Message | Coordinator call |
|---|---|
| REGISTER | registry_register -> db_register_worker |
| SUBMIT_JOB | task_validate -> db_submit_job |
| REQUEST_JOB | scheduler_claim_job |
| HEARTBEAT | db_update_heartbeat |
| JOB_COMPLETE | db_complete_job |
| JOB_FAILED | db_fail_job |
| GET_STATUS | db_get_job |
| LIST_JOBS | db_list_jobs |
| LIST_WORKERS | db_list_workers |

5. Build all responses using cJSON with checked allocations. Map enum names explicitly to protocol strings, not integer enum ordinals. Ensure untrusted strings are encoded via library functions, not interpolated into raw JSON.
6. M1 provides protocol_rpc for M3 and M5, handling send, receive, parse, correlation and cleanup. Request-specific field validation must be consistent with the wire contract.
7. Test local networking using a mock DB/test server before Oracle integration where practical. Test fragmented messages, oversized messages, invalid JSON, disconnected clients, concurrency cap, no-job behavior and request ID matching.
8. Logging: timestamp, severity, event, relevant IDs, attempt number, state change and reason. Example: `[WARN] worker=worker-01 attempt=... event=lease_expired`. Do not log secrets.

## 8. Worker and task execution (M3)

### 8.1 Workflow

- One worker process represents one execution slot. It registers with ID and hostname (gethostname with explicit termination), obtains a session ID, and stores it locally.
- Send heartbeat periodically both idle and busy. Request jobs every JOB_POLL_INTERVAL_SEC when idle. Never request another job while an execution is active or completion status is uncertain.
- Use a single-threaded worker loop initially, which simplifies fork safety. Launch job in a child and monitor without blocking indefinitely. Schedule heartbeat based on monotonic deadlines, not job completion. Sleep briefly or poll between checks to avoid busy spinning.
- On ASSIGN_JOB, validate the assignment and store job/attempt ID. Launch child. Report result/failure with session ID and attempt ID. On ACK return to idle, maintaining heartbeat schedule.
- If start/poll fails locally, report failure if the session is still valid; if the state is ambiguous or network RPC fails, stop heartbeats and exit after cleanup as specified in §5.4.
- Worker-side SIGINT/SIGTERM requests cleanup. For SIGKILL demonstration, use Linux parent-death signal for the child (PR_SET_PDEATHSIG with SIGKILL and a parent-PID race check) or explicitly test that orphaned work is harmless and cleaned up by a controlled process-group strategy. Do not claim child termination is guaranteed solely by killing its parent.

```mermaid
flowchart TD
    A[Register] --> B[Receive session]
    B --> H[Heartbeat when due]
    H --> R[Request job]
    R -->|NO_JOB| I[Wait briefly]
    I --> H
    R -->|ASSIGN_JOB| E[Fork child]
    E --> P[Poll child and send heartbeats]
    P -->|Running| P
    P -->|Success or failure| J[Report result]
    J -->|ACK| H
    J -->|Ambiguous or stale| Q[Cancel/reap if needed; stop heartbeats; exit]
```

### 8.2 Executor

Private Execution holds child_pid, result_pipe_fd, monotonic start timestamp, allowed duration, buffered result and flags for finished/reaped. The parent owns the context.

- Call pipe(), then fork(). Close unused pipe ends immediately. Child performs only predefined computation and writes a bounded result record (e.g., fixed-size explicitly initialized ExecutionResult shared between parent/child, with full read/write loops); it exits via _exit(). If choosing exec(), define a separate framing format and executable routing with M1.
- Parent sets read end nonblocking (fcntl), uses poll/read and waitpid(WNOHANG), tracks partial read, drains pipe as necessary, and only accepts complete valid output and successful child status. Be careful not to wait for child before draining a potentially full pipe.
- Handle EINTR, EOF, short read, signal death, invalid result and timeouts. Check WIFEXITED/WEXITSTATUS or WIFSIGNALED/WTERMSIG. For failed tasks fill ExecutionResult.success=false, descriptive error and exit_code (normal nonzero exit or 128+signal by convention).
- Use CLOCK_MONOTONIC for elapsed time, not wall clock. At timeout terminate child, reap, return a task failure result with error "execution timeout". For simplicity immediate SIGKILL is acceptable for purely computational children; graceful SIGTERM + bounded grace is optional. Never signal an already reaped PID.
- Cancel/destroy close FDs, reap safely, and release memory. Test repeated execution and no zombies. A multithreaded worker alternative must not invoke unsafe functions after fork in the child before exec; single-threaded worker design is preferred.

### 8.3 Job type contract

| Type | Payload object | Validation | Successful result JSON text |
|---|---|---|---|
| prime_count | {"limit":1000000} | exactly one integer limit, 2..10000000 inclusive | {"count":78498} |
| sleep | {"seconds":10} | exactly one integer seconds, 1..120 inclusive | {"slept_seconds":10} |
| fail | {} | no extra fields | Always fails with exit_code=1, error="intentional task failure" |

- prime_count counts primes from 2 through limit inclusive. For limit=10 expected count=4. Trial division or sieve allowed; keep computation deterministic and memory bounded. Avoid integer overflow (e.g. divisor <= n/divisor).
- sleep simulates blocking/wait-bound work. It intentionally may exceed a given timeout to test recovery.
- fail deliberately exercises retries.
- All tasks are side-effect-free except controlled computation/output. Never invoke system(), shell commands or user-supplied executable paths. task_validate is shared by client, coordinator, and worker; coordinator is authoritative.
- Task validation also checks retry and timeout bounds in §4.2. task_execute returns LQ_OK with success=false for normal task failure; negative for invalid input or infrastructure failure.

### 8.4 Proof of concept (Phase 1)

tests/poc/test_executor.c: parent creates pipe and forks child, child computes sum 1..100 (5050), sends result, parent reads, closes and waits, prints result and child exit code. No Oracle or network needed. Document expected command/output in docs/worker.md and define headers today.

## 9. Fault tolerance and recovery (M4)

### 9.1 Invariants and state transitions

```mermaid
stateDiagram-v2
    [*] --> PENDING: submitted
    PENDING --> RUNNING: transactional claim
    RUNNING --> COMPLETED: valid successful report
    RUNNING --> PENDING: failed or expired; retries remain
    RUNNING --> FAILED: failed or expired; budget exhausted
    COMPLETED --> [*]
    FAILED --> [*]
```

Attempt state is separately RUNNING -> COMPLETED / FAILED / EXPIRED (terminal). Worker states IDLE -> BUSY on claim; BUSY -> IDLE on valid completion/failure; either -> OFFLINE on expiration or coordinator restart; OFFLINE -> IDLE only with new session. Session, attempt and job IDs serve distinct purposes. Requeued jobs stay in FIFO order by original created_at. Retry budget: maximum attempts = 1 + max_retries. Increment attempt number at assignment, not on receipt or completion.

At most one RUNNING attempt per job and worker. Every RUNNING job must correspond to exactly one RUNNING attempt with a BUSY worker; PENDING/terminal jobs have no RUNNING attempt. Worker session can expire between monitor scans; invalidity is determined by deadline, not merely by stored status.

### 9.2 Monitor

Private Monitor contains pthread_t, Db* and an atomic stop flag (or mutex-protected equivalent). monitor_start allocates context and starts monitoring thread. Every MONITOR_INTERVAL_SEC, call recovery_scan -> db_recover_expired, log counts only when useful, handle database errors without inventing state. Sleep outside DB mutex. monitor_stop signals stop, joins, and frees context. Coordinator must call monitor_stop before db_close.

### 9.3 Failure detection and recovery algorithm

```text
serialize transaction using Db mutex:
    now = authoritative database time
    find expired worker sessions or active attempt leases
    for each affected worker:
        mark OFFLINE
        for each associated RUNNING attempt:
            mark EXPIRED and record finished_at/error
            if attempts < 1 + max_retries:
                job = PENDING
            else:
                job = FAILED; set completed_at
        count only actual state transitions
    commit
on error: rollback where possible; return LQ_ERR_DATABASE
```

All SQL belongs to M2. M4 supplies recovery policy/pseudocode, calls M2's transactional functions and tests behavior. Coordinator must reject expired heartbeats and claims even if monitor has not yet set OFFLINE.

```mermaid
sequenceDiagram
    participant A as Worker A
    participant C as Coordinator
    participant B as Worker B
    A->>C: REQUEST_JOB
    C-->>A: ASSIGN_JOB J1/A1
    A->>C: HEARTBEAT
    Note over A: Crash or network failure
    Note over C: Session/lease expiration detected
    Note over C: Transaction: expire A1, requeue J1
    B->>C: REQUEST_JOB
    C-->>B: ASSIGN_JOB J1/A2
    A-->>C: Late JOB_COMPLETE J1/A1
    C-->>A: ERROR STALE
    B->>C: JOB_COMPLETE J1/A2
    C-->>B: ACK after commit
```

### 9.4 Stale result protection

Within the same transaction that changes state, require all:
- Job RUNNING and the reported attempt RUNNING.
- Attempt belongs to reported job, worker ID and session ID.
- Worker has matching active session, is BUSY, and heartbeat deadline not expired.
- Attempt lease_expires_at is strictly greater than database time.
- The reported attempt is the active current assignment.

Otherwise return LQ_ERR_STALE without modifying current state. This applies to both JOB_COMPLETE and JOB_FAILED. If monitor wins a race before a late completion, the old report is stale. If valid completion commits first, recovery no longer sees a RUNNING attempt.

### 9.5 Recovery on coordinator restart

Coordinator opens existing schema and recovers before accepting traffic. Mark old workers OFFLINE, invalidate all old sessions by status, mark unfinished attempts EXPIRED, requeue or fail jobs according to budget, commit, then run monitor and TCP listener. Workers exit when coordinator becomes unreachable or rejects their old session; start them again after restart. Completed results are unchanged. Session validity cannot be restored by a late heartbeat. Never run multiple coordinator instances against this schema.

### 9.6 Failure matrix

| Fault | Detection | Recovery / expected outcome |
|---|---|---|
| Worker crash | Missed heartbeats | Worker OFFLINE; attempt EXPIRED; job requeued or FAILED |
| Worker network loss | Session or lease expiry | Same; stale old reports rejected |
| Child exception/signal | waitpid | JOB_FAILED, retry or terminal failure |
| Child timeout | Monotonic elapsed time | Cancel/reap, JOB_FAILED, retry or terminal failure |
| Repeated task failure | Attempt count | Terminal FAILED at configured attempt budget |
| Lost assignment response | Worker RPC ambiguity | Worker stops heartbeats; abandoned assignment expires |
| Lost completion response | Worker RPC ambiguity | If committed, result persists; otherwise recover after expiry |
| Coordinator process crash | Startup recovery | Persisted unfinished jobs requeued/failed; old sessions invalidated |
| Database unavailable | Driver error | No new success ACK; report error and monitor retry; durable state depends on DB |
| Concurrent claims | Serialized transaction + conditional unique indexes | No duplicate active assignment |
| Stale result/heartbeat | Transactional fencing check | Reject without changing newer state |
| Duplicate registration | Current session check | LQ_ERR_CONFLICT until OFFLINE |

Fault tolerance is about crash recovery and protecting authoritative state, not distinguishing network partition from crash with certainty. Exactly-once computation, uninterrupted coordinator service and Byzantine faults are not promised.

## 10. CLI application and evaluation (M5)

### 10.1 User interface contract

```text
./bin/client [--host HOST] [--port PORT] COMMAND [OPTIONS]

submit prime_count --limit N [--retries N] [--timeout N]
submit sleep --seconds N [--retries N] [--timeout N]
submit fail [--retries N] [--timeout N]
status JOB_ID
jobs [--offset N] [--limit N]
workers [--offset N] [--limit N]
help
```

Global defaults host=127.0.0.1, port=8080. Pagination defaults offset=0, limit=20. Submission defaults retries=3, timeout=30. Use getopt/getopt_long or a small explicit parser; validate integer conversions and range (do not use atoi without validation). Missing/invalid arguments exit 2. Network/server failures exit 1. Successful command exits 0; querying a FAILED job is successful as a CLI query. Print errors to stderr and outputs to stdout. Never echo credentials. A successful submit prints the full returned job ID for copy/paste; listings may show abbreviated IDs clearly, but status accepts the full ID. Output statuses, attempt count, result/error, worker and pagination counts. The CLI is an RPC client, not direct SQL access.

Examples of planned commands (not a claim of current functionality):
```bash
./bin/client submit prime_count --limit 1000000
./bin/client submit sleep --seconds 20
./bin/client submit fail --retries 2
./bin/client status <full_job_id>
./bin/client jobs
./bin/client workers
```

Use M1 protocol_rpc and M3 task_validate; do not duplicate networking or validation. M5 may design readable table formatting but no GUI required.

### 10.2 Test plan

Write docs/test-plan.md with each test ID, objective, preconditions, procedure, expected result, actual result, pass/fail, and evidence. Record actual outcomes only after running tests. C unit tests can use asserts or a lightweight harness; integration can use bash plus standard tools (Python optional for test harness only, not core system).

| ID | Test | Expected result |
|---|---|---|
| TC01 | Submit without workers | Durable PENDING job with unique ID, attempts=0 |
| TC02 | Register one worker | Valid new session; IDLE |
| TC03 | Execute prime_count limit=10 | COMPLETED with count=4 |
| TC04 | Three workers, six sleep jobs | Concurrent execution across workers |
| TC05 | Two workers simultaneously claim one job | Exactly one RUNNING attempt, one assignment |
| TC06 | Idle worker heartbeat | Remains online beyond timeout |
| TC07 | 20s sleep, timeout=30 | Heartbeats continue; successful completion |
| TC08 | Kill specific busy worker | Worker OFFLINE, attempt EXPIRED after deadline |
| TC09 | Surviving worker after TC08 | New attempt ID, job completes |
| TC10 | fail with max_retries=2 | Three attempts, terminal FAILED |
| TC11 | sleep 20, timeout=5, max_retries=0 | Child terminated/reaped, one failed attempt |
| TC12 | Old result after reassignment | ERROR -5, newer attempt unaffected |
| TC13 | Restart coordinator during execution | Recover RUNNING attempts before accepting jobs |
| TC14 | Malformed JSON, oversize, partial frame, wrong type | Error/close; server remains responsive |
| TC15 | Duplicate active worker ID | ERROR -8 |
| TC16 | Restart after completed job | Completed result remains durable |
| TC17 | Expired session heartbeat/claim before monitor scan | ERROR -5, no resurrection |
| TC18 | Repeated worker child executions | No persistent zombies/leaked descriptors |
| TC19 | Lose reply to committed assignment | Session stops renewing; eventual retry |
| TC20 | Lose reply to committed success | Terminal result intact; no duplicate overwrite |
| TC21 | Race completion vs recovery | One transactional winner; invariants hold |
| TC22 | Database operation error | ERROR -3 or uncertain network outcome; no false ACK |
| TC23 | Paginated lists, result escaping, boundary lengths | Correct schema/correlation/count, bounded message |
| TC24 | Re-register OFFLINE worker | Fresh session; prior session rejected |
| TC25 | Clean shutdown | Threads joined and DB/FD/child resources cleaned |

Use disposable data in the dedicated project schema. Do not destroy shared or unrelated data. Integration tests may use actual processes on localhost; a mock can test transport and protocol but cannot establish Oracle durability/transaction correctness.

### 10.3 Fault injection demonstration

Start coordinator, start two workers, submit a 20-second sleep job, inspect which worker is BUSY, terminate that specific worker with kill -9 <verified_worker_pid>, and observe the worker become OFFLINE, old attempt EXPIRED, job requeued, surviving worker claims the new attempt and completes. Capture IDs, timestamps, logs, Oracle query history and CLI status. Verify the surviving computation completed and the outdated attempt cannot commit.

Use distinct worker IDs and test-scoped process PIDs. Do not use broad killall/pkill commands against unrelated processes. Observe child-process cleanup separately. If no live demo is required, record results and screenshots for presentation.

### 10.4 Benchmarks

Use repeatable workloads, same coordinator and DB setup, same input, freshly isolated test workload, and record hardware, CPU cores, worker placement, OS, database driver and commit revision. Measure at least 3 trials per configuration if feasible.

| Experiment | Workers | Jobs | Workload |
|---|---:|---:|---|
| E01–E03 | 1, 2, 4 | 12 each | sleep 2 seconds |
| E04–E06 | 1, 2, 4 | 12 each | prime_count with fixed calibrated limit |
| E07 | 2 | 1 | sleep 20 seconds, worker crash and reassignment |

Metrics: makespan = final completion minus first submission (measure both with a consistent clock), throughput = completed jobs / makespan in seconds, speedup = T1/Tn, parallel efficiency = speedup / number of workers, failure detection latency = detection time minus crash time, reassignment latency = new assignment time minus crash time, completion rate = completed/submitted. Record failures and retries separately. The sleep benchmark theoretical ideal (ignoring overhead) is 24s, 12s and 6s respectively; that is not a measured result or a CPU speedup claim. Prime benchmark measures CPU-bound work. Do not invent numerical findings.

## 11. Build, run and development environment

Only coordinator links ODPI-C/OCI; client and worker should build without Oracle SDK. Use consistent cJSON installation/include flags (pkg-config if available). If vendoring dependencies, pin a version and preserve licenses; do not fetch unspecified versions at build time. ODPI-C can be built from its approved source release; document driver/client versions.

Suggested Makefile targets (M1 implements with module owners):
- `make all` — build bin/coordinator, bin/worker, bin/client once implementations exist.
- `make coordinator`, `make worker`, `make client` — separate targets.
- `make poc-oracle`, `make poc-executor` — compile only the respective proofs of concept.
- `make check-headers` — compile one translation unit per public header with `-fsyntax-only`, no link required.
- `make test` — run available unit tests, with documented dependencies; do not falsely pass missing tests.
- `make test-integration` — require configured dedicated DB, initialized schema and binaries.
- `make clean` — remove generated build/bin artifacts only.

Use `-std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -g`, add `-pthread` at compile and link for threaded components. Enable appropriate Linux feature definitions for Linux-specific APIs. Support CC, CPPFLAGS, CFLAGS, LDFLAGS, LDLIBS and dependency-specific config overrides. Avoid gating all Phase 1 builds on missing .c files. Use debug sanitizers when practical; document Oracle library compatibility and any test skips.

Database connectivity PoC: tests/poc/test_oracle.c reads DB_* from environment, loads Oracle client, creates context/connection, prepares SELECT 1 FROM dual, executes/fetches/verifies 1, releases statement/connection/context, exits nonzero on failure. Show actual output and exact build command in docs/database.md. Do not include real credentials. Oracle SQL Developer can execute schema.sql and indexes.sql against the dedicated schema.

.env.example:
```bash
DB_USER=labqueue
DB_PASSWORD=replace_me
DB_CONNECT_STRING=localhost:1521/FREEPDB1
```

Example final launch (actual DB setup required first):
```bash
# Terminal 1, with DB_* already exported
./bin/coordinator --port 8080

# Terminal 2 and 3
./bin/worker --host 127.0.0.1 --port 8080 --id worker-01
./bin/worker --host 127.0.0.1 --port 8080 --id worker-02

# Terminal 4
./bin/client submit prime_count --limit 1000000
./bin/client submit sleep --seconds 20
./bin/client jobs
./bin/client workers
```

The coordinator listens on a lab-reachable interface (e.g. IPv4 INADDR_ANY for the stated server_run signature); do not expose it on the public internet. For a local-only demo restrict the port with firewall or agree on a bind-address extension. Client/worker host flags select the coordinator endpoint. No Docker required; optional only after core functionality passes.

## 12. Schedule, individual assignments and phase exit criteria

Original five-phase schedule agreed in discussion. Dates are Vietnam local time (UTC+7); phase deadlines 23:59 unless otherwise noted. As of 17 December, the original Phase 1 deadline has passed; check actual completion before proceeding rather than assume delivered. Resolve any Oracle blocker and freeze shared contracts immediately if outstanding.

| Phase | Dates | Exit criteria |
|---|---|---|
| 1 — Planning and setup | 16 Dec | Shared headers/protocol/schema/design, team ownership, Oracle and IPC PoCs |
| 2 — Core module development | 17–18 Dec | Each module works in isolation or against documented mock |
| 3 — Integration and basic MVP | 19–20 Dec | Real end-to-end submission, Oracle queue, concurrent workers, heartbeat |
| 4 — Fault tolerance & system tests | 21–22 Dec | Recovery, retry, timeout, stale fencing, restart and actual tests; feature freeze 22 Dec |
| 5 — Docs and submission | 23–25 Dec | Docs and slides on 23rd, clean build/rehearsal/release 24th, submit 25th |

### Member 1 — Coordinator / project lead

| Phase | Tasks and deliverables |
|---|---|
| 1 | Create repo/main/develop/feature branches, tree, Makefile/.gitignore/.env.example/README; finalize models.h, config.h, protocol.h, network.h, server.h, registry.h, architecture.md and protocol.md. Review all public interfaces. |
| 2 | Implement TCP listener/handler lifecycle, bounded framing, validation, protocol_rpc, thin registry and routing against mocks. Test sockets and malformed messages. |
| 3 | Integrate database/scheduler, workers, and CLI; verify responses and simultaneous connections; merge compatible PRs. |
| 4 | Integrate monitor/startup recovery, graceful shutdown and error mapping; review concurrency, resource safety, and failure cases. |
| 5 | Architecture diagrams and project integration notes; final clean build, review main, tag release and prepare submission. |

### Member 2 — Oracle database / scheduler

| Phase | Tasks and deliverables |
|---|---|
| 1 | Verify actual Oracle DB access and ODPI-C/OCI PoC; schema.sql/indexes.sql, ERD, database.h/scheduler.h, docs/database.md; agree transaction/lease rules with M4. |
| 2 | Implement driver setup, Db mutex, CRUD, worker registry/heartbeat, FIFO claim, job query and result persistence; independently test DB functions. |
| 3 | Integrate real DB with coordinator; concurrent claims and persistent result tests; validate row/attempt state. |
| 4 | Complete transactionally fenced fail/complete, expired session recovery, restart recovery, retry limits and race tests with M4. |
| 5 | Final verified SQL scripts/setup, ERD and database/transaction explanation; clean-schema rehearsal. |

### Member 3 — Worker / executor

| Phase | Tasks and deliverables |
|---|---|
| 1 | worker.h, executor.h, heartbeat.h, tasks.h; worker.md and job-types.md; IPC proof of concept; agree task inputs with M5. |
| 2 | Implement worker registration/job requests via shared RPC, fork/pipe/waitpid executor and three tasks; unit test standalone child results. |
| 3 | Integrate ASSIGN_JOB/NO_JOB, result reporting and heartbeat scheduling; run multiple workers. |
| 4 | Implement/enforce execution timeouts and cancellation/reaping; stale and ambiguous RPC handling; shutdown and resource tests. |
| 5 | Document OS process/IPC workflow, provide process diagrams/logs, verify cleanup. |

### Member 4 — Fault tolerance / recovery

| Phase | Tasks and deliverables |
|---|---|
| 1 | monitor.h/recovery.h, fault-tolerance.md, failure matrix, lifecycle and recovery sequence diagrams; agree transactional policy with M2. |
| 2 | Implement monitoring thread and wrappers against mock database as needed; test expiration/retry logic. |
| 3 | Integrate heartbeat handling, monitor and DB recovery interface, detect unresponsive workers. |
| 4 | Verify requeue/final failure, lease invalidation, stale result races, coordinator restart and bounded retry behavior; fault injection and recovery latency. |
| 5 | Write recovery results/limitations, sequence diagrams, test evidence and reliability explanation. |

### Member 5 — CLI / testing / benchmarks

| Phase | Tasks and deliverables |
|---|---|
| 1 | client.h, cli.md, test-plan.md, benchmark-plan.md including test procedures, metrics and expected outputs. |
| 2 | Implement CLI parsing and RPC commands against mock responses, validation and readable output. |
| 3 | Integrate CLI with coordinator, test full workflow and multiple workers; create reproducible integration scripts. |
| 4 | Execute mandatory test suite, coordinate fault tests, benchmark one/two/four workers; record actual results and limitations. |
| 5 | User instructions and README updates with M1; charts, test report, deployment/runbook, final rehearsal. |

### Phase 1 immediate review list

| Owner | Minimum exit deliverables |
|---|---|
| M1 | Repo and branches; Makefile; shared headers/models/config; protocol/architecture docs |
| M2 | database.h, scheduler.h, working Oracle PoC, schema.sql, indexes.sql, ERD, database.md |
| M3 | worker.h, executor.h, heartbeat.h, tasks.h, IPC PoC, worker.md, job-types.md |
| M4 | monitor.h, recovery.h, fault-tolerance.md, diagrams and recovery pseudocode |
| M5 | client.h, cli.md, test-plan.md, benchmark-plan.md |

Daily progress before 22:00: completed work, current task, blockers, plan, commit/PR link. Report blocking conflicts immediately. Prefer small PRs; each reviewed by at least one other teammate. Integrate by 19 Dec, freeze features 22 Dec, preserve 24 Dec for release verification. Main stays stable; develop is integration; no direct pushes to main and no destructive shared branch rewrites. Conventional commit prefixes feat/fix/test/docs/refactor/chore.

## 13. Definition of done, delivery and presentation

A module is complete when public interfaces match approved headers, compilation is warning-clean for project-owned code, errors and cleanup are tested, another member can integrate it, documentation matches behavior, tests are run and results recorded, and the PR is reviewed/merged. A mock DB build is not sufficient to call the final Oracle-backed system complete.

Final delivery checklist:
- [ ] Source, public headers and Makefile.
- [ ] Oracle schema/index scripts and reproducible DB setup instructions.
- [ ] README with actual build and launch steps, dependencies and known limitations.
- [ ] Architecture, protocol, ERD, process and recovery diagrams.
- [ ] End-to-end result and crash recovery evidence, actual benchmark measurements and test report.
- [ ] Clean build and final run on a verified Linux environment.
- [ ] Stable main/release ready by 24 December; submit by official hour on 25 December.
- [ ] No credentials, build artifacts, invented results or unrelated changes.

Presentation (suggested 10–12 minutes, confirm actual slot and requirements):
1. M1 — Problem and architecture, socket-based coordinator, distributed queue.
2. M2 — Oracle ERD, FIFO and atomic transactions.
3. M3 — OS-level process creation, pipes, parent-child execution and heartbeat continuity.
4. M4 — Failure detection, requeue, retries, attempt fencing, restart recovery.
5. M5 — CLI, actual test results/benchmark, limitations and demonstration if required.

Emphasize the distinction between scheduling jobs across workers and kernel CPU scheduling; the OS mechanisms used are process creation, threads, IPC, socket I/O, synchronization, signals and resource cleanup. A central database/coordinator remains a single point of failure despite restart recovery. No exactly-once claim.

## 14. References and open decisions

Technical references (consult official documentation during implementation):
- Oracle ODPI-C: https://oracle.github.io/odpi/ ; implementation repository https://github.com/oracle/odpi
- Oracle Instant Client: https://www.oracle.com/database/technologies/instant-client.html
- Oracle CREATE INDEX / conditional uniqueness: https://docs.oracle.com/en/database/oracle/oracle-database/19/sqlrf/CREATE-INDEX.html
- cJSON usage, thread safety and parsing: https://github.com/DaveGamble/cJSON
- TCP sockets: https://man7.org/linux/man-pages/man7/tcp.7.html ; https://beej.us/guide/bgnet/
- poll(2), waitpid(2), pipe(2), fork(2): https://man7.org/linux/man-pages/man2/poll.2.html ; https://man7.org/linux/man-pages/man2/waitpid.2.html ; https://man7.org/linux/man-pages/man2/pipe.2.html ; https://man7.org/linux/man-pages/man2/fork.2.html
- Monotonic time: https://man7.org/linux/man-pages/man2/clock_gettime.2.html
- Linux parent-death signal: https://man7.org/linux/man-pages/man2/PR_SET_PDEATHSIG.2const.html
- OS concepts: https://pages.cs.wisc.edu/~remzi/OSTEP/

Open items requiring team confirmation: actual repository and current code/phase status; Oracle host, version, service and schema privileges; ODPI-C vs OCI and allowed dependencies; whether fork-only task dispatch satisfies the lecturer or an explicit exec() is expected; official submission time and demo/presentation requirements.

This revision consolidates the earlier planning/design contract and resolves under-specified details (bounded page/input sizes, exact query response shape, session/attempt fencing, ambiguous RPC outcomes, child cleanup and API ownership). These are proposed project-level decisions, not statements from the lecturer. The shared models.h and config.h examples passed a standalone GCC syntax check, and all JSON example blocks parsed successfully. The remaining interfaces, example DDL and execution instructions have not been validated against the team's repository or Oracle instance. Any conflicting existing approved contract needs team review before modification.
