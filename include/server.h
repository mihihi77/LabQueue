#ifndef LABQUEUE_SERVER_H
#define LABQUEUE_SERVER_H

#include "database.h"

/* Borrows db until all connection handlers have finished. */
LqStatus server_run(Db *db, uint16_t port);

#endif
