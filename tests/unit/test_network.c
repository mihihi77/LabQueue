/*
 * Exercises the shared transport with local sockets and an IPv4 loopback listener.
 * Covers descriptor ownership, framing, size limits, invalid input, and deadlines.
 */

#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "network.h"

static void write_bytes(int fd, const char *bytes, size_t length)
{
    while (length > 0) {
        ssize_t count = write(fd, bytes, length);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        assert(count > 0);
        bytes += count;
        length -= (size_t)count;
    }
}

static void test_connect(void)
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    assert(listener >= 0);
    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
    };
    assert(bind(listener, (const struct sockaddr *)&address, sizeof(address)) == 0);
    assert(listen(listener, 1) == 0);
    socklen_t address_length = sizeof(address);
    assert(getsockname(listener, (struct sockaddr *)&address, &address_length) == 0);
    uint16_t port = ntohs(address.sin_port);

    int client = net_connect("127.0.0.1", port);
    assert(client >= 0);
    int peer = accept(listener, NULL, NULL);
    assert(peer >= 0);

    cJSON *message = cJSON_CreateObject();
    assert(message != NULL);
    assert(cJSON_AddStringToObject(message, "text", "line\nnext") != NULL);
    assert(net_send_json(client, message) == LQ_OK);
    cJSON *received = NULL;
    assert(net_recv_json(peer, &received) == LQ_OK);
    assert(cJSON_Compare(message, received, true));
    cJSON_Delete(received);
    cJSON_Delete(message);
    assert(close(client) == 0);
    assert(close(peer) == 0);
    assert(close(listener) == 0);

    errno = 0;
    assert(net_connect("127.0.0.1", 0) == -1 && errno == EINVAL);
    errno = 0;
    assert(net_connect(NULL, port) == -1 && errno == EINVAL);

    /* A bound socket without listen() gives a refused connection on this port. */
    int unlistening = socket(AF_INET, SOCK_STREAM, 0);
    assert(unlistening >= 0);
    address.sin_port = 0;
    assert(bind(unlistening, (const struct sockaddr *)&address, sizeof(address)) == 0);
    address_length = sizeof(address);
    assert(getsockname(unlistening, (struct sockaddr *)&address, &address_length) == 0);
    errno = 0;
    assert(net_connect("127.0.0.1", ntohs(address.sin_port)) == -1 && errno == ECONNREFUSED);
    assert(close(unlistening) == 0);
}

static void *write_fragments(void *argument)
{
    int fd = *(const int *)argument;
    const char first[] = "{\"text\":\"\\u00";
    const char second[] = "e0\\\\u0000 \\ud83d\\ude42\",\"number\":-1.25e+2}\n";
    write_bytes(fd, first, sizeof(first) - 1);
    struct timespec pause = {.tv_nsec = 20000000};
    while (nanosleep(&pause, &pause) == -1) {
        assert(errno == EINTR);
    }
    write_bytes(fd, second, sizeof(second) - 1);
    return NULL;
}

static void test_fragmented_receive(void)
{
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    pthread_t writer;
    assert(pthread_create(&writer, NULL, write_fragments, &sockets[0]) == 0);

    cJSON *message = NULL;
    assert(net_recv_json(sockets[1], &message) == LQ_OK);
    const cJSON *text = cJSON_GetObjectItemCaseSensitive(message, "text");
    const cJSON *number = cJSON_GetObjectItemCaseSensitive(message, "number");
    assert(cJSON_IsString(text));
    assert(strcmp(text->valuestring, "\xc3\xa0\\u0000 \xf0\x9f\x99\x82") == 0);
    assert(cJSON_IsNumber(number) && number->valuedouble == -125);
    cJSON_Delete(message);
    assert(pthread_join(writer, NULL) == 0);
    assert(close(sockets[0]) == 0);
    assert(close(sockets[1]) == 0);
}

static void expect_invalid_frame(const char *frame, size_t length)
{
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    write_bytes(sockets[0], frame, length);
    cJSON *sentinel = cJSON_CreateObject();
    assert(sentinel != NULL);
    cJSON *message = sentinel;
    assert(net_recv_json(sockets[1], &message) == LQ_ERR_INVALID);
    assert(message == NULL);
    cJSON_Delete(sentinel);
    assert(close(sockets[0]) == 0);
    assert(close(sockets[1]) == 0);
}

static void test_invalid_frames(void)
{
    static const char invalid[][50] = {
        "\n",
        "[]\n",
        "{\"value\":}\n",
        "{} trailing\n",
        "{}\n{}\n",
        "{\"text\":\"\\u0000\"}\n",
        "{\"text\":\"\\u00x0\"}\n",
        "{\"text\":\"\001\"}\n",
        "{\"text\":\"\xc0\x80\"}\n",
        "{\"text\":\"\xed\xa0\x80\"}\n",
        "{\"number\":01}\n",
        "{\"number\":1.}\n",
        "{\"number\":-.5}\n",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        expect_invalid_frame(invalid[i], strlen(invalid[i]));
    }

    const char embedded_nul[] = "{\"text\":\"a\0b\"}\n";
    expect_invalid_frame(embedded_nul, sizeof(embedded_nul) - 1);

    char *boundary = malloc(MAX_MESSAGE_SIZE + sizeof("\n{}\n") - 1);
    assert(boundary != NULL);
    memset(boundary, ' ', MAX_MESSAGE_SIZE + 1);
    memcpy(boundary, "{}", 2);
    boundary[MAX_MESSAGE_SIZE + 1] = '\n';
    expect_invalid_frame(boundary, MAX_MESSAGE_SIZE + 2);

    /* The first frame fills the receive buffer, leaving the extra frame queued. */
    memcpy(boundary + MAX_MESSAGE_SIZE, "\n{}\n", sizeof("\n{}\n") - 1);
    expect_invalid_frame(boundary, MAX_MESSAGE_SIZE + sizeof("\n{}\n") - 1);
    free(boundary);
}

static cJSON *text_object(size_t body_size)
{
    size_t text_size = body_size - (sizeof("{\"text\":\"\"}") - 1);
    char *text = malloc(text_size + 1);
    assert(text != NULL);
    memset(text, 'x', text_size);
    text[text_size] = '\0';
    cJSON *object = cJSON_CreateObject();
    assert(object != NULL);
    assert(cJSON_AddStringToObject(object, "text", text) != NULL);
    free(text);
    return object;
}

struct SendJob {
    int fd;
    cJSON *message;
    LqStatus status;
};

static void *send_message(void *argument)
{
    struct SendJob *job = argument;
    job->status = net_send_json(job->fd, job->message);
    return NULL;
}

static void test_frame_limit(void)
{
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    int send_buffer = 2048;
    assert(setsockopt(sockets[0], SOL_SOCKET, SO_SNDBUF, &send_buffer, sizeof(send_buffer)) == 0);
    struct SendJob job = {.fd = sockets[0], .message = text_object(MAX_MESSAGE_SIZE)};
    pthread_t writer;
    assert(pthread_create(&writer, NULL, send_message, &job) == 0);

    cJSON *message = NULL;
    assert(net_recv_json(sockets[1], &message) == LQ_OK);
    assert(pthread_join(writer, NULL) == 0);
    assert(job.status == LQ_OK && cJSON_Compare(job.message, message, true));
    cJSON_Delete(message);
    cJSON_Delete(job.message);

    cJSON *oversize = text_object(MAX_MESSAGE_SIZE + 1);
    assert(net_send_json(sockets[0], oversize) == LQ_ERR_INVALID);
    cJSON_Delete(oversize);
    char byte;
    assert(recv(sockets[1], &byte, 1, MSG_DONTWAIT) == -1);
    assert(errno == EAGAIN || errno == EWOULDBLOCK);
    assert(close(sockets[0]) == 0);
    assert(close(sockets[1]) == 0);
}

static void test_disconnect(void)
{
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    write_bytes(sockets[0], "{", 1);
    assert(close(sockets[0]) == 0);

    cJSON *message = NULL;
    assert(net_recv_json(sockets[1], &message) == LQ_ERR_NETWORK && message == NULL);
    message = cJSON_CreateObject();
    assert(message != NULL);
    /* Sending to a closed peer must return an error without delivering SIGPIPE. */
    assert(net_send_json(sockets[1], message) == LQ_ERR_NETWORK);
    cJSON_Delete(message);
    assert(close(sockets[1]) == 0);
}

static void test_deadlines(void)
{
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    write_bytes(sockets[0], "{", 1);
    cJSON *message = NULL;
    assert(net_recv_json(sockets[1], &message) == LQ_ERR_TIMEOUT && message == NULL);

    int send_buffer = 2048;
    assert(setsockopt(sockets[0], SOL_SOCKET, SO_SNDBUF, &send_buffer, sizeof(send_buffer)) == 0);
    message = text_object(MAX_MESSAGE_SIZE);
    assert(net_send_json(sockets[0], message) == LQ_ERR_TIMEOUT);
    cJSON_Delete(message);
    assert(close(sockets[0]) == 0);
    assert(close(sockets[1]) == 0);
}

int main(void)
{
    test_connect();
    test_fragmented_receive();
    test_invalid_frames();
    test_frame_limit();
    test_disconnect();
    test_deadlines();
    puts("Network transport tests passed.");
    return EXIT_SUCCESS;
}
