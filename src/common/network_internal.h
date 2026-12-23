/*
 * Private deadline-aware transport operations used to share one RPC budget.
 * Callers outside the common module use the public functions in network.h.
 */

#ifndef LABQUEUE_NETWORK_INTERNAL_H
#define LABQUEUE_NETWORK_INTERNAL_H

#include "network.h"

/* Deadlines are absolute CLOCK_MONOTONIC milliseconds. */
int64_t net_start_deadline(void);
int net_remaining_ms(int64_t deadline);
int net_connect_until(const char *host, uint16_t port, int64_t deadline);
LqStatus net_send_json_until(int fd, const cJSON *message, int64_t deadline);
LqStatus net_recv_json_until(int fd, cJSON **out, int64_t deadline);

#endif
