/*
 * Shared defaults and upper bounds for networking, scheduling, and jobs.
 */

#ifndef LABQUEUE_CONFIG_H
#define LABQUEUE_CONFIG_H

#define DEFAULT_HOST "127.0.0.1"
#define DEFAULT_PORT 8080
#define HEARTBEAT_INTERVAL_SEC 3
#define WORKER_TIMEOUT_SEC 9
#define MONITOR_INTERVAL_SEC 1
#define JOB_POLL_INTERVAL_SEC 1
#define DEFAULT_MAX_RETRIES 3
#define DEFAULT_JOB_TIMEOUT_SEC 30
#define MAX_MESSAGE_SIZE 65536
#define MAX_PAGE_SIZE 20
#define MAX_CONNECTIONS 64
#define NETWORK_TIMEOUT_SEC 2

/* Clarified input bounds for the MVP. */
#define MAX_RETRIES 10
#define MAX_JOB_TIMEOUT_SEC 300
#define MAX_LIST_OFFSET 1000000

#endif
