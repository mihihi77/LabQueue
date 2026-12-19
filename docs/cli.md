# Client CLI specification 

Executable: `./bin/client`

```
./bin/client [global-options] <command> [command-options]
```

The client talks to the coordinator only through `protocol_rpc()` (M1), one TCP
connection per request/response. It never connects to Oracle Database.

## Global options

| Option | Default | Description |
|---|---|---|
| `--host` | `127.0.0.1` (`DEFAULT_HOST`) | Coordinator hostname or IP address |
| `--port` | `8080` (`DEFAULT_PORT`) | Coordinator port |
| `--help` | N/A | Display usage information |

## Commands

| Command | Arguments | Purpose |
|---|---|---|
| `submit prime_count` | `--limit <number>` | Submit prime-counting task |
| `submit sleep` | `--seconds <number>` | Submit long-running test task |
| `submit fail` | none | Submit intentional failure task |
| `status` | `<job_id>` | Retrieve individual job details |
| `jobs` | `--offset`, `--limit` | List submitted jobs |
| `workers` | `--offset`, `--limit` | List worker nodes |
| `help` | none | Display available commands |

Additional submission options (all `submit` commands):

| Option | Default | Description |
|---|---|---|
| `--retries` | 3 (`DEFAULT_MAX_RETRIES`) | Maximum retries after the initial attempt |
| `--timeout` | 30 (`DEFAULT_JOB_TIMEOUT_SEC`) | Maximum execution time in seconds |

List commands: default `--offset` 0, default `--limit` 20 (`MAX_PAGE_SIZE`).
Global options go before the command; command options after it.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | Command completed successfully |
| 1 | Network, protocol or server error |
| 2 | Invalid command-line arguments |

Errors go to stderr; normal output goes to stdout.

## Command behaviour and expected output

### 1. `submit prime_count --limit 1000000`

Builds a `JobSpec` (`job_type = "prime_count"`, `payload = {"limit":1000000}`,
`max_retries`, `timeout_sec`), validates it, sends `SUBMIT_JOB`:

```json
{"type":"SUBMIT_JOB","request_id":"req-001","job_type":"prime_count",
 "payload":{"limit":1000000},"max_retries":3,"timeout_sec":30}
```

On `ACK` it prints the complete generated job ID (never shortened, so it can be passed
to `status`):

```
Job submitted successfully.

Job ID:       aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
Job type:     prime_count
Status:       PENDING
```

On `ERROR` it prints the message and exits 1. A submission is never retried
automatically. If the network fails after the request may have been sent (connection
lost, timeout, unreadable reply) the client says so and exits 1:

```
error: network error: coordinator at 127.0.0.1:8080 did not respond in time
note: the submission outcome might be unknown. Check './bin/client jobs' before submitting again;
the client never resubmits automatically.
```

### 2. `submit sleep --seconds 20`

Same flow with `job_type = "sleep"`, payload `{"seconds":20}`; the output has the same three lines.

### 3. `submit fail --retries 2`

Same flow with `job_type = "fail"`, payload `{}`. The job runs at most three times
(one initial attempt plus two retries).

### 4. `status <job_id>`

```
JOB DETAILS
----------------------------------------
Job ID:       8a21f0c3...
Job type:     prime_count
Status:       COMPLETED
Worker:       worker-01
Attempts:     1
Max retries:  3
Result:       {"count":78498}
----------------------------------------
```

- PENDING jobs show `Worker: -` (never a stale worker).
- FAILED jobs add an `Error:` line with the latest error message.
- `Result:` appears only for COMPLETED jobs; it is the serialized JSON string as stored.

### 5. `jobs [--offset N] [--limit N]`

```
JOB ID       TYPE          STATUS       ATTEMPTS
------------------------------------------------
8a21f0c3...  prime_count   COMPLETED    1
94e12ab0...  sleep         RUNNING      1
72bcf1a0...  fail          PENDING      2
681f00d1...  prime_count   FAILED       4
------------------------------------------------
Showing 4 jobs.
```

IDs are shortened to 8 characters plus `...` in lists only (the shortening is visible,
never silent). When a full page is returned, a hint follows:
`More jobs may exist. Use --offset 20.` An empty result prints `No jobs found.`

### 6. `workers [--offset N] [--limit N]`

```
WORKER ID    HOSTNAME     STATUS    CURRENT JOB
------------------------------------------------
worker-01    lab-pc-01    BUSY      94e12ab0...
worker-02    lab-pc-02    IDLE      -
worker-03    lab-pc-03    OFFLINE   -
------------------------------------------------
Online on this page: 2
Offline on this page: 1
```

`BUSY` and `IDLE` count as online. The CURRENT JOB column shows a job only for BUSY workers; other states show `-`. The counts say "on this page" because the
client only sees one page; they are never presented as totals. Worker session IDs are never
displayed. An empty result prints `No workers found.`

## Validation and error handling

All checks below run before anything is sent, unless marked "server".

| Invalid command or input | Behaviour | Exit |
|---|---|---|
| Unknown command | Print error and usage | 2 |
| Missing required argument | Print "missing argument" error | 2 |
| Unknown option, extra argument, repeated option | Print error and usage | 2 |
| Negative or non-numeric prime limit | Reject job | 2 |
| Sleep duration outside allowed range | Reject job | 2 |
| Unsupported job type | Reject job | 2 |
| Invalid port (not 1 to 65535) | Reject connection configuration | 2 |
| Malformed job ID (empty, over 36 characters, not hex or `-`) | Reject before sending | 2 |
| `--offset` negative, `--limit` 0 or above `MAX_PAGE_SIZE` | Reject | 2 |
| Payload longer than `LQ_PAYLOAD_CAP` - 1 | Reject job | 2 |
| Coordinator unavailable | `error: network error: cannot reach coordinator at HOST:PORT` (or `did not respond in time`) | 1 |
| Unknown job ID (server) | `error: job not found: <id>` | 1 |
| Other `ERROR` reply (server) | `error: coordinator returned error (code N): <message>` | 1 |
| Malformed server response (bad JSON, missing or mistyped fields, unknown status string, missing `count`, wrong type, mismatched `request_id`) | `error: protocol error: ...`, nothing printed, no crash | 1 |
| Identifier, job type or result too long for the shared buffers | Treated as a malformed response; never silently truncated | 1 |

Field checks use `task_validate()` (M3) for the authoritative job-parameter rules,
so the CLI and the worker never disagree. Text from the server is printed with
control characters replaced, so a reply cannot inject terminal escape codes.

A sleep duration longer than `--timeout` is deliberately allowed (TC11 needs it).

## Protocol mapping

| Command | Request `type` | Extra request fields | ACK fields used |
|---|---|---|---|
| submit | `SUBMIT_JOB` | `job_type`, `payload` (object), `max_retries`, `timeout_sec` | `job_id` |
| status | `GET_STATUS` | `job_id` | job fields |
| jobs | `LIST_JOBS` | `offset`, `limit` | jobs array |
| workers | `LIST_WORKERS` | `offset`, `limit` | workers array |

Every request carries `type` and a unique `request_id`; the reply's `request_id`
must match. `ERROR` carries a numeric `LqStatus` code and a message.
States are upper case strings; `last_heartbeat` is Unix seconds.

## Implementation notes

- Payloads: `prime_count` sends `{"limit":N}`, `sleep` sends `{"seconds":N}`, `fail` sends `{}`.
  The payload is sent as exact JSON text, so large numbers are not rounded.
- Option values are strict whole numbers; `-5`, `1.5`, `abc` and values beyond the
  option's range are rejected with exit code 2 and nothing is sent.
- `--help` also works after a command (`./bin/client jobs --help`).
- Request IDs look like `req-<pid>-<counter>`.
- If the coordinator replies `ERROR` without a valid LqStatus code, the client treats it as `LQ_ERR_INTERNAL`.

## Reply layout the client expects (assumed, M1 to confirm)

```
SUBMIT_JOB    ACK {"job_id": "..."}
GET_STATUS    ACK {"job": {"job_id","job_type","status","worker_id","attempts","max_retries","result","error"}}
              (the same fields directly in the ACK are also accepted)
LIST_JOBS     ACK {"jobs": [{"job_id","job_type","status","attempts"}, ...], "count": N}
LIST_WORKERS  ACK {"workers": [{"worker_id","hostname","status","current_job_id"}, ...], "count": N}
any failure   ERROR {"code": <LqStatus, negative>, "message": "..."}
```

`count` must be present (Phase 2: "parse jobs[] and count"). It is taken as the number of
entries on this page; if it differs from the array length the client prints a warning to
stderr and shows the entries it received.

## Open questions for the team

1. The GET_STATUS, LIST_JOBS and LIST_WORKERS reply layouts are not in the shared
   contract (M1 to confirm: field names, whether the job is nested, page totals).
2. Sleep payload key (`seconds`) and the allowed range come from M3's job spec.
3. Lists shorten IDs, but `status` needs the full ID. Proposal: add `jobs --full-ids`.
4. Phase 2 shows a three-line submit output; Max retries and Timeout are no longer printed
   (the Phase 1 example had them). Confirm which one the team wants.
5. `MAX_PAGE_SIZE` (20) is used as the upper bound for `--limit`.
