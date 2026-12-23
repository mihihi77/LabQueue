#define _POSIX_C_SOURCE 200809L

#include <cJSON.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "tasks.h"

LqStatus task_sleep_execute(const JobSpec *spec, ExecutionResult *out) {
    if (spec == NULL || out == NULL) {
        return LQ_ERR_INVALID;
    }

    cJSON *root = cJSON_Parse(spec->payload);
    if (root == NULL || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return LQ_ERR_INVALID;
    }

    cJSON *sec_item = cJSON_GetObjectItemCaseSensitive(root, "seconds");
    if (!cJSON_IsNumber(sec_item)) {
        cJSON_Delete(root);
        return LQ_ERR_INVALID;
    }

    long seconds = (long)sec_item->valuedouble;
    cJSON_Delete(root);

    if (seconds < 1L || seconds > 120L) {
        return LQ_ERR_INVALID;
    }

    struct timespec req;
    struct timespec rem;
    req.tv_sec = (time_t)seconds;
    req.tv_nsec = 0;

    while (nanosleep(&req, &rem) != 0) {
        if (errno == EINTR) {
            req = rem;
            continue;
        }
        return LQ_ERR_INTERNAL;
    }

    out->success = true;
    out->exit_code = 0;
    out->error[0] = '\0';
    int nwritten = snprintf(out->result, LQ_RESULT_CAP, "{\"slept_seconds\":%ld}", seconds);
    if (nwritten < 0 || nwritten >= LQ_RESULT_CAP) {
        return LQ_ERR_INTERNAL;
    }
    return LQ_OK;
}