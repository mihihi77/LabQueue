#define _POSIX_C_SOURCE 200809L

#include <cJSON.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "tasks.h"

LqStatus task_prime_execute(const JobSpec *spec, ExecutionResult *out);
LqStatus task_sleep_execute(const JobSpec *spec, ExecutionResult *out);
LqStatus task_fail_execute(const JobSpec *spec, ExecutionResult *out);

static bool is_integer_json(const cJSON *item, long *out_val) {
    if (!cJSON_IsNumber(item)) {
        return false;
    }
    double d = item->valuedouble;
    if (d < (double)LONG_MIN || d > (double)LONG_MAX) {
        return false;
    }
    long v = (long)d;
    if ((double)v != d) {
        return false;
    }
    *out_val = v;
    return true;
}

static bool has_only_expected_keys(const cJSON *obj, const char *expected_key) {
    int count = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, obj) {
        count++;
        if (expected_key == NULL) {
            return false;
        }
        if (item->string == NULL || strcmp(item->string, expected_key) != 0) {
            return false;
        }
    }
    if (expected_key == NULL) {
        return count == 0;
    }
    return count == 1;
}

LqStatus task_validate(const JobSpec *spec) {
    if (spec == NULL) {
        return LQ_ERR_INVALID;
    }
    if (spec->job_type[0] == '\0' || spec->payload[0] == '\0') {
        return LQ_ERR_INVALID;
    }
    if (spec->max_retries > MAX_RETRIES) {
        return LQ_ERR_INVALID;
    }
    if (spec->timeout_sec < 1U || spec->timeout_sec > MAX_JOB_TIMEOUT_SEC) {
        return LQ_ERR_INVALID;
    }

    cJSON *root = cJSON_Parse(spec->payload);
    if (root == NULL) {
        return LQ_ERR_INVALID;
    }
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return LQ_ERR_INVALID;
    }

    LqStatus status = LQ_ERR_INVALID;

    if (strcmp(spec->job_type, "prime_count") == 0) {
        if (has_only_expected_keys(root, "limit")) {
            cJSON *limit_item = cJSON_GetObjectItemCaseSensitive(root, "limit");
            long limit = 0;
            if (is_integer_json(limit_item, &limit) &&
                limit >= 2L && limit <= 10000000L) {
                status = LQ_OK;
            }
        }
    } else if (strcmp(spec->job_type, "sleep") == 0) {
        if (has_only_expected_keys(root, "seconds")) {
            cJSON *sec_item = cJSON_GetObjectItemCaseSensitive(root, "seconds");
            long seconds = 0;
            if (is_integer_json(sec_item, &seconds) &&
                seconds >= 1L && seconds <= 120L) {
                status = LQ_OK;
            }
        }
    } else if (strcmp(spec->job_type, "fail") == 0) {
        if (has_only_expected_keys(root, NULL)) {
            status = LQ_OK;
        }
    }

    cJSON_Delete(root);
    return status;
}

LqStatus task_execute(const JobSpec *spec, ExecutionResult *out) {
    if (out == NULL) {
        return LQ_ERR_INVALID;
    }
    LqStatus status = task_validate(spec);
    if (status != LQ_OK) {
        return status;
    }

    memset(out, 0, sizeof(*out));

    if (strcmp(spec->job_type, "prime_count") == 0) {
        return task_prime_execute(spec, out);
    }
    if (strcmp(spec->job_type, "sleep") == 0) {
        return task_sleep_execute(spec, out);
    }
    if (strcmp(spec->job_type, "fail") == 0) {
        return task_fail_execute(spec, out);
    }

    return LQ_ERR_INVALID;
}