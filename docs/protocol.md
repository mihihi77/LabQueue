<!--
Reference for LabQueue message framing, schemas, and RPC outcomes.
-->

# LabQueue TCP/JSON protocol

See §5 of the [project specification](../PROJECT_SPEC.md#5-tcpjson-protocol) for the full wire contract and examples.

## Framing and validation

An RPC uses one TCP connection for one request and one response. Each message is a compact UTF-8 JSON object followed by LF. The body limit is 65,536 bytes, excluding the LF. A newline inside a string must be escaped. Close the connection after the response.

Handle partial sends and receives and retry interrupted operations within the deadline. The RPC shares a monotonic two-second deadline across connect, send, and receive. A synchronous DNS lookup may exceed that time. Use a numeric lab IP for deadline-sensitive tests. Bound the reads and writes on accepted sockets and suppress SIGPIPE on send. Dispatch one request at most per connection. Coalesced extra frames are invalid.

Reject duplicate keys, wrong types, unknown request fields, out-of-range or non-integral numbers where integers are required, embedded NUL bytes or NUL escapes, and trailing non-JSON data. Field names and message types are case-sensitive. Use a valid request ID for an error when one can be identified. Otherwise send an error with a null request ID if safe, or close.

Every valid request has `type` and a client-generated ASCII `request_id` of 1–36 bytes. A reply echoes the ID exactly. Database-generated job, attempt, and session IDs are lowercase 32-character hex strings and are treated as opaque identifiers by clients. Worker IDs are case-sensitive, with 1–63 ASCII letters, digits, underscores, periods, or hyphens.

## Requests and routing

| Request | Additional required fields | Success | Coordinator call |
|---|---|---|---|
| `REGISTER` | `worker_id`, `hostname` | `ACK` with `session_id` | `registry_register` → `db_register_worker` |
| `SUBMIT_JOB` | `job_type`, `payload` object, `max_retries` integer 0–10, `timeout_sec` integer 1–300 | `ACK` with `job_id` | `task_validate` → `db_submit_job` |
| `REQUEST_JOB` | `worker_id`, `session_id` | `ASSIGN_JOB` or `NO_JOB` | `scheduler_claim_job` |
| `HEARTBEAT` | `worker_id`, `session_id` | `ACK` | `db_update_heartbeat` |
| `JOB_COMPLETE` | `worker_id`, `session_id`, `job_id`, `attempt_id`, `result` string | `ACK` | `db_complete_job` |
| `JOB_FAILED` | `worker_id`, `session_id`, `job_id`, `attempt_id`, `error` string | `ACK` | `db_fail_job` |
| `GET_STATUS` | `job_id` | `ACK` with `job` object | `db_get_job` |
| `LIST_JOBS` | `offset` integer 0–1,000,000, `limit` integer 1–20 | `ACK` with `jobs` array and `count` integer | `db_list_jobs` |
| `LIST_WORKERS` | `offset` integer 0–1,000,000, `limit` integer 1–20 | `ACK` with `workers` array and `count` integer | `db_list_workers` |

IDs, `hostname`, and `job_type` are strings. CLI defaults are encoded as fields before sending. Compact serialized payloads fit in 2,047 bytes, result strings in 1,023 bytes, and error strings in 255 bytes. The corresponding C capacities include the NUL terminator. Reject oversize values.

`ASSIGN_JOB` includes `job_id`, `attempt_id`, `job_type`, `payload`, `attempts`, `max_retries`, and `timeout_sec`. `NO_JOB` carries only the response envelope. Mutation acknowledgments and assignments follow a successful commit.

## Query responses

- A job object contains `job_id`, `attempt_id`, `worker_id`, `job_type`, `payload`, `status`, `attempts`, `max_retries`, `timeout_sec`, `result`, and `error`. Job states are `PENDING`, `RUNNING`, `COMPLETED`, and `FAILED`. Pending jobs have empty attempt and worker IDs. Running jobs show the current attempt. Terminal jobs can show the latest attempt. The payload is a JSON object. The result is JSON text carried inside a string. Use empty result or error strings when absent.
- A worker object contains `worker_id`, `hostname`, `status`, `current_job_id`, and `last_heartbeat`. Worker states are `IDLE`, `BUSY`, and `OFFLINE`. Use an empty `current_job_id` when there is no active job. `last_heartbeat` is integer Unix time in seconds. Query responses omit session IDs.
- Sort jobs by creation time then job ID and workers by worker ID. Return at most the requested page length and only whole objects that fit the frame. `count` is the returned array length. Concurrent changes can affect later pages.

## Errors and uncertain outcomes

An `ERROR` response carries an integer `code` and a descriptive `message`. Use `-1` for invalid input, `-3` for a database error, `-4` for an unknown job, `-5` for a stale session or attempt, `-7` for an internal failure, and `-8` for an active duplicate registration or busy-worker claim.

`protocol_rpc` owns and closes its connection. It verifies the reply schema for the original request and requires an exact request ID match. It returns `LQ_OK` for a well-formed correlated reply, including `ERROR` or `NO_JOB` where applicable. The caller owns that JSON object, maps server errors, and deletes the object with `cJSON_Delete`. On failure, the response output is null. Transport failures and invalid responses use `LQ_ERR_NETWORK`, and a socket deadline uses `LQ_ERR_TIMEOUT`.

A request ID correlates a reply. If a submit response is lost, report that the outcome is unknown and let the user inspect the queue before trying again. On an ambiguous worker RPC or a stale session or attempt response, stop heartbeats, cancel and reap any active child, and exit. The coordinator will recover unfinished work when the session or attempt expires.
