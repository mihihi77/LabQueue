/*
 * Tests protocol schemas and client RPC behavior with a loopback peer.
 * The deadline test spends part of the same budget before connecting.
 */

#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "network.h"
#include "protocol.h"

#define MESSAGE(type) "{\"type\":\"" type "\",\"request_id\":\"req-1\""
#define SESSION ",\"worker_id\":\"worker.1\",\"session_id\":\"session\""
#define ATTEMPT ",\"job_id\":\"job\",\"attempt_id\":\"attempt\""
#define JOB_SPEC ",\"job_type\":\"fail\",\"payload\":{},\"max_retries\":0,\"timeout_sec\":30"
#define JOB "{\"job_id\":\"job\",\"attempt_id\":\"\",\"worker_id\":\"\"" JOB_SPEC \
            ",\"status\":\"PENDING\",\"attempts\":0,\"result\":\"\",\"error\":\"\"}"
#define WORKER "{\"worker_id\":\"worker.1\",\"hostname\":\"host\",\"status\":\"IDLE\"," \
               "\"current_job_id\":\"\",\"last_heartbeat\":4294967296}"

static const char heartbeat[] = MESSAGE("HEARTBEAT") SESSION "}";
static const char claim[] = MESSAGE("REQUEST_JOB") SESSION "}";

static cJSON *parse(const char *text)
{
    cJSON *message = cJSON_ParseWithOpts(text, NULL, true);
    assert(message != NULL);
    return message;
}

static void test_validation(void)
{
    static const char *const valid[] = {
        MESSAGE("REGISTER") ",\"worker_id\":\"w-._1\",\"hostname\":\"host\"}",
        MESSAGE("SUBMIT_JOB") JOB_SPEC "}",
        MESSAGE("REQUEST_JOB") SESSION "}",
        MESSAGE("HEARTBEAT") SESSION "}",
        MESSAGE("JOB_COMPLETE") SESSION ATTEMPT ",\"result\":\"{\\\"count\\\":4}\"}",
        MESSAGE("JOB_FAILED") SESSION ATTEMPT ",\"error\":\"failed\"}",
        MESSAGE("GET_STATUS") ",\"job_id\":\"job\"}",
        MESSAGE("LIST_JOBS") ",\"offset\":1000000,\"limit\":20}",
        MESSAGE("LIST_WORKERS") ",\"offset\":0,\"limit\":1}",
        MESSAGE("ACK") "}",
        MESSAGE("ACK") ",\"session_id\":\"session\"}",
        MESSAGE("ACK") ",\"job_id\":\"job\"}",
        MESSAGE("ACK") ",\"job\":" JOB "}",
        MESSAGE("ACK") ",\"jobs\":[" JOB "],\"count\":1}",
        MESSAGE("ACK") ",\"workers\":[" WORKER "],\"count\":1}",
        MESSAGE("ASSIGN_JOB") ATTEMPT JOB_SPEC ",\"attempts\":1}",
        MESSAGE("NO_JOB") "}",
        MESSAGE("ERROR") ",\"code\":-5,\"message\":\"expired\"}",
        "{\"type\":\"ERROR\",\"request_id\":null,\"code\":-1,\"message\":\"invalid request\"}",
    };
    static const char *const invalid[] = {
        "[]",
        MESSAGE("heartbeat") SESSION "}",
        MESSAGE("HEARTBEAT") ",\"Worker_id\":\"worker.1\",\"session_id\":\"session\"}",
        MESSAGE("HEARTBEAT") SESSION ",\"extra\":1}",
        MESSAGE("HEARTBEAT") SESSION ",\"request_id\":\"duplicate\"}",
        MESSAGE("HEARTBEAT") ",\"worker_id\":\"bad id\",\"session_id\":\"session\"}",
        MESSAGE("GET_STATUS") ",\"job_id\":42}",
        MESSAGE("LIST_JOBS") ",\"offset\":1000001,\"limit\":20}",
        MESSAGE("LIST_JOBS") ",\"offset\":0,\"limit\":20.5}",
        MESSAGE("LIST_JOBS") ",\"offset\":0,\"limit\":1e999}",
        MESSAGE("LIST_WORKERS") ",\"offset\":0,\"limit\":0}",
        MESSAGE("SUBMIT_JOB") ",\"job_type\":\"fail\",\"payload\":[],\"max_retries\":0,\"timeout_sec\":30}",
        MESSAGE("SUBMIT_JOB") ",\"job_type\":\"fail\",\"payload\":{\"n\":[{\"x\":1,\"x\":2}]},"
                              "\"max_retries\":0,\"timeout_sec\":30}",
        MESSAGE("ACK") ",\"job_id\":\"job\",\"session_id\":\"session\"}",
        MESSAGE("ACK") ",\"jobs\":[" JOB "],\"count\":0}",
        MESSAGE("ACK") ",\"workers\":[{\"worker_id\":\"w\",\"hostname\":\"h\",\"status\":\"IDLE\","
                        "\"current_job_id\":\"\",\"last_heartbeat\":0,\"session_id\":\"secret\"}],\"count\":1}",
        MESSAGE("ACK") ",\"workers\":[{\"worker_id\":\"w\",\"hostname\":\"h\",\"status\":\"BUSY\","
                        "\"current_job_id\":\"\",\"last_heartbeat\":0}],\"count\":1}",
        MESSAGE("ASSIGN_JOB") ATTEMPT JOB_SPEC ",\"attempts\":2}",
        MESSAGE("NO_JOB") ",\"job_id\":\"job\"}",
        MESSAGE("ERROR") ",\"code\":3,\"message\":\"invalid status\"}",
        "{\"type\":\"ACK\",\"request_id\":null}",
        "{\"type\":\"ACK\",\"request_id\":\"non-ascii-\\u00e0\"}",
    };

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); ++i) {
        cJSON *message = parse(valid[i]);
        assert(protocol_validate(message) == LQ_OK);
        cJSON_Delete(message);
    }
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        cJSON *message = parse(invalid[i]);
        assert(protocol_validate(message) == LQ_ERR_INVALID);
        cJSON_Delete(message);
    }

    cJSON *message = parse(MESSAGE("SUBMIT_JOB") JOB_SPEC "}");
    cJSON *payload = cJSON_GetObjectItemCaseSensitive(message, "payload");
    char text[LQ_PAYLOAD_CAP];
    const size_t max_text = sizeof(text) - sizeof("{\"x\":\"\"}");
    memset(text, 'x', max_text + 1);
    text[max_text] = '\0';
    cJSON *value = cJSON_AddStringToObject(payload, "x", text);
    assert(value != NULL && protocol_validate(message) == LQ_OK);
    text[max_text] = 'x';
    text[max_text + 1] = '\0';
    assert(cJSON_SetValuestring(value, text) != NULL);
    assert(protocol_validate(message) == LQ_ERR_INVALID);
    cJSON_Delete(message);
}

static void sleep_ms(unsigned int milliseconds)
{
    struct timespec delay = {
        .tv_sec = milliseconds / 1000,
        .tv_nsec = (long)(milliseconds % 1000) * 1000000,
    };
    while (nanosleep(&delay, &delay) == -1) {
        assert(errno == EINTR);
    }
}

static unsigned int connect_delay_ms;

/* The linker intercepts only protocol.c's connect call. The real transport still runs. */
int __real_net_connect_until(const char *host, uint16_t port, int64_t deadline);
int __wrap_net_connect_until(const char *host, uint16_t port, int64_t deadline)
{
    sleep_ms(connect_delay_ms);
    return __real_net_connect_until(host, port, deadline);
}

typedef struct {
    int listener;
    const char *reply;
    unsigned int reply_delay_ms;
} Peer;

static void *serve_one(void *argument)
{
    const Peer *peer = argument;
    struct pollfd ready = {.fd = peer->listener, .events = POLLIN};
    assert(poll(&ready, 1, 2 * NETWORK_TIMEOUT_SEC * 1000) == 1);
    int connection = accept(peer->listener, NULL, NULL);
    assert(connection >= 0);
    cJSON *request = NULL;
    assert(net_recv_json(connection, &request) == LQ_OK);
    assert(protocol_validate(request) == LQ_OK);
    cJSON_Delete(request);
    sleep_ms(peer->reply_delay_ms);

    size_t length = strlen(peer->reply);
    ssize_t sent = send(connection, peer->reply, length, MSG_NOSIGNAL);
    if (peer->reply_delay_ms == 0) {
        assert(sent == (ssize_t)length);
    }
    assert(close(connection) == 0);
    return NULL;
}

static void expect_rpc(const char *request_text, const char *reply_text,
                       unsigned int connect_delay, unsigned int reply_delay, LqStatus expected)
{
    Peer peer = {
        .listener = socket(AF_INET, SOCK_STREAM, 0),
        .reply = reply_text,
        .reply_delay_ms = reply_delay,
    };
    assert(peer.listener >= 0);
    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
    };
    assert(bind(peer.listener, (const struct sockaddr *)&address, sizeof(address)) == 0);
    assert(listen(peer.listener, 1) == 0);
    socklen_t length = sizeof(address);
    assert(getsockname(peer.listener, (struct sockaddr *)&address, &length) == 0);
    pthread_t thread;
    assert(pthread_create(&thread, NULL, serve_one, &peer) == 0);

    cJSON *request = parse(request_text);
    cJSON *reply = request;
    connect_delay_ms = connect_delay;
    assert(protocol_rpc("127.0.0.1", ntohs(address.sin_port), request, &reply) == expected);
    connect_delay_ms = 0;
    if (expected == LQ_OK) {
        cJSON *wanted = parse(reply_text);
        assert(cJSON_Compare(reply, wanted, true));
        cJSON_Delete(wanted);
        cJSON_Delete(reply);
    } else {
        assert(reply == NULL);
    }
    cJSON_Delete(request);
    assert(pthread_join(thread, NULL) == 0);
    assert(close(peer.listener) == 0);
}

static void test_rpc(void)
{
    expect_rpc(heartbeat, MESSAGE("ACK") "}\n", 0, 0, LQ_OK);
    expect_rpc(claim, MESSAGE("NO_JOB") "}\n", 0, 0, LQ_OK);
    expect_rpc(heartbeat, MESSAGE("ERROR") ",\"code\":-5,\"message\":\"expired\"}\n", 0, 0, LQ_OK);
    expect_rpc(heartbeat, "{\"type\":\"ACK\",\"request_id\":\"other\"}\n", 0, 0, LQ_ERR_NETWORK);
    expect_rpc(heartbeat, MESSAGE("ACK") ",\"job_id\":\"job\"}\n", 0, 0, LQ_ERR_NETWORK);
    expect_rpc(heartbeat, MESSAGE("NO_JOB") "}\n", 0, 0, LQ_ERR_NETWORK);
    expect_rpc(heartbeat, "{\"type\":\"ERROR\",\"request_id\":null,\"code\":-1,\"message\":\"error\"}\n",
               0, 0, LQ_ERR_NETWORK);
    expect_rpc(heartbeat, "malformed JSON\n", 0, 0, LQ_ERR_NETWORK);
    expect_rpc(MESSAGE("GET_STATUS") ",\"job_id\":\"job\"}",
               MESSAGE("ACK") ",\"job\":" JOB "}\n", 0, 0, LQ_OK);
    expect_rpc(MESSAGE("GET_STATUS") ",\"job_id\":\"wrong-job\"}",
               MESSAGE("ACK") ",\"job\":" JOB "}\n", 0, 0, LQ_ERR_NETWORK);
    expect_rpc(MESSAGE("LIST_JOBS") ",\"offset\":0,\"limit\":1}",
               MESSAGE("ACK") ",\"jobs\":[" JOB "," JOB "],\"count\":2}\n", 0, 0, LQ_ERR_NETWORK);

    /* Each stage fits in the timeout by itself, but the combined RPC does not. */
    unsigned int delay = NETWORK_TIMEOUT_SEC * 600;
    expect_rpc(heartbeat, MESSAGE("ACK") "}\n", delay, delay, LQ_ERR_TIMEOUT);

    cJSON *ack = parse(MESSAGE("ACK") "}");
    cJSON *reply = ack;
    assert(protocol_rpc("127.0.0.1", 1, ack, &reply) == LQ_ERR_INVALID && reply == NULL);
    cJSON_Delete(ack);
}

int main(void)
{
    test_validation();
    test_rpc();
    puts("Protocol validation and RPC tests passed.");
    return EXIT_SUCCESS;
}
