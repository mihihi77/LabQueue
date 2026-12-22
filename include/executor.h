#ifndef LABQUEUE_EXECUTOR_H
#define LABQUEUE_EXECUTOR_H

#include "models.h"

typedef struct Execution Execution;

LqStatus executor_start(const Job *job, Execution **out);
LqStatus executor_poll(Execution *execution, ExecutionResult *out);
void executor_cancel(Execution *execution);
void executor_destroy(Execution *execution);

#endif