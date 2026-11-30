#ifndef SPOTIC_SPOTIFY_AUTH_H
#define SPOTIC_SPOTIFY_AUTH_H

/**
 * @file spotify_auth.h
 * @brief OAuth 2.0 Authorization Code + PKCE (S256) for the Spotify Web API, and token storage.
 *
 * The login is split in begin / wait / end so the caller (CLI today, TUI tomorrow) decides how to
 * show the authorization URL. Nothing here prints. Every buffer holding a secret (tokens, the PKCE
 * verifier, request bodies) is wiped with platform_secure_zero() before it goes out of scope.
 *
 * Credentials live in `<data_dir>/web_auth.json`, written atomically with owner-only permissions;
 * they are independent from Soloist's own API key in `<data_dir>/credentials/`.
 */

#include "platform.h"
#include "spotify_common.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Scopes requested at login (space separated), exactly as the Web API plane needs them. */
#define SPOTIFY_OAUTH_SCOPES                                                                   \
    "user-library-read playlist-read-private playlist-read-collaborative user-follow-read " \
    "user-read-playback-position"

/** Default loopback port of the OAuth redirect URI. */
#define SPOTIFY_DEFAULT_OAUTH_PORT 8888U

/** Refresh the access token this many seconds before its expiry. */
#define SPOTIFY_TOKEN_EXPIRY_MARGIN_S 60

#define SPOTIFY_CLIENT_ID_CAP 129U
#define SPOTIFY_TOKEN_CAP 1536U
#define SPOTIFY_SCOPE_CAP 512U
#define SPOTIFY_URL_CAP 256U
#define SPOTIFY_VERIFIER_CAP 65U
#define SPOTIFY_STATE_CAP 33U
#define SPOTIFY_AUTHORIZE_URL_CAP 2048U
#define SPOTIFY_CALLBACK_CODE_CAP 512U
#define SPOTIFY_CALLBACK_FIELD_CAP 128U
#define SPOTIFY_CALLBACK_DESC_CAP 256U

/** Largest accepted `web_auth.json` (64 KiB). */
#define SPOTIFY_AUTH_FILE_MAX_BYTES (64U * 1024U)

/** Where requests go and how long they may take. Built once by spotify_config_init(). */
typedef struct {
    char data_dir[SPOTIC_PATH_CAP];     /**< Directory of web_auth.json. */
    char accounts_url[SPOTIFY_URL_CAP]; /**< Origin of the OAuth server, no trailing slash. */
    char api_url[SPOTIFY_URL_CAP];      /**< Origin of the Web API, no trailing slash. */
    bool allow_loopback_http;           /**< True when a test override points at http://127.0.0.1. */
    uint32_t timeout_ms;                /**< Timeout of every HTTP request. */
    /** Optional out-parameter owned by the caller (NULL by default): every spotify_api_get_* resets it and,
     *  when the request fails with an HTTP answer, stores the status and the Retry-After there. */
    spotify_error_info_t *error_info;
} spotify_config_t;

/** Stored Web API session. Wipe it with spotify_credentials_wipe() when done. */
typedef struct {
    char client_id[SPOTIFY_CLIENT_ID_CAP];
    char access_token[SPOTIFY_TOKEN_CAP];
    char refresh_token[SPOTIFY_TOKEN_CAP];
    int64_t expires_at; /**< Unix time at which the access token stops being valid. */
    char scope[SPOTIFY_SCOPE_CAP];
} spotify_credentials_t;

/** State of one interactive login; owns the loopback listener. Release with spotify_login_end(). */
typedef struct {
    spotic_socket_t listener;
    uint16_t port;
    char redirect_uri[64];
    char client_id[SPOTIFY_CLIENT_ID_CAP];
    char code_verifier[SPOTIFY_VERIFIER_CAP];
    char state[SPOTIFY_STATE_CAP];
    char authorize_url[SPOTIFY_AUTHORIZE_URL_CAP];
} spotify_login_t;

/** Classification of a request received on the OAuth callback listener. */
typedef enum {
    SPOTIFY_CALLBACK_RESULT = 0, /**< GET /callback[?...]: the redirect from Spotify. */
    SPOTIFY_CALLBACK_OTHER_PATH, /**< A well-formed request for another path (e.g. /favicon.ico). */
    SPOTIFY_CALLBACK_MALFORMED   /**< Not a valid GET request line, or an undecodable query. */
} spotify_callback_kind_t;

/** Query parameters of the callback; every field is empty when the parameter is absent. */
typedef struct {
    char code[SPOTIFY_CALLBACK_CODE_CAP];
    char state[SPOTIFY_CALLBACK_FIELD_CAP];
    char error[SPOTIFY_CALLBACK_FIELD_CAP];
    char error_description[SPOTIFY_CALLBACK_DESC_CAP];
} spotify_callback_t;

/**
 * @brief Builds the configuration, honouring the test overrides.
 *
 * `SPOTIC_ACCOUNTS_URL` and `SPOTIC_WEB_API_URL` replace the production origins; each must pass
 * http_validate_url() (with loopback http allowed) and carry no path, query or trailing data
 * beyond an optional final '/'. An override pointing at http://127.0.0.1 or localhost enables
 * plain HTTP for those hosts only.
 *
 * @param cfg Output.
 * @param data_dir Directory of web_auth.json.
 * @param timeout_ms Per-request timeout.
 * @param err Receives the reason on failure.
 * @return SPOTIFY_OK, or SPOTIFY_ERR_USAGE for an invalid override or an over-long directory.
 */
spotify_status_t spotify_config_init(spotify_config_t *cfg, const char *data_dir,
                                     uint32_t timeout_ms, char *err, size_t err_cap);

/** @brief Validates a client id: 1..128 printable ASCII characters, no whitespace. */
bool spotify_client_id_valid(const char *client_id);

/** @brief Writes the client id shortened to its first 6 characters plus "..." (display only). */
void spotify_mask_client_id(const char *client_id, char *out, size_t cap);

/** @brief Wipes every secret in `creds` (NULL-safe). */
void spotify_credentials_wipe(spotify_credentials_t *creds);

/** @brief True when the access token is still valid at `now_s` (with the refresh margin). */
bool spotify_credentials_token_valid(const spotify_credentials_t *creds, int64_t now_s);

/**
 * @brief Serializes credentials as the on-disk JSON document (version 1).
 * @return Heap string owned by the caller, which must wipe it (it holds tokens) and free() it;
 *         NULL on failure. `*out_len` receives its length.
 */
char *spotify_credentials_to_json(const spotify_credentials_t *creds, size_t *out_len);

/**
 * @brief Parses the on-disk document, rejecting a wrong version or a missing/invalid field.
 * @return SPOTIFY_OK, or SPOTIFY_ERR_PROTOCOL when the document is not usable.
 */
spotify_status_t spotify_credentials_from_json(const char *json, size_t len, spotify_credentials_t *creds);

/**
 * @brief Loads `<data_dir>/web_auth.json`.
 * @return SPOTIFY_OK, or SPOTIFY_ERR_PROTOCOL when it is missing, oversized or corrupt (the message
 *         tells the user to run `spotic auth-login`).
 */
spotify_status_t spotify_credentials_load(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                          char *err, size_t err_cap);

/** @brief Writes the credentials atomically with owner-only permissions. */
spotify_status_t spotify_credentials_save(const spotify_config_t *cfg, const spotify_credentials_t *creds,
                                          char *err, size_t err_cap);

/** @brief True when `<data_dir>/web_auth.json` exists. */
bool spotify_credentials_exist(const spotify_config_t *cfg);

/** @brief Deletes `web_auth.json` (and a stale temporary copy). A missing file is a success. */
spotify_status_t spotify_credentials_delete(const spotify_config_t *cfg, char *err, size_t err_cap);

/**
 * @brief Pure parser of an OAuth token response (`/api/token`).
 *
 * Requires a non-empty access_token and a positive expires_in. A refresh_token is required when
 * `require_refresh_token` is set (initial exchange); on a refresh it is optional and, when
 * absent, the one already in `creds` is preserved. `scope` updates the stored scope when present.
 * `creds` is only modified on success.
 *
 * @param now_s Current Unix time (expires_at = now_s + expires_in).
 * @return SPOTIFY_OK, or SPOTIFY_ERR_PROTOCOL on malformed JSON or a missing/invalid field.
 */
spotify_status_t spotify_parse_token_response(const char *json, size_t len, int64_t now_s,
                                              bool require_refresh_token, spotify_credentials_t *creds,
                                              char *err, size_t err_cap);

/**
 * @brief Extracts `error` and `error_description` of an OAuth error body (both sanitized).
 * @return true when the body is an OAuth error object with a string `error`.
 */
bool spotify_parse_oauth_error(const char *json, size_t len, char *error, size_t error_cap,
                               char *description, size_t description_cap);

/**
 * @brief Classifies and parses the request head received on the callback listener (pure).
 *
 * Accepts only `GET <target> HTTP/1.0|1.1`. A target of `/callback` (optionally followed by a
 * query) is a RESULT; any other well-formed target is OTHER_PATH; the rest, including an embedded
 * NUL or a query with a malformed percent-escape, is MALFORMED. `out` is zeroed first.
 *
 * @param request Request bytes (at least the request line).
 * @param len Number of bytes.
 */
spotify_callback_kind_t spotify_parse_callback_request(const char *request, size_t len,
                                                       spotify_callback_t *out);

/**
 * @brief Binds the loopback listener and prepares the PKCE material and authorization URL.
 *
 * On success `login->authorize_url` is ready to be shown to the user; the listener is already
 * accepting connections. The caller must call spotify_login_end() in every case.
 *
 * @param client_id Public Spotify application id (validated here).
 * @param port Loopback port of the redirect URI (1..65535).
 * @return SPOTIFY_OK; USAGE for an invalid client id or port; NETWORK when the port cannot be bound.
 */
spotify_status_t spotify_login_begin(const spotify_config_t *cfg, const char *client_id, uint16_t port,
                                     spotify_login_t *login, char *err, size_t err_cap);

/**
 * @brief Waits for the browser callback, exchanges the code for tokens and stores them.
 *
 * Requests for other paths get a 404 and the wait continues until `wait_timeout_ms` has elapsed in
 * total. A missing/mismatching `state` or an `error` parameter ends the login (PROTOCOL).
 *
 * @return SPOTIFY_OK; NETWORK on timeout, listener failure or a transport error / 5xx from the token
 *         endpoint; PROTOCOL on denial, state mismatch or a rejected exchange.
 */
spotify_status_t spotify_login_wait(const spotify_config_t *cfg, spotify_login_t *login,
                                    uint32_t wait_timeout_ms, char *err, size_t err_cap);

/** @brief Closes the listener and wipes the verifier (NULL-safe, idempotent). */
void spotify_login_end(spotify_login_t *login);

/**
 * @brief Refreshes the access token with the stored refresh token and persists the result.
 * @return SPOTIFY_OK; PROTOCOL when Spotify rejects the refresh (suggesting `spotic auth-login`);
 *         NETWORK on a transport error or 5xx.
 */
spotify_status_t spotify_auth_refresh(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                      char *err, size_t err_cap);

/**
 * @brief Loads the credentials and refreshes them when the access token is (about to be) expired.
 * @param creds Receives credentials whose access token is valid on success.
 */
spotify_status_t spotify_auth_ensure_valid_token(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                                 char *err, size_t err_cap);

#endif /* SPOTIC_SPOTIFY_AUTH_H */
