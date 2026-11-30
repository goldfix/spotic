#ifndef SPOTIC_HTTP_CLIENT_H
#define SPOTIC_HTTP_CLIENT_H

/**
 * @file http_client.h
 * @brief Minimal HTTPS client over libcurl (the only network path of the Spotify Web API plane).
 *
 * Hardened by construction: an allow-list of origins, TLS verification on, redirects never
 * followed (so an `Authorization` header cannot be forwarded to another host), a hard cap on the
 * response size and bounded timeouts. It knows nothing about Spotify's JSON or about OAuth, and
 * it never prints. The libcurl types stay out of this header.
 *
 * Soloist traffic does not use this module (that is plain WebSocket over loopback).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Hard cap on a response body (2 MiB): a larger transfer is aborted. */
#define SPOTIC_MAX_HTTP_BODY_BYTES (2U * 1024U * 1024U)

/** Longest URL accepted by http_validate_url(). */
#define SPOTIC_MAX_URL_LEN 2048U

/** Longest bearer token accepted by http_client_perform(). */
#define SPOTIC_MAX_BEARER_LEN 4096U

/** Largest Retry-After value reported (24 h); bigger values are clamped. */
#define SPOTIC_MAX_RETRY_AFTER_S 86400U

/** HTTP methods supported by http_client_perform(). */
typedef enum {
    HTTP_METHOD_GET = 0,
    HTTP_METHOD_POST
} http_method_t;

/** One HTTP request. All pointers are borrowed and must outlive the call. */
typedef struct {
    http_method_t method;
    const char *url;          /**< Must pass http_validate_url(url, allow_loopback_http). */
    bool allow_loopback_http; /**< Permit http://127.0.0.1:<port>/ and http://localhost:<port>/ (tests only). */
    const char *bearer_token; /**< Optional; printable ASCII without spaces; never logged, wiped internally. */
    const char *content_type; /**< Required for POST (e.g. "application/x-www-form-urlencoded"). */
    const char *body;         /**< POST body; the caller wipes it when it holds secrets. */
    size_t body_len;
    uint32_t timeout_ms;      /**< Whole-transfer and connect timeout, 1..600000. */
} http_request_t;

/** Result of a transfer. Release the body with http_response_free(). */
typedef struct {
    long status_code;       /**< HTTP status (200, 401, 403, 429, ...); 0 when nothing was received. */
    char *body;             /**< Heap-allocated, always NUL-terminated (may be empty); owned by the caller. */
    size_t body_len;
    uint32_t retry_after_s; /**< Parsed Retry-After seconds when present, else 0. */
} http_response_t;

/**
 * @brief Initializes libcurl once for the process (idempotent). Call before any request.
 * @return 0 on success, -1 when libcurl cannot be initialized or lacks HTTPS support.
 */
int http_client_global_init(void);

/** @brief Releases the shared connection handle and libcurl (safe without a prior init). */
void http_client_global_cleanup(void);

/**
 * @brief Checks that `url` targets an allowed origin.
 *
 * Always allowed: `https://api.spotify.com/...` and `https://accounts.spotify.com/...` (exact
 * host, default port). With `allow_loopback_http`, also `http://127.0.0.1:<port>/...` and
 * `http://localhost:<port>/...`. Rejected: control characters, spaces, non-ASCII bytes,
 * backslashes, fragments, credentials (`user:pass@host`), other schemes, other hosts (including
 * look-alikes such as `api.spotify.com.evil.com`), an explicit port on the HTTPS origins, and URLs
 * longer than SPOTIC_MAX_URL_LEN.
 *
 * @param url Untrusted null-terminated URL (may be NULL).
 * @param allow_loopback_http Whether the plain-HTTP loopback origins are acceptable.
 * @return 0 when the URL is acceptable, -1 otherwise.
 */
int http_validate_url(const char *url, bool allow_loopback_http);

/**
 * @brief Executes one request.
 *
 * Redirects are not followed: a 3xx answer is returned as is for the caller to treat as an error.
 * Any HTTP status, including 4xx/5xx, is a successful transfer.
 *
 * @param req Request (validated here: URL, method, token and timeout).
 * @param out_resp Receives the response; on failure it is zeroed (nothing to free).
 * @param err_buf Receives a short message on failure (never contains the token); may be NULL.
 * @param err_cap Capacity of `err_buf`.
 * @return 0 when an HTTP response was received, -1 on an invalid request or a transport failure
 *         (DNS, connect, TLS, timeout, response over SPOTIC_MAX_HTTP_BODY_BYTES).
 */
int http_client_perform(const http_request_t *req, http_response_t *out_resp, char *err_buf,
                        size_t err_cap);

/** Polled by libcurl while a transfer runs (about once a second when idle): true aborts it. */
typedef bool (*http_abort_fn)(void *ctx);

/**
 * @brief Installs (or, with NULL, removes) a check that can abort a transfer in progress.
 *
 * The TUI's Web API worker uses it so that quitting does not have to wait for a slow answer: an
 * aborted http_client_perform() fails with the message "the request was cancelled". The check runs
 * on the thread that performs the request; set it from that same thread (the handle is shared and
 * not thread-safe, so exactly one thread may perform requests while a check is installed).
 *
 * @param fn Check, or NULL to remove it.
 * @param ctx Passed to `fn`.
 */
void http_client_set_abort_check(http_abort_fn fn, void *ctx);

/** @brief Frees the body of `resp` and zeroes the structure (NULL-safe, idempotent). */
void http_response_free(http_response_t *resp);

/**
 * @brief Parses one `Retry-After: <seconds>` header line (name case-insensitive).
 *
 * Only the integer-seconds form is understood; the HTTP-date form, signs, fractions and empty
 * values are rejected. Values above SPOTIC_MAX_RETRY_AFTER_S are clamped to it.
 *
 * @param header_line Header line, with or without the trailing CR/LF; not necessarily terminated.
 * @param len Number of bytes of `header_line`.
 * @param out_seconds Receives the seconds on success.
 * @return true when `header_line` is a valid Retry-After header.
 */
bool http_parse_retry_after_header(const char *header_line, size_t len, uint32_t *out_seconds);

#endif /* SPOTIC_HTTP_CLIENT_H */
