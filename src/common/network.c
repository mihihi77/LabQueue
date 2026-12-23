/*
 * TCP transport shared by the coordinator, worker, and client.
 * Connects and transfers one bounded LF-delimited JSON frame per call.
 * Request types, field validation, and reply correlation belong to protocol.c.
 */

#include "network_internal.h"

#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "config.h"

/* cJSON's preallocated printer requires extra room beyond the finished text. */
#define CJSON_PRINT_HEADROOM 5

static int64_t monotonic_ms(void)
{
    struct timespec now;

    if (clock_gettime(CLOCK_MONOTONIC, &now) == -1) {
        return -1;
    }
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int64_t net_start_deadline(void)
{
    int64_t now = monotonic_ms();
    return now < 0 ? -1 : now + NETWORK_TIMEOUT_SEC * INT64_C(1000);
}

int net_remaining_ms(int64_t deadline)
{
    int64_t now = monotonic_ms();
    if (now < 0) {
        return -1;
    }
    if (now >= deadline) {
        return 0;
    }
    int64_t remaining = deadline - now;
    return remaining > INT_MAX ? INT_MAX : (int)remaining;
}

static LqStatus wait_ready(int fd, short events, int64_t deadline)
{
    struct pollfd socket_poll = {.fd = fd, .events = events};

    for (;;) {
        int remaining = net_remaining_ms(deadline);
        if (remaining < 0) {
            return LQ_ERR_INTERNAL;
        }
        if (remaining == 0) {
            errno = ETIMEDOUT;
            return LQ_ERR_TIMEOUT;
        }

        int ready = poll(&socket_poll, 1, remaining);
        if (ready > 0) {
            if (socket_poll.revents & POLLNVAL) {
                errno = EBADF;
                return LQ_ERR_NETWORK;
            }
            /* Let send, recv, or SO_ERROR report the underlying error or EOF. */
            return LQ_OK;
        }
        if (ready < 0 && errno != EINTR) {
            return LQ_ERR_NETWORK;
        }
    }
}

static int finish_connect(int fd, int64_t deadline)
{
    if (wait_ready(fd, POLLOUT, deadline) != LQ_OK) {
        return -1;
    }

    int socket_error;
    socklen_t length = sizeof(socket_error);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &length) == -1) {
        return -1;
    }
    if (socket_error != 0) {
        errno = socket_error;
        return -1;
    }
    return 0;
}

static int connect_address(const struct addrinfo *address, int64_t deadline)
{
    int fd = socket(address->ai_family, address->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK,
                    address->ai_protocol);
    if (fd == -1) {
        return -1;
    }
    if (connect(fd, address->ai_addr, address->ai_addrlen) == 0) {
        return fd;
    }
    if ((errno == EINPROGRESS || errno == EINTR) && finish_connect(fd, deadline) == 0) {
        return fd;
    }

    int error = errno;
    close(fd);
    errno = error;
    return -1;
}

int net_connect_until(const char *host, uint16_t port, int64_t deadline)
{
    if (host == NULL || host[0] == '\0' || port == 0) {
        errno = EINVAL;
        return -1;
    }
    int remaining = net_remaining_ms(deadline);
    if (remaining <= 0) {
        if (remaining == 0) {
            errno = ETIMEDOUT;
        }
        return -1;
    }

    char service[sizeof("65535")];
    snprintf(service, sizeof(service), "%u", (unsigned int)port);
    struct addrinfo hints = {
        .ai_family = AF_UNSPEC,
        .ai_socktype = SOCK_STREAM,
        .ai_protocol = IPPROTO_TCP,
        .ai_flags = AI_NUMERICSERV,
    };
    struct addrinfo *addresses = NULL;
    int resolve_status = getaddrinfo(host, service, &hints, &addresses);
    if (resolve_status != 0) {
        int resolve_error = resolve_status == EAI_SYSTEM ? errno :
                            resolve_status == EAI_MEMORY ? ENOMEM : EHOSTUNREACH;
        remaining = net_remaining_ms(deadline);
        if (remaining >= 0) {
            errno = remaining == 0 ? ETIMEDOUT : resolve_error;
        }
        return -1;
    }

    /* Resolution can block, but every candidate uses only the remaining time. */
    int fd = -1;
    int error = EHOSTUNREACH;
    for (const struct addrinfo *address = addresses; address != NULL; address = address->ai_next) {
        remaining = net_remaining_ms(deadline);
        if (remaining <= 0) {
            error = remaining == 0 ? ETIMEDOUT : errno;
            break;
        }
        fd = connect_address(address, deadline);
        if (fd >= 0) {
            break;
        }
        error = errno;
    }

    freeaddrinfo(addresses);
    if (fd == -1) {
        errno = error;
    }
    return fd;
}

int net_connect(const char *host, uint16_t port)
{
    int64_t deadline = net_start_deadline();
    return deadline < 0 ? -1 : net_connect_until(host, port, deadline);
}

static bool is_digit(unsigned char byte)
{
    return byte >= '0' && byte <= '9';
}

static bool is_hex_digit(unsigned char byte)
{
    return is_digit(byte) || (byte >= 'a' && byte <= 'f') || (byte >= 'A' && byte <= 'F');
}

static bool is_frame_whitespace(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\r';
}

static const unsigned char *scan_utf8(const unsigned char *cursor, const unsigned char *end)
{
    unsigned char lead = *cursor++;
    unsigned int continuation_count;
    uint32_t code_point;
    uint32_t minimum;

    if (lead >= 0xc2 && lead <= 0xdf) {
        continuation_count = 1;
        code_point = lead & 0x1f;
        minimum = 0x80;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        continuation_count = 2;
        code_point = lead & 0x0f;
        minimum = 0x800;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        continuation_count = 3;
        code_point = lead & 0x07;
        minimum = 0x10000;
    } else {
        return NULL;
    }

    if ((size_t)(end - cursor) < continuation_count) {
        return NULL;
    }
    for (unsigned int i = 0; i < continuation_count; ++i) {
        unsigned char next = *cursor++;
        if ((next & 0xc0) != 0x80) {
            return NULL;
        }
        code_point = (code_point << 6) | (next & 0x3f);
    }
    if (code_point < minimum || code_point > 0x10ffff ||
        (code_point >= 0xd800 && code_point <= 0xdfff)) {
        return NULL;
    }
    return cursor;
}

static const unsigned char *scan_string(const unsigned char *cursor, const unsigned char *end)
{
    while (cursor < end) {
        unsigned char byte = *cursor++;
        if (byte == '"') {
            return cursor;
        }
        if (byte < 0x20) {
            return NULL;
        }
        if (byte >= 0x80) {
            cursor = scan_utf8(cursor - 1, end);
            if (cursor == NULL) {
                return NULL;
            }
        } else if (byte == '\\') {
            if (cursor == end) {
                return NULL;
            }
            if (*cursor != 'u') {
                if (*cursor == '\0' || strchr("\"\\/bfnrt", *cursor) == NULL) {
                    return NULL;
                }
                ++cursor;
                continue;
            }

            if (end - cursor < 5 || memcmp(cursor + 1, "0000", 4) == 0) {
                return NULL;
            }
            for (int i = 1; i <= 4; ++i) {
                if (!is_hex_digit(cursor[i])) {
                    return NULL;
                }
            }
            cursor += 5;
        }
    }
    return NULL;
}

static const unsigned char *scan_digits(const unsigned char *cursor, const unsigned char *end)
{
    while (cursor < end && is_digit(*cursor)) {
        ++cursor;
    }
    return cursor;
}

static const unsigned char *scan_number(const unsigned char *cursor, const unsigned char *end)
{
    if (*cursor == '-') {
        ++cursor;
    }
    if (cursor == end || !is_digit(*cursor)) {
        return NULL;
    }
    cursor = *cursor == '0' ? cursor + 1 : scan_digits(cursor, end);

    if (cursor < end && *cursor == '.') {
        const unsigned char *digits = cursor + 1;
        cursor = scan_digits(digits, end);
        if (cursor == digits) {
            return NULL;
        }
    }
    if (cursor < end && (*cursor == 'e' || *cursor == 'E')) {
        ++cursor;
        if (cursor < end && (*cursor == '+' || *cursor == '-')) {
            ++cursor;
        }
        const unsigned char *digits = cursor;
        cursor = scan_digits(digits, end);
        if (cursor == digits) {
            return NULL;
        }
    }

    if (cursor == end || is_frame_whitespace(*cursor) ||
        *cursor == ',' || *cursor == ']' || *cursor == '}') {
        return cursor;
    }
    return NULL;
}

static bool valid_frame_text(const char *frame, size_t length)
{
    const unsigned char *cursor = (const unsigned char *)frame;
    const unsigned char *end = cursor + length;

    /* cJSON checks object and array syntax. Check UTF-8, escapes, and strict number spelling here. */
    while (cursor < end) {
        if (*cursor == '"') {
            cursor = scan_string(cursor + 1, end);
        } else if (*cursor == '-' || is_digit(*cursor)) {
            cursor = scan_number(cursor, end);
        } else if (*cursor >= 0x80 || (*cursor < 0x20 && !is_frame_whitespace(*cursor))) {
            return false;
        } else {
            ++cursor;
        }
        if (cursor == NULL) {
            return false;
        }
    }
    return true;
}

static LqStatus send_frame(int fd, const char *frame, size_t length, int64_t deadline)
{
    size_t sent = 0;
    while (sent < length) {
        LqStatus status = wait_ready(fd, POLLOUT, deadline);
        if (status != LQ_OK) {
            return status;
        }

        ssize_t count = send(fd, frame + sent, length - sent, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (count > 0) {
            sent += (size_t)count;
        } else if (count == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
            return LQ_ERR_NETWORK;
        }
    }
    return LQ_OK;
}

LqStatus net_send_json_until(int fd, const cJSON *message, int64_t deadline)
{
    if (fd < 0 || !cJSON_IsObject(message)) {
        return LQ_ERR_INVALID;
    }

    const int capacity = MAX_MESSAGE_SIZE + 1 + CJSON_PRINT_HEADROOM;
    char *frame = malloc((size_t)capacity);
    if (frame == NULL) {
        return LQ_ERR_INTERNAL;
    }

    LqStatus status = LQ_ERR_INVALID;
    /* The preallocated printer takes a non-const pointer but only reads the message. */
    if (cJSON_PrintPreallocated((cJSON *)message, frame, capacity, false)) {
        size_t length = strlen(frame);
        if (length <= MAX_MESSAGE_SIZE && valid_frame_text(frame, length)) {
            frame[length] = '\n';
            status = send_frame(fd, frame, length + 1, deadline);
        }
    }
    free(frame);
    return status;
}

LqStatus net_send_json(int fd, const cJSON *message)
{
    int64_t deadline = net_start_deadline();
    return deadline < 0 ? LQ_ERR_INTERNAL : net_send_json_until(fd, message, deadline);
}

static LqStatus check_queued_bytes(int fd, int64_t deadline)
{
    /* Reject extra bytes already queued without waiting for a later request or for EOF. */
    char extra;
    for (;;) {
        ssize_t count = recv(fd, &extra, 1, MSG_DONTWAIT | MSG_PEEK);
        if (count > 0) {
            return LQ_ERR_INVALID;
        }
        if (count == 0 || errno == EAGAIN || errno == EWOULDBLOCK) {
            return LQ_OK;
        }
        if (errno != EINTR) {
            return LQ_ERR_NETWORK;
        }
        int remaining = net_remaining_ms(deadline);
        if (remaining <= 0) {
            return remaining == 0 ? LQ_ERR_TIMEOUT : LQ_ERR_INTERNAL;
        }
    }
}

static LqStatus receive_frame(int fd, char *frame, size_t *length, int64_t deadline)
{
    const size_t capacity = MAX_MESSAGE_SIZE + 1;
    size_t used = 0;

    while (used < capacity) {
        LqStatus status = wait_ready(fd, POLLIN, deadline);
        if (status != LQ_OK) {
            return status;
        }

        ssize_t count = recv(fd, frame + used, capacity - used, MSG_DONTWAIT);
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            continue;
        }
        if (count <= 0) {
            return LQ_ERR_NETWORK;
        }

        char *lf = memchr(frame + used, '\n', (size_t)count);
        used += (size_t)count;
        if (lf != NULL) {
            if (lf != frame + used - 1) {
                return LQ_ERR_INVALID;
            }
            *lf = '\0';
            *length = (size_t)(lf - frame);
            return check_queued_bytes(fd, deadline);
        }
    }
    return LQ_ERR_INVALID;
}

LqStatus net_recv_json_until(int fd, cJSON **out, int64_t deadline)
{
    if (out == NULL) {
        return LQ_ERR_INVALID;
    }
    *out = NULL;
    if (fd < 0) {
        return LQ_ERR_INVALID;
    }

    char *frame = malloc(MAX_MESSAGE_SIZE + 1);
    if (frame == NULL) {
        return LQ_ERR_INTERNAL;
    }

    size_t length;
    LqStatus status = receive_frame(fd, frame, &length, deadline);
    if (status == LQ_OK) {
        if (valid_frame_text(frame, length)) {
            *out = cJSON_ParseWithLengthOpts(frame, length + 1, NULL, true);
        }
        if (!cJSON_IsObject(*out)) {
            cJSON_Delete(*out);
            *out = NULL;
            status = LQ_ERR_INVALID;
        }
    }
    free(frame);
    return status;
}

LqStatus net_recv_json(int fd, cJSON **out)
{
    if (out == NULL) {
        return LQ_ERR_INVALID;
    }
    *out = NULL;
    int64_t deadline = net_start_deadline();
    return deadline < 0 ? LQ_ERR_INTERNAL : net_recv_json_until(fd, out, deadline);
}
