#include "scheduler.h"
#include "../database/database_internal.h"

LqStatus scheduler_claim_job(Db *db, const WorkerSession *session, Job *out)
{
    return db_claim_fifo(db, session, out);
}
