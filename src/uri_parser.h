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

/**
 * @brief Extracts the Base62 id of an entity given either as a raw id or a canonical URI.
 *
 * Used by the Web API commands, whose id ends up in a request path, so everything that is
 * not plain Base62 must be refused before any network activity. Accepted inputs: a bare
 * identifier (1..64 ASCII alphanumerics) or `spotify:<expected_type>:<id>`. A URI of another
 * type (`spotify:track:...` for an album), web links, queries (`id?x=1`), path segments
 * (`../me`), spaces and quotes are rejected.
 *
 * @param input Untrusted null-terminated input from the CLI (may be NULL).
 * @param expected_type One of "track", "album", "playlist", "episode", "artist", "show".
 * @param out_id Receives the id, null-terminated; untouched on failure.
 * @param out_cap Capacity of `out_id` (SPOTIC_MAX_URI_ID_LEN + 1 always suffices).
 * @return 0 on success, -1 on any invalid argument or input.
 */
int spotic_extract_entity_id(const char *input, const char *expected_type, char *out_id,
                             size_t out_cap);

#endif /* SPOTIC_URI_PARSER_H */
