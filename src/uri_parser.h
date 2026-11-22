#ifndef SPOTIC_URI_PARSER_H
#define SPOTIC_URI_PARSER_H

/**
 * @file uri_parser.h
 * @brief Strict validator for canonical Spotify URIs.
 *
 * All CLI-supplied URIs are untrusted: they are embedded into JSON payloads sent
 * to Soloist, so only canonical, playable URIs made of Base62 characters are
 * accepted. Anything else must be rejected before any network activity.
 */

#include <stddef.h>

/** Maximum accepted URI length in bytes, including the null terminator. */
#define SPOTIC_MAX_URI_LEN 128U

/** Maximum accepted length of the Base62 identifier part. */
#define SPOTIC_MAX_URI_ID_LEN 64U

/**
 * @brief Validates that `uri` is a canonical playable Spotify URI.
 *
 * Strictly enforces the format `spotify:<type>:<id>` where `<type>` is one of
 * {"track", "album", "playlist", "episode"} and `<id>` consists solely of 1 to
 * 64 ASCII alphanumeric (Base62) characters. Web URLs, upper-case prefixes,
 * extra colons and any other format are rejected.
 *
 * The function is pure: it never allocates, never modifies `uri` and never
 * performs I/O.
 *
 * @param uri Untrusted null-terminated input string from CLI arguments (may be NULL).
 * @return 0 if `uri` is a valid canonical Spotify URI, -1 otherwise.
 */
int spotic_validate_uri(const char *uri);

/**
 * @brief Returns the playable entity type of an already validated URI.
 *
 * @param uri URI previously accepted by spotic_validate_uri().
 * @return Pointer to the static type token (e.g. "track"), or NULL if `uri`
 *         is NULL or invalid. Ownership stays with the library.
 */
const char *spotic_uri_type(const char *uri);

#endif /* SPOTIC_URI_PARSER_H */
