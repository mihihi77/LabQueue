/*
 * Private coordinator interface for routing one request and creating error replies.
 */

#ifndef LABQUEUE_DISPATCH_H
#define LABQUEUE_DISPATCH_H

#include <cJSON.h>

#include "database.h"

cJSON *coordinator_dispatch(Db *db, const cJSON *request);
cJSON *coordinator_error(const char *request_id, LqStatus status);

#endif
