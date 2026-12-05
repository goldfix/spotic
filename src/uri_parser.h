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
 * Strictly enforces either the 3-segment form `spotify:<type>:<id>` where `<type>` is one of
 * {"track", "album", "playlist", "episode", "artist"}, or the 4-segment radio form
 * `spotify:station:<seed>:<id>` where `<seed>` is one of {"artist", "track"}. In every case
 * `<id>` consists solely of 1 to 64 ASCII alphanumeric (Base62) characters and the total
 * length stays below SPOTIC_MAX_URI_LEN. Web URLs, upper-case prefixes, extra colons and any
 * other format (including `show` and the other station seeds) are rejected.
 *
 * The function is pure: it never allocates, never modifies `uri` and never
 * performs I/O.
 *
 * @param uri Untrusted null-terminated input string from CLI arguments (may be NULL).
 * @return 0 if `uri` is a valid canonical Spotify URI, -1 otherwise.
 */
int spotic_validate_uri(const char *uri);

/**
 * @brief Returns the playable type of a canonical Spotify URI.
 *
 * Performs the full validation (including Base62 on the identifier), so it can be called on
 * untrusted input.
 *
 * @param uri Canonical Spotify URI (may be NULL).
 * @return Pointer to the static type token ("track", "album", "playlist", "episode",
 *         "artist", "station:artist" or "station:track"), or NULL if `uri` is NULL or
 *         invalid. Ownership stays with the library.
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

/**
 * @brief Builds a canonical station (radio) URI from a seed type and an id or URI.
 *
 * Pure (no heap, no I/O); meant for the TUI and future commands, so a station can be derived
 * from `spotify_artist_t` / `spotify_track_t` ids. `seed_type` is "artist" or "track"; `input` is
 * a bare Base62 id or the matching `spotify:<seed_type>:<id>` (a URI of another type, a station
 * URI, web links and non-Base62 characters are rejected through spotic_extract_entity_id()).
 * Produces `spotify:station:<seed_type>:<id>`, which spotic_validate_uri() accepts.
 *
 * @param seed_type "artist" or "track" (may be NULL).
 * @param input Untrusted bare id or matching canonical URI (may be NULL).
 * @param out_uri Destination buffer; untouched on failure.
 * @param out_cap Capacity of `out_uri` (SPOTIC_MAX_URI_LEN always suffices).
 * @return 0 on success, -1 on invalid arguments or input, or when the result does not fit.
 */
int spotic_build_station_uri(const char *seed_type, const char *input, char *out_uri, size_t out_cap);

/** Longest Web URL accepted by spotic_parse_web_url() (long enough for the query string Spotify appends). */
#define SPOTIC_MAX_WEB_URL_LEN 1024U

/**
 * @brief Parses a Spotify Web URL of an artist, playlist or show and extracts its Base62 id.
 *
 * Accepted form (exact): `https://open.spotify.com/[intl-<loc>/]<type>/<id>[/][?query][#fragment]`.
 * The scheme and the host are exactly lower-case `https://open.spotify.com/` (no port, no userinfo, no
 * look-alike host); `<loc>` is 2 to 16 ASCII letters, digits, '-' or '_'; `<type>` is `artist`, `playlist`
 * or `show`; `<id>` is 1 to SPOTIC_MAX_URI_ID_LEN Base62 characters followed by the end, one optional '/',
 * '?' or '#'. Nothing after the id except a query or a fragment (no extra path segment). Control bytes,
 * spaces and anything longer than SPOTIC_MAX_WEB_URL_LEN are refused; `spotify:` URIs, `http://` and short
 * links are not Web URLs. The caller trims the user's spaces first. Pure: no heap, no I/O.
 *
 * The type is returned (not checked against an expectation) so a caller can say "this is a playlist URL".
 *
 * @param url Untrusted null-terminated input (may be NULL).
 * @param out_type Receives "artist", "playlist" or "show" (a string literal; may be NULL).
 * @param out_id Receives the id, null-terminated; untouched on failure.
 * @param out_cap Capacity of `out_id` (SPOTIC_MAX_URI_ID_LEN + 1 always suffices).
 * @return 0 on success, -1 on any invalid argument or input.
 */
int spotic_parse_web_url(const char *url, const char **out_type, char *out_id, size_t out_cap);

#endif /* SPOTIC_URI_PARSER_H */
