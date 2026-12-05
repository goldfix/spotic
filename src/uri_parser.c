/** @file uri_parser.c
 *  @brief Strict canonical Spotify URI validation (no heap, no I/O).
 */

#include "uri_parser.h"

#include <stdbool.h>
#include <string.h>

#define SPOTIC_URI_PREFIX "spotify:"
#define SPOTIC_URI_PREFIX_LEN 8U

#define SPOTIC_STATION_PREFIX "spotify:station:"
#define SPOTIC_STATION_PREFIX_LEN 16U

/* What `play` accepts. "station:<seed>" is the two-segment type of a radio URI
 * (spotify:station:<seed>:<id>): it is matched as a whole, never split further. */
static const char *const k_playable_types[] = {"track",  "album",          "playlist",     "episode",
                                               "artist", "station:artist", "station:track"};
static const size_t k_playable_type_count = sizeof(k_playable_types) / sizeof(k_playable_types[0]);

/* Seeds a station can be built from (the ones verified against a real Soloist). */
static const char *const k_station_seed_types[] = {"artist", "track"};
static const size_t k_station_seed_type_count = sizeof(k_station_seed_types) / sizeof(k_station_seed_types[0]);

typedef struct {
    const char *type; /* Start of the type token inside the input string. */
    size_t type_len;
    const char *id; /* Start of the Base62 identifier. */
    size_t id_len;
} parsed_uri_t;

/** Base62 only: A-Z, a-z, 0-9. Anything else (quotes, colons, '.' etc.) fails. */
static bool spotic_is_base62(char c)
{
    const unsigned char uc = (unsigned char)c;

    return (uc >= (unsigned char)'0' && uc <= (unsigned char)'9') ||
           (uc >= (unsigned char)'A' && uc <= (unsigned char)'Z') ||
           (uc >= (unsigned char)'a' && uc <= (unsigned char)'z');
}

static bool spotic_id_is_valid(const char *id, size_t id_len)
{
    size_t i;

    if (id_len == 0U || id_len > SPOTIC_MAX_URI_ID_LEN) {
        return false;
    }
    for (i = 0U; i < id_len; ++i) {
        if (!spotic_is_base62(id[i])) {
            return false;
        }
    }
    return true;
}

/**
 * Splits `uri` into type and id without allocating, rejecting anything that
 * does not match the exact `spotify:<type>:<id>` shape (the type may hold one colon).
 */
static int spotic_parse_uri(const char *uri, parsed_uri_t *out)
{
    const char *cursor = NULL;
    const char *separator = NULL;
    size_t total_len = 0;

    if (uri == NULL) {
        return -1;
    }
    total_len = strlen(uri);
    if (total_len == 0U || total_len >= SPOTIC_MAX_URI_LEN) {
        return -1;
    }
    if (strncmp(uri, SPOTIC_URI_PREFIX, SPOTIC_URI_PREFIX_LEN) != 0) {
        return -1;
    }

    cursor = uri + SPOTIC_URI_PREFIX_LEN;
    /* The LAST colon starts the id, so `station:artist` stays together in the type. Any further
     * colon (`track:a:b`, `station:artist:a:b`, `station::x`) lands in the type, where
     * spotic_match_type() finds no match, or in the id, where Base62 validation fails. */
    separator = strrchr(cursor, ':');
    if (separator == NULL || separator == cursor) {
        return -1;
    }

    out->type = cursor;
    out->type_len = (size_t)(separator - cursor);
    out->id = separator + 1;
    out->id_len = total_len - (size_t)(out->id - uri);
    if (!spotic_id_is_valid(out->id, out->id_len)) {
        return -1;
    }
    return 0;
}

static const char *spotic_match_type(const parsed_uri_t *parsed)
{
    size_t i;

    for (i = 0U; i < k_playable_type_count; ++i) {
        const size_t candidate_len = strlen(k_playable_types[i]);

        if (candidate_len == parsed->type_len &&
            memcmp(parsed->type, k_playable_types[i], candidate_len) == 0) {
            return k_playable_types[i];
        }
    }
    return NULL;
}

const char *spotic_uri_type(const char *uri)
{
    parsed_uri_t parsed;

    if (spotic_parse_uri(uri, &parsed) != 0) {
        return NULL;
    }
    return spotic_match_type(&parsed);
}

/* One source of truth: validation is "has a type", so the two functions cannot diverge. */
int spotic_validate_uri(const char *uri)
{
    return (spotic_uri_type(uri) != NULL) ? 0 : -1;
}

/* Entity types the Web API commands accept: the playable ones plus artists and shows. */
static const char *const k_entity_types[] = {"track", "album", "playlist", "episode", "artist", "show"};

int spotic_extract_entity_id(const char *input, const char *expected_type, char *out_id,
                             size_t out_cap)
{
    const char *id = input;
    size_t id_len;
    size_t i;
    bool known_type = false;

    if (input == NULL || expected_type == NULL || out_id == NULL || out_cap == 0U) {
        return -1;
    }
    for (i = 0U; i < sizeof(k_entity_types) / sizeof(k_entity_types[0]); ++i) {
        if (strcmp(expected_type, k_entity_types[i]) == 0) {
            known_type = true;
        }
    }
    if (!known_type) {
        return -1;
    }

    if (strncmp(input, SPOTIC_URI_PREFIX, SPOTIC_URI_PREFIX_LEN) == 0) {
        const size_t type_len = strlen(expected_type);
        const char *rest = input + SPOTIC_URI_PREFIX_LEN;

        if (strncmp(rest, expected_type, type_len) != 0 || rest[type_len] != ':') {
            return -1;
        }
        id = rest + type_len + 1U;
    }
    id_len = strlen(id);
    if (!spotic_id_is_valid(id, id_len) || id_len >= out_cap) {
        return -1;
    }
    memcpy(out_id, id, id_len + 1U);
    return 0;
}

int spotic_build_station_uri(const char *seed_type, const char *input, char *out_uri, size_t out_cap)
{
    char id[SPOTIC_MAX_URI_ID_LEN + 1U];
    size_t i;
    size_t type_len;
    size_t id_len;
    size_t total_len;
    bool seed_ok = false;

    if (seed_type == NULL || input == NULL || out_uri == NULL || out_cap == 0U) {
        return -1;
    }
    for (i = 0U; i < k_station_seed_type_count; ++i) {
        if (strcmp(seed_type, k_station_seed_types[i]) == 0) {
            seed_ok = true;
            break;
        }
    }
    if (!seed_ok || spotic_extract_entity_id(input, seed_type, id, sizeof(id)) != 0) {
        return -1;
    }

    type_len = strlen(seed_type);
    id_len = strlen(id);
    total_len = SPOTIC_STATION_PREFIX_LEN + type_len + 1U + id_len;
    /* Every check precedes the first write: a failure leaves `out_uri` untouched. */
    if (total_len >= out_cap || total_len >= SPOTIC_MAX_URI_LEN) {
        return -1;
    }

    memcpy(out_uri, SPOTIC_STATION_PREFIX, SPOTIC_STATION_PREFIX_LEN);
    memcpy(out_uri + SPOTIC_STATION_PREFIX_LEN, seed_type, type_len);
    out_uri[SPOTIC_STATION_PREFIX_LEN + type_len] = ':';
    memcpy(out_uri + SPOTIC_STATION_PREFIX_LEN + type_len + 1U, id, id_len);
    out_uri[total_len] = '\0';
    return 0;
}

/* ---------------------------------------------------------------- Web URLs */

#define SPOTIC_WEB_PREFIX "https://open.spotify.com/"
#define SPOTIC_WEB_PREFIX_LEN 25U
#define SPOTIC_WEB_LOCALE_PREFIX "intl-"
#define SPOTIC_WEB_LOCALE_PREFIX_LEN 5U
#define SPOTIC_WEB_LOCALE_MIN 2U
#define SPOTIC_WEB_LOCALE_MAX 16U

static const char *const k_web_types[] = {"artist", "playlist", "show"};

static bool spotic_is_locale_char(char c)
{
    return spotic_is_base62(c) || c == '-' || c == '_';
}

int spotic_parse_web_url(const char *url, const char **out_type, char *out_id, size_t out_cap)
{
    const char *p;
    const char *segment_end;
    const char *type = NULL;
    const char *id_start;
    size_t id_len = 0U;
    size_t total = 0U;
    size_t i;

    if (url == NULL || out_id == NULL || out_cap == 0U) {
        return -1;
    }
    /* Bounded scan: the input is untrusted and may be any length. Spaces and control bytes are never valid. */
    while (url[total] != '\0') {
        const unsigned char c = (unsigned char)url[total];

        if (c <= 0x20U || c == 0x7FU || total >= SPOTIC_MAX_WEB_URL_LEN) {
            return -1;
        }
        total++;
    }
    if (strncmp(url, SPOTIC_WEB_PREFIX, SPOTIC_WEB_PREFIX_LEN) != 0) {
        return -1;
    }
    p = url + SPOTIC_WEB_PREFIX_LEN;

    if (strncmp(p, SPOTIC_WEB_LOCALE_PREFIX, SPOTIC_WEB_LOCALE_PREFIX_LEN) == 0) {
        size_t loc_len = 0U;

        p += SPOTIC_WEB_LOCALE_PREFIX_LEN;
        while (spotic_is_locale_char(p[loc_len])) {
            loc_len++;
        }
        if (loc_len < SPOTIC_WEB_LOCALE_MIN || loc_len > SPOTIC_WEB_LOCALE_MAX || p[loc_len] != '/') {
            return -1;
        }
        p += loc_len + 1U;
    }

    segment_end = strchr(p, '/');
    if (segment_end == NULL) {
        return -1;
    }
    for (i = 0U; i < sizeof(k_web_types) / sizeof(k_web_types[0]); ++i) {
        if (strlen(k_web_types[i]) == (size_t)(segment_end - p) && memcmp(p, k_web_types[i], (size_t)(segment_end - p)) == 0) {
            type = k_web_types[i];
        }
    }
    if (type == NULL) {
        return -1;
    }
    p = segment_end + 1;
    id_start = p;

    while (spotic_is_base62(p[id_len])) {
        id_len++;
    }
    if (!spotic_id_is_valid(p, id_len) || id_len >= out_cap) {
        return -1;
    }
    p += id_len;
    if (*p == '/') {
        p++; /* one trailing slash, then only a query or a fragment may follow */
    }
    if (*p != '\0' && *p != '?' && *p != '#') {
        return -1;
    }

    memcpy(out_id, id_start, id_len);
    out_id[id_len] = '\0';
    if (out_type != NULL) {
        *out_type = type;
    }
    return 0;
}
