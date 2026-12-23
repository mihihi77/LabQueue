#include <string.h>
#include "cJSON.h"
#include "client.h"
#include "mock_rpc.h"
#include "test_util.h"

#define ID_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define ID_B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define ID_C "cccccccccccccccccccccccccccccccc"
#define HEAD "{\"type\":\"ACK\",\"request_id\":\"%REQID%\","
/* the same prefix for use inside printf-style format strings */
#define HEAD_FMT "{\"type\":\"ACK\",\"request_id\":\"%%REQID%%\","
#define ERROR_REPLY(code, message) \
    "{\"type\":\"ERROR\",\"request_id\":\"%REQID%\",\"code\":" #code ",\"message\":\"" message "\"}"

static char out[16384];
static char err[16384];
static ClientConfig config;

static void setup(void)
{
    memset(&config, 0, sizeof(config));
    snprintf(config.host, sizeof(config.host), "%s", "127.0.0.1");
    config.port = 8080;
    mock_rpc_reset();
}

static JobSpec make_spec(const char *type, const char *payload)
{
    JobSpec spec;
    memset(&spec, 0, sizeof(spec));
    snprintf(spec.job_type, sizeof(spec.job_type), "%s", type);
    snprintf(spec.payload, sizeof(spec.payload), "%s", payload);
    spec.max_retries = 3;
    spec.timeout_sec = 30;
    return spec;
}

static LqStatus submit(const JobSpec *spec, char job_id[LQ_ID_CAP])
{
    capture_begin();
    LqStatus status = client_submit(&config, spec, job_id);
    capture_end(out, sizeof(out), err, sizeof(err));
    return status;
}

static LqStatus get_status(const char *id, Job *job)
{
    capture_begin();
    LqStatus status = client_get_status(&config, id, job);
    capture_end(out, sizeof(out), err, sizeof(err));
    return status;
}

static void test_submit_success(void)
{
    char job_id[LQ_ID_CAP] = "";
    JobSpec spec = make_spec("prime_count", "{\"limit\":1000}");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job_id\":\"" ID_A "\"}");
    CHECK_INT(submit(&spec, job_id), LQ_OK);
    CHECK_STR(job_id, ID_A);
    CHECK_INT(mock_rpc_call_count(), 1);
    CHECK_STR(mock_rpc_last_host(), "127.0.0.1");
    CHECK_INT(mock_rpc_last_port(), 8080);

    char *text = cJSON_PrintUnformatted(mock_rpc_last_request());
    CHECK_CONTAINS(text, "\"type\":\"SUBMIT_JOB\"");
    CHECK_CONTAINS(text, "\"request_id\":\"req-");
    CHECK_CONTAINS(text, "\"job_type\":\"prime_count\"");
    CHECK_CONTAINS(text, "\"payload\":{\"limit\":1000}");
    CHECK_CONTAINS(text, "\"max_retries\":3");
    CHECK_CONTAINS(text, "\"timeout_sec\":30");
    free(text);
    CHECK_STR(err, "");
}

static void test_submit_input_checks(void)
{
    char job_id[LQ_ID_CAP];
    JobSpec spec = make_spec("prime_count", "{\"limit\":1000}");
    JobSpec bad_type = make_spec("rm_rf", "{}");
    JobSpec bad_limit = make_spec("prime_count", "{\"limit\":-1}");
    JobSpec bad_json = make_spec("fail", "not json");
    JobSpec array = make_spec("fail", "[1]");
    JobSpec zero_timeout = make_spec("fail", "{}");
    zero_timeout.timeout_sec = 0;

    setup();
    CHECK_INT(client_submit(NULL, &spec, job_id), LQ_ERR_INVALID);
    CHECK_INT(client_submit(&config, NULL, job_id), LQ_ERR_INVALID);
    CHECK_INT(client_submit(&config, &spec, NULL), LQ_ERR_INVALID);
    CHECK_INT(submit(&bad_type, job_id), LQ_ERR_INVALID);
    CHECK_INT(submit(&bad_limit, job_id), LQ_ERR_INVALID);
    CHECK_INT(submit(&bad_json, job_id), LQ_ERR_INVALID);
    CHECK_INT(submit(&array, job_id), LQ_ERR_INVALID);
    CHECK_INT(submit(&zero_timeout, job_id), LQ_ERR_INVALID);
    CHECK_INT(mock_rpc_call_count(), 0);
}

static void test_submit_failures(void)
{
    char job_id[LQ_ID_CAP] = "";
    JobSpec spec = make_spec("fail", "{}");

    setup();
    mock_rpc_reply(LQ_ERR_NETWORK, NULL);
    CHECK_INT(submit(&spec, job_id), LQ_ERR_NETWORK);
    CHECK_CONTAINS(err, "cannot reach coordinator");
    CHECK_CONTAINS(err, "submission outcome might be unknown");
    CHECK_INT(mock_rpc_call_count(), 1);
    CHECK_STR(job_id, "");

    setup();
    mock_rpc_reply(LQ_ERR_TIMEOUT, NULL);
    CHECK_INT(submit(&spec, job_id), LQ_ERR_TIMEOUT);
    CHECK_CONTAINS(err, "did not respond in time");
    CHECK_CONTAINS(err, "submission outcome might be unknown");

    setup();
    mock_rpc_reply(LQ_ERR_INVALID, NULL);
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);
    CHECK_CONTAINS(err, "protocol error");
    CHECK_CONTAINS(err, "might be unknown");

    setup();
    mock_rpc_reply(LQ_OK, ERROR_REPLY(-3, "database unavailable"));
    CHECK_INT(submit(&spec, job_id), LQ_ERR_DATABASE);
    CHECK_CONTAINS(err, "(code -3): database unavailable");
    CHECK_NOT_CONTAINS(err, "might be unknown");

    setup();
    mock_rpc_reply(LQ_OK, ERROR_REPLY(-1, "invalid job"));
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INVALID);

    setup();
    mock_rpc_reply(LQ_OK, ERROR_REPLY(-99, "weird"));
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);
    CHECK_CONTAINS(err, "weird");

    setup();
    mock_rpc_reply(LQ_OK, "{\"type\":\"ERROR\",\"request_id\":\"%REQID%\"}");
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);
    CHECK_CONTAINS(err, "no message");

    setup();
    mock_rpc_reply(LQ_OK, "{\"type\":\"ERROR\",\"request_id\":\"%REQID%\",\"code\":-3,\"message\":\"bad \\u001b[31mred\"}");
    CHECK_INT(submit(&spec, job_id), LQ_ERR_DATABASE);
    CHECK_NOT_CONTAINS(err, "\x1b");
    CHECK_CONTAINS(err, "bad ?[31mred");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"nothing\":1}");
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);
    CHECK_CONTAINS(err, "missing a valid job_id");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job_id\":\"" ID_A "0000000\"}");
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job_id\":5}");
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);

    setup();
    mock_rpc_reply(LQ_OK, "{\"type\":\"ACK\",\"request_id\":\"req-other\",\"job_id\":\"" ID_A "\"}");
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);
    CHECK_CONTAINS(err, "request_id mismatch");

    setup();
    mock_rpc_reply(LQ_OK, "{\"type\":\"NO_JOB\",\"request_id\":\"%REQID%\"}");
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);
    CHECK_CONTAINS(err, "unexpected reply type");

    setup();
    mock_rpc_reply(LQ_OK, "{\"request_id\":\"%REQID%\"}");
    CHECK_INT(submit(&spec, job_id), LQ_ERR_INTERNAL);
    CHECK_STR(job_id, "");
}

static void test_get_status(void)
{
    Job job;

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
                                "\"worker_id\":\"worker-01\",\"job_type\":\"prime_count\","
                                "\"payload\":{\"limit\":1000},\"timeout_sec\":30,"
                                "\"status\":\"COMPLETED\",\"attempts\":1,\"max_retries\":3,"
                                "\"result\":\"{\\\"count\\\":168}\",\"error\":\"\"}}");
    CHECK_INT(get_status(ID_A, &job), LQ_OK);
    CHECK_STR(job.job_id, ID_A);
    CHECK_STR(job.spec.job_type, "prime_count");
    CHECK_INT(job.status, JOB_COMPLETED);
    CHECK_STR(job.worker_id, "worker-01");
    CHECK_INT(job.attempts, 1);
    CHECK_INT(job.spec.max_retries, 3);
    CHECK_INT(job.spec.timeout_sec, 30);
    CHECK_STR(job.spec.payload, "{\"limit\":1000}");
    CHECK_STR(job.result, "{\"count\":168}");
    char *text = cJSON_PrintUnformatted(mock_rpc_last_request());
    CHECK_CONTAINS(text, "\"type\":\"GET_STATUS\"");
    CHECK_CONTAINS(text, "\"job_id\":\"" ID_A "\"");
    free(text);

    /* every status string maps to the shared enum */
    const char *names[] = {"PENDING", "RUNNING", "COMPLETED", "FAILED"};
    JobStatus expected[] = {JOB_PENDING, JOB_RUNNING, JOB_COMPLETED, JOB_FAILED};
    for (int i = 0; i < 4; i++) {
        char reply[768];
        snprintf(reply, sizeof(reply), HEAD_FMT
                 "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
                 "\"worker_id\":\"\",\"job_type\":\"fail\",\"payload\":{},"
                 "\"timeout_sec\":30,\"status\":\"%s\",\"attempts\":2,"
                 "\"max_retries\":3,\"result\":\"\",\"error\":\"\"}}", names[i]);
        setup();
        mock_rpc_reply(LQ_OK, reply);
        CHECK_INT(get_status(ID_A, &job), LQ_OK);
        CHECK_INT(job.status, expected[i]);
        CHECK_STR(job.job_id, ID_A);
    }

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
                                "\"worker_id\":\"worker-01\",\"job_type\":\"fail\",\"payload\":{},"
                                "\"timeout_sec\":30,\"status\":\"FAILED\",\"error\":\"boom\","
                                "\"attempts\":4,\"max_retries\":3,\"result\":\"\"}");
    CHECK_INT(get_status(ID_A, &job), LQ_OK); /* fields at the top level of the ACK */
    CHECK_INT(job.status, JOB_FAILED);
    CHECK_STR(job.error, "boom");

    /* values exceeding shared byte capacities are rejected, never truncated */
    char long_error[400], reply[1200];
    memset(long_error, 'e', sizeof(long_error) - 1);
    long_error[sizeof(long_error) - 1] = '\0';
    snprintf(reply, sizeof(reply), HEAD_FMT
             "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
             "\"worker_id\":\"\",\"job_type\":\"fail\",\"payload\":{},"
             "\"timeout_sec\":30,\"status\":\"FAILED\",\"attempts\":1,"
             "\"max_retries\":3,\"result\":\"\",\"error\":\"%s\"}}", long_error);
    setup();
    mock_rpc_reply(LQ_OK, reply);
    CHECK_INT(get_status(ID_A, &job), LQ_ERR_INTERNAL);
    CHECK_CONTAINS(err, "protocol error");

    /* malformed fields are rejected */
    const char *malformed[] = {
        HEAD "\"job\":{\"job_type\":\"sleep\"}}",
        HEAD "\"job\":{\"status\":\"DONE\"}}",
        HEAD "\"job\":{\"status\":3}}",
        HEAD "\"job\":{\"status\":\"PENDING\",\"worker_id\":7}}",
        HEAD "\"job\":{\"status\":\"PENDING\",\"error\":7}}",
        HEAD "\"job\":{\"status\":\"PENDING\",\"job_id\":\"" ID_A ID_B "\"}}",
        HEAD "\"job\":{\"status\":\"PENDING\",\"worker_id\":\"0123456789012345678901234567890123456789012345678901234567890123\"}}",
        HEAD "\"job\":{\"status\":\"PENDING\",\"job_type\":\"0123456789012345678901234567890123\"}}",
        HEAD "\"job\":[1,2]}",
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i++) {
        setup();
        mock_rpc_reply(LQ_OK, malformed[i]);
        CHECK_INT(get_status(ID_A, &job), LQ_ERR_INTERNAL);
        CHECK_CONTAINS(err, "protocol error");
    }

    /* an oversized result is rejected instead of truncated */
    static char big[LQ_RESULT_CAP + 64];
    static char big_reply[LQ_RESULT_CAP + 512];
    memset(big, '9', LQ_RESULT_CAP + 20);
    big[LQ_RESULT_CAP + 20] = '\0';
    snprintf(big_reply, sizeof(big_reply), HEAD_FMT
             "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
             "\"worker_id\":\"worker-01\",\"job_type\":\"prime_count\",\"payload\":{},"
             "\"timeout_sec\":30,\"status\":\"COMPLETED\",\"attempts\":1,"
             "\"max_retries\":3,\"result\":\"%s\",\"error\":\"\"}}", big);
    setup();
    mock_rpc_reply(LQ_OK, big_reply);
    CHECK_INT(get_status(ID_A, &job), LQ_ERR_INTERNAL);

    /* a result of exactly the maximum length is kept whole */
    memset(big, '8', LQ_RESULT_CAP - 1);
    big[LQ_RESULT_CAP - 1] = '\0';
    snprintf(big_reply, sizeof(big_reply), HEAD_FMT
             "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
             "\"worker_id\":\"worker-01\",\"job_type\":\"prime_count\",\"payload\":{},"
             "\"timeout_sec\":30,\"status\":\"COMPLETED\",\"attempts\":1,"
             "\"max_retries\":3,\"result\":\"%s\",\"error\":\"\"}}", big);
    setup();
    mock_rpc_reply(LQ_OK, big_reply);
    CHECK_INT(get_status(ID_A, &job), LQ_OK);
    CHECK_INT(strlen(job.result), LQ_RESULT_CAP - 1);

    /* server and network errors */
    setup();
    mock_rpc_reply(LQ_OK, ERROR_REPLY(-4, "no such job"));
    CHECK_INT(get_status(ID_A, &job), LQ_ERR_NOT_FOUND);
    CHECK_CONTAINS(err, "job not found: " ID_A);
    setup();
    mock_rpc_reply(LQ_ERR_NETWORK, NULL);
    CHECK_INT(get_status(ID_A, &job), LQ_ERR_NETWORK);
    CHECK_NOT_CONTAINS(err, "might be unknown");
    setup();
    mock_rpc_reply(LQ_ERR_TIMEOUT, NULL);
    CHECK_INT(get_status(ID_A, &job), LQ_ERR_TIMEOUT);
    setup();
    mock_rpc_reply(LQ_OK, ERROR_REPLY(-3, "db down"));
    CHECK_INT(get_status(ID_A, &job), LQ_ERR_DATABASE);

    /* bad arguments never reach the network */
    setup();
    CHECK_INT(client_get_status(NULL, ID_A, &job), LQ_ERR_INVALID);
    CHECK_INT(client_get_status(&config, NULL, &job), LQ_ERR_INVALID);
    CHECK_INT(client_get_status(&config, ID_A, NULL), LQ_ERR_INVALID);
    CHECK_INT(client_get_status(&config, "", &job), LQ_ERR_INVALID);
    CHECK_INT(client_get_status(&config, "zzzz", &job), LQ_ERR_INVALID);
    CHECK_INT(client_get_status(&config, ID_A ID_B, &job), LQ_ERR_INVALID);
    CHECK_INT(mock_rpc_call_count(), 0);
}

static void test_status_display(void)
{
    Job job;
    memset(&job, 0, sizeof(job));
    snprintf(job.job_id, sizeof(job.job_id), "%s", ID_A);
    snprintf(job.spec.job_type, sizeof(job.spec.job_type), "sleep");
    snprintf(job.worker_id, sizeof(job.worker_id), "worker-02");
    job.attempts = 2;
    job.spec.max_retries = 3;
    snprintf(job.error, sizeof(job.error), "earlier failure");

    /* the functions below are exercised through client_run in the CLI tests; here we
     * check the status mapping through the public API with a PENDING job that still
     * carries a stale worker_id from a previous attempt */
    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
                                "\"job_type\":\"sleep\",\"payload\":{\"seconds\":2},\"timeout_sec\":30,"
                                "\"status\":\"PENDING\",\"worker_id\":\"worker-02\","
                                "\"attempts\":2,\"max_retries\":3,\"result\":\"\",\"error\":\"\"}}");
    char *argv[] = {"client", "status", ID_A};
    extern int client_run(int, char **);
    capture_begin();
    int code = client_run(3, argv);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    CHECK_CONTAINS(out, "Status:       PENDING");
    CHECK_CONTAINS(out, "Worker:       -");
    CHECK_NOT_CONTAINS(out, "worker-02");
    CHECK_NOT_CONTAINS(out, "Result:");
    CHECK_NOT_CONTAINS(out, "Error:");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
                                "\"job_type\":\"fail\",\"payload\":{},\"timeout_sec\":30,"
                                "\"status\":\"FAILED\",\"worker_id\":\"worker-02\","
                                "\"attempts\":3,\"max_retries\":2,\"result\":\"\","
                                "\"error\":\"simulated failure\"}}");
    capture_begin();
    code = client_run(3, argv);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    CHECK_CONTAINS(out, "Status:       FAILED");
    CHECK_CONTAINS(out, "Error:        simulated failure");
    CHECK_CONTAINS(out, "Worker:       worker-02");
    CHECK_NOT_CONTAINS(out, "Result:");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
                                "\"job_type\":\"fail\",\"payload\":{},\"timeout_sec\":30,"
                                "\"status\":\"FAILED\",\"worker_id\":\"\",\"attempts\":1,"
                                "\"max_retries\":3,\"result\":\"\",\"error\":\"\"}}");
    capture_begin();
    code = client_run(3, argv);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_CONTAINS(out, "Error:        -");

    /* the complete job ID and result are printed, never shortened */
    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"job\":{\"job_id\":\"" ID_A "\",\"attempt_id\":\"" ID_B "\","
                                "\"job_type\":\"prime_count\",\"payload\":{\"limit\":1000000},\"timeout_sec\":30,"
                                "\"status\":\"COMPLETED\",\"worker_id\":\"w\",\"attempts\":1,"
                                "\"max_retries\":3,\"result\":\"{\\\"count\\\":78498,\\\"limit\\\":1000000}\",\"error\":\"\"}}");
    capture_begin();
    code = client_run(3, argv);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_CONTAINS(out, "Job ID:       " ID_A "\n");
    CHECK_CONTAINS(out, "Result:       {\"count\":78498,\"limit\":1000000}\n");
    CHECK_NOT_CONTAINS(out, "...");
}

#define JOB_ROW(id, type, status, attempts) \
    "{\"job_id\":\"" id "\",\"job_type\":\"" type "\",\"status\":\"" status "\",\"attempts\":" #attempts "}"

static void test_list_jobs(void)
{
    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"jobs\":[" JOB_ROW(ID_A, "prime_count", "COMPLETED", 1) ","
                                JOB_ROW(ID_B, "sleep", "RUNNING", 1) "," JOB_ROW(ID_C, "fail", "PENDING", 2) "],\"count\":3}");
    capture_begin();
    LqStatus status = client_list_jobs(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(status, LQ_OK);
    CHECK_STR(out,
              "JOB ID       TYPE          STATUS       ATTEMPTS\n"
              "------------------------------------------------\n"
              "aaaaaaaa...  prime_count   COMPLETED    1\n"
              "bbbbbbbb...  sleep         RUNNING      1\n"
              "cccccccc...  fail          PENDING      2\n"
              "------------------------------------------------\n"
              "Showing 3 jobs.\n");
    CHECK_STR(err, "");
    char *text = cJSON_PrintUnformatted(mock_rpc_last_request());
    CHECK_CONTAINS(text, "\"type\":\"LIST_JOBS\"");
    CHECK_CONTAINS(text, "\"offset\":0,\"limit\":20");
    free(text);

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"jobs\":[" JOB_ROW(ID_A, "sleep", "FAILED", 4) "],\"count\":1}");
    capture_begin();
    status = client_list_jobs(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_CONTAINS(out, "Showing 1 job.\n");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"jobs\":[" JOB_ROW(ID_A, "sleep", "FAILED", 4) "," JOB_ROW(ID_B, "sleep", "FAILED", 4)
                                "],\"count\":2}");
    capture_begin();
    status = client_list_jobs(&config, 10, 2);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_CONTAINS(out, "Use --offset 12.");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"jobs\":[],\"count\":0}");
    capture_begin();
    status = client_list_jobs(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(status, LQ_OK);
    CHECK_STR(out, "No jobs found.\n");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"jobs\":[" JOB_ROW(ID_A, "sleep", "FAILED", 4) "],\"count\":5}");
    capture_begin();
    status = client_list_jobs(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(status, LQ_ERR_INTERNAL);
    CHECK_STR(out, "");
    CHECK_CONTAINS(err, "protocol error: list count does not match");

    const char *malformed[] = {
        HEAD "\"jobs\":[]}",
        HEAD "\"count\":0}",
        HEAD "\"jobs\":{},\"count\":0}",
        HEAD "\"jobs\":[],\"count\":\"0\"}",
        HEAD "\"jobs\":[],\"count\":-1}",
        HEAD "\"jobs\":[5],\"count\":1}",
        HEAD "\"jobs\":[{\"job_id\":\"" ID_A "\",\"job_type\":\"sleep\",\"status\":\"WAT\",\"attempts\":1}],\"count\":1}",
        HEAD "\"jobs\":[{\"job_type\":\"sleep\",\"status\":\"PENDING\",\"attempts\":1}],\"count\":1}",
        HEAD "\"jobs\":[{\"job_id\":\"" ID_A "\",\"status\":\"PENDING\",\"attempts\":1}],\"count\":1}",
        HEAD "\"jobs\":[{\"job_id\":\"" ID_A "\",\"job_type\":\"sleep\",\"status\":\"PENDING\"}],\"count\":1}",
        HEAD "\"jobs\":[{\"job_id\":\"" ID_A ID_B "\",\"job_type\":\"sleep\",\"status\":\"PENDING\",\"attempts\":1}],\"count\":1}",
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i++) {
        setup();
        mock_rpc_reply(LQ_OK, malformed[i]);
        capture_begin();
        status = client_list_jobs(&config, 0, 20);
        capture_end(out, sizeof(out), err, sizeof(err));
        CHECK_INT(status, LQ_ERR_INTERNAL);
        CHECK_CONTAINS(err, "protocol error");
        CHECK_STR(out, ""); /* nothing is printed for a malformed list */
    }

    setup();
    mock_rpc_reply(LQ_OK, ERROR_REPLY(-3, "db down"));
    capture_begin();
    status = client_list_jobs(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(status, LQ_ERR_DATABASE);
    setup();
    mock_rpc_reply(LQ_ERR_NETWORK, NULL);
    capture_begin();
    status = client_list_jobs(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(status, LQ_ERR_NETWORK);

    setup();
    CHECK_INT(client_list_jobs(&config, 0, 0), LQ_ERR_INVALID);
    CHECK_INT(client_list_jobs(&config, 0, 21), LQ_ERR_INVALID);
    CHECK_INT(client_list_jobs(NULL, 0, 20), LQ_ERR_INVALID);
    CHECK_INT(mock_rpc_call_count(), 0);
}

static void test_list_workers(void)
{
    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"workers\":["
        "{\"worker_id\":\"worker-01\",\"hostname\":\"lab-pc-01\",\"status\":\"BUSY\",\"current_job_id\":\"" ID_B "\",\"session_id\":\"SECRET-SESSION-1\"},"
        "{\"worker_id\":\"worker-02\",\"hostname\":\"lab-pc-02\",\"status\":\"IDLE\",\"current_job_id\":\"\",\"session_id\":\"SECRET-SESSION-2\"},"
        "{\"worker_id\":\"worker-03\",\"hostname\":\"lab-pc-03\",\"status\":\"OFFLINE\",\"current_job_id\":null,\"session_id\":\"SECRET-SESSION-3\"}],\"count\":3}");
    capture_begin();
    LqStatus status = client_list_workers(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(status, LQ_OK);
    CHECK_STR(out,
              "WORKER ID    HOSTNAME     STATUS    CURRENT JOB\n"
              "------------------------------------------------\n"
              "worker-01    lab-pc-01    BUSY      bbbbbbbb...\n"
              "worker-02    lab-pc-02    IDLE      -\n"
              "worker-03    lab-pc-03    OFFLINE   -\n"
              "------------------------------------------------\n"
              "Online on this page: 2\n"
              "Offline on this page: 1\n");
    CHECK_NOT_CONTAINS(out, "SECRET-SESSION");
    char *text = cJSON_PrintUnformatted(mock_rpc_last_request());
    CHECK_CONTAINS(text, "\"type\":\"LIST_WORKERS\"");
    CHECK_CONTAINS(text, "\"offset\":0,\"limit\":20");
    free(text);

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"workers\":[],\"count\":0}");
    capture_begin();
    status = client_list_workers(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_STR(out, "No workers found.\n");

    setup();
    mock_rpc_reply(LQ_OK, HEAD "\"workers\":[{\"worker_id\":\"a-very-long-worker-identifier\",\"hostname\":\"h\",\"status\":\"IDLE\"}],\"count\":1}");
    capture_begin();
    status = client_list_workers(&config, 4, 1);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(status, LQ_OK);
    CHECK_CONTAINS(out, "a-very-long-worker-identifier");
    CHECK_CONTAINS(out, "Use --offset 5.");

    const char *malformed[] = {
        HEAD "\"workers\":[{\"worker_id\":\"w\",\"hostname\":\"h\",\"status\":\"SLEEPING\"}],\"count\":1}",
        HEAD "\"workers\":[{\"hostname\":\"h\",\"status\":\"IDLE\"}],\"count\":1}",
        HEAD "\"workers\":[{\"worker_id\":\"w\",\"status\":\"IDLE\"}],\"count\":1}",
        HEAD "\"workers\":[{\"worker_id\":\"w\",\"hostname\":\"h\"}],\"count\":1}",
        HEAD "\"workers\":[{\"worker_id\":\"w\",\"hostname\":\"h\",\"status\":\"BUSY\",\"current_job_id\":9}],\"count\":1}",
        HEAD "\"workers\":[{\"worker_id\":\"w\",\"hostname\":\"h\",\"status\":\"BUSY\",\"current_job_id\":\"" ID_A ID_B "\"}],\"count\":1}",
        HEAD "\"workers\":[3],\"count\":1}",
        HEAD "\"workers\":[]}",
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i++) {
        setup();
        mock_rpc_reply(LQ_OK, malformed[i]);
        capture_begin();
        status = client_list_workers(&config, 0, 20);
        capture_end(out, sizeof(out), err, sizeof(err));
        CHECK_INT(status, LQ_ERR_INTERNAL);
        CHECK_STR(out, "");
    }

    setup();
    mock_rpc_reply(LQ_OK, ERROR_REPLY(-7, "internal"));
    capture_begin();
    status = client_list_workers(&config, 0, 20);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(status, LQ_ERR_INTERNAL);
    CHECK_CONTAINS(err, "(code -7): internal");

    setup();
    CHECK_INT(client_list_workers(&config, 0, 0), LQ_ERR_INVALID);
    CHECK_INT(client_list_workers(&config, 0, 99), LQ_ERR_INVALID);
    CHECK_INT(mock_rpc_call_count(), 0);
}

int main(void)
{
    test_submit_success();
    test_submit_input_checks();
    test_submit_failures();
    test_get_status();
    test_status_display();
    test_list_jobs();
    test_list_workers();
    mock_rpc_reset();
    return finish_tests("test_client");
}
