#ifndef SPOTIC_SPOTIFY_BROWSE_H
#define SPOTIC_SPOTIFY_BROWSE_H

/**
 * @file spotify_browse.h
 * @brief Command-line presentation of the Spotify Web API plane: auth commands and library views.
 *
 * A thin layer over spotify_auth and spotify_api (which never print): it resolves the client id,
 * prints the login guidance, formats text tables or `--json` documents and maps statuses onto the
 * shared exit codes (exit_codes.h). Every handler returns the process exit code. The caller
 * (main.c) must have initialized the HTTP client with http_client_global_init().
 *
 * stdout carries only the requested data; every diagnostic goes to stderr.
 */

#include <stdbool.h>
#include <stdint.h>

/** Arguments of the browse and drill-down commands, already validated by main.c. */
typedef struct {
    const char *data_dir;   /**< Directory holding web_auth.json. */
    uint32_t timeout_ms;    /**< Timeout of every HTTP request. */
    uint32_t limit;         /**< Page size (1..50, or 1..10 for artist-albums). */
    uint32_t offset;        /**< Offset (offset-paginated commands). */
    const char *after;      /**< Cursor of `artists`; NULL for the first page. */
    const char *target;     /**< Entity id or canonical URI of the drill-down commands. */
    bool json;              /**< Emit a JSON document instead of the text table. */
} spotify_browse_args_t;

/** Arguments of the `search` command, already validated by main.c. */
typedef struct {
    const char *data_dir; /**< Directory holding web_auth.json. */
    uint32_t timeout_ms;  /**< Timeout of every HTTP request. */
    const char *query;    /**< Search text (spotify_search_query_valid()). */
    uint32_t types;       /**< SPOTIFY_SEARCH_* bits. */
    uint32_t limit;       /**< Results per type (1..10). */
    uint32_t offset;      /**< Offset shared by every type (0..1000). */
    bool json;            /**< Emit a JSON document instead of the text sections. */
} spotify_search_args_t;

/** Arguments of the auth commands. */
typedef struct {
    const char *data_dir;   /**< Directory holding web_auth.json. */
    uint32_t timeout_ms;    /**< auth-login: callback wait. Other commands: HTTP timeout. */
    const char *client_id;  /**< auth-login: --client-id / SPOTIC_CLIENT_ID, or NULL to ask. */
    bool use_stdin;         /**< auth-login: read the client id from stdin, without a prompt. */
    uint16_t redirect_port; /**< auth-login: loopback port of the redirect URI. */
    bool json;              /**< auth-status: JSON output. */
} spotify_auth_args_t;

/** @name Authentication commands. @return Process exit code. */
/**@{*/
int spotify_cmd_auth_login(const spotify_auth_args_t *args);
int spotify_cmd_auth_status(const spotify_auth_args_t *args);
int spotify_cmd_auth_logout(const spotify_auth_args_t *args);
/**@}*/

/** @name Library views and drill-downs. @return Process exit code. */
/**@{*/
int spotify_cmd_albums(const spotify_browse_args_t *args);
int spotify_cmd_playlists(const spotify_browse_args_t *args);
int spotify_cmd_artists(const spotify_browse_args_t *args);
int spotify_cmd_shows(const spotify_browse_args_t *args);
int spotify_cmd_album_tracks(const spotify_browse_args_t *args);
int spotify_cmd_playlist_items(const spotify_browse_args_t *args);
int spotify_cmd_artist_albums(const spotify_browse_args_t *args);
int spotify_cmd_show_episodes(const spotify_browse_args_t *args);
/**@}*/

/**
 * @brief `search`: one section per requested type (tracks, albums, artists, playlists, shows,
 *        episodes), each row ending with the canonical URI, or a JSON document with `--json`.
 * @return Process exit code.
 */
int spotify_cmd_search(const spotify_search_args_t *args);

/** @brief Formats a duration as `MM:SS`, or `H:MM:SS` from one hour up (`out` of at least 16 bytes). */
void spotify_format_duration(uint32_t duration_ms, char *out, unsigned out_cap);

#endif /* SPOTIC_SPOTIFY_BROWSE_H */
