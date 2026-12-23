#ifndef TEST_UTIL_H
#define TEST_UTIL_H

/* Minimal test helpers: checks with counters, and stdout/stderr capture. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int tests_run = 0;
static int tests_failed = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        tests_run++;                                                              \
        if (!(condition)) {                                                       \
            tests_failed++;                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);           \
        }                                                                         \
    } while (0)

#define CHECK_INT(actual, expected)                                                       \
    do {                                                                                  \
        long a_ = (long)(actual), e_ = (long)(expected);                                  \
        tests_run++;                                                                      \
        if (a_ != e_) {                                                                   \
            tests_failed++;                                                               \
            printf("FAIL %s:%d: %s == %ld, expected %ld\n", __FILE__, __LINE__, #actual, a_, e_); \
        }                                                                                 \
    } while (0)

#define CHECK_CONTAINS(haystack, needle)                                                  \
    do {                                                                                  \
        tests_run++;                                                                      \
        if (strstr((haystack), (needle)) == NULL) {                                       \
            tests_failed++;                                                               \
            printf("FAIL %s:%d: output does not contain \"%s\"\n--- output ---\n%s\n-----------\n", \
                   __FILE__, __LINE__, (needle), (haystack));                             \
        }                                                                                 \
    } while (0)

#define CHECK_NOT_CONTAINS(haystack, needle)                                              \
    do {                                                                                  \
        tests_run++;                                                                      \
        if (strstr((haystack), (needle)) != NULL) {                                       \
            tests_failed++;                                                               \
            printf("FAIL %s:%d: output unexpectedly contains \"%s\"\n", __FILE__, __LINE__, (needle)); \
        }                                                                                 \
    } while (0)

#define CHECK_STR(actual, expected)                                                       \
    do {                                                                                  \
        tests_run++;                                                                      \
        if (strcmp((actual), (expected)) != 0) {                                          \
            tests_failed++;                                                               \
            printf("FAIL %s:%d: got\n%s\nexpected\n%s\n", __FILE__, __LINE__, (actual), (expected)); \
        }                                                                                 \
    } while (0)

static FILE *capture_out_file;
static FILE *capture_err_file;
static int saved_stdout_fd;
static int saved_stderr_fd;

static void capture_begin(void)
{
    fflush(stdout);
    fflush(stderr);
    saved_stdout_fd = dup(STDOUT_FILENO);
    saved_stderr_fd = dup(STDERR_FILENO);
    capture_out_file = tmpfile();
    capture_err_file = tmpfile();
    dup2(fileno(capture_out_file), STDOUT_FILENO);
    dup2(fileno(capture_err_file), STDERR_FILENO);
}

static void read_back(FILE *file, char *buffer, size_t cap)
{
    fseek(file, 0, SEEK_SET);
    size_t n = fread(buffer, 1, cap - 1, file);
    buffer[n] = '\0';
    fclose(file);
}

static void capture_end(char *out, size_t out_cap, char *err, size_t err_cap)
{
    fflush(stdout);
    fflush(stderr);
    dup2(saved_stdout_fd, STDOUT_FILENO);
    dup2(saved_stderr_fd, STDERR_FILENO);
    close(saved_stdout_fd);
    close(saved_stderr_fd);
    read_back(capture_out_file, out, out_cap);
    read_back(capture_err_file, err, err_cap);
}

static int finish_tests(const char *name)
{
    printf("%s: %d checks, %d failed\n", name, tests_run, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}

#endif
