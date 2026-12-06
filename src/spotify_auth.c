/** @file spotify_auth.c
 *  @brief OAuth 2.0 PKCE login, token refresh and credential storage for the Spotify Web API.
 */

#include "spotify_auth.h"

#include "crypto_util.h"
#include "http_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPOTIFY_CREDENTIALS_FILE "web_auth.json"
#define SPOTIFY_CREDENTIALS_VERSION 1
#define SPOTIFY_MAX_EXPIRES_IN_S 31536000.0 /* one year: anything longer is not a real token */
#define SPOTIFY_CALLBACK_HEAD_CAP 4096U
#define SPOTIFY_CALLBACK_CLIENT_IO_MS 2000U
#define SPOTIFY_FORM_BODY_CAP 4096U

static const char k_page_ok[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>spotic</title></head>"
    "<body><p>spotic authorization complete. You may close this browser tab.</p></body></html>";
static const char k_page_denied[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>spotic</title></head>"
    "<body><p>Authorization was not granted. You may close this browser tab and "
    "check the spotic terminal.</p></body></html>";
static const char k_page_bad[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>spotic</title></head>"
    "<body><p>Invalid authorization callback. Return to the spotic terminal.</p></body></html>";

/* ------------------------------------------------------------------ config */

/** Accepts `value` as an origin override: scheme://host[:port] with an optional single trailing '/'. */
static spotify_status_t spotify_override_origin(const char *variable, const char *value, char *out,
                                                size_t out_cap, bool *loopback, char *err,
                                                size_t err_cap)
{
    char probe[SPOTIFY_URL_CAP + 2U];
    size_t len = strlen(value);
    const char *authority;
    char message[160];

    if (len > 0U && value[len - 1U] == '/') {
        --len;
    }
    if (len == 0U || len >= out_cap || len >= SPOTIFY_URL_CAP) {
        goto invalid;
    }
    memcpy(out, value, len);
    out[len] = '\0';
    (void)snprintf(probe, sizeof(probe), "%s/", out);
    authority = strstr(out, "://");
    if (http_validate_url(probe, true) != 0 || authority == NULL ||
        strchr(authority + 3, '/') != NULL || strchr(authority + 3, '?') != NULL) {
        goto invalid;
    }
    if (strncmp(out, "http://", 7U) == 0) {
        *loopback = true;
    }
    return SPOTIFY_OK;

invalid:
    out[0] = '\0';
    (void)snprintf(message, sizeof(message),
                   "%s must be https://api.spotify.com, https://accounts.spotify.com or an "
                   "http://127.0.0.1:<port> / http://localhost:<port> origin",
                   variable);
    spotify_set_error(err, err_cap, message);
    return SPOTIFY_ERR_USAGE;
}

spotify_status_t spotify_config_init(spotify_config_t *cfg, const char *data_dir,
                                     uint32_t timeout_ms, char *err, size_t err_cap)
{
    const char *accounts_env = getenv("SPOTIC_ACCOUNTS_URL");
    const char *api_env = getenv("SPOTIC_WEB_API_URL");
    spotify_status_t status;

    if (cfg == NULL || data_dir == NULL || data_dir[0] == '\0' || strlen(data_dir) >= sizeof(cfg->data_dir)) {
        spotify_set_error(err, err_cap, "invalid data directory");
        return SPOTIFY_ERR_USAGE;
    }
    memset(cfg, 0, sizeof(*cfg));
    memcpy(cfg->data_dir, data_dir, strlen(data_dir) + 1U);
    cfg->timeout_ms = timeout_ms;
    (void)snprintf(cfg->accounts_url, sizeof(cfg->accounts_url), "%s", "https://accounts.spotify.com");
    (void)snprintf(cfg->api_url, sizeof(cfg->api_url), "%s", "https://api.spotify.com");

    if (accounts_env != NULL && accounts_env[0] != '\0') {
        status = spotify_override_origin("SPOTIC_ACCOUNTS_URL", accounts_env, cfg->accounts_url,
                                         sizeof(cfg->accounts_url), &cfg->allow_loopback_http, err, err_cap);
        if (status != SPOTIFY_OK) {
            return status;
        }
    }
    if (api_env != NULL && api_env[0] != '\0') {
        status = spotify_override_origin("SPOTIC_WEB_API_URL", api_env, cfg->api_url, sizeof(cfg->api_url),
                                         &cfg->allow_loopback_http, err, err_cap);
        if (status != SPOTIFY_OK) {
            return status;
        }
    }
    return SPOTIFY_OK;
}

/* ------------------------------------------------------------- client id */

bool spotify_client_id_valid(const char *client_id)
{
    size_t len;
    size_t i;

    if (client_id == NULL) {
        return false;
    }
    len = strlen(client_id);
    if (len == 0U || len >= SPOTIFY_CLIENT_ID_CAP) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        const unsigned char c = (unsigned char)client_id[i];

        if (c < 0x21U || c > 0x7EU) {
            return false;
        }
    }
    return true;
}

void spotify_mask_client_id(const char *client_id, char *out, size_t cap)
{
    size_t len;

    if (out == NULL || cap == 0U) {
        return;
    }
    out[0] = '\0';
    if (client_id == NULL) {
        return;
    }
    len = strlen(client_id);
    if (len <= 6U) {
        spotify_sanitize_copy(out, cap, client_id);
        return;
    }
    if (cap < 10U) {
        return;
    }
    memcpy(out, client_id, 6U);
    memcpy(out + 6U, "...", 4U);
}

/* ------------------------------------------------------------ credentials */

void spotify_credentials_wipe(spotify_credentials_t *creds)
{
    if (creds != NULL) {
        platform_secure_zero(creds, sizeof(*creds));
    }
}

bool spotify_credentials_token_valid(const spotify_credentials_t *creds, int64_t now_s)
{
    return creds != NULL && creds->access_token[0] != '\0' &&
           now_s + SPOTIFY_TOKEN_EXPIRY_MARGIN_S < creds->expires_at;
}

/** An opaque token goes into an HTTP header and a form body: demand printable ASCII, no spaces. */
static bool spotify_token_text_valid(const char *text, size_t cap)
{
    size_t len;
    size_t i;

    if (text == NULL) {
        return false;
    }
    len = strlen(text);
    if (len == 0U || len >= cap) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        const unsigned char c = (unsigned char)text[i];

        if (c < 0x21U || c > 0x7EU) {
            return false;
        }
    }
    return true;
}

/** Copies the string member `key` of `object` when it is a valid opaque token. */
static bool spotify_json_copy_token(const cJSON *object, const char *key, char *out, size_t cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);

    if (!cJSON_IsString(item) || !spotify_token_text_valid(item->valuestring, cap)) {
        return false;
    }
    memcpy(out, item->valuestring, strlen(item->valuestring) + 1U);
    return true;
}

/** cJSON frees without wiping: clear the token strings first. */
static void spotify_json_wipe_tokens(cJSON *root)
{
    static const char *const keys[] = {"access_token", "refresh_token"};
    size_t i;

    for (i = 0U; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        cJSON *item = cJSON_GetObjectItemCaseSensitive(root, keys[i]);

        if (cJSON_IsString(item) && item->valuestring != NULL) {
            platform_secure_zero(item->valuestring, strlen(item->valuestring));
        }
    }
}

char *spotify_credentials_to_json(const spotify_credentials_t *creds, size_t *out_len)
{
    cJSON *root;
    char *text = NULL;

    if (creds == NULL) {
        return NULL;
    }
    root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }
    if (cJSON_AddNumberToObject(root, "version", SPOTIFY_CREDENTIALS_VERSION) != NULL &&
        cJSON_AddStringToObject(root, "client_id", creds->client_id) != NULL &&
        cJSON_AddStringToObject(root, "access_token", creds->access_token) != NULL &&
        cJSON_AddStringToObject(root, "refresh_token", creds->refresh_token) != NULL &&
        cJSON_AddNumberToObject(root, "expires_at", (double)creds->expires_at) != NULL &&
        cJSON_AddStringToObject(root, "scope", creds->scope) != NULL) {
        text = cJSON_PrintUnformatted(root);
    }
    spotify_json_wipe_tokens(root);
    cJSON_Delete(root);
    if (text != NULL && out_len != NULL) {
        *out_len = strlen(text);
    }
    return text;
}

spotify_status_t spotify_credentials_from_json(const char *json, size_t len, spotify_credentials_t *creds)
{
    spotify_credentials_t parsed;
    cJSON *root;
    const cJSON *version;
    const cJSON *expires;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    if (creds == NULL) {
        return SPOTIFY_ERR_PROTOCOL;
    }
    memset(&parsed, 0, sizeof(parsed));
    root = spotify_json_parse(json, len);
    if (root == NULL) {
        return SPOTIFY_ERR_PROTOCOL;
    }
    version = cJSON_GetObjectItemCaseSensitive(root, "version");
    expires = cJSON_GetObjectItemCaseSensitive(root, "expires_at");
    if (cJSON_IsObject(root) && cJSON_IsNumber(version) && version->valuedouble == SPOTIFY_CREDENTIALS_VERSION &&
        cJSON_IsNumber(expires) && expires->valuedouble >= 0.0 && expires->valuedouble < 9.0e15 &&
        spotify_json_copy_token(root, "access_token", parsed.access_token, sizeof(parsed.access_token)) &&
        spotify_json_copy_token(root, "refresh_token", parsed.refresh_token, sizeof(parsed.refresh_token)) &&
        spotify_json_copy_token(root, "client_id", parsed.client_id, sizeof(parsed.client_id)) &&
        spotify_client_id_valid(parsed.client_id)) {
        parsed.expires_at = (int64_t)expires->valuedouble;
        (void)spotify_json_copy_string(root, "scope", parsed.scope, sizeof(parsed.scope));
        *creds = parsed;
        status = SPOTIFY_OK;
    }
    spotify_json_wipe_tokens(root);
    cJSON_Delete(root);
    spotify_credentials_wipe(&parsed);
    return status;
}

static int spotify_credentials_path(const spotify_config_t *cfg, char *out, size_t cap)
{
    return platform_path_join(out, cap, cfg->data_dir, SPOTIFY_CREDENTIALS_FILE);
}

spotify_status_t spotify_credentials_load(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                          char *err, size_t err_cap)
{
    char path[SPOTIC_PATH_CAP];
    char *buffer;
    size_t len = 0U;
    int read_rc;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    if (cfg == NULL || creds == NULL || spotify_credentials_path(cfg, path, sizeof(path)) != 0) {
        spotify_set_error(err, err_cap, "invalid data directory");
        return SPOTIFY_ERR_USAGE;
    }
    buffer = (char *)malloc(SPOTIFY_AUTH_FILE_MAX_BYTES + 1U);
    if (buffer == NULL) {
        spotify_set_error(err, err_cap, "out of memory");
        return SPOTIFY_ERR_PROTOCOL;
    }
    read_rc = platform_read_file(path, buffer, SPOTIFY_AUTH_FILE_MAX_BYTES, &len);
    if (read_rc == 1) {
        spotify_set_error(err, err_cap, "not logged in to the Spotify Web API. Run: spotic auth-login");
    } else if (read_rc != 0 || spotify_credentials_from_json(buffer, len, creds) != SPOTIFY_OK) {
        spotify_set_error(err, err_cap,
                          "the stored Web API credentials are unreadable. Run: spotic auth-login");
    } else {
        status = SPOTIFY_OK;
    }
    platform_secure_zero(buffer, SPOTIFY_AUTH_FILE_MAX_BYTES + 1U);
    free(buffer);
    return status;
}

spotify_status_t spotify_credentials_save(const spotify_config_t *cfg, const spotify_credentials_t *creds,
                                          char *err, size_t err_cap)
{
    char path[SPOTIC_PATH_CAP];
    size_t len = 0U;
    char *text;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    if (cfg == NULL || creds == NULL || spotify_credentials_path(cfg, path, sizeof(path)) != 0) {
        spotify_set_error(err, err_cap, "invalid data directory");
        return SPOTIFY_ERR_USAGE;
    }
    text = spotify_credentials_to_json(creds, &len);
    if (text == NULL) {
        spotify_set_error(err, err_cap, "cannot serialize the Web API credentials");
        return SPOTIFY_ERR_PROTOCOL;
    }
    if (platform_ensure_dir(cfg->data_dir) == 0 && platform_write_file_atomic(path, text, len, true) == 0) {
        status = SPOTIFY_OK;
    } else {
        spotify_set_error(err, err_cap, "cannot write the Web API credentials file");
    }
    platform_secure_zero(text, len);
    free(text);
    return status;
}

bool spotify_credentials_exist(const spotify_config_t *cfg)
{
    char path[SPOTIC_PATH_CAP];

    return cfg != NULL && spotify_credentials_path(cfg, path, sizeof(path)) == 0 && platform_file_exists(path);
}

spotify_status_t spotify_credentials_delete(const spotify_config_t *cfg, char *err, size_t err_cap)
{
    char path[SPOTIC_PATH_CAP];
    char tmp_path[SPOTIC_PATH_CAP + 8U];

    if (cfg == NULL || spotify_credentials_path(cfg, path, sizeof(path)) != 0) {
        spotify_set_error(err, err_cap, "invalid data directory");
        return SPOTIFY_ERR_USAGE;
    }
    (void)snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (platform_remove_file(path) != 0) {
        spotify_set_error(err, err_cap, "cannot delete the Web API credentials file");
        return SPOTIFY_ERR_PROTOCOL;
    }
    (void)platform_remove_file(tmp_path);
    return SPOTIFY_OK;
}

/* ------------------------------------------------------------ token JSON */

spotify_status_t spotify_parse_token_response(const char *json, size_t len, int64_t now_s,
                                              bool require_refresh_token, spotify_credentials_t *creds,
                                              char *err, size_t err_cap)
{
    spotify_credentials_t updated;
    cJSON *root;
    const cJSON *expires;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;
    bool has_refresh;

    if (creds == NULL) {
        return SPOTIFY_ERR_PROTOCOL;
    }
    updated = *creds;
    root = spotify_json_parse(json, len);
    if (root == NULL || !cJSON_IsObject(root)) {
        spotify_set_error(err, err_cap, "Spotify returned an unreadable token response");
        goto cleanup;
    }
    if (!spotify_json_copy_token(root, "access_token", updated.access_token, sizeof(updated.access_token))) {
        spotify_set_error(err, err_cap, "the token response has no valid access_token");
        goto cleanup;
    }
    expires = cJSON_GetObjectItemCaseSensitive(root, "expires_in");
    if (!cJSON_IsNumber(expires) || !(expires->valuedouble >= 1.0) ||
        expires->valuedouble > SPOTIFY_MAX_EXPIRES_IN_S) {
        spotify_set_error(err, err_cap, "the token response has no valid expires_in");
        goto cleanup;
    }
    updated.expires_at = now_s + (int64_t)expires->valuedouble;

    /* A refresh response may omit refresh_token when it was not rotated: keep the old one. */
    {
        const cJSON *refresh_item = cJSON_GetObjectItemCaseSensitive(root, "refresh_token");

        /* Absent, null and "" all mean "not rotated"; any other non-string is a malformed answer. */
        has_refresh = refresh_item != NULL && !cJSON_IsNull(refresh_item) &&
                      !(cJSON_IsString(refresh_item) && refresh_item->valuestring != NULL &&
                        refresh_item->valuestring[0] == '\0');
    }
    if (has_refresh) {
        if (!spotify_json_copy_token(root, "refresh_token", updated.refresh_token,
                                     sizeof(updated.refresh_token))) {
            spotify_set_error(err, err_cap, "the token response has an invalid refresh_token");
            goto cleanup;
        }
    } else if (require_refresh_token || updated.refresh_token[0] == '\0') {
        spotify_set_error(err, err_cap, "the token response has no refresh_token");
        goto cleanup;
    }
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(root, "scope"))) {
        (void)spotify_json_copy_string(root, "scope", updated.scope, sizeof(updated.scope));
    }
    *creds = updated;
    status = SPOTIFY_OK;

cleanup:
    if (root != NULL) {
        spotify_json_wipe_tokens(root);
        cJSON_Delete(root);
    }
    spotify_credentials_wipe(&updated);
    return status;
}

bool spotify_parse_oauth_error(const char *json, size_t len, char *error, size_t error_cap,
                               char *description, size_t description_cap)
{
    cJSON *root = spotify_json_parse(json, len);
    bool found = false;

    if (error != NULL && error_cap > 0U) {
        error[0] = '\0';
    }
    if (description != NULL && description_cap > 0U) {
        description[0] = '\0';
    }
    if (root == NULL) {
        return false;
    }
    if (cJSON_IsObject(root) && cJSON_IsString(cJSON_GetObjectItemCaseSensitive(root, "error"))) {
        found = true;
        (void)spotify_json_copy_string(root, "error", error, error_cap);
        (void)spotify_json_copy_string(root, "error_description", description, description_cap);
    }
    cJSON_Delete(root);
    return found;
}

/* -------------------------------------------------------- callback parsing */

static bool spotify_callback_field(const char *name, size_t name_len, const char *key)
{
    return strlen(key) == name_len && memcmp(name, key, name_len) == 0;
}

/** Decodes the query string into `out`; false on a malformed escape or an over-long value. */
static bool spotify_parse_callback_query(const char *query, size_t len, spotify_callback_t *out)
{
    bool seen_code = false;
    bool seen_state = false;
    bool seen_error = false;
    bool seen_description = false;
    size_t pos = 0U;

    while (pos < len) {
        const char *pair = query + pos;
        size_t pair_len = len - pos;
        const char *amp = memchr(pair, '&', pair_len);
        const char *eq;
        char key[32];
        char value[SPOTIFY_CALLBACK_CODE_CAP];
        size_t key_len;
        size_t value_len;
        int decoded_key;
        int decoded_value;

        if (amp != NULL) {
            pair_len = (size_t)(amp - pair);
        }
        pos += pair_len + 1U;
        if (pair_len == 0U) {
            continue;
        }
        eq = memchr(pair, '=', pair_len);
        key_len = (eq != NULL) ? (size_t)(eq - pair) : pair_len;
        value_len = (eq != NULL) ? pair_len - key_len - 1U : 0U;

        decoded_key = crypto_url_decode(pair, key_len, key, sizeof(key));
        if (decoded_key < 0) {
            if (key_len >= sizeof(key)) {
                continue; /* a long unknown parameter name is simply not one of ours */
            }
            return false;
        }
        decoded_value = (value_len == 0U) ? (value[0] = '\0', 0)
                                          : crypto_url_decode(eq + 1, value_len, value, sizeof(value));
        if (decoded_value < 0) {
            return false;
        }

        if (spotify_callback_field(key, (size_t)decoded_key, "code") && !seen_code) {
            seen_code = true;
            memcpy(out->code, value, (size_t)decoded_value + 1U);
        } else if (spotify_callback_field(key, (size_t)decoded_key, "state") && !seen_state) {
            seen_state = true;
            if ((size_t)decoded_value >= sizeof(out->state)) {
                return false;
            }
            memcpy(out->state, value, (size_t)decoded_value + 1U);
        } else if (spotify_callback_field(key, (size_t)decoded_key, "error") && !seen_error) {
            seen_error = true;
            spotify_sanitize_copy(out->error, sizeof(out->error), value);
        } else if (spotify_callback_field(key, (size_t)decoded_key, "error_description") && !seen_description) {
            seen_description = true;
            spotify_sanitize_copy(out->error_description, sizeof(out->error_description), value);
        }
    }
    return true;
}

spotify_callback_kind_t spotify_parse_callback_request(const char *request, size_t len,
                                                       spotify_callback_t *out)
{
    static const char path[] = "/callback";
    const size_t path_len = sizeof(path) - 1U;
    const char *line_end;
    const char *target;
    const char *space;
    const char *version;
    size_t line_len;
    size_t target_len;
    size_t i;

    if (out == NULL) {
        return SPOTIFY_CALLBACK_MALFORMED;
    }
    memset(out, 0, sizeof(*out));
    if (request == NULL || len == 0U || memchr(request, '\0', len) != NULL) {
        return SPOTIFY_CALLBACK_MALFORMED;
    }
    line_end = memchr(request, '\n', len);
    if (line_end == NULL) {
        return SPOTIFY_CALLBACK_MALFORMED; /* the request line is not complete */
    }
    line_len = (size_t)(line_end - request);
    if (line_len > 0U && request[line_len - 1U] == '\r') {
        --line_len;
    }
    if (line_len < 14U || memcmp(request, "GET ", 4U) != 0) { /* "GET / HTTP/1.1" is the shortest */
        return SPOTIFY_CALLBACK_MALFORMED;
    }
    target = request + 4;
    space = memchr(target, ' ', line_len - 4U);
    if (space == NULL) {
        return SPOTIFY_CALLBACK_MALFORMED;
    }
    version = space + 1;
    if ((size_t)(request + line_len - version) != 8U ||
        (memcmp(version, "HTTP/1.1", 8U) != 0 && memcmp(version, "HTTP/1.0", 8U) != 0)) {
        return SPOTIFY_CALLBACK_MALFORMED;
    }
    target_len = (size_t)(space - target);
    if (target_len == 0U || target[0] != '/') {
        return SPOTIFY_CALLBACK_MALFORMED;
    }
    for (i = 0U; i < target_len; ++i) {
        const unsigned char c = (unsigned char)target[i];

        if (c < 0x21U || c == 0x7FU) {
            return SPOTIFY_CALLBACK_MALFORMED;
        }
    }
    if (target_len < path_len || memcmp(target, path, path_len) != 0 ||
        (target_len > path_len && target[path_len] != '?')) {
        return SPOTIFY_CALLBACK_OTHER_PATH;
    }
    if (target_len > path_len + 1U &&
        !spotify_parse_callback_query(target + path_len + 1U, target_len - path_len - 1U, out)) {
        memset(out, 0, sizeof(*out));
        return SPOTIFY_CALLBACK_MALFORMED;
    }
    return SPOTIFY_CALLBACK_RESULT;
}

/* -------------------------------------------------------------- token calls */

/** Builds "<accounts>/api/token" and POSTs `body` (an x-www-form-urlencoded string). */
static spotify_status_t spotify_token_post(const spotify_config_t *cfg, const char *body, size_t body_len,
                                           http_response_t *resp, char *err, size_t err_cap)
{
    http_request_t req;
    char url[SPOTIFY_URL_CAP + 16U];
    char http_err[160];
    char message[SPOTIFY_ERR_CAP];

    (void)snprintf(url, sizeof(url), "%s/api/token", cfg->accounts_url);
    memset(&req, 0, sizeof(req));
    req.method = HTTP_METHOD_POST;
    req.url = url;
    req.allow_loopback_http = cfg->allow_loopback_http;
    req.content_type = "application/x-www-form-urlencoded";
    req.body = body;
    req.body_len = body_len;
    req.timeout_ms = cfg->timeout_ms;
    if (http_client_perform(&req, resp, http_err, sizeof(http_err)) != 0) {
        (void)snprintf(message, sizeof(message), "cannot reach the Spotify accounts service: %s", http_err);
        spotify_set_error(err, err_cap, message);
        return SPOTIFY_ERR_NETWORK;
    }
    return SPOTIFY_OK;
}

/** Turns a non-200 answer of the token endpoint into a status and a message. */
static spotify_status_t spotify_token_http_error(const http_response_t *resp, char *err, size_t err_cap)
{
    char code[SPOTIFY_CALLBACK_FIELD_CAP];
    char description[SPOTIFY_CALLBACK_DESC_CAP];
    char message[SPOTIFY_ERR_CAP];

    if (resp->status_code >= 500) {
        (void)snprintf(message, sizeof(message), "the Spotify accounts service is unavailable (HTTP %ld)",
                       resp->status_code);
        spotify_set_error(err, err_cap, message);
        return SPOTIFY_ERR_NETWORK;
    }
    if (resp->status_code == 429) {
        char wait[32];

        spotify_format_wait(wait, sizeof(wait), resp->retry_after_s);
        if (resp->retry_after_s >= 60U) {
            (void)snprintf(message, sizeof(message), "Spotify rate limit exceeded (HTTP 429). Retry after %us (about %s).",
                           (unsigned)resp->retry_after_s, wait);
        } else {
            (void)snprintf(message, sizeof(message), "Spotify rate limit exceeded (HTTP 429). Retry after %us.",
                           (unsigned)resp->retry_after_s);
        }
    } else if (spotify_parse_oauth_error(resp->body, resp->body_len, code, sizeof(code), description,
                                         sizeof(description))) {
        (void)snprintf(message, sizeof(message), "Spotify rejected the request (HTTP %ld): %s%s%s",
                       resp->status_code, code, description[0] != '\0' ? " - " : "", description);
    } else {
        (void)snprintf(message, sizeof(message), "Spotify rejected the request (HTTP %ld)", resp->status_code);
    }
    spotify_set_error(err, err_cap, message);
    return SPOTIFY_ERR_PROTOCOL;
}

/** Sends the form body, wipes it and the response, and folds a 200 answer into `creds`. */
static spotify_status_t spotify_token_exchange(const spotify_config_t *cfg, char *body, size_t body_len,
                                               bool require_refresh_token, spotify_credentials_t *creds,
                                               char *err, size_t err_cap)
{
    http_response_t resp;
    spotify_status_t status;

    memset(&resp, 0, sizeof(resp));
    status = spotify_token_post(cfg, body, body_len, &resp, err, err_cap);
    platform_secure_zero(body, body_len);
    if (status != SPOTIFY_OK) {
        return status;
    }
    if (resp.status_code == 200) {
        status = spotify_parse_token_response(resp.body, resp.body_len, platform_unix_time_s(),
                                              require_refresh_token, creds, err, err_cap);
    } else {
        status = spotify_token_http_error(&resp, err, err_cap);
    }
    if (resp.body != NULL) {
        platform_secure_zero(resp.body, resp.body_len);
    }
    http_response_free(&resp);
    return status;
}

spotify_status_t spotify_auth_refresh(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                      char *err, size_t err_cap)
{
    char enc_token[SPOTIFY_TOKEN_CAP * 3U];
    char enc_client[SPOTIFY_CLIENT_ID_CAP * 3U];
    char body[SPOTIFY_FORM_BODY_CAP];
    char detail[SPOTIFY_ERR_CAP];
    spotify_credentials_t updated;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;
    int body_len;

    if (cfg == NULL || creds == NULL) {
        return SPOTIFY_ERR_USAGE;
    }
    updated = *creds;
    if (crypto_url_encode(updated.refresh_token, enc_token, sizeof(enc_token)) < 0 ||
        crypto_url_encode(updated.client_id, enc_client, sizeof(enc_client)) < 0) {
        spotify_set_error(err, err_cap, "the stored Web API credentials are unusable. Run: spotic auth-login");
        goto cleanup;
    }
    body_len = snprintf(body, sizeof(body), "grant_type=refresh_token&refresh_token=%s&client_id=%s",
                        enc_token, enc_client);
    if (body_len < 0 || (size_t)body_len >= sizeof(body)) {
        spotify_set_error(err, err_cap, "the stored Web API credentials are unusable. Run: spotic auth-login");
        goto cleanup;
    }
    detail[0] = '\0';
    status = spotify_token_exchange(cfg, body, (size_t)body_len, false, &updated, detail, sizeof(detail));
    if (status == SPOTIFY_ERR_PROTOCOL) {
        char message[SPOTIFY_ERR_CAP];

        (void)snprintf(message, sizeof(message), "the Web API session could not be renewed (%s). Run: spotic auth-login",
                       detail);
        spotify_set_error(err, err_cap, message);
        goto cleanup;
    }
    if (status != SPOTIFY_OK) {
        spotify_set_error(err, err_cap, detail);
        goto cleanup;
    }
    status = spotify_credentials_save(cfg, &updated, err, err_cap);
    if (status == SPOTIFY_OK) {
        *creds = updated;
    }

cleanup:
    platform_secure_zero(enc_token, sizeof(enc_token));
    platform_secure_zero(body, sizeof(body));
    spotify_credentials_wipe(&updated);
    return status;
}

spotify_status_t spotify_auth_ensure_valid_token(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                                 char *err, size_t err_cap)
{
    spotify_status_t status;

    if (cfg == NULL || creds == NULL) {
        return SPOTIFY_ERR_USAGE;
    }
    status = spotify_credentials_load(cfg, creds, err, err_cap);
    if (status != SPOTIFY_OK) {
        return status;
    }
    if (spotify_credentials_token_valid(creds, platform_unix_time_s())) {
        return SPOTIFY_OK;
    }
    status = spotify_auth_refresh(cfg, creds, err, err_cap);
    if (status != SPOTIFY_OK) {
        spotify_credentials_wipe(creds);
    }
    return status;
}

/* ------------------------------------------------------------------ login */

void spotify_login_end(spotify_login_t *login)
{
    if (login == NULL) {
        return;
    }
    platform_tcp_close(&login->listener);
    platform_secure_zero(login, sizeof(*login));
    login->listener = SPOTIC_INVALID_SOCKET;
}

spotify_status_t spotify_login_begin(const spotify_config_t *cfg, const char *client_id, uint16_t port,
                                     spotify_login_t *login, char *err, size_t err_cap)
{
    uint8_t verifier_bytes[48];
    uint8_t state_bytes[24];
    uint8_t digest[CRYPTO_SHA256_DIGEST_LEN];
    char challenge[CRYPTO_BASE64URL_CAP(CRYPTO_SHA256_DIGEST_LEN)];
    char enc_client[SPOTIFY_CLIENT_ID_CAP * 3U];
    char enc_redirect[192];
    char enc_scope[256];
    spotify_status_t status = SPOTIFY_ERR_USAGE;
    int url_len;

    if (cfg == NULL || login == NULL) {
        return SPOTIFY_ERR_USAGE;
    }
    memset(login, 0, sizeof(*login));
    login->listener = SPOTIC_INVALID_SOCKET;
    if (!spotify_client_id_valid(client_id)) {
        spotify_set_error(err, err_cap, "invalid client id (1 to 128 printable characters, no spaces)");
        return SPOTIFY_ERR_USAGE;
    }
    if (port == 0U) {
        spotify_set_error(err, err_cap, "invalid redirect port");
        return SPOTIFY_ERR_USAGE;
    }
    memcpy(login->client_id, client_id, strlen(client_id) + 1U);
    login->port = port;
    (void)snprintf(login->redirect_uri, sizeof(login->redirect_uri), "http://127.0.0.1:%u/callback", (unsigned)port);

    /* 48 random bytes -> 64 Base64URL characters, inside RFC 7636's 43..128 verifier range. */
    if (platform_random_bytes(verifier_bytes, sizeof(verifier_bytes)) != 0 ||
        platform_random_bytes(state_bytes, sizeof(state_bytes)) != 0 ||
        crypto_base64url_encode(verifier_bytes, sizeof(verifier_bytes), login->code_verifier,
                                sizeof(login->code_verifier)) < 0 ||
        crypto_base64url_encode(state_bytes, sizeof(state_bytes), login->state, sizeof(login->state)) < 0) {
        spotify_set_error(err, err_cap, "cannot gather secure random data");
        status = SPOTIFY_ERR_NETWORK;
        goto cleanup;
    }
    crypto_sha256((const uint8_t *)login->code_verifier, strlen(login->code_verifier), digest);
    if (crypto_base64url_encode(digest, sizeof(digest), challenge, sizeof(challenge)) < 0) {
        status = SPOTIFY_ERR_NETWORK;
        goto cleanup;
    }

    /* Bind first: when the port is taken the user must not be sent to the browser for nothing. */
    if (platform_tcp_listen_loopback(port, &login->listener) != 0) {
        char message[SPOTIFY_ERR_CAP];

        (void)snprintf(message, sizeof(message),
                       "cannot bind OAuth callback listener on 127.0.0.1:%u (port already in use?). "
                       "Retry with another port: spotic auth-login --redirect-port <PORT>",
                       (unsigned)port);
        spotify_set_error(err, err_cap, message);
        status = SPOTIFY_ERR_NETWORK;
        goto cleanup;
    }

    if (crypto_url_encode(login->client_id, enc_client, sizeof(enc_client)) < 0 ||
        crypto_url_encode(login->redirect_uri, enc_redirect, sizeof(enc_redirect)) < 0 ||
        crypto_url_encode(SPOTIFY_OAUTH_SCOPES, enc_scope, sizeof(enc_scope)) < 0) {
        status = SPOTIFY_ERR_USAGE;
        goto cleanup;
    }
    url_len = snprintf(login->authorize_url, sizeof(login->authorize_url),
                       "%s/authorize?client_id=%s&response_type=code&redirect_uri=%s"
                       "&code_challenge_method=S256&code_challenge=%s&state=%s&scope=%s",
                       cfg->accounts_url, enc_client, enc_redirect, challenge, login->state, enc_scope);
    if (url_len < 0 || (size_t)url_len >= sizeof(login->authorize_url)) {
        spotify_set_error(err, err_cap, "the authorization URL is too long");
        status = SPOTIFY_ERR_USAGE;
        goto cleanup;
    }
    status = SPOTIFY_OK;

cleanup:
    platform_secure_zero(verifier_bytes, sizeof(verifier_bytes));
    platform_secure_zero(state_bytes, sizeof(state_bytes));
    if (status != SPOTIFY_OK) {
        spotify_login_end(login);
    }
    return status;
}

static bool spotify_head_complete(const uint8_t *buf, size_t len)
{
    size_t i;

    for (i = 0U; i + 3U < len; ++i) {
        if (buf[i] == '\r' && buf[i + 1U] == '\n' && buf[i + 2U] == '\r' && buf[i + 3U] == '\n') {
            return true;
        }
    }
    return false;
}

/** Reads one request head (at most 4 KiB, at most CLIENT_IO_MS overall) from an accepted socket. */
static bool spotify_read_request_head(spotic_socket_t client, uint8_t *buf, size_t cap, size_t *out_len)
{
    const uint64_t deadline = platform_now_ms() + SPOTIFY_CALLBACK_CLIENT_IO_MS;
    size_t len = 0U;

    while (len < cap && platform_now_ms() < deadline) {
        const int got = platform_tcp_recv_some(client, buf + len, cap - len);

        if (got <= 0) {
            return false; /* closed, silent or failing: nothing to answer */
        }
        len += (size_t)got;
        if (spotify_head_complete(buf, len)) {
            *out_len = len;
            return true;
        }
    }
    return false;
}

static void spotify_send_page(spotic_socket_t client, int status, const char *reason, const char *html)
{
    char head[192];
    const size_t html_len = (html != NULL) ? strlen(html) : 0U;
    const int head_len = snprintf(head, sizeof(head),
                                  "HTTP/1.1 %d %s\r\nContent-Type: text/html; charset=utf-8\r\n"
                                  "Content-Length: %u\r\nConnection: close\r\n\r\n",
                                  status, reason, (unsigned)html_len);

    if (head_len > 0 && (size_t)head_len < sizeof(head)) {
        (void)platform_tcp_send_all(client, (const uint8_t *)head, (size_t)head_len);
        if (html_len > 0U) {
            (void)platform_tcp_send_all(client, (const uint8_t *)html, html_len);
        }
    }
}

/** Exchanges the authorization code for tokens and stores them. */
static spotify_status_t spotify_login_exchange(const spotify_config_t *cfg, const spotify_login_t *login,
                                               const char *code, char *err, size_t err_cap)
{
    char enc_code[SPOTIFY_CALLBACK_CODE_CAP * 3U];
    char enc_redirect[192];
    char enc_client[SPOTIFY_CLIENT_ID_CAP * 3U];
    char enc_verifier[SPOTIFY_VERIFIER_CAP * 3U];
    char body[SPOTIFY_FORM_BODY_CAP];
    spotify_credentials_t creds;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;
    int body_len;

    memset(&creds, 0, sizeof(creds));
    if (crypto_url_encode(code, enc_code, sizeof(enc_code)) < 0 ||
        crypto_url_encode(login->redirect_uri, enc_redirect, sizeof(enc_redirect)) < 0 ||
        crypto_url_encode(login->client_id, enc_client, sizeof(enc_client)) < 0 ||
        crypto_url_encode(login->code_verifier, enc_verifier, sizeof(enc_verifier)) < 0) {
        spotify_set_error(err, err_cap, "the authorization code is unusable");
        goto cleanup;
    }
    body_len = snprintf(body, sizeof(body),
                        "grant_type=authorization_code&code=%s&redirect_uri=%s&client_id=%s&code_verifier=%s",
                        enc_code, enc_redirect, enc_client, enc_verifier);
    if (body_len < 0 || (size_t)body_len >= sizeof(body)) {
        spotify_set_error(err, err_cap, "the authorization code is unusable");
        goto cleanup;
    }
    memcpy(creds.client_id, login->client_id, strlen(login->client_id) + 1U);
    status = spotify_token_exchange(cfg, body, (size_t)body_len, true, &creds, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_credentials_save(cfg, &creds, err, err_cap);
    }

cleanup:
    platform_secure_zero(enc_code, sizeof(enc_code));
    platform_secure_zero(enc_verifier, sizeof(enc_verifier));
    platform_secure_zero(body, sizeof(body));
    spotify_credentials_wipe(&creds);
    return status;
}

spotify_status_t spotify_login_wait(const spotify_config_t *cfg, spotify_login_t *login,
                                    uint32_t wait_timeout_ms, char *err, size_t err_cap)
{
    const uint64_t deadline = platform_now_ms() + (uint64_t)wait_timeout_ms;
    spotify_callback_t callback;
    uint8_t head[SPOTIFY_CALLBACK_HEAD_CAP + 1U];
    spotify_status_t status = SPOTIFY_ERR_NETWORK;

    if (cfg == NULL || login == NULL || login->listener == SPOTIC_INVALID_SOCKET) {
        spotify_set_error(err, err_cap, "no OAuth callback listener is open");
        return SPOTIFY_ERR_USAGE;
    }
    memset(&callback, 0, sizeof(callback));

    for (;;) {
        const uint64_t now = platform_now_ms();
        spotic_socket_t client = SPOTIC_INVALID_SOCKET;
        size_t head_len = 0U;
        spotify_callback_kind_t kind;
        int accepted;

        if (now >= deadline) {
            accepted = 1;
        } else {
            accepted = platform_tcp_accept(login->listener, (uint32_t)(deadline - now),
                                           SPOTIFY_CALLBACK_CLIENT_IO_MS, &client);
        }
        if (accepted == 1) {
            char message[96];

            (void)snprintf(message, sizeof(message), "timed out waiting for the browser callback (%us)",
                           (unsigned)(wait_timeout_ms / 1000U));
            spotify_set_error(err, err_cap, message);
            break;
        }
        if (accepted < 0) {
            spotify_set_error(err, err_cap, "the OAuth callback listener failed");
            break;
        }

        if (!spotify_read_request_head(client, head, SPOTIFY_CALLBACK_HEAD_CAP, &head_len)) {
            platform_tcp_close(&client); /* a silent browser pre-connection: keep waiting */
            continue;
        }
        kind = spotify_parse_callback_request((const char *)head, head_len, &callback);
        if (kind == SPOTIFY_CALLBACK_OTHER_PATH) {
            spotify_send_page(client, 404, "Not Found", NULL);
            platform_tcp_close(&client);
            continue;
        }
        if (kind == SPOTIFY_CALLBACK_MALFORMED) {
            spotify_send_page(client, 400, "Bad Request", k_page_bad);
            platform_tcp_close(&client);
            continue;
        }

        /* A callback that does not carry our state is not an answer to our request. */
        if (!crypto_ct_equal(callback.state, login->state)) {
            spotify_send_page(client, 400, "Bad Request", k_page_bad);
            platform_tcp_close(&client);
            spotify_set_error(err, err_cap, "the OAuth callback state does not match: login aborted");
            status = SPOTIFY_ERR_PROTOCOL;
            break;
        }
        if (callback.error[0] != '\0') {
            char message[SPOTIFY_ERR_CAP];

            spotify_send_page(client, 200, "OK", k_page_denied);
            platform_tcp_close(&client);
            (void)snprintf(message, sizeof(message), "Spotify authorization was not granted: %s%s%s",
                           callback.error, callback.error_description[0] != '\0' ? " - " : "",
                           callback.error_description);
            spotify_set_error(err, err_cap, message);
            status = SPOTIFY_ERR_PROTOCOL;
            break;
        }
        if (callback.code[0] == '\0') {
            spotify_send_page(client, 400, "Bad Request", k_page_bad);
            platform_tcp_close(&client);
            spotify_set_error(err, err_cap, "the OAuth callback carries no authorization code");
            status = SPOTIFY_ERR_PROTOCOL;
            break;
        }
        spotify_send_page(client, 200, "OK", k_page_ok);
        platform_tcp_close(&client);
        status = spotify_login_exchange(cfg, login, callback.code, err, err_cap);
        break;
    }

    platform_secure_zero(head, sizeof(head));
    platform_secure_zero(&callback, sizeof(callback));
    return status;
}
