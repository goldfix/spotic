/** @file uri_parser.c
 *  @brief Strict canonical Spotify URI validation (no heap, no I/O).
 */

#include "uri_parser.h"

#include <stdbool.h>
#include <string.h>

#define SPOTIC_URI_PREFIX "spotify:"
#define SPOTIC_URI_PREFIX_LEN 8U

static const char *const k_playable_types[] = {"track", "album", "playlist", "episode"};
static const size_t k_playable_type_count = sizeof(k_playable_types) / sizeof(k_playable_types[0]);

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

/**
 * Splits `uri` into type and id without allocating, rejecting anything that
 * does not match the exact `spotify:<type>:<id>` shape.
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
    separator = strchr(cursor, ':');
    if (separator == NULL) {
        return -1;
    }
    if (separator == cursor) {
        return -1;
    }

    out->type = cursor;
    out->type_len = (size_t)(separator - cursor);
    out->id = separator + 1;
    out->id_len = total_len - (size_t)(out->id - uri);
    if (out->id_len == 0U || out->id_len > SPOTIC_MAX_URI_ID_LEN) {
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

int spotic_validate_uri(const char *uri)
{
    parsed_uri_t parsed;
    size_t i;

    if (spotic_parse_uri(uri, &parsed) != 0) {
        return -1;
    }
    if (spotic_match_type(&parsed) == NULL) {
        return -1;
    }
    for (i = 0U; i < parsed.id_len; ++i) {
        if (!spotic_is_base62(parsed.id[i])) {
            return -1;
        }
    }
    return 0;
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
    if (id_len == 0U || id_len > SPOTIC_MAX_URI_ID_LEN || id_len >= out_cap) {
        return -1;
    }
    for (i = 0U; i < id_len; ++i) {
        if (!spotic_is_base62(id[i])) {
            return -1;
        }
    }
    memcpy(out_id, id, id_len + 1U);
    return 0;
}

const char *spotic_uri_type(const char *uri)
{
    parsed_uri_t parsed;

    if (spotic_parse_uri(uri, &parsed) != 0) {
        return NULL;
    }
    return spotic_match_type(&parsed);
}
