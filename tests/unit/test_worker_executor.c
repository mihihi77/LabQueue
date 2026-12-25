/*
 * Runs production worker tasks through the fork/pipe executor without a coordinator.
 */

#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>

#include "executor.h"

static ExecutionResult execute(JobSpec spec)
{
    Job job = {.spec = spec};
    Execution *execution = NULL;
    assert(executor_start(&job, &execution) == LQ_OK);

    const struct timespec interval = {.tv_nsec = 10000000};
    ExecutionResult result = {0};
    LqStatus status = LQ_IN_PROGRESS;
    for (int i = 0; i < 600 && status == LQ_IN_PROGRESS; ++i) {
        status = executor_poll(execution, &result);
        if (status == LQ_IN_PROGRESS) {
            nanosleep(&interval, NULL);
        }
    }

    executor_destroy(execution);
    assert(status == LQ_OK);
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    return result;
}

int main(void)
{
    ExecutionResult prime = execute((JobSpec){
        .job_type = "prime_count", .payload = "{\"limit\":10}", .timeout_sec = 4,
    });
    assert(prime.success && prime.exit_code == 0 && strcmp(prime.result, "{\"count\":4}") == 0);
    puts("PASS prime_count returned 4 through the child pipe");

    ExecutionResult sleep = execute((JobSpec){
        .job_type = "sleep", .payload = "{\"seconds\":1}", .timeout_sec = 4,
    });
    assert(sleep.success && sleep.exit_code == 0 &&
           strcmp(sleep.result, "{\"slept_seconds\":1}") == 0);
    puts("PASS sleep returned its result through the child pipe");

    ExecutionResult fail = execute((JobSpec){
        .job_type = "fail", .payload = "{}", .timeout_sec = 4,
    });
    assert(!fail.success && fail.exit_code == 1 &&
           strcmp(fail.error, "intentional task failure") == 0);
    puts("PASS fail returned the expected task error");

    ExecutionResult timeout = execute((JobSpec){
        .job_type = "sleep", .payload = "{\"seconds\":4}", .timeout_sec = 1,
    });
    assert(!timeout.success && strcmp(timeout.error, "execution timeout") == 0);
    puts("PASS a timed-out child returned a failure and was reaped");
}
