#include "monitor.h"
#include "config.h"
#include "recovery.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct Monitor {
    Db *db;
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    bool stop;
    bool thread_started;
};

static void *monitor_thread_main(void *arg) {
    Monitor *m = (Monitor *)arg;

    for (;;) {
        pthread_mutex_lock(&m->mutex);
        if (m->stop) {
            pthread_mutex_unlock(&m->mutex);
            break;
        }

        /* Use CLOCK_REALTIME on Windows (MinGW) and CLOCK_MONOTONIC on POSIX */
        struct timespec deadline;
#ifdef _WIN32
        clock_gettime(CLOCK_REALTIME, &deadline);
#else
        clock_gettime(CLOCK_MONOTONIC, &deadline);
#endif
        deadline.tv_sec += MONITOR_INTERVAL_SEC;

        while (!m->stop) {
            int rc = pthread_cond_timedwait(&m->cond, &m->mutex, &deadline);
            if (rc == ETIMEDOUT) {
                break;
            }
        }

        bool should_stop = m->stop;
        pthread_mutex_unlock(&m->mutex);

        if (should_stop) {
            break;
        }

        /* Run periodic recovery outside the monitor mutex */
        RecoveryStats stats = {0};
        LqStatus status = recovery_scan(m->db, &stats);
        if (status != LQ_OK) {
            fprintf(stderr, "[monitor] recovery_scan failed with status=%d\n", (int)status);
        } else if (stats.workers_offline > 0 || stats.jobs_requeued > 0 || stats.jobs_failed > 0) {
            fprintf(stderr,
                    "[monitor] recovery committed: workers_offline=%zu jobs_requeued=%zu jobs_failed=%zu\n",
                    stats.workers_offline, stats.jobs_requeued, stats.jobs_failed);
        }
    }

    return NULL;
}

LqStatus monitor_start(Db *db, Monitor **out) {
    if (out != NULL) {
        *out = NULL;
    }
    if (db == NULL || out == NULL) {
        return LQ_ERR_INVALID;
    }

    Monitor *m = (Monitor *)calloc(1, sizeof(Monitor));
    if (m == NULL) {
        return LQ_ERR_INTERNAL;
    }
    m->db = db;
    m->stop = false;
    m->thread_started = false;

    if (pthread_mutex_init(&m->mutex, NULL) != 0) {
        free(m);
        return LQ_ERR_INTERNAL;
    }

#ifdef _WIN32
    if (pthread_cond_init(&m->cond, NULL) != 0) {
        pthread_mutex_destroy(&m->mutex);
        free(m);
        return LQ_ERR_INTERNAL;
    }
#else
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) {
        pthread_mutex_destroy(&m->mutex);
        free(m);
        return LQ_ERR_INTERNAL;
    }

    if (pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) != 0 ||
        pthread_cond_init(&m->cond, &attr) != 0) {
        pthread_condattr_destroy(&attr);
        pthread_mutex_destroy(&m->mutex);
        free(m);
        return LQ_ERR_INTERNAL;
    }
    pthread_condattr_destroy(&attr);
#endif

    if (pthread_create(&m->thread, NULL, monitor_thread_main, m) != 0) {
        pthread_cond_destroy(&m->cond);
        pthread_mutex_destroy(&m->mutex);
        free(m);
        return LQ_ERR_INTERNAL;
    }

    m->thread_started = true;
    *out = m;
    return LQ_OK;
}

void monitor_stop(Monitor *monitor) {
    if (monitor == NULL) {
        return;
    }

    /* Signal the monitor thread to wake up and exit */
    pthread_mutex_lock(&monitor->mutex);
    monitor->stop = true;
    pthread_cond_broadcast(&monitor->cond);
    pthread_mutex_unlock(&monitor->mutex);

    /* Wait for any in-flight scan to finish before freeing resources */
    if (monitor->thread_started) {
        pthread_join(monitor->thread, NULL);
        monitor->thread_started = false;
    }

    pthread_cond_destroy(&monitor->cond);
    pthread_mutex_destroy(&monitor->mutex);
    free(monitor);
}