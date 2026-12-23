#ifndef LABQUEUE_MONITOR_H
#define LABQUEUE_MONITOR_H

#include "database.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Monitor Monitor;

/* Start the background monitor thread using a borrowed Db handle. */
LqStatus monitor_start(Db *db, Monitor **out);

/* Signal, wake, join the monitor thread, and free its context. */
void monitor_stop(Monitor *monitor);

#ifdef __cplusplus
}
#endif

#endif /* LABQUEUE_MONITOR_H */