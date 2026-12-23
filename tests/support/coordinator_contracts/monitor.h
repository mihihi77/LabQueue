/*
 * Monitor lifecycle declarations for the isolated coordinator tests.
 */

#ifndef LABQUEUE_MONITOR_H
#define LABQUEUE_MONITOR_H

#include "database.h"

typedef struct Monitor Monitor;
LqStatus monitor_start(Db *db, Monitor **out);
void monitor_stop(Monitor *monitor);

#endif
