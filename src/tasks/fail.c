#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "tasks.h"

LqStatus task_fail_execute(const JobSpec *spec, ExecutionResult *out) {
    (void)spec;
    if (out == NULL) {
        return LQ_ERR_INVALID;
    }

    out->success = false;
    out->exit_code = 1;
    out->result[0] = '\0';
    snprintf(out->error, LQ_ERROR_CAP, "intentional task failure");
    return LQ_OK;
}