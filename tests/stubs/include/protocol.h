#ifndef LABQUEUE_PROTOCOL_H
#define LABQUEUE_PROTOCOL_H

/* TEST STAND-IN for M1's protocol.h; signatures follow the shared contract. */

#include <stdint.h>

#include "cJSON.h"
#include "models.h"

LqStatus protocol_validate(const cJSON *message);
LqStatus protocol_rpc(const char *host, uint16_t port, const cJSON *request, cJSON **response);

#endif
