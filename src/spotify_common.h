#ifndef SPOTIC_SPOTIFY_COMMON_H
#define SPOTIC_SPOTIFY_COMMON_H

/**
 * @file spotify_common.h
 * @brief Shared building blocks of the Spotify Web API plane (status codes, text sanitizing, JSON).
 *
 * Like spotify_auth and spotify_api, this module never prints: it returns status codes and fills
 * caller-provided message buffers so a TUI can reuse it unchanged.
 */

#include "cJSON.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Capacity of every human-readable error message buffer of the Web API plane. */
#define SPOTIFY_ERR_CAP 512U

/** Outcome of a Web API / OAuth operation; the CLI maps it onto the shared exit codes. */
typedef enum {
    SPOTIFY_OK = 0,
    SPOTIFY_ERR_USAGE,    /**< Invalid argument or configuration (exit 1). */
    SPOTIFY_ERR_NETWORK,  /**< Transport failure, timeout, 5xx, oversized body (exit 2). */
    SPOTIFY_ERR_PROTOCOL  /**< Not logged in, denied, 4xx/429, malformed JSON (exit 3). */
} spotify_status_t;

/**
 * Details of the latest failed request, for callers (the TUI) that must tell a 403 from a 429 without
 * parsing the message. Filled through spotify_config_t::error_info.
 */
typedef struct {
    long http_status;       /**< HTTP status of the failed answer; 0 when nothing was received. */
    uint32_t retry_after_s; /**< `Retry-After` seconds of a 429 (0 when absent). */
} spotify_error_info_t;

/** Deepest JSON nesting accepted by spotify_json_parse(). Spotify's payloads need about 6. */
#define SPOTIFY_JSON_MAX_DEPTH 32U

/**
 * @brief Copies `in` into `out`, making it safe to print on a terminal.
 *
 * Bytes below 0x20 and 0x7F (which include ESC, BEL, CR, LF) and the C1 controls U+0080..U+009F
 * become '?'. The copy is truncated to fit, never in the middle of a UTF-8 sequence, and is always
 * null-terminated. A NULL `in` yields an empty string.
 *
 * @param out Destination buffer.
 * @param cap Capacity of `out` (> 0).
 * @param in Untrusted null-terminated text (may be NULL).
 */
void spotify_sanitize_copy(char *out, size_t cap, const char *in);

/**
 * @brief Parses untrusted JSON, refusing documents nested deeper than SPOTIFY_JSON_MAX_DEPTH.
 * @param json Text (not necessarily null-terminated).
 * @param len Number of bytes.
 * @return Parsed tree owned by the caller (cJSON_Delete), or NULL when invalid or too deep.
 */
cJSON *spotify_json_parse(const char *json, size_t len);

/**
 * @brief Copies the string member `key` of `object` into `out` (sanitized, truncated).
 * @return true when the member exists and is a string; `out` is emptied otherwise.
 */
bool spotify_json_copy_string(const cJSON *object, const char *key, char *out, size_t cap);

/**
 * @brief Reads a non-negative integer member `key` of `object` (a JSON number, clamped to UINT32_MAX).
 * @return true when the member exists and is a finite number >= 0; `*out` is untouched otherwise.
 */
bool spotify_json_get_u32(const cJSON *object, const char *key, uint32_t *out);

/** @brief Returns the member `key` when it is a JSON object, else NULL (also for a NULL `object`). */
const cJSON *spotify_json_object(const cJSON *object, const char *key);

/** @brief Returns the member `key` when it is a JSON array, else NULL (also for a NULL `object`). */
const cJSON *spotify_json_array(const cJSON *object, const char *key);

/**
 * @brief Writes a short human waiting time: `45s`, `2m 5s`, `4h 44m` (never rounds up; 0 gives `0s`).
 * @param out Destination, always terminated when `cap` > 0 (no-op when `out` is NULL or `cap` is 0).
 */
void spotify_format_wait(char *out, size_t cap, uint32_t seconds);

/** @brief Stores a formatted message in `err` (no-op when `err` is NULL); never overflows. */
void spotify_set_error(char *err, size_t err_cap, const char *message);

#endif /* SPOTIC_SPOTIFY_COMMON_H */
