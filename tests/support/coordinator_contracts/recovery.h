/*
 * Startup recovery declaration for the isolated coordinator tests.
 */

#ifndef LABQUEUE_RECOVERY_H
#define LABQUEUE_RECOVERY_H

#include "database.h"

LqStatus recovery_on_startup(Db *db, RecoveryStats *out);

#endif
