/* Test stand-in for the shared protocol and task validators. Keep task bounds
 * aligned with src/tasks/tasks.c and the M5 client contract. */
#include <math.h>
#include <string.h>

#include "config.h"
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

static int is_integer_in_range(const cJSON *value, double minimum, double maximum)
{
    return cJSON_IsNumber(value) && value->valuedouble >= minimum &&
           value->valuedouble <= maximum && floor(value->valuedouble) == value->valuedouble;
}

LqStatus task_validate(const JobSpec *spec)
{
    if (spec == NULL || spec->timeout_sec < 1 || spec->timeout_sec > MAX_JOB_TIMEOUT_SEC ||
        spec->max_retries > MAX_RETRIES) {
        return LQ_ERR_INVALID;
    }

    cJSON *payload = cJSON_Parse(spec->payload);
    LqStatus status = LQ_ERR_INVALID;
    if (cJSON_IsObject(payload)) {
        const cJSON *limit = cJSON_GetObjectItemCaseSensitive(payload, "limit");
        const cJSON *seconds = cJSON_GetObjectItemCaseSensitive(payload, "seconds");
        if (strcmp(spec->job_type, "prime_count") == 0 &&
            cJSON_GetArraySize(payload) == 1 && is_integer_in_range(limit, 2, 10000000)) {
            status = LQ_OK;
        } else if (strcmp(spec->job_type, "sleep") == 0 &&
                   cJSON_GetArraySize(payload) == 1 && is_integer_in_range(seconds, 1, 120)) {
            status = LQ_OK;
        } else if (strcmp(spec->job_type, "fail") == 0 && cJSON_GetArraySize(payload) == 0) {
            status = LQ_OK;
        }
    }
    cJSON_Delete(payload);
    return status;
}
