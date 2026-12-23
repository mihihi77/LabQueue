/*
 * Public socket and JSON frame operations used by the shared transport.
 */

#ifndef LABQUEUE_NETWORK_H
#define LABQUEUE_NETWORK_H

#include <cJSON.h>

#include "models.h"

/* Returns a caller-owned socket or -1 with errno set. */
int net_connect(const char *host, uint16_t port);

/* Sends one JSON frame. The caller retains ownership of the socket and message. */
LqStatus net_send_json(int fd, const cJSON *message);

/* Sets *out to NULL on failure. On success, the caller deletes *out. */
LqStatus net_recv_json(int fd, cJSON **out);

#endif
