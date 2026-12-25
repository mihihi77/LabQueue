#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <time.h>
#include <unistd.h>
#include "executor.h"
#include "tasks.h"

struct Execution {
    pid_t child_pid;
    pid_t child_pgid;
    int result_pipe_fd;
    int64_t started_at_ms;
    unsigned int timeout_sec;
    bool finished;
    bool reaped;
    ExecutionResult result;
    size_t bytes_received;
    char pipe_buf[LQ_RESULT_CAP + LQ_ERROR_CAP + 128];
};

static int64_t monotonic_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static bool set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static bool write_all(int fd, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, p + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

static void drain_pipe_nonblocking(struct Execution *exec) {
    if (exec->result_pipe_fd < 0) {
        return;
    }
    for (;;) {
        if (exec->bytes_received + 1 >= sizeof(exec->pipe_buf)) {
            break;
        }
        ssize_t n = read(exec->result_pipe_fd,
                         exec->pipe_buf + exec->bytes_received,
                         sizeof(exec->pipe_buf) - 1 - exec->bytes_received);
        if (n > 0) {
            exec->bytes_received += (size_t)n;
            exec->pipe_buf[exec->bytes_received] = '\0';
        } else if (n == 0) {
            close(exec->result_pipe_fd);
            exec->result_pipe_fd = -1;
            break;
        } else {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            close(exec->result_pipe_fd);
            exec->result_pipe_fd = -1;
            break;
        }
    }
}

static void parse_child_payload(struct Execution *exec) {
    if (exec->bytes_received == 0) {
        return;
    }
    exec->pipe_buf[exec->bytes_received] = '\0';
    char *nl = strchr(exec->pipe_buf, '\n');
    if (nl != NULL) {
        *nl = '\0';
    }

    char *sep1 = strchr(exec->pipe_buf, '|');
    if (sep1 == NULL) {
        return;
    }
    *sep1 = '\0';
    char *sep2 = strchr(sep1 + 1, '|');
    if (sep2 == NULL) {
        return;
    }
    *sep2 = '\0';

    int ok_flag = atoi(exec->pipe_buf);
    int exit_code = atoi(sep1 + 1);
    const char *body = sep2 + 1;

    exec->result.success = (ok_flag != 0);
    exec->result.exit_code = exit_code;
    exec->result.result[0] = '\0';
    exec->result.error[0] = '\0';

    if (exec->result.success) {
        snprintf(exec->result.result, LQ_RESULT_CAP, "%s", body);
    } else {
        snprintf(exec->result.error, LQ_ERROR_CAP, "%s",
                 body[0] != '\0' ? body : "execution failed");
    }
}

static void stop_child_with_reason(struct Execution *execution, const char *reason) {
    if (execution == NULL) {
        return;
    }

    if (!execution->reaped && execution->child_pid > 0) {
        pid_t target_pgid = (execution->child_pgid > 0) ? execution->child_pgid : execution->child_pid;

        (void)kill(-target_pgid, SIGTERM);
        (void)kill(execution->child_pid, SIGTERM);

        int status = 0;
        pid_t waited;
        do {
            waited = waitpid(execution->child_pid, &status, WNOHANG);
        } while (waited < 0 && errno == EINTR);

        if (waited == 0) {
            struct timespec ts = {0, 100000000L};
            (void)nanosleep(&ts, NULL);
            (void)kill(-target_pgid, SIGKILL);
            (void)kill(execution->child_pid, SIGKILL);
            do {
                waited = waitpid(execution->child_pid, &status, 0);
            } while (waited < 0 && errno == EINTR);
        }

        for (;;) {
            pid_t sub = waitpid(-target_pgid, &status, WNOHANG);
            if (sub <= 0) {
                if (sub < 0 && errno == EINTR) {
                    continue;
                }
                break;
            }
        }

        execution->reaped = true;
        execution->finished = true;
        execution->result.success = false;
        execution->result.exit_code = 1;
        execution->result.result[0] = '\0';
        snprintf(execution->result.error, LQ_ERROR_CAP, "%s",
                 (reason != NULL && reason[0] != '\0') ? reason : "execution cancelled");
    }

    if (execution->result_pipe_fd >= 0) {
        close(execution->result_pipe_fd);
        execution->result_pipe_fd = -1;
    }
}

LqStatus executor_start(const Job *job, Execution **out) {
    if (job == NULL || out == NULL) {
        return LQ_ERR_INVALID;
    }
    if (task_validate(&job->spec) != LQ_OK) {
        return LQ_ERR_INVALID;
    }

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        return LQ_ERR_INTERNAL;
    }

    struct Execution *exec = calloc(1, sizeof(*exec));
    if (exec == NULL) {
        close(pipefd[0]);
        close(pipefd[1]);
        return LQ_ERR_INTERNAL;
    }

    exec->result_pipe_fd = -1;
    exec->started_at_ms = monotonic_now_ms();
    exec->timeout_sec = job->spec.timeout_sec;

    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        free(exec);
        close(pipefd[0]);
        close(pipefd[1]);
        return LQ_ERR_INTERNAL;
    }

    if (pid == 0) {
        (void)signal(SIGINT, SIG_DFL);
        (void)signal(SIGTERM, SIG_DFL);
#ifdef __linux__
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) == -1 || getppid() != parent) {
            _exit(1);
        }
#else
        (void)parent;
#endif
        (void)setpgid(0, 0);
        close(pipefd[0]);

        ExecutionResult child_res;
        memset(&child_res, 0, sizeof(child_res));
        LqStatus st = task_execute(&job->spec, &child_res);

        const char *body = "";
        if (st == LQ_OK) {
            body = child_res.success ? child_res.result : child_res.error;
        } else {
            body = "task execution error";
        }

        char pkt[LQ_RESULT_CAP + LQ_ERROR_CAP + 128];
        int len = snprintf(pkt, sizeof(pkt), "%d|%d|%s\n",
                           (st == LQ_OK && child_res.success) ? 1 : 0,
                           (st == LQ_OK) ? child_res.exit_code : 1,
                           body);
        if (len > 0) {
            (void)write_all(pipefd[1], pkt, (size_t)len);
        }

        close(pipefd[1]);
        _exit((st == LQ_OK && child_res.success) ? 0 : 1);
    }

    (void)setpgid(pid, pid);
    close(pipefd[1]);
    if (!set_nonblocking(pipefd[0])) {
        close(pipefd[0]);
        (void)kill(-pid, SIGKILL);
        (void)kill(pid, SIGKILL);
        int status = 0;
        (void)waitpid(pid, &status, 0);
        free(exec);
        return LQ_ERR_INTERNAL;
    }

    exec->child_pid = pid;
    exec->child_pgid = pid;
    exec->result_pipe_fd = pipefd[0];
    *out = exec;
    return LQ_OK;
}

LqStatus executor_poll(Execution *execution, ExecutionResult *out) {
    if (execution == NULL || out == NULL) {
        return LQ_ERR_INVALID;
    }

    drain_pipe_nonblocking(execution);

    if (execution->finished && execution->reaped) {
        *out = execution->result;
        return LQ_OK;
    }

    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(execution->child_pid, &status, WNOHANG);
    } while (waited < 0 && errno == EINTR);

    if (waited < 0) {
        return LQ_ERR_INTERNAL;
    }

    if (waited == 0) {
        int64_t elapsed_ms = monotonic_now_ms() - execution->started_at_ms;
        if (execution->timeout_sec > 0U &&
            elapsed_ms >= (int64_t)execution->timeout_sec * 1000LL) {
            stop_child_with_reason(execution, "execution timeout");
            *out = execution->result;
            return LQ_OK;
        }
        return LQ_IN_PROGRESS;
    }

    execution->reaped = true;
    execution->finished = true;
    drain_pipe_nonblocking(execution);

    if (execution->result_pipe_fd >= 0) {
        close(execution->result_pipe_fd);
        execution->result_pipe_fd = -1;
    }

    parse_child_payload(execution);

    if (WIFSIGNALED(status)) {
        execution->result.success = false;
        execution->result.exit_code = 128 + WTERMSIG(status);
        execution->result.result[0] = '\0';
        snprintf(execution->result.error, LQ_ERROR_CAP, "child terminated by signal");
    } else if (WIFEXITED(status) && !execution->result.success && execution->result.exit_code == 0) {
        execution->result.exit_code = WEXITSTATUS(status);
    }

    *out = execution->result;
    return LQ_OK;
}

void executor_cancel(Execution *execution) {
    stop_child_with_reason(execution, "execution cancelled");
}

void executor_destroy(Execution *execution) {
    if (execution == NULL) {
        return;
    }

    if (!execution->reaped && execution->child_pid > 0) {
        executor_cancel(execution);
    }

    if (execution->result_pipe_fd >= 0) {
        close(execution->result_pipe_fd);
        execution->result_pipe_fd = -1;
    }

    free(execution);
}