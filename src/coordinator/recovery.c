#include "recovery.h"

LqStatus recovery_scan(Db *db, RecoveryStats *out) {
    if (db == NULL || out == NULL) {
        return LQ_ERR_INVALID;
    }

    /* Reset output statistics before delegating to the database layer */
    *out = (RecoveryStats){0};
    return db_recover_expired(db, out);
}

LqStatus recovery_on_startup(Db *db, RecoveryStats *out) {
    if (db == NULL || out == NULL) {
        return LQ_ERR_INVALID;
    }

    /* Reset output statistics before delegating to the database layer */
    *out = (RecoveryStats){0};
    return db_recover_on_startup(db, out);
}