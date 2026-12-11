#include "lane_http.h"
#include "mcp_json.h"

#include <ctype.h>
#include <curl/curl.h>
#include <stdio.h>
#include <string.h>

enum { MAX_REPORT_BYTES = 16384, TOKEN_LENGTH = 64 };

typedef struct {
    char data[MCP_JSON_MAX_BYTES];
    size_t length;
} response_buffer;

static size_t receive(char *data, size_t size, size_t count, void *user)
{
    response_buffer *const response = user;
    if (size != 0 && count > (sizeof response->data - response->length) / size)
        return 0;
    const size_t bytes = size * count;
    memcpy(response->data + response->length, data, bytes);
    response->length += bytes;
    return bytes;
}

static int config_line(FILE *file, char *value, size_t capacity)
{
    if (fgets(value, (int)capacity, file) == NULL)
        return 0;
    const size_t length = strlen(value);
    if (length == 0 || value[length - 1] != '\n')
        return 0;
    value[length - 1] = '\0';
    return strpbrk(value, "\r\t") == NULL;
}

static long request(const char *url, const char *ca, const char *token,
                    const char *body, size_t length, response_buffer *response)
{
    CURL *curl = curl_easy_init();
    long status = 0;
    if (curl == NULL)
        return status;
    struct curl_slist *headers = NULL;
    if (body != NULL) {
        headers = curl_slist_append(NULL, "Content-Type: application/json");
        if (headers == NULL)
            goto done;
    }
    if (token != NULL) {
        char header[sizeof "X-DiskSonde-Token: " + TOKEN_LENGTH];
        (void)snprintf(header, sizeof header, "X-DiskSonde-Token: %s", token);
        struct curl_slist *with_token = curl_slist_append(headers, header);
        if (with_token == NULL)
            goto done;
        headers = with_token;
    }
    const int local = token == NULL;
#define SET(option, value) if (curl_easy_setopt(curl, option, value) != CURLE_OK) goto done
    SET(CURLOPT_URL, url);
    SET(CURLOPT_PROTOCOLS_STR, local ? "http" : "https");
    const CURLcode proxy = curl_easy_setopt(curl, CURLOPT_PROXY, "");
    if (proxy != CURLE_OK && proxy != CURLE_NOT_BUILT_IN && proxy != CURLE_UNKNOWN_OPTION)
        goto done;
    SET(CURLOPT_FOLLOWLOCATION, 0L);
    SET(CURLOPT_NOSIGNAL, 1L);
    SET(CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    SET(CURLOPT_CONNECTTIMEOUT_MS, local ? 2500L : 3000L);
    SET(CURLOPT_TIMEOUT_MS, local ? 3000L : 8000L);
    SET(CURLOPT_SSL_VERIFYPEER, 1L);
    SET(CURLOPT_SSL_VERIFYHOST, 2L);
    SET(CURLOPT_WRITEFUNCTION, receive);
    SET(CURLOPT_WRITEDATA, response);
    SET(CURLOPT_HTTPHEADER, headers);
    if (!local) {
        SET(CURLOPT_CAINFO, *ca != '\0' ? ca : "/etc/ssl/certs/ca-certificates.crt");
    }
    if (body != NULL) {
        SET(CURLOPT_POSTFIELDS, body);
        SET(CURLOPT_POSTFIELDSIZE, (long)length);
    } else {
        SET(CURLOPT_NOBODY, 1L);
    }
#undef SET
    if (curl_easy_perform(curl) == CURLE_OK)
        (void)curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
done:
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    return status;
}

static int report(const char *file_name, int upload)
{
    char url[1024], ca[1024], token[TOKEN_LENGTH + 2];
    FILE *file = fopen(file_name, "r");
    if (file == NULL)
        return 64;
    const int parsed = config_line(file, url, sizeof url) &&
        config_line(file, token, sizeof token) &&
        config_line(file, ca, sizeof ca) && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    if (!parsed || strncmp(url, "https://", 8) != 0 || strlen(token) != TOKEN_LENGTH)
        return 64;
    for (size_t i = 0; i < TOKEN_LENGTH; ++i)
        if (!isxdigit((unsigned char)token[i]))
            return 64;

    char body[MAX_REPORT_BYTES + 1];
    const size_t length = upload ? fread(body, 1, sizeof body, stdin) : 0;
    if (upload && (ferror(stdin) || length == 0 || length > MAX_REPORT_BYTES))
        return 64;
    response_buffer response;
    response.length = 0;
    const long status = request(url, ca, token, upload ? body : NULL, length, &response);
    printf("%ld\n", status);
    return status == 0 ? 2 : 0;
}

int ds_lane_http(int argc, char *argv[])
{
    if (argc == 1 && strcmp(argv[0], "available") == 0)
        return curl_version_info(CURLVERSION_NOW)->features & CURL_VERSION_SSL ? 0 : 2;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        return 2;

    int result = 64;
    if (argc == 1 && strcmp(argv[0], "duty") == 0) {
        response_buffer response;
        response.length = 0;
        const long status = request("http://127.0.0.1:10000/api/status", NULL, NULL, "{}", 2, &response);
        result = status == 200 ? ds_lane_duty_status(response.data, response.length) : 2;
    } else if (argc == 2 && strcmp(argv[0], "check") == 0) {
        result = report(argv[1], 0);
    } else if (argc == 2 && strcmp(argv[0], "upload") == 0) {
        result = report(argv[1], 1);
    }
    curl_global_cleanup();
    return result;
}
