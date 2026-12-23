#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dpi.h>

int main(void)
{
    dpiContext *context = NULL;
    dpiConn *connection = NULL;
    dpiStmt *statement = NULL;
    dpiErrorInfo error;
    dpiData *data = NULL;
    dpiNativeTypeNum native_type;

    uint32_t column_count;
    uint32_t buffer_index;

    int found;
    int result = EXIT_FAILURE;

    const char *username = getenv("DB_USER");
    const char *password = getenv("DB_PASSWORD");
    const char *connect_string = getenv("DB_CONNECT_STRING");

    const char *sql = "SELECT 1 FROM dual";

    if (!username || !*username ||
        !password || !*password ||
        !connect_string || !*connect_string)
    {
        fprintf(stderr, "[ERROR] Missing database credentials.\n");
        return EXIT_FAILURE;
    }

    printf("[INFO] Initializing Oracle database context...\n");

    if (dpiContext_create(
            DPI_MAJOR_VERSION,
            DPI_MINOR_VERSION,
            &context,
            &error) < 0)
    {
        fprintf(stderr, "[ERROR] %.*s\n",
                (int)error.messageLength,
                error.message);

        return EXIT_FAILURE;
    }

    printf("[INFO] Connecting to Oracle Database...\n");

    if (dpiConn_create(
            context,
            username,
            (uint32_t)strlen(username),
            password,
            (uint32_t)strlen(password),
            connect_string,
            (uint32_t)strlen(connect_string),
            NULL,
            NULL,
            &connection) < 0)
    {
        goto error_handler;
    }

    printf("[OK] Database connection established.\n");

    if (dpiConn_prepareStmt(
            connection,
            0,
            sql,
            (uint32_t)strlen(sql),
            NULL,
            0,
            &statement) < 0)
    {
        goto error_handler;
    }

    if (dpiStmt_execute(
            statement,
            DPI_MODE_EXEC_DEFAULT,
            &column_count) < 0)
    {
        goto error_handler;
    }

    if (dpiStmt_defineValue(
            statement,
            1,
            DPI_ORACLE_TYPE_NUMBER,
            DPI_NATIVE_TYPE_INT64,
            0,
            0,
            NULL) < 0)
    {
        goto error_handler;
    }

    if (dpiStmt_fetch(
            statement,
            &found,
            &buffer_index) < 0)
    {
        goto error_handler;
    }

    if (!found)
    {
        fprintf(stderr, "[ERROR] No data returned.\n");
        goto cleanup;
    }

    if (dpiStmt_getQueryValue(
            statement,
            1,
            &native_type,
            &data) < 0)
    {
        goto error_handler;
    }

    if (data->isNull ||
        native_type != DPI_NATIVE_TYPE_INT64 ||
        data->value.asInt64 != 1)
    {
        fprintf(stderr, "[ERROR] Unexpected query result.\n");
        goto cleanup;
    }

    printf("[OK] SELECT 1 FROM dual returned: %lld\n",
           (long long)data->value.asInt64);

    result = EXIT_SUCCESS;
    goto cleanup;

error_handler:

    dpiContext_getError(context, &error);

    fprintf(stderr, "[ERROR] %.*s\n",
            (int)error.messageLength,
            error.message);

cleanup:

    if (statement != NULL)
    {
        if (dpiStmt_release(statement) < 0)
            result = EXIT_FAILURE;
    }

    if (connection != NULL)
    {
        if (dpiConn_release(connection) < 0)
            result = EXIT_FAILURE;
    }

    if (context != NULL)
    {
        if (dpiContext_destroy(context) < 0)
            result = EXIT_FAILURE;
    }

    if (result == EXIT_SUCCESS)
    {
        printf("[OK] Connection closed successfully.\n");
    }

    return result;
}
