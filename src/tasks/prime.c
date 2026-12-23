#define _POSIX_C_SOURCE 200809L

#include <cJSON.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tasks.h"

LqStatus task_prime_execute(const JobSpec *spec, ExecutionResult *out) {
    if (spec == NULL || out == NULL) {
        return LQ_ERR_INVALID;
    }

    cJSON *root = cJSON_Parse(spec->payload);
    if (root == NULL || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return LQ_ERR_INVALID;
    }

    cJSON *limit_item = cJSON_GetObjectItemCaseSensitive(root, "limit");
    if (!cJSON_IsNumber(limit_item)) {
        cJSON_Delete(root);
        return LQ_ERR_INVALID;
    }

    long limit = (long)limit_item->valuedouble;
    cJSON_Delete(root);

    if (limit < 2L || limit > 10000000L) {
        return LQ_ERR_INVALID;
    }

    size_t n = (size_t)limit;
    unsigned char *is_prime = calloc(n + 1, sizeof(unsigned char));
    if (is_prime == NULL) {
        return LQ_ERR_INTERNAL;
    }

    for (size_t i = 2; i <= n; ++i) {
        is_prime[i] = 1;
    }

    for (size_t p = 2; p * p <= n; ++p) {
        if (is_prime[p]) {
            for (size_t m = p * p; m <= n; m += p) {
                is_prime[m] = 0;
            }
        }
    }

    long count = 0;
    for (size_t i = 2; i <= n; ++i) {
        if (is_prime[i]) {
            count++;
        }
    }
    free(is_prime);

    out->success = true;
    out->exit_code = 0;
    out->error[0] = '\0';
    int nwritten = snprintf(out->result, LQ_RESULT_CAP, "{\"count\":%ld}", count);
    if (nwritten < 0 || nwritten >= LQ_RESULT_CAP) {
        return LQ_ERR_INTERNAL;
    }
    return LQ_OK;
}