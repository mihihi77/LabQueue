#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void) {
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        perror("pipe");
        return EXIT_FAILURE;
    }

    pid_t worker_pid = getpid();
    printf("[ PARENT ] Worker PID: %d\n", (int)worker_pid);

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        close(pipefd[0]);
        close(pipefd[1]);
        return EXIT_FAILURE;
    }

    if (pid == 0) {
        close(pipefd[0]);

        printf("[ CHILD ] Executing computation...\n");
        fflush(stdout);

        long long sum = 0;
        for (int i = 1; i <= 100; ++i) {
            sum += i;
        }

        char buf[64];
        int len = snprintf(buf, sizeof(buf), "%lld", sum);
        if (len < 0 || (size_t)len >= sizeof(buf)) {
            close(pipefd[1]);
            _exit(1);
        }

        size_t total_written = 0;
        while (total_written < (size_t)len) {
            ssize_t n = write(pipefd[1], buf + total_written, (size_t)len - total_written);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                perror("write");
                close(pipefd[1]);
                _exit(1);
            }
            total_written += (size_t)n;
        }

        close(pipefd[1]);
        _exit(0);
    }

    close(pipefd[1]);
    printf("[ PARENT ] Created child PID: %d\n", (int)pid);

    char recv_buf[64];
    size_t total_read = 0;
    while (total_read < sizeof(recv_buf) - 1) {
        ssize_t n = read(pipefd[0], recv_buf + total_read, sizeof(recv_buf) - 1 - total_read);
        if (n > 0) {
            total_read += (size_t)n;
        } else if (n == 0) {
            break;
        } else {
            if (errno == EINTR) {
                continue;
            }
            perror("read");
            break;
        }
    }
    recv_buf[total_read] = '\0';
    close(pipefd[0]);

    printf("[ PARENT ] Received result: %s\n", recv_buf);

    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    if (waited < 0) {
        perror("waitpid");
        return EXIT_FAILURE;
    }

    if (WIFEXITED(status)) {
        printf("[ PARENT ] Child exited with status %d\n", WEXITSTATUS(status));
    } else if (WIFSIGNALED(status)) {
        printf("[ PARENT ] Child terminated by signal %d\n", WTERMSIG(status));
    }

    return EXIT_SUCCESS;
}