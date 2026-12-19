/*
 * TEST STAND-IN for protocol_validate() (M1) and task_validate() (M3).
 * Assumed task rules: prime_count needs an integer limit >= 0; sleep needs an
 * integer seconds in [0, 3600]; fail takes no parameters; timeout_sec >= 1.
 */
#include <math.h>
#include <string.h>

#include "protocol.h"
#include "tasks.h"

LqStatus protocol_validate(const cJSON *message)
{
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(message, "type");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(message, "request_id");
    if (!cJSON_IsObject(message) || !cJSON_IsString(type) || !cJSON_IsString(id)) {
        return LQ_ERR_INVALID;
    }
    return LQ_OK;
}

LqStatus task_validate(const JobSpec *spec)
{
    if (spec == NULL || spec->timeout_sec < 1) {
        return LQ_ERR_INVALID;
    }
    cJSON *payload = cJSON_Parse(spec->payload);
    LqStatus status = LQ_ERR_INVALID;

    if (cJSON_IsObject(payload)) {
        const cJSON *limit = cJSON_GetObjectItemCaseSensitive(payload, "limit");
        const cJSON *seconds = cJSON_GetObjectItemCaseSensitive(payload, "seconds");
        if (strcmp(spec->job_type, "prime_count") == 0) {
            if (cJSON_IsNumber(limit) && limit->valuedouble >= 0 &&
                limit->valuedouble == floor(limit->valuedouble)) {
                status = LQ_OK;
            }
        } else if (strcmp(spec->job_type, "sleep") == 0) {
            if (cJSON_IsNumber(seconds) && seconds->valuedouble >= 0 && seconds->valuedouble <= 3600 &&
                seconds->valuedouble == floor(seconds->valuedouble)) {
                status = LQ_OK;
            }
        } else if (strcmp(spec->job_type, "fail") == 0) {
            status = LQ_OK;
        }
    }
    cJSON_Delete(payload);
    return status;
}
