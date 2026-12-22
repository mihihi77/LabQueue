#ifndef LABQUEUE_DATABASE_INTERNAL_H
#define LABQUEUE_DATABASE_INTERNAL_H
#include "database.h"

LqStatus db_claim_fifo(Db *db, const WorkerSession *session, Job *out);
#endif
