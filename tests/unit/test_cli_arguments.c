/* Unit tests for command-line parsing in client_run(), using the mock protocol_rpc(). */
#include <string.h>

#include "cJSON.h"
#include "client.h"
#include "mock_rpc.h"
#include "test_util.h"

#define ACK_SUBMIT "{\"type\":\"ACK\",\"request_id\":\"%REQID%\",\"job_id\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}"
#define ACK_JOBS_EMPTY "{\"type\":\"ACK\",\"request_id\":\"%REQID%\",\"jobs\":[],\"count\":0}"
#define ACK_WORKERS_EMPTY "{\"type\":\"ACK\",\"request_id\":\"%REQID%\",\"workers\":[],\"count\":0}"
#define ACK_STATUS                                                                             \
    "{\"type\":\"ACK\",\"request_id\":\"%REQID%\",\"job\":{\"job_id\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"," \
    "\"attempt_id\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\",\"job_type\":\"prime_count\"," \
    "\"payload\":{\"limit\":1000},\"timeout_sec\":30,\"status\":\"COMPLETED\"," \
    "\"worker_id\":\"worker-01\",\"attempts\":1,\"max_retries\":3," \
    "\"result\":\"{\\\"count\\\":168}\",\"error\":\"\"}}"

static char out[8192];
static char err[8192];

#define RUN(code, ...)                                                           \
    do {                                                                         \
        char *argv_[] = {"client", __VA_ARGS__};                                 \
        mock_rpc_reset();                                                        \
        capture_begin();                                                         \
        code = client_run((int)(sizeof(argv_) / sizeof(argv_[0])), argv_);       \
        capture_end(out, sizeof(out), err, sizeof(err));                         \
    } while (0)

/* Runs a command that must be rejected locally: exit 2, nothing sent, message shown. */
#define EXPECT_USAGE_ERROR(message, ...)                  \
    do {                                                  \
        int code_;                                        \
        RUN(code_, __VA_ARGS__);                          \
        CHECK_INT(code_, 2);                              \
        CHECK_INT(mock_rpc_call_count(), 0);              \
        CHECK_CONTAINS(err, message);                     \
    } while (0)

static char *request_text(void)
{
    return cJSON_PrintUnformatted(mock_rpc_last_request());
}

static void test_basic_commands(void)
{
    int code;
    char *no_args[] = {"client"};

    mock_rpc_reset();
    capture_begin();
    code = client_run(1, no_args);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 2);
    CHECK_CONTAINS(err, "missing command");
    CHECK_INT(mock_rpc_call_count(), 0);

    RUN(code, "help");
    CHECK_INT(code, 0);
    CHECK_CONTAINS(out, "Usage: ./bin/client [global-options] <command> [command-options]");
    CHECK_CONTAINS(out, "--retries");
    RUN(code, "--help");
    CHECK_INT(code, 0);
    CHECK_CONTAINS(out, "Usage:");
    RUN(code, "jobs", "--help");
    CHECK_INT(code, 0);
    CHECK_INT(mock_rpc_call_count(), 0);
    RUN(code, "submit", "--help");
    CHECK_INT(code, 0);

    EXPECT_USAGE_ERROR("unknown command 'frobnicate'", "frobnicate");
    EXPECT_USAGE_ERROR("unknown option '--verbose'", "--verbose", "jobs");
}

static void test_global_options(void)
{
    int code;
    mock_rpc_reset();

    char *defaults[] = {"client", "jobs"};
    mock_rpc_reply(LQ_OK, ACK_JOBS_EMPTY);
    capture_begin();
    code = client_run(2, defaults);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    CHECK_STR(mock_rpc_last_host(), "127.0.0.1");
    CHECK_INT(mock_rpc_last_port(), 8080);

    char *custom[] = {"client", "--host", "10.0.0.5", "--port", "9090", "jobs"};
    mock_rpc_reply(LQ_OK, ACK_JOBS_EMPTY);
    capture_begin();
    code = client_run(6, custom);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    CHECK_STR(mock_rpc_last_host(), "10.0.0.5");
    CHECK_INT(mock_rpc_last_port(), 9090);

    EXPECT_USAGE_ERROR("invalid port '0'", "--port", "0", "jobs");
    EXPECT_USAGE_ERROR("invalid port '65536'", "--port", "65536", "jobs");
    EXPECT_USAGE_ERROR("invalid port 'abc'", "--port", "abc", "jobs");
    EXPECT_USAGE_ERROR("invalid port '-1'", "--port", "-1", "jobs");
    EXPECT_USAGE_ERROR("invalid port ''", "--port", "", "jobs");
    EXPECT_USAGE_ERROR("requires a value", "--port");
    EXPECT_USAGE_ERROR("invalid host 'a b'", "--host", "a b", "jobs");
    EXPECT_USAGE_ERROR("invalid host '-x'", "--host", "-x", "jobs");
    EXPECT_USAGE_ERROR("invalid host ''", "--host", "", "jobs");
}

static void test_submit_parsing(void)
{
    int code;
    char *text;

    mock_rpc_reset();
    char *prime[] = {"client", "submit", "prime_count", "--limit", "1000"};
    mock_rpc_reply(LQ_OK, ACK_SUBMIT);
    capture_begin();
    code = client_run(5, prime);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    text = request_text();
    CHECK_CONTAINS(text, "\"type\":\"SUBMIT_JOB\"");
    CHECK_CONTAINS(text, "\"job_type\":\"prime_count\"");
    CHECK_CONTAINS(text, "\"payload\":{\"limit\":1000}");
    CHECK_CONTAINS(text, "\"max_retries\":3");
    CHECK_CONTAINS(text, "\"timeout_sec\":30");
    free(text);
    CHECK_STR(out,
              "Job submitted successfully.\n"
              "\n"
              "Job ID:       aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
              "Job type:     prime_count\n"
              "Status:       PENDING\n");

    /* Prime-count lower bound is 2; 0 and 1 must be rejected before RPC. */
    char *prime_lower[] = {"client", "submit", "prime_count", "--limit", "2"};
    mock_rpc_reply(LQ_OK, ACK_SUBMIT);
    capture_begin();
    code = client_run(5, prime_lower);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    text = request_text();
    CHECK_CONTAINS(text, "\"payload\":{\"limit\":2}");
    free(text);

    char *sleep_job[] = {"client", "submit", "sleep", "--seconds", "20"};
    mock_rpc_reply(LQ_OK, ACK_SUBMIT);
    capture_begin();
    code = client_run(5, sleep_job);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    text = request_text();
    CHECK_CONTAINS(text, "\"payload\":{\"seconds\":20}");
    free(text);

    char *fail_job[] = {"client", "submit", "fail", "--retries", "2", "--timeout", "5"};
    mock_rpc_reply(LQ_OK, ACK_SUBMIT);
    capture_begin();
    code = client_run(7, fail_job);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    text = request_text();
    CHECK_CONTAINS(text, "\"payload\":{}");
    CHECK_CONTAINS(text, "\"max_retries\":2");
    CHECK_CONTAINS(text, "\"timeout_sec\":5");
    free(text);

    char *zero_retries[] = {"client", "submit", "fail", "--retries", "0"};
    mock_rpc_reply(LQ_OK, ACK_SUBMIT);
    capture_begin();
    code = client_run(5, zero_retries);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    text = request_text();
    CHECK_CONTAINS(text, "\"max_retries\":0");
    free(text);
}

static void test_submit_rejections(void)
{
    EXPECT_USAGE_ERROR("requires a job type", "submit");
    EXPECT_USAGE_ERROR("unsupported job type 'rm_rf'", "submit", "rm_rf");
    EXPECT_USAGE_ERROR("missing required argument --limit", "submit", "prime_count");
    EXPECT_USAGE_ERROR("missing required argument --seconds", "submit", "sleep");
    EXPECT_USAGE_ERROR("job parameters rejected by validation", "submit", "prime_count", "--limit", "0");
    EXPECT_USAGE_ERROR("job parameters rejected by validation", "submit", "prime_count", "--limit", "1");
    EXPECT_USAGE_ERROR("must not be negative", "submit", "prime_count", "--limit", "-5");
    EXPECT_USAGE_ERROR("expects a whole number", "submit", "prime_count", "--limit", "abc");
    EXPECT_USAGE_ERROR("expects a whole number", "submit", "prime_count", "--limit", "1.5");
    EXPECT_USAGE_ERROR("expects a whole number", "submit", "prime_count", "--limit", "");
    EXPECT_USAGE_ERROR("too large", "submit", "prime_count", "--limit", "99999999999999999999999");
    EXPECT_USAGE_ERROR("rejected by validation", "submit", "sleep", "--seconds", "99999");
    EXPECT_USAGE_ERROR("must not be negative", "submit", "sleep", "--seconds", "-1");
    EXPECT_USAGE_ERROR("not valid for sleep", "submit", "sleep", "--limit", "5");
    EXPECT_USAGE_ERROR("not valid for prime_count", "submit", "prime_count", "--seconds", "5");
    EXPECT_USAGE_ERROR("takes no", "submit", "fail", "--limit", "5");
    EXPECT_USAGE_ERROR("more than once", "submit", "prime_count", "--limit", "5", "--limit", "6");
    EXPECT_USAGE_ERROR("requires a value", "submit", "prime_count", "--limit");
    EXPECT_USAGE_ERROR("unknown option '--bogus'", "submit", "fail", "--bogus", "1");
    EXPECT_USAGE_ERROR("unexpected argument 'extra'", "submit", "fail", "extra");
    EXPECT_USAGE_ERROR("at least 1", "submit", "fail", "--timeout", "0");
    EXPECT_USAGE_ERROR("expects a whole number", "submit", "fail", "--retries", "many");
    EXPECT_USAGE_ERROR("must not be negative", "submit", "fail", "--retries", "-1");
}

static void test_status_parsing(void)
{
    int code;
    char *text;
    char *valid[] = {"client", "status", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"};

    mock_rpc_reset();
    mock_rpc_reply(LQ_OK, ACK_STATUS);
    capture_begin();
    code = client_run(3, valid);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    text = request_text();
    CHECK_CONTAINS(text, "\"type\":\"GET_STATUS\"");
    CHECK_CONTAINS(text, "\"job_id\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"");
    free(text);
    CHECK_STR(out,
              "JOB DETAILS\n"
              "----------------------------------------\n"
              "Job ID:       aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
              "Job type:     prime_count\n"
              "Status:       COMPLETED\n"
              "Worker:       worker-01\n"
              "Attempts:     1\n"
              "Max retries:  3\n"
              "Result:       {\"count\":168}\n"
              "----------------------------------------\n");

    EXPECT_USAGE_ERROR("requires a job ID", "status");
    EXPECT_USAGE_ERROR("unexpected argument", "status", "aaaa", "bbbb");
    EXPECT_USAGE_ERROR("not a valid job ID", "status", "not-hex!");
    EXPECT_USAGE_ERROR("not a valid job ID", "status", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    EXPECT_USAGE_ERROR("not a valid job ID", "status", "x;rm -rf /");
}

static void test_list_parsing(void)
{
    int code;
    const cJSON *offset, *limit;

    char *defaults[] = {"client", "jobs"};
    mock_rpc_reset();
    mock_rpc_reply(LQ_OK, ACK_JOBS_EMPTY);
    capture_begin();
    code = client_run(2, defaults);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    CHECK_CONTAINS(out, "No jobs found.");
    CHECK_STR(cJSON_GetObjectItemCaseSensitive(mock_rpc_last_request(), "type")->valuestring, "LIST_JOBS");
    offset = cJSON_GetObjectItemCaseSensitive(mock_rpc_last_request(), "offset");
    limit = cJSON_GetObjectItemCaseSensitive(mock_rpc_last_request(), "limit");
    CHECK_INT(offset->valueint, 0);
    CHECK_INT(limit->valueint, 20);

    char *paged[] = {"client", "jobs", "--offset", "40", "--limit", "5"};
    mock_rpc_reply(LQ_OK, ACK_JOBS_EMPTY);
    capture_begin();
    code = client_run(6, paged);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    CHECK_INT(cJSON_GetObjectItemCaseSensitive(mock_rpc_last_request(), "offset")->valueint, 40);
    CHECK_INT(cJSON_GetObjectItemCaseSensitive(mock_rpc_last_request(), "limit")->valueint, 5);

    char *workers[] = {"client", "workers", "--limit", "20", "--offset", "3"};
    mock_rpc_reply(LQ_OK, ACK_WORKERS_EMPTY);
    capture_begin();
    code = client_run(6, workers);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 0);
    CHECK_CONTAINS(out, "No workers found.");
    CHECK_STR(cJSON_GetObjectItemCaseSensitive(mock_rpc_last_request(), "type")->valuestring, "LIST_WORKERS");
    CHECK_INT(cJSON_GetObjectItemCaseSensitive(mock_rpc_last_request(), "offset")->valueint, 3);

    EXPECT_USAGE_ERROR("between 1 and 20", "jobs", "--limit", "0");
    EXPECT_USAGE_ERROR("between 1 and 20", "jobs", "--limit", "21");
    EXPECT_USAGE_ERROR("between 1 and 20", "workers", "--limit", "100");
    EXPECT_USAGE_ERROR("must not be negative", "jobs", "--offset", "-1");
    EXPECT_USAGE_ERROR("expects a whole number", "workers", "--offset", "x");
    EXPECT_USAGE_ERROR("unexpected argument 'all'", "jobs", "all");
    EXPECT_USAGE_ERROR("unknown option", "workers", "--status", "x");
    EXPECT_USAGE_ERROR("more than once", "jobs", "--limit", "5", "--limit", "6");
}

static void test_exit_codes_for_runtime_errors(void)
{
    int code;
    char *list[] = {"client", "jobs"};
    char *submit[] = {"client", "submit", "fail"};

    mock_rpc_reset();
    mock_rpc_reply(LQ_ERR_NETWORK, NULL);
    capture_begin();
    code = client_run(2, list);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 1);
    CHECK_CONTAINS(err, "cannot reach coordinator at 127.0.0.1:8080");

    mock_rpc_reply(LQ_OK, "{\"type\":\"ERROR\",\"request_id\":\"%REQID%\",\"code\":-3,\"message\":\"db down\"}");
    capture_begin();
    code = client_run(2, list);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 1);
    CHECK_CONTAINS(err, "db down");

    /* A submission that hits a network failure is never repeated. */
    mock_rpc_reset();
    mock_rpc_reply(LQ_ERR_NETWORK, NULL);
    capture_begin();
    code = client_run(3, submit);
    capture_end(out, sizeof(out), err, sizeof(err));
    CHECK_INT(code, 1);
    CHECK_INT(mock_rpc_call_count(), 1);
    CHECK_CONTAINS(err, "submission outcome might be unknown");
    CHECK_NOT_CONTAINS(out, "Job submitted successfully");
}

int main(void)
{
    test_basic_commands();
    test_global_options();
    test_submit_parsing();
    test_submit_rejections();
    test_status_parsing();
    test_list_parsing();
    test_exit_codes_for_runtime_errors();
    mock_rpc_reset();
    return finish_tests("test_cli_arguments");
}
