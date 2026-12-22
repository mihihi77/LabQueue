#define _POSIX_C_SOURCE 200809L

#include "mock_rpc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "protocol.h"

static LqStatus scripted_status = LQ_ERR_NETWORK;
static char *scripted_template = NULL;
static int calls = 0;
static cJSON *last_request = NULL;
static char last_host[256];
static uint16_t last_port = 0;

void mock_rpc_reset(void)
{
    free(scripted_template);
    scripted_template = NULL;
    scripted_status = LQ_ERR_NETWORK;
    calls = 0;
    cJSON_Delete(last_request);
    last_request = NULL;
    last_host[0] = '\0';
    last_port = 0;
}

void mock_rpc_reply(LqStatus status, const char *reply_template)
{
    free(scripted_template);
    scripted_template = reply_template != NULL ? strdup(reply_template) : NULL;
    scripted_status = status;
}

int mock_rpc_call_count(void) { return calls; }
const cJSON *mock_rpc_last_request(void) { return last_request; }
const char *mock_rpc_last_host(void) { return last_host; }
uint16_t mock_rpc_last_port(void) { return last_port; }

LqStatus protocol_rpc(const char *host, uint16_t port, const cJSON *request, cJSON **response)
{
    calls++;
    snprintf(last_host, sizeof(last_host), "%s", host);
    last_port = port;
    cJSON_Delete(last_request);
    last_request = cJSON_Duplicate(request, 1);

    if (scripted_status != LQ_OK || scripted_template == NULL) {
        return scripted_status;
    }

    const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "request_id");
    const char *marker = strstr(scripted_template, "%REQID%");
    size_t id_len = cJSON_IsString(id) ? strlen(id->valuestring) : 0;
    char *text = malloc(strlen(scripted_template) + id_len + 1);
    if (text == NULL) {
        return LQ_ERR_INTERNAL;
    }
    if (marker != NULL && cJSON_IsString(id)) {
        size_t head = (size_t)(marker - scripted_template);
        memcpy(text, scripted_template, head);
        memcpy(text + head, id->valuestring, id_len);
        strcpy(text + head + id_len, marker + strlen("%REQID%"));
    } else {
        strcpy(text, scripted_template);
    }
    *response = cJSON_Parse(text);
    free(text);
    return *response != NULL ? LQ_OK : LQ_ERR_INVALID;
}
