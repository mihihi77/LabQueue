/*
 * Accepts TCP connections, runs bounded request handlers, and drains them on shutdown.
 */

#define _GNU_SOURCE

#include "server_internal.h"

#include <cJSON.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <unistd.h>

#include "config.h"
#include "dispatch.h"
#include "network.h"

#define HANDLER_CHECK_MS 50

typedef struct {
    pthread_t thread;
    Db *db;
    int fd;
    bool active;
    atomic_bool finished;
} Handler;

/* A signal may arrive on a handler or monitor thread. */
static atomic_bool stop_requested;

static void request_stop(int signal_number)
{
    (void)signal_number;
    atomic_store_explicit(&stop_requested, true, memory_order_relaxed);
}

bool server_stop_requested(void)
{
    return atomic_load_explicit(&stop_requested, memory_order_relaxed);
}

static void *handle_connection(void *argument)
{
    Handler *handler = argument;
    cJSON *request = NULL;
    cJSON *reply = NULL;

    LqStatus status = net_recv_json(handler->fd, &request);
    if (status == LQ_OK) {
        reply = coordinator_dispatch(handler->db, request);
    } else if (status == LQ_ERR_INVALID) {
        reply = coordinator_error(NULL, status);
    }
    if (reply != NULL) {
        (void)net_send_json(handler->fd, reply);
    }
    cJSON_Delete(reply);
    cJSON_Delete(request);
    close(handler->fd);
    atomic_store(&handler->finished, true);
    return NULL;
}

static int open_listener(uint16_t port)
{
    int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_TCP);
    if (listener < 0) {
        return -1;
    }
    int reuse = 1;
    const struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == -1 ||
        bind(listener, (const struct sockaddr *)&address, sizeof(address)) == -1 ||
        listen(listener, MAX_CONNECTIONS) == -1) {
        close(listener);
        return -1;
    }
    return listener;
}

static Handler *available_slot(Handler slots[MAX_CONNECTIONS])
{
    Handler *available = NULL;
    for (size_t i = 0; i < MAX_CONNECTIONS; ++i) {
        Handler *slot = &slots[i];
        if (slot->active && atomic_load(&slot->finished)) {
            /* This thread is the sole owner of all the joinable handler IDs. */
            pthread_join(slot->thread, NULL);
            slot->active = false;
        }
        if (!slot->active && available == NULL) {
            available = slot;
        }
    }
    return available;
}

static LqStatus accept_connections(int listener, Db *db, Handler slots[MAX_CONNECTIONS])
{
    while (!server_stop_requested()) {
        Handler *slot = available_slot(slots);
        struct pollfd ready = {.fd = slot == NULL ? -1 : listener, .events = POLLIN};
        int count = poll(&ready, 1, HANDLER_CHECK_MS);
        if (count < 0 && errno != EINTR) {
            return LQ_ERR_NETWORK;
        }
        if (count <= 0 || server_stop_requested()) {
            continue;
        }
        if (!(ready.revents & POLLIN)) {
            return LQ_ERR_NETWORK;
        }
        int fd = accept4(listener, NULL, NULL, SOCK_CLOEXEC);
        if (fd == -1) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNABORTED) {
                continue;
            }
            return LQ_ERR_NETWORK;
        }
        if (server_stop_requested()) {
            close(fd);
            break;
        }
        slot->fd = fd;
        slot->db = db;
        atomic_store(&slot->finished, false);
        if (pthread_create(&slot->thread, NULL, handle_connection, slot) != 0) {
            close(fd);
            return LQ_ERR_INTERNAL;
        }
        slot->active = true;
    }
    return LQ_OK;
}

LqStatus server_install_signal_handlers(ServerSignalHandlers *handlers)
{
    if (!atomic_is_lock_free(&stop_requested)) {
        return LQ_ERR_INTERNAL;
    }
    atomic_store_explicit(&stop_requested, false, memory_order_relaxed);
    struct sigaction stop = {.sa_handler = request_stop};
    if (sigemptyset(&stop.sa_mask) == -1 ||
        sigaction(SIGINT, &stop, &handlers->previous_int) == -1) {
        return LQ_ERR_INTERNAL;
    }
    if (sigaction(SIGTERM, &stop, &handlers->previous_term) == -1) {
        sigaction(SIGINT, &handlers->previous_int, NULL);
        return LQ_ERR_INTERNAL;
    }
    return LQ_OK;
}

void server_restore_signal_handlers(const ServerSignalHandlers *handlers)
{
    sigaction(SIGTERM, &handlers->previous_term, NULL);
    sigaction(SIGINT, &handlers->previous_int, NULL);
}

LqStatus server_serve(Db *db, uint16_t port)
{
    if (db == NULL || port == 0) {
        return LQ_ERR_INVALID;
    }
    if (server_stop_requested()) {
        return LQ_OK;
    }

    LqStatus status = LQ_ERR_NETWORK;
    int listener = open_listener(port);
    if (listener >= 0) {
        Handler slots[MAX_CONNECTIONS] = {0};
        for (size_t i = 0; i < MAX_CONNECTIONS; ++i) {
            atomic_init(&slots[i].finished, false);
        }
        status = accept_connections(listener, db, slots);
        close(listener);
        for (size_t i = 0; i < MAX_CONNECTIONS; ++i) {
            if (slots[i].active) {
                pthread_join(slots[i].thread, NULL);
            }
        }
    }
    return status;
}

LqStatus server_run(Db *db, uint16_t port)
{
    if (db == NULL || port == 0) {
        return LQ_ERR_INVALID;
    }
    ServerSignalHandlers handlers;
    LqStatus status = server_install_signal_handlers(&handlers);
    if (status == LQ_OK) {
        status = server_serve(db, port);
        server_restore_signal_handlers(&handlers);
    }
    return status;
}
