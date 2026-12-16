# Client CLI specification 

Executable: `./bin/client`

```
./bin/client [global-options] <command> [command-options]
```

The client talks to the coordinator ONLY through `protocol_rpc()`, one TCP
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
| 1 | Network, server or execution error |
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

On `ACK` it prints the generated job ID (shown in full so it can be passed to `status`):

```
Job submitted successfully.

Job ID:       8a21f0c3...
Job type:     prime_count
Status:       PENDING
Max retries:  3
Timeout:      30 seconds
```

On `ERROR` it prints the message and exits 1. A submission is never retried
automatically after an ambiguous network failure (it could create a duplicate job).

### 2. `submit sleep --seconds 20`

Same flow with `job_type = "sleep"`, payload `{"seconds":20}`. Output uses the same
layout as above.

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

IDs are shortened to 8 characters plus `...` in lists only. When a full page is
returned, a hint follows: `More jobs may exist. Use --offset 20.`

### 6. `workers [--offset N] [--limit N]`

```
WORKER ID    HOSTNAME     STATUS    CURRENT JOB
--------------------------------------------------
worker-01    lab-pc-01    BUSY      94e12ab0...
worker-02    lab-pc-02    IDLE      -
worker-03    lab-pc-03    OFFLINE   -
--------------------------------------------------
Online (this page): 2
Offline (this page): 1
```

`BUSY` and `IDLE` count as online. The CURRENT JOB column shows a job only for BUSY workers; other states show `-`. The counts always say "(this page)" because the
client only sees one page; they are never presented as totals.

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
| Malformed server response (bad JSON, missing fields, wrong type, mismatched `request_id`) | `error: protocol error: ...`, no crash | 1 |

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
