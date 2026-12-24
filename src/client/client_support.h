#ifndef LABQUEUE_CLIENT_SUPPORT_H
#define LABQUEUE_CLIENT_SUPPORT_H

/* Private helpers for src/client/main.c. Not part of the shared interface. */

#include <stddef.h>

#include "cJSON.h"
#include "client.h"
#include "models.h"

#define CLIENT_EXIT_OK     0
#define CLIENT_EXIT_ERROR  1
#define CLIENT_EXIT_USAGE  2

#define REQUEST_ID_CAP     48
#define DISPLAY_CAP        (LQ_RESULT_CAP + 16)
#define MAX_JOB_ID_LENGTH  (LQ_ID_CAP - 1)

typedef enum {
    PARSE_OK,
    PARSE_NOT_NUMBER,
    PARSE_NEGATIVE,
    PARSE_TOO_LARGE
} ParseResult;

typedef struct {
    int occurred;
    char message[LQ_ERROR_CAP];
} ServerError;

/* Argument checking */
ParseResult support_parse_unsigned(const char *text, unsigned long long max, unsigned long long *out);
int support_is_host_valid(const char *host);
int support_is_job_id_valid(const char *job_id);
int support_is_job_type_supported(const char *job_type);

/* Display */
void support_sanitize(char *dst, size_t cap, const char *src);
void support_print_line(const char *label, const char *value);
void support_shorten_id(char *dst, size_t cap, const char *id);
void support_print_rule(size_t width);
const char *support_job_status_name(JobStatus status);
int support_parse_job_status(const char *text, JobStatus *out);
void support_print_job_details(const Job *job);

/* Protocol */
cJSON *support_new_request(const char *type, char *request_id, size_t cap);
LqStatus support_exchange(const ClientConfig *config, cJSON *request, const char *request_id,
                          cJSON **reply, ServerError *server_error);
void support_report_server_error(LqStatus status, const char *message);
LqStatus support_protocol_failure(const char *detail);
LqStatus support_parse_job(const cJSON *object, const char *fallback_id, Job *out);

/* Response field access */
unsigned int support_number_field(const cJSON *object, const char *name);
/* Returns 1 if the field is absent/null or a string of at most cap-1 characters
 * (copied into dst), 0 if it has the wrong type or would not fit (never truncates). */
int support_copy_string_field(const cJSON *object, const char *name, char *dst, size_t cap);
/* Returns 1 if the field is a string of 1..cap-1 characters. */
int support_has_string_field(const cJSON *object, const char *name, size_t cap);
size_t support_column_width(const cJSON *array, const char *field, size_t minimum);
void support_field_text(const cJSON *object, const char *name, char *dst, size_t cap);

#endif
