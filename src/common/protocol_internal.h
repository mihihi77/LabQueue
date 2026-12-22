/*
 * Provides safe request ID extraction for coordinator error responses.
 */

#ifndef LABQUEUE_PROTOCOL_INTERNAL_H
#define LABQUEUE_PROTOCOL_INTERNAL_H

#include "protocol.h"

/* Borrows a valid, unambiguous request ID. Returns NULL when none can be used. */
const char *protocol_request_id(const cJSON *message);

#endif
