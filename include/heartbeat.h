#ifndef LABQUEUE_HEARTBEAT_H
#define LABQUEUE_HEARTBEAT_H

#include <stdint.h>
#include "models.h"

LqStatus heartbeat_send(const char *host, uint16_t port, const WorkerSession *session);

#endif