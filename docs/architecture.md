<!--
Describes the coordinator lifecycle, component boundaries, and state ownership.
-->

# LabQueue architecture

This document describes the planned integrated system. The [project specification](../PROJECT_SPEC.md) defines the module interfaces, file ownership, and phase exit criteria.

```mermaid
flowchart LR
    Client[CLI client] <-->|TCP JSON RPC| Server[Coordinator listener and handlers]
    Worker[Worker process] <-->|TCP JSON RPC| Server
    Worker -->|fork| Child[Task child]
    Child -->|pipe result| Worker
    Server --> Dispatch[Validation and request routing]
    Dispatch --> Registry[Worker registry]
    Dispatch --> Scheduler[FIFO scheduler]
    Dispatch --> DB[Serialized database interface]
    Registry --> DB
    Scheduler --> DB
    Monitor[Recovery monitor] --> DB
    DB --> Oracle[(Oracle schema)]
```

## Module boundaries

| Owner | Component | Integration contract |
|---|---|---|
| M1 | Coordinator, network and protocol, registry | Runs the listener and request handlers, validates messages, translates wire values into shared models, and maps module outcomes to responses. The registry delegates registration to `db_register_worker`. |
| M2 | Database and scheduler | Owns Oracle connections, queries and transactions. Oracle holds the authoritative job, worker, session, and attempt state. FIFO claims order eligible jobs by creation time and job ID. |
| M3 | Worker, executor, heartbeat, and tasks | Runs one task child per worker at a time and collects results through a pipe. Uses the shared RPC API to send heartbeats while idle and busy. Supplies `task_validate` for coordinator and CLI submissions. |
| M4 | Recovery and monitor | Runs startup and periodic recovery through M2's database functions. Defines expiration and retry policy with M2. |
| M5 | Client and integration testing | Uses the shared RPC API for submissions and queries and verifies full-system behavior through the executable interfaces. |

## Coordinator lifecycle

1. Parse the port and read the Oracle environment into `DbConfig`. Open the shared `Db`.
2. Run startup recovery and stop startup if it fails. Once recovery commits, start the monitor and listen for requests.
3. Use one bounded handler per accepted connection, with up to 64 live handlers. Each handler reads and validates one frame, dispatches it, sends a response, frees JSON objects, and closes its socket. The server owns each accepted socket through that handler lifecycle.
4. On SIGINT or SIGTERM, request shutdown through a signal-safe notification. Stop accepting connections and wait for handlers. Stop and join the monitor, then close the shared `Db`.

## Job and worker state

A submission becomes `PENDING` with zero attempts after commit. A valid idle worker can claim the oldest eligible job. The claim transaction creates a `RUNNING` attempt, marks the job `RUNNING`, and marks the worker `BUSY`. The coordinator returns the assignment after the claim commits.

A valid terminal report changes the current attempt and the worker state in one transaction. A successful result moves the job to `COMPLETED`. A failed or expired attempt returns the job to `PENDING` while the job has remaining attempts, or moves it to `FAILED` when the budget is exhausted. The attempt budget is `1 + max_retries`. Job history keeps each attempt identity.

The database checks the worker session and active attempt against their deadlines inside the transaction. An expired session cannot be renewed between monitor scans. A late report cannot change the job assigned to a newer attempt. Startup recovery invalidates old sessions and recovers remaining `RUNNING` attempts before listening for traffic.

## Concurrency and resource ownership

- The database layer serializes access to its shared connection and whole transactions. Handlers send responses after releasing the database lock. The monitor sleeps outside that lock.
- Use Oracle time for persisted leases and a monotonic clock for socket deadlines and worker execution timeouts.
- One worker represents one execution slot. Multiple independent worker processes provide parallel execution.
- Logs record timestamps, outcomes, and relevant job, attempt, and worker IDs. Keep credentials and full session tokens out of logs.
- Deploy a single coordinator per project schema on a trusted lab network. The coordinator and Oracle are single points of failure.
