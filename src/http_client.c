/** @file http_client.c
 *  @brief libcurl-backed HTTPS client with an origin allow-list and bounded responses.
 */

#include "http_client.h"

#include "platform.h"

#include <curl/curl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SPOTIC_BUILD_VERSION
#define SPOTIC_BUILD_VERSION "dev"
#endif

#define HTTP_MAX_TIMEOUT_MS 600000U
#define HTTP_MAX_POST_BYTES (64U * 1024U)
#define HTTP_MAX_CONTENT_TYPE_LEN 128U

/* One process-wide handle: successive requests to the same host reuse its TLS connection
 * (the future TUI issues many small requests). It is reset before every transfer. */
static bool g_curl_ready = false;
static CURL *g_handle = NULL;
static http_abort_fn g_abort_fn = NULL; /* touched only by the thread that performs requests */
static void *g_abort_ctx = NULL;

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    bool too_large;
    bool out_of_memory;
} http_body_t;

typedef struct {
    uint32_t retry_after_s;
} http_header_state_t;

/* ----------------------------------------------------------------- helpers */

static void http_set_error(char *err_buf, size_t err_cap, const char *message)
{
    if (err_buf != NULL && err_cap > 0U) {
        (void)snprintf(err_buf, err_cap, "%s", message);
    }
}

static bool http_ascii_lower_equals(char c, char lower)
{
    return (c == lower) || (c >= 'A' && c <= 'Z' && (char)(c - 'A' + 'a') == lower);
}

static bool http_is_digit(char c)
{
    return c >= '0' && c <= '9';
}

/** Every byte must be a visible ASCII character; '\\' and '#' have no place in our URLs. */
static bool http_url_chars_ok(const char *url, size_t len)
{
    size_t i;

    for (i = 0U; i < len; ++i) {
        const unsigned char c = (unsigned char)url[i];

        if (c < 0x21U || c > 0x7EU || c == (unsigned char)'\\' || c == (unsigned char)'#') {
            return false;
        }
    }
    return true;
}

/** Parses "<digits>" as a TCP port in [1, 65535]. */
static bool http_port_ok(const char *text, size_t len)
{
    unsigned long value = 0UL;
    size_t i;

    if (len == 0U || len > 5U) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        if (!http_is_digit(text[i])) {
            return false;
        }
        value = value * 10UL + (unsigned long)(text[i] - '0');
    }
    return value >= 1UL && value <= 65535UL;
}

static bool http_authority_is_loopback(const char *authority, size_t len)
{
    static const char *const hosts[] = {"127.0.0.1", "localhost"};
    size_t i;

    for (i = 0U; i < sizeof(hosts) / sizeof(hosts[0]); ++i) {
        const size_t host_len = strlen(hosts[i]);

        if (len > host_len + 1U && memcmp(authority, hosts[i], host_len) == 0 &&
            authority[host_len] == ':' && http_port_ok(authority + host_len + 1U, len - host_len - 1U)) {
            return true;
        }
    }
    return false;
}

static bool http_authority_is_spotify(const char *authority, size_t len)
{
    static const char *const hosts[] = {"api.spotify.com", "accounts.spotify.com"};
    size_t i;

    for (i = 0U; i < sizeof(hosts) / sizeof(hosts[0]); ++i) {
        if (strlen(hosts[i]) == len && memcmp(authority, hosts[i], len) == 0) {
            return true;
        }
    }
    return false;
}

/* --------------------------------------------------------------- public API */

int http_validate_url(const char *url, bool allow_loopback_http)
{
    const char *authority;
    size_t len;
    size_t authority_len;
    bool is_https;

    if (url == NULL) {
        return -1;
    }
    len = strlen(url);
    if (len == 0U || len >= SPOTIC_MAX_URL_LEN || !http_url_chars_ok(url, len)) {
        return -1;
    }
    if (strncmp(url, "https://", 8U) == 0) {
        authority = url + 8U;
        is_https = true;
    } else if (allow_loopback_http && strncmp(url, "http://", 7U) == 0) {
        authority = url + 7U;
        is_https = false;
    } else {
        return -1;
    }

    /* The authority must end at a '/': "https://api.spotify.com?x=1" is not an origin we use. */
    authority_len = strcspn(authority, "/?");
    if (authority[authority_len] != '/' || memchr(authority, '@', authority_len) != NULL) {
        return -1;
    }
    if (is_https) {
        return http_authority_is_spotify(authority, authority_len) ? 0 : -1;
    }
    return http_authority_is_loopback(authority, authority_len) ? 0 : -1;
}

bool http_parse_retry_after_header(const char *header_line, size_t len, uint32_t *out_seconds)
{
    static const char name[] = "retry-after";
    const size_t name_len = sizeof(name) - 1U;
    uint32_t value = 0U;
    size_t digits = 0U;
    size_t i;

    if (header_line == NULL || out_seconds == NULL || len <= name_len) {
        return false;
    }
    for (i = 0U; i < name_len; ++i) {
        if (!http_ascii_lower_equals(header_line[i], name[i])) {
            return false;
        }
    }
    if (header_line[name_len] != ':') {
        return false;
    }
    i = name_len + 1U;
    while (i < len && (header_line[i] == ' ' || header_line[i] == '\t')) {
        ++i;
    }
    while (i < len && http_is_digit(header_line[i])) {
        /* Saturate instead of wrapping: a hostile huge value must not become a small one. */
        if (value < SPOTIC_MAX_RETRY_AFTER_S) {
            value = value * 10U + (uint32_t)(header_line[i] - '0');
        }
        ++digits;
        ++i;
    }
    while (i < len && (header_line[i] == ' ' || header_line[i] == '\t' || header_line[i] == '\r' ||
                       header_line[i] == '\n')) {
        ++i;
    }
    if (digits == 0U || i != len) {
        return false; /* HTTP-date form, sign, fraction or trailing junk */
    }
    *out_seconds = (value > SPOTIC_MAX_RETRY_AFTER_S) ? SPOTIC_MAX_RETRY_AFTER_S : value;
    return true;
}

void http_response_free(http_response_t *resp)
{
    if (resp == NULL) {
        return;
    }
    free(resp->body);
    memset(resp, 0, sizeof(*resp));
}

int http_client_global_init(void)
{
    const curl_version_info_data *info;
    const char *const *protocol;
    bool has_https = false;

    if (g_curl_ready) {
        return 0;
    }
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        return -1;
    }
    info = curl_version_info(CURLVERSION_NOW);
    if (info != NULL && info->protocols != NULL) {
        for (protocol = info->protocols; *protocol != NULL; ++protocol) {
            if (strcmp(*protocol, "https") == 0) {
                has_https = true;
            }
        }
    }
    if (!has_https) {
        curl_global_cleanup();
        return -1;
    }
    g_curl_ready = true;
    return 0;
}

void http_client_global_cleanup(void)
{
    if (g_handle != NULL) {
        curl_easy_cleanup(g_handle);
        g_handle = NULL;
    }
    if (g_curl_ready) {
        curl_global_cleanup();
        g_curl_ready = false;
    }
}

/* ------------------------------------------------------------- transfer I/O */

/* Aborts the transfer (by returning a short count) as soon as the cap is exceeded: the check
 * is made before growing, so a hostile server cannot make us allocate beyond it. */
static size_t http_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    http_body_t *body = (http_body_t *)userdata;
    size_t chunk;
    size_t needed;

    if (size != 0U && nmemb > SIZE_MAX / size) {
        return 0U;
    }
    chunk = size * nmemb;
    if (chunk > SPOTIC_MAX_HTTP_BODY_BYTES || body->len > SPOTIC_MAX_HTTP_BODY_BYTES - chunk) {
        body->too_large = true;
        return 0U;
    }
    needed = body->len + chunk + 1U; /* one spare byte for the terminator */
    if (needed > body->cap) {
        size_t new_cap = (body->cap == 0U) ? 4096U : body->cap;
        char *grown;

        while (new_cap < needed) {
            new_cap *= 2U;
        }
        grown = (char *)realloc(body->data, new_cap);
        if (grown == NULL) {
            body->out_of_memory = true;
            return 0U;
        }
        body->data = grown;
        body->cap = new_cap;
    }
    if (chunk > 0U) {
        memcpy(body->data + body->len, ptr, chunk);
        body->len += chunk;
    }
    body->data[body->len] = '\0';
    return chunk;
}

static size_t http_header_cb(char *buffer, size_t size, size_t nitems, void *userdata)
{
    http_header_state_t *state = (http_header_state_t *)userdata;
    uint32_t seconds = 0U;

    if (size != 0U && nitems > SIZE_MAX / size) {
        return 0U;
    }
    if (http_parse_retry_after_header(buffer, size * nitems, &seconds)) {
        state->retry_after_s = seconds;
    }
    return size * nitems;
}

static bool http_bearer_ok(const char *token)
{
    size_t len;
    size_t i;

    if (token == NULL) {
        return false;
    }
    len = strlen(token);
    if (len == 0U || len > SPOTIC_MAX_BEARER_LEN) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        const unsigned char c = (unsigned char)token[i];

        if (c < 0x21U || c > 0x7EU) { /* no spaces/control bytes: header injection */
            return false;
        }
    }
    return true;
}

static bool http_content_type_ok(const char *value)
{
    size_t len;
    size_t i;

    if (value == NULL) {
        return false;
    }
    len = strlen(value);
    if (len == 0U || len > HTTP_MAX_CONTENT_TYPE_LEN) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        const unsigned char c = (unsigned char)value[i];

        if (c < 0x20U || c > 0x7EU) {
            return false;
        }
    }
    return true;
}

/** Overwrites the header copies libcurl made of the Authorization line, then frees the list. */
static void http_headers_wipe_and_free(struct curl_slist *headers)
{
    struct curl_slist *node;

    for (node = headers; node != NULL; node = node->next) {
        if (node->data != NULL && strncmp(node->data, "Authorization:", 14U) == 0) {
            platform_secure_zero(node->data, strlen(node->data));
        }
    }
    curl_slist_free_all(headers);
}

/* Every libcurl option is checked: a silently ignored security option would be worse than a failure. */
#define HTTP_SETOPT(option, value)                                          \
    do {                                                                    \
        if (curl_easy_setopt(handle, (option), (value)) != CURLE_OK) {      \
            http_set_error(err_buf, err_cap, "cannot configure the HTTP transfer"); \
            goto cleanup;                                                   \
        }                                                                   \
    } while (0)

void http_client_set_abort_check(http_abort_fn fn, void *ctx)
{
    g_abort_fn = fn;
    g_abort_ctx = (fn != NULL) ? ctx : NULL;
}

/* Returning non-zero makes libcurl stop the transfer with CURLE_ABORTED_BY_CALLBACK. */
static int http_progress_cb(void *clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal,
                            curl_off_t ulnow)
{
    (void)clientp;
    (void)dltotal;
    (void)dlnow;
    (void)ultotal;
    (void)ulnow;
    return (g_abort_fn != NULL && g_abort_fn(g_abort_ctx)) ? 1 : 0;
}

int http_client_perform(const http_request_t *req, http_response_t *out_resp, char *err_buf,
                        size_t err_cap)
{
    CURL *handle = NULL;
    struct curl_slist *headers = NULL;
    struct curl_slist *appended = NULL;
    http_body_t body;
    http_header_state_t header_state;
    char curl_error[CURL_ERROR_SIZE];
    char auth_line[SPOTIC_MAX_BEARER_LEN + 32U];
    long status = 0L;
    CURLcode result;
    int rc = -1;

    memset(&body, 0, sizeof(body));
    memset(&header_state, 0, sizeof(header_state));
    memset(curl_error, 0, sizeof(curl_error));
    auth_line[0] = '\0';
    if (err_buf != NULL && err_cap > 0U) {
        err_buf[0] = '\0';
    }
    if (out_resp == NULL) {
        return -1;
    }
    memset(out_resp, 0, sizeof(*out_resp));

    if (req == NULL || !g_curl_ready) {
        http_set_error(err_buf, err_cap, "HTTP client not initialized");
        return -1;
    }
    if (http_validate_url(req->url, req->allow_loopback_http) != 0) {
        http_set_error(err_buf, err_cap, "refusing to contact a URL outside the allowed origins");
        return -1;
    }
    if (req->timeout_ms == 0U || req->timeout_ms > HTTP_MAX_TIMEOUT_MS ||
        (req->method != HTTP_METHOD_GET && req->method != HTTP_METHOD_POST) ||
        (req->bearer_token != NULL && !http_bearer_ok(req->bearer_token))) {
        http_set_error(err_buf, err_cap, "invalid HTTP request");
        return -1;
    }
    if (req->method == HTTP_METHOD_POST &&
        (!http_content_type_ok(req->content_type) || req->body == NULL ||
         req->body_len > HTTP_MAX_POST_BYTES)) {
        http_set_error(err_buf, err_cap, "invalid HTTP request");
        return -1;
    }

    if (g_handle == NULL) {
        g_handle = curl_easy_init();
    }
    handle = g_handle;
    if (handle == NULL) {
        http_set_error(err_buf, err_cap, "cannot create the HTTP transfer");
        return -1;
    }
    curl_easy_reset(handle);

    HTTP_SETOPT(CURLOPT_URL, req->url);
    HTTP_SETOPT(CURLOPT_NOSIGNAL, 1L);        /* no SIGALRM-based resolver timeouts in a CLI */
    HTTP_SETOPT(CURLOPT_FOLLOWLOCATION, 0L);  /* never forward Authorization to another host */
    HTTP_SETOPT(CURLOPT_SSL_VERIFYPEER, 1L);
    HTTP_SETOPT(CURLOPT_SSL_VERIFYHOST, 2L);
    HTTP_SETOPT(CURLOPT_SSLVERSION, (long)CURL_SSLVERSION_TLSv1_2);
    HTTP_SETOPT(CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    HTTP_SETOPT(CURLOPT_CONNECTTIMEOUT_MS, (long)req->timeout_ms);
    HTTP_SETOPT(CURLOPT_TIMEOUT_MS, (long)req->timeout_ms);
    HTTP_SETOPT(CURLOPT_USERAGENT, "spotic/" SPOTIC_BUILD_VERSION);
    HTTP_SETOPT(CURLOPT_ERRORBUFFER, curl_error);
    HTTP_SETOPT(CURLOPT_WRITEFUNCTION, http_write_cb);
    HTTP_SETOPT(CURLOPT_WRITEDATA, &body);
    HTTP_SETOPT(CURLOPT_HEADERFUNCTION, http_header_cb);
    HTTP_SETOPT(CURLOPT_HEADERDATA, &header_state);
#if LIBCURL_VERSION_NUM >= 0x075500 /* 7.85.0: CURLOPT_PROTOCOLS_STR */
    HTTP_SETOPT(CURLOPT_PROTOCOLS_STR, req->allow_loopback_http ? "http,https" : "https");
#else
    HTTP_SETOPT(CURLOPT_PROTOCOLS, req->allow_loopback_http ? (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS)
                                                            : (long)CURLPROTO_HTTPS);
#endif
    if (req->allow_loopback_http) {
        HTTP_SETOPT(CURLOPT_NOPROXY, "*"); /* test traffic to the loopback mock never goes through a proxy */
    }

    appended = curl_slist_append(headers, "Accept: application/json");
    if (appended == NULL) {
        http_set_error(err_buf, err_cap, "out of memory");
        goto cleanup;
    }
    headers = appended;
    if (req->method == HTTP_METHOD_POST) {
        char content_line[HTTP_MAX_CONTENT_TYPE_LEN + 16U];

        if (snprintf(content_line, sizeof(content_line), "Content-Type: %s", req->content_type) < 0 ||
            (appended = curl_slist_append(headers, content_line)) == NULL) {
            http_set_error(err_buf, err_cap, "out of memory");
            goto cleanup;
        }
        headers = appended;
        HTTP_SETOPT(CURLOPT_POST, 1L);
        HTTP_SETOPT(CURLOPT_POSTFIELDS, req->body);
        HTTP_SETOPT(CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)req->body_len);
    }
    if (req->bearer_token != NULL) {
        const int line_len = snprintf(auth_line, sizeof(auth_line), "Authorization: Bearer %s", req->bearer_token);

        if (line_len < 0 || (size_t)line_len >= sizeof(auth_line) ||
            (appended = curl_slist_append(headers, auth_line)) == NULL) {
            http_set_error(err_buf, err_cap, "out of memory");
            goto cleanup;
        }
        headers = appended;
        platform_secure_zero(auth_line, sizeof(auth_line));
    }
    HTTP_SETOPT(CURLOPT_HTTPHEADER, headers);
    if (g_abort_fn != NULL) {
        HTTP_SETOPT(CURLOPT_NOPROGRESS, 0L);
        HTTP_SETOPT(CURLOPT_XFERINFOFUNCTION, http_progress_cb);
        HTTP_SETOPT(CURLOPT_XFERINFODATA, NULL);
    }

    result = curl_easy_perform(handle);
    if (body.too_large) {
        http_set_error(err_buf, err_cap, "the response is larger than the allowed maximum");
        goto cleanup;
    }
    if (result != CURLE_OK) {
        if (body.out_of_memory) {
            http_set_error(err_buf, err_cap, "out of memory");
        } else if (result == CURLE_ABORTED_BY_CALLBACK) {
            http_set_error(err_buf, err_cap, "the request was cancelled");
        } else if (err_buf != NULL && err_cap > 0U) {
            (void)snprintf(err_buf, err_cap, "%s",
                           (curl_error[0] != '\0') ? curl_error : curl_easy_strerror(result));
        }
        goto cleanup;
    }
    if (curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status) != CURLE_OK) {
        http_set_error(err_buf, err_cap, "cannot read the HTTP status");
        goto cleanup;
    }

    if (body.data == NULL) { /* empty body: still hand out a valid empty string */
        body.data = (char *)calloc(1U, 1U);
        if (body.data == NULL) {
            http_set_error(err_buf, err_cap, "out of memory");
            goto cleanup;
        }
    }
    out_resp->status_code = status;
    out_resp->body = body.data;
    out_resp->body_len = body.len;
    out_resp->retry_after_s = header_state.retry_after_s;
    body.data = NULL;
    rc = 0;

cleanup:
    if (handle != NULL) {
        /* Drop every pointer into this stack frame; the connection cache survives a reset. */
        curl_easy_reset(handle);
    }
    platform_secure_zero(auth_line, sizeof(auth_line));
    http_headers_wipe_and_free(headers);
    free(body.data);
    return rc;
}
