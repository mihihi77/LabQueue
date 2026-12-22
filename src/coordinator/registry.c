/*
 * Delegates worker registration to the authoritative database.
 */

#include "registry.h"

LqStatus registry_register(Db *db, const char *worker_id, const char *hostname, WorkerSession *out)
{
    return db_register_worker(db, worker_id, hostname, out);
}
