/*
 * Public API for wire-message validation and one-request TCP exchanges.
 */

#ifndef LABQUEUE_PROTOCOL_H
#define LABQUEUE_PROTOCOL_H

#include <cJSON.h>

#include "models.h"

LqStatus protocol_validate(const cJSON *message);

/* Owns the connection. On LQ_OK, the caller deletes *response, including for ERROR and NO_JOB. */
LqStatus protocol_rpc(const char *host, uint16_t port, const cJSON *request, cJSON **response);

#endif
