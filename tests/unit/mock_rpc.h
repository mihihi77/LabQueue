#ifndef MOCK_RPC_H
#define MOCK_RPC_H

/* Test-only replacement for protocol_rpc(): returns a scripted reply and records the request. */

#include <stdint.h>

#include "cJSON.h"
#include "models.h"

void mock_rpc_reset(void);
/* If status is LQ_OK the reply template is parsed and returned; "%REQID%" is replaced by the request's request_id. */
void mock_rpc_reply(LqStatus status, const char *reply_template);
int mock_rpc_call_count(void);
const cJSON *mock_rpc_last_request(void);
const char *mock_rpc_last_host(void);
uint16_t mock_rpc_last_port(void);

#endif
