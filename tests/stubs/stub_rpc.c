/* TEST STAND-IN for M1's protocol_rpc(): one TCP connection per exchange, newline-delimited JSON. */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "config.h"
#include "protocol.h"

static int connect_to(const char *host, uint16_t port)
{
    char service[8];
    struct addrinfo hints, *results = NULL, *entry;
    int fd = -1;

    snprintf(service, sizeof(service), "%u", (unsigned)port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, service, &hints, &results) != 0) {
        return -1;
    }
    for (entry = results; entry != NULL; entry = entry->ai_next) {
        fd = socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (connect(fd, entry->ai_addr, entry->ai_addrlen) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(results);
    return fd;
}

LqStatus protocol_rpc(const char *host, uint16_t port, const cJSON *request, cJSON **response)
{
    static char buffer[MAX_MESSAGE_SIZE + 1];
    int fd = connect_to(host, port);
    if (fd < 0) {
        return LQ_ERR_NETWORK;
    }
    struct timeval timeout = {NETWORK_TIMEOUT_SEC, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

    char *text = cJSON_PrintUnformatted(request);
    if (text == NULL) {
        close(fd);
        return LQ_ERR_INTERNAL;
    }
    size_t length = strlen(text);
    text[length] = '\n';
    size_t sent = 0;
    while (sent < length + 1) {
        ssize_t n = send(fd, text + sent, length + 1 - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            free(text);
            close(fd);
            return LQ_ERR_NETWORK;
        }
        sent += (size_t)n;
    }
    free(text);

    size_t used = 0;
    for (;;) {
        char c;
        ssize_t n = recv(fd, &c, 1, 0);
        if (n < 0) {
            close(fd);
            return (errno == EAGAIN || errno == EWOULDBLOCK) ? LQ_ERR_TIMEOUT : LQ_ERR_NETWORK;
        }
        if (n == 0) {
            close(fd);
            return LQ_ERR_NETWORK;
        }
        if (c == '\n') {
            break;
        }
        if (used >= MAX_MESSAGE_SIZE) {
            close(fd);
            return LQ_ERR_INVALID;
        }
        buffer[used++] = c;
    }
    close(fd);
    buffer[used] = '\0';
    *response = cJSON_Parse(buffer);
    return *response != NULL ? LQ_OK : LQ_ERR_INVALID;
}
