#ifndef SPOTIC_SPOTIFY_API_H
#define SPOTIC_SPOTIFY_API_H

/**
 * @file spotify_api.h
 * @brief Read-only Spotify Web API access to the user's library, following the February 2026 contract.
 *
 * Pure parsers (`spotify_parse_*`) turn a response body into typed pages and are testable without a
 * network. The fetch functions (`spotify_api_get_*`) add authentication, the single automatic token
 * refresh on 401 and the mapping of HTTP failures onto spotify_status_t. Nothing here prints.
 *
 * Pagination is always client-driven: the `next` URLs returned by Spotify are never requested (they
 * can point to removed endpoints and would leak the bearer token to an unexpected path); `next` is
 * only used as a "there is more" hint.
 *
 * Strings in the domain structs are fixed-capacity, sanitized (control characters replaced by '?')
 * and truncated; an item list is heap-allocated and released with the matching `*_page_free()`.
 */

#include "spotify_auth.h"
#include "spotify_common.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SPOTIFY_ID_CAP 65U
#define SPOTIFY_URI_CAP 128U
#define SPOTIFY_NAME_CAP 256U
#define SPOTIFY_SUBTITLE_CAP 256U
#define SPOTIFY_DATE_CAP 32U
#define SPOTIFY_TYPE_CAP 32U
#define SPOTIFY_GENRES_CAP 256U

/** Page-size limits enforced by the CLI and re-checked by the fetch functions. */
#define SPOTIFY_DEFAULT_LIMIT 20U
#define SPOTIFY_MAX_LIMIT 50U
#define SPOTIFY_ARTIST_ALBUMS_DEFAULT_LIMIT 10U
#define SPOTIFY_ARTIST_ALBUMS_MAX_LIMIT 10U
#define SPOTIFY_MAX_OFFSET 1000000U

/** Search limits (February 2026: at most 10 results per type, default 5; offsets up to 1000). */
#define SPOTIFY_SEARCH_DEFAULT_LIMIT 5U
#define SPOTIFY_SEARCH_MAX_LIMIT 10U
#define SPOTIFY_SEARCH_MAX_OFFSET 1000U
/** Longest accepted search query, in bytes (its percent-encoded form must fit the request URL). */
#define SPOTIFY_SEARCH_QUERY_MAX 200U

/** Entity types of a search, as bits (the order is also the display order). */
#define SPOTIFY_SEARCH_TRACK 0x01U
#define SPOTIFY_SEARCH_ALBUM 0x02U
#define SPOTIFY_SEARCH_ARTIST 0x04U
#define SPOTIFY_SEARCH_PLAYLIST 0x08U
#define SPOTIFY_SEARCH_SHOW 0x10U
#define SPOTIFY_SEARCH_EPISODE 0x20U
#define SPOTIFY_SEARCH_ALL_TYPES 0x3FU

/** A page never holds more items than this, whatever the server sends. */
#define SPOTIFY_MAX_PAGE_ITEMS 50U

/** Pagination state of one fetched page. */
typedef struct {
    bool is_cursor;        /**< false: offset mode, true: cursor mode (followed artists). */
    uint32_t limit;        /**< The requested page size. */
    uint32_t offset;       /**< Requested offset (offset mode). */
    uint32_t total;        /**< Total number of items on the server (as reported). */
    bool has_total;        /**< The server did send `total` (otherwise `total` is derived from what was fetched: not comparable). */
    size_t count;          /**< Number of usable elements in the item array. */
    uint32_t fetched;      /**< Elements the server returned, including skipped ones (offset mode). */
    bool has_next;         /**< More data is available. */
    uint32_t next_offset;  /**< offset + fetched; valid when !is_cursor && has_next. */
    char next_after[SPOTIFY_ID_CAP]; /**< Cursor for the next page; valid when is_cursor && has_next. */
} spotify_page_info_t;

typedef struct {
    char id[SPOTIFY_ID_CAP];
    char uri[SPOTIFY_URI_CAP];
    char name[SPOTIFY_NAME_CAP];
    char artists[SPOTIFY_SUBTITLE_CAP]; /**< Comma-joined artist names. */
    char release_date[SPOTIFY_DATE_CAP];
    char album_type[SPOTIFY_TYPE_CAP];  /**< "album", "single", "compilation". */
    uint32_t total_tracks;
    char artist_id[SPOTIFY_ID_CAP];     /**< Id of the first artist (empty when absent or not Base62). */
    char artist_name[SPOTIFY_NAME_CAP]; /**< Name of that artist. */
    bool appears_on;                    /**< Set by the TUI views (never by a parser): the album comes from the artist's
                                             "appears on" series, not from the artist's own albums. */
} spotify_album_t;

typedef struct {
    char id[SPOTIFY_ID_CAP];
    char uri[SPOTIFY_URI_CAP];
    char name[SPOTIFY_NAME_CAP];
    char owner[SPOTIFY_NAME_CAP];
    uint32_t total_items;
    bool items_restricted; /**< true when playlist.items was absent/null (Dev Mode, not owned). */
    bool is_public;
    bool collaborative;
} spotify_playlist_t;

typedef struct {
    char id[SPOTIFY_ID_CAP];
    char uri[SPOTIFY_URI_CAP];
    char name[SPOTIFY_NAME_CAP];
    char genres[SPOTIFY_GENRES_CAP]; /**< Comma-joined genres (often empty since 2026). */
} spotify_artist_t;

typedef struct {
    char id[SPOTIFY_ID_CAP];
    char uri[SPOTIFY_URI_CAP];
    char name[SPOTIFY_NAME_CAP];
    uint32_t total_episodes;
    char description[SPOTIFY_SUBTITLE_CAP]; /**< Optional, sanitized and truncated. */
} spotify_show_t;

typedef struct {
    char id[SPOTIFY_ID_CAP];
    char uri[SPOTIFY_URI_CAP];
    char name[SPOTIFY_NAME_CAP];
    char artists[SPOTIFY_SUBTITLE_CAP];
    char album[SPOTIFY_NAME_CAP]; /**< Album title; only present in search results (empty otherwise). */
    uint32_t duration_ms;
    uint32_t track_number;
    uint32_t disc_number;
    bool is_explicit;
    char album_id[SPOTIFY_ID_CAP];      /**< Album id (empty when the JSON has no usable album, e.g. the tracks of an album). */
    char artist_id[SPOTIFY_ID_CAP];     /**< First artist of the album, else of the track (empty when not Base62). */
    char artist_name[SPOTIFY_NAME_CAP]; /**< Name of that artist. */
} spotify_track_t;

typedef struct {
    char id[SPOTIFY_ID_CAP];
    char uri[SPOTIFY_URI_CAP];
    char name[SPOTIFY_NAME_CAP];
    char release_date[SPOTIFY_DATE_CAP];
    uint32_t duration_ms;
    bool fully_played;
    uint32_t resume_position_ms;
} spotify_episode_t;

typedef struct {
    char item_type[SPOTIFY_TYPE_CAP]; /**< "track", "episode" or "unknown". */
    char id[SPOTIFY_ID_CAP];          /**< Empty for local files. */
    char uri[SPOTIFY_URI_CAP];        /**< Empty for local files. */
    char name[SPOTIFY_NAME_CAP];
    char subtitle[SPOTIFY_SUBTITLE_CAP]; /**< Artists (track) or show name (episode). */
    uint32_t duration_ms;
    bool is_local;
} spotify_playlist_item_t;

/** The show an episode belongs to (`GET /v1/episodes/{id}`). */
typedef struct {
    char show_id[SPOTIFY_ID_CAP];
    char show_name[SPOTIFY_NAME_CAP];
} spotify_episode_show_t;

/** One page per entity type: pagination info plus a heap array of `info.count` items. */
typedef struct { spotify_page_info_t info; spotify_album_t *items; } spotify_album_page_t;
typedef struct { spotify_page_info_t info; spotify_playlist_t *items; } spotify_playlist_page_t;
typedef struct { spotify_page_info_t info; spotify_artist_t *items; } spotify_artist_page_t;
typedef struct { spotify_page_info_t info; spotify_show_t *items; } spotify_show_page_t;
typedef struct { spotify_page_info_t info; spotify_track_t *items; } spotify_track_page_t;
typedef struct { spotify_page_info_t info; spotify_episode_t *items; } spotify_episode_page_t;
typedef struct { spotify_page_info_t info; spotify_playlist_item_t *items; } spotify_playlist_item_page_t;

/**
 * Result of a search: one page per requested type (a type that was not requested, or that Spotify
 * left out of the answer, has an empty page). All pages share `offset` and `limit`.
 */
typedef struct {
    uint32_t types;       /**< SPOTIFY_SEARCH_* bits that were requested. */
    uint32_t limit;       /**< Results per type that were asked for. */
    uint32_t offset;      /**< Offset shared by every type. */
    uint32_t fetched;     /**< Entries Spotify returned over all types (skipped `null` ones included). */
    bool has_next;        /**< Some type has more results and the next page is still within reach. */
    uint32_t next_offset; /**< `offset + limit`, the one offset that pages every type (when has_next). */
    spotify_track_page_t tracks;
    spotify_album_page_t albums;
    spotify_artist_page_t artists;
    spotify_playlist_page_t playlists;
    spotify_show_page_t shows;
    spotify_episode_page_t episodes;
} spotify_search_result_t;

/** @name Destructors (NULL-safe, idempotent: the page is left empty). */
/**@{*/
void spotify_album_page_free(spotify_album_page_t *page);
void spotify_playlist_page_free(spotify_playlist_page_t *page);
void spotify_artist_page_free(spotify_artist_page_t *page);
void spotify_show_page_free(spotify_show_page_t *page);
void spotify_track_page_free(spotify_track_page_t *page);
void spotify_episode_page_free(spotify_episode_page_t *page);
void spotify_playlist_item_page_free(spotify_playlist_item_page_t *page);
void spotify_search_result_free(spotify_search_result_t *result);
/**@}*/

/**
 * @brief Parses a `--type` list: comma-separated `track`, `album`, `artist`, `playlist`, `show`,
 *        `episode` (lower case, no spaces, duplicates allowed).
 * @param text Untrusted list.
 * @param mask Receives the SPOTIFY_SEARCH_* bits on success; untouched otherwise.
 * @return true when every element is a known type and the list is not empty.
 */
bool spotify_parse_search_types(const char *text, uint32_t *mask);

/**
 * @brief Name of one SPOTIFY_SEARCH_* bit as Spotify spells it in `type=` (`"track"`, ...).
 * @return A static string, or NULL when `bit` is not exactly one known type.
 */
const char *spotify_search_type_name(uint32_t bit);

/**
 * @brief Checks a search query: 1 to SPOTIFY_SEARCH_QUERY_MAX bytes, no control characters
 *        (below 0x20, 0x7F) and at least one character that is not a space.
 */
bool spotify_search_query_valid(const char *query);

/**
 * @name Pure parsers
 * Each parses a complete response body (untrusted) into a page. The page is only filled on success
 * (and then owns its items); `err` receives the reason otherwise. Elements that cannot be used
 * (null entries, missing or malformed identifiers) are skipped, never fatal. `req_offset` and
 * `req_limit` are what was asked for and feed the pagination info.
 *
 * @return SPOTIFY_OK, or SPOTIFY_ERR_PROTOCOL for malformed JSON or an unexpected document shape.
 */
/**@{*/
spotify_status_t spotify_parse_albums_json(const char *json, size_t len, uint32_t req_offset, uint32_t req_limit,
                                           spotify_album_page_t *out, char *err, size_t err_cap);
spotify_status_t spotify_parse_playlists_json(const char *json, size_t len, uint32_t req_offset, uint32_t req_limit,
                                              spotify_playlist_page_t *out, char *err, size_t err_cap);
/** Followed artists: the page lives under the root key "artists" and is cursor-paginated. */
spotify_status_t spotify_parse_artists_json(const char *json, size_t len, uint32_t req_limit,
                                            spotify_artist_page_t *out, char *err, size_t err_cap);
spotify_status_t spotify_parse_shows_json(const char *json, size_t len, uint32_t req_offset, uint32_t req_limit,
                                          spotify_show_page_t *out, char *err, size_t err_cap);
spotify_status_t spotify_parse_album_tracks_json(const char *json, size_t len, uint32_t req_offset,
                                                 uint32_t req_limit, spotify_track_page_t *out, char *err,
                                                 size_t err_cap);
/** Playlist items: `items[].item` (2026), falling back to `items[].track` only when `item` is absent. */
spotify_status_t spotify_parse_playlist_items_json(const char *json, size_t len, uint32_t req_offset,
                                                   uint32_t req_limit, spotify_playlist_item_page_t *out,
                                                   char *err, size_t err_cap);
spotify_status_t spotify_parse_artist_albums_json(const char *json, size_t len, uint32_t req_offset,
                                                  uint32_t req_limit, spotify_album_page_t *out, char *err,
                                                  size_t err_cap);
spotify_status_t spotify_parse_show_episodes_json(const char *json, size_t len, uint32_t req_offset,
                                                  uint32_t req_limit, spotify_episode_page_t *out, char *err,
                                                  size_t err_cap);
/**
 * Search response: one paging object per requested type under `tracks`, `albums`, `artists`,
 * `playlists`, `shows` and `episodes`. A requested type that is missing is an empty page; when none
 * of the requested types is present the document is rejected. Null entries are skipped.
 * `types` are SPOTIFY_SEARCH_* bits. `has_next` is set when any type has more results and
 * `offset + limit` does not exceed SPOTIFY_SEARCH_MAX_OFFSET (a later page could not be requested).
 */
spotify_status_t spotify_parse_search_json(const char *json, size_t len, uint32_t types, uint32_t req_offset,
                                           uint32_t req_limit, spotify_search_result_t *out, char *err,
                                           size_t err_cap);

/**
 * Parses a `GET /v1/episodes/{id}` body for the show it belongs to. Search results carry no show, so this
 * is how the TUI finds the podcast of an episode. Fails (PROTOCOL) when the episode id, the show or its id
 * is missing or not Base62.
 */
spotify_status_t spotify_parse_episode_show_json(const char *json, size_t len, spotify_episode_show_t *out, char *err,
                                                 size_t err_cap);

/**
 * Parse the body of `GET /v1/artists/{id}`, `/v1/playlists/{id}` or `/v1/shows/{id}` into one entity. The
 * same item readers as the lists are used, so a playlist without `items` is `items_restricted`. PROTOCOL
 * (and `*out` zeroed) when the body is not an object or its `id` is missing or not Base62.
 */
spotify_status_t spotify_parse_artist_json(const char *json, size_t len, spotify_artist_t *out, char *err,
                                           size_t err_cap);
spotify_status_t spotify_parse_playlist_json(const char *json, size_t len, spotify_playlist_t *out, char *err,
                                             size_t err_cap);
spotify_status_t spotify_parse_show_json(const char *json, size_t len, spotify_show_t *out, char *err,
                                         size_t err_cap);
/**@}*/

/**
 * @brief Extracts the message of a Web API error body (`{"error":{"status":N,"message":"..."}}`)
 *        or of an OAuth one (`{"error":"code","error_description":"..."}`), sanitized.
 * @return true when a message was found; `err_buf` is emptied otherwise.
 */
bool spotify_parse_api_error(const char *json, size_t len, char *err_buf, size_t err_cap);

/**
 * @name Fetch functions
 * Each builds the request deterministically from the fixed API origin, the endpoint path and
 * explicit paging parameters, authenticates with `creds->access_token`, and on a 401 refreshes the
 * token exactly once (updating `creds` and the stored file) before retrying. Entity arguments accept
 * a raw Base62 id or `spotify:<type>:<id>` and are validated before they reach a URL.
 *
 * Failures: USAGE for an invalid id/limit/offset/cursor (nothing is sent); NETWORK for transport
 * errors, HTTP 5xx and an oversized body; PROTOCOL for 3xx (never followed), 401 after the retry,
 * 403, 404, 429 (the message carries the Retry-After seconds), and malformed JSON.
 */
/**@{*/
spotify_status_t spotify_api_get_albums(const spotify_config_t *cfg, spotify_credentials_t *creds, uint32_t limit,
                                        uint32_t offset, spotify_album_page_t *out, char *err, size_t err_cap);
spotify_status_t spotify_api_get_playlists(const spotify_config_t *cfg, spotify_credentials_t *creds, uint32_t limit,
                                           uint32_t offset, spotify_playlist_page_t *out, char *err, size_t err_cap);
/** @param after Optional cursor (Base62, 1..64 characters) from a previous page; NULL for the first. */
spotify_status_t spotify_api_get_artists(const spotify_config_t *cfg, spotify_credentials_t *creds, uint32_t limit,
                                         const char *after, spotify_artist_page_t *out, char *err, size_t err_cap);
spotify_status_t spotify_api_get_shows(const spotify_config_t *cfg, spotify_credentials_t *creds, uint32_t limit,
                                       uint32_t offset, spotify_show_page_t *out, char *err, size_t err_cap);
spotify_status_t spotify_api_get_album_tracks(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                              const char *album, uint32_t limit, uint32_t offset,
                                              spotify_track_page_t *out, char *err, size_t err_cap);
/** A 403 is reported with the Development Mode explanation and the `spotic play` alternative. */
spotify_status_t spotify_api_get_playlist_items(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                                const char *playlist, uint32_t limit, uint32_t offset,
                                                spotify_playlist_item_page_t *out, char *err, size_t err_cap);
/** Which `include_groups` the albums of an artist are asked with. Spotify no longer says which group an album
 *  belongs to (`album_group` was removed in February 2026), so the groups are told apart by asking twice. */
typedef enum {
    SPOTIFY_ALBUM_GROUPS_ALL = 0,   /**< No `include_groups`: every group (what the CLI shows). */
    SPOTIFY_ALBUM_GROUPS_OWN,       /**< `album,single,compilation`: the artist's own discography. */
    SPOTIFY_ALBUM_GROUPS_APPEARS_ON /**< `appears_on`: albums of other artists the artist appears on. */
} spotify_album_groups_t;

/** `limit` is capped at SPOTIFY_ARTIST_ALBUMS_MAX_LIMIT (Spotify's 2026 restriction). */
spotify_status_t spotify_api_get_artist_albums(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                               const char *artist, uint32_t limit, uint32_t offset,
                                               spotify_album_groups_t groups, spotify_album_page_t *out, char *err,
                                               size_t err_cap);
spotify_status_t spotify_api_get_show_episodes(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                               const char *show, uint32_t limit, uint32_t offset,
                                               spotify_episode_page_t *out, char *err, size_t err_cap);
/**
 * `GET /v1/search`: `query` is validated with spotify_search_query_valid() and percent-encoded;
 * `types` are SPOTIFY_SEARCH_* bits (non-empty); `limit` is 1..SPOTIFY_SEARCH_MAX_LIMIT and
 * `offset` 0..SPOTIFY_SEARCH_MAX_OFFSET (both checked here, USAGE on violation, nothing sent).
 * `market` is deliberately not sent: with a user token Spotify uses the account's country.
 */
spotify_status_t spotify_api_search(const spotify_config_t *cfg, spotify_credentials_t *creds, const char *query,
                                    uint32_t types, uint32_t limit, uint32_t offset, spotify_search_result_t *out,
                                    char *err, size_t err_cap);
/** `GET /v1/episodes/{id}`: the show of `episode` (id or URI). `market` is not sent, as for the search. */
spotify_status_t spotify_api_get_episode_show(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                              const char *episode, spotify_episode_show_t *out, char *err,
                                              size_t err_cap);
/**
 * `GET /v1/artists/{id}`, `/v1/playlists/{id}`, `/v1/shows/{id}`: one entity (id or URI, Base62-checked before
 * the path is built; `market` is not sent). A hidden playlist answers 403/404: see `cfg->error_info`.
 */
spotify_status_t spotify_api_get_artist(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                        const char *artist, spotify_artist_t *out, char *err, size_t err_cap);
spotify_status_t spotify_api_get_playlist(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                          const char *playlist, spotify_playlist_t *out, char *err, size_t err_cap);
spotify_status_t spotify_api_get_show(const spotify_config_t *cfg, spotify_credentials_t *creds, const char *show,
                                      spotify_show_t *out, char *err, size_t err_cap);
/**@}*/

#endif /* SPOTIC_SPOTIFY_API_H */
