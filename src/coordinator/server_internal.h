#ifndef LABQUEUE_SERVER_INTERNAL_H
#define LABQUEUE_SERVER_INTERNAL_H

#include <signal.h>

#include "server.h"

typedef struct {
    struct sigaction previous_int;
    struct sigaction previous_term;
} ServerSignalHandlers;

LqStatus server_install_signal_handlers(ServerSignalHandlers *handlers);
void server_restore_signal_handlers(const ServerSignalHandlers *handlers);
bool server_stop_requested(void);

/* The caller keeps the signal handlers installed until its resources are closed. */
LqStatus server_serve(Db *db, uint16_t port);

#endif
