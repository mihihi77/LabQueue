#define _POSIX_C_SOURCE 200809L

#include <cJSON.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "heartbeat.h"
#include "protocol.h"

LqStatus heartbeat_send(const char *host, uint16_t port, const WorkerSession *session) {
    static uint64_t hb_seq = 0;

    if (host == NULL || port == 0 || session == NULL ||
        session->worker_id[0] == '\0' || session->session_id[0] == '\0') {
        return LQ_ERR_INVALID;
    }

    char req_id[LQ_ID_CAP];
    snprintf(req_id, sizeof(req_id), "req-hb-%llu", (unsigned long long)(++hb_seq));

    cJSON *req = cJSON_CreateObject();
    if (req == NULL) {
        return LQ_ERR_INTERNAL;
    }

    cJSON_AddStringToObject(req, "type", "HEARTBEAT");
    cJSON_AddStringToObject(req, "request_id", req_id);
    cJSON_AddStringToObject(req, "worker_id", session->worker_id);
    cJSON_AddStringToObject(req, "session_id", session->session_id);

    cJSON *resp = NULL;
    LqStatus rpc_status = protocol_rpc(host, port, req, &resp);
    cJSON_Delete(req);

    if (rpc_status != LQ_OK) {
        if (resp != NULL) {
            cJSON_Delete(resp);
        }
        return rpc_status;
    }

    LqStatus result_status = LQ_OK;
    if (resp != NULL) {
        const cJSON *type_item = cJSON_GetObjectItemCaseSensitive(resp, "type");
        const cJSON *code_item = cJSON_GetObjectItemCaseSensitive(resp, "code");
        if (cJSON_IsString(type_item) && strcmp(type_item->valuestring, "ERROR") == 0) {
            if (cJSON_IsNumber(code_item) && (int)code_item->valuedouble == LQ_ERR_STALE) {
                result_status = LQ_ERR_STALE;
            } else if (cJSON_IsNumber(code_item)) {
                result_status = (LqStatus)(int)code_item->valuedouble;
            } else {
                result_status = LQ_ERR_INVALID;
            }
        }
        cJSON_Delete(resp);
    }

    return result_status;
}