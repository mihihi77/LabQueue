#ifndef LABQUEUE_TASKS_H
#define LABQUEUE_TASKS_H

#include "models.h"

LqStatus task_validate(const JobSpec *spec);
LqStatus task_execute(const JobSpec *spec, ExecutionResult *out);

#endif