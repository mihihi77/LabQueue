#ifndef LABQUEUE_WORKER_H
#define LABQUEUE_WORKER_H

#include <stdint.h>
#include "models.h"

LqStatus worker_run(const char *host, uint16_t port, const char *worker_id);

#endif