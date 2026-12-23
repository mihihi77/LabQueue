#ifndef LABQUEUE_SCHEDULER_H
#define LABQUEUE_SCHEDULER_H

#include "database.h"

LqStatus scheduler_claim_job(
    Db *db,
    const WorkerSession *session,
    Job *out
);

#endif
