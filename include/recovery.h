#ifndef LABQUEUE_RECOVERY_H
#define LABQUEUE_RECOVERY_H

#include "database.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Forward periodic expired-job recovery to db_recover_expired. */
LqStatus recovery_scan(Db *db, RecoveryStats *out);

/* Forward startup recovery to db_recover_on_startup. */
LqStatus recovery_on_startup(Db *db, RecoveryStats *out);

#ifdef __cplusplus
}
#endif

#endif /* LABQUEUE_RECOVERY_H */