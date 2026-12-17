#ifndef LABQUEUE_REGISTRY_H
#define LABQUEUE_REGISTRY_H

#include "database.h"

LqStatus registry_register(Db *db, const char *worker_id, const char *hostname, WorkerSession *out);

#endif
