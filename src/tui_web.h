#ifndef SPOTIC_TUI_WEB_H
#define SPOTIC_TUI_WEB_H

/**
 * @file tui_web.h
 * @brief The Web API worker of the TUI (Iteration 4.3): one thread that runs every HTTPS request.
 *
 * `http_client.c` owns a single libcurl handle, so after the preflight this worker is the only thread
 * allowed to call `spotify_api_*` / `spotify_auth_*`. The UI thread posts small requests
 * (tui_web_post()) and later collects the answers (tui_web_take_result()); nothing here blocks it and
 * nothing here prints. Every request carries a `request_id` that comes back unchanged, so the UI can
 * discard an answer that no longer matches what it is waiting for.
 *
 * Credentials live only inside the thread: they are loaded (and refreshed when they are about to
 * expire) on the first request and wiped with spotify_credentials_wipe() on every way out.
 *
 * The worker also paces itself: between two requests to Spotify (the token refresh counts as one) at least `min_gap_ms`
 * pass, whoever asked for them (the pages of a long list, a sync, a key pressed twice), so a burst can never trip
 * Spotify's rate limit. The first request after a pause goes out at once; the wait ends early when the worker is
 * stopped. Answers given locally (see below) are not requests and are not delayed.
 *
 * After an HTTP 429 the worker stops sending for the whole advertised `Retry-After` (already capped at
 * SPOTIC_MAX_RETRY_AFTER_S, 24 hours, by the header parser), for every kind of request: requests posted meanwhile
 * are answered at once with a "rate limit" error that says how long is left, so a key held down, or a retry after a
 * few minutes, cannot hammer Spotify and renew the penalty.
 *
 * tui_web_stop() aborts a transfer in progress (http_client_set_abort_check()), so quitting never has
 * to wait for a slow answer longer than libcurl's next progress poll (about a second).
 */

#include "platform_thread.h"
#include "spotify_api.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TUI_WEB_QUEUE_CAP 16U
#define TUI_WEB_RESULT_CAP 8U
#define TUI_WEB_ERROR_CAP 256U
/** Default pause between the end of a request to Spotify and the start of the next one (any kind of request). */
#define TUI_WEB_MIN_GAP_MS 10000U
/** Largest pause that can be asked for (SPOTIC_WEB_MIN_GAP_MS). */
#define TUI_WEB_MIN_GAP_MAX_MS 60000U

/** What a request fetches. */
typedef enum {
    TUI_WEB_ARTISTS = 0,   /**< Followed artists (cursor pages; `id` empty). */
    TUI_WEB_ARTIST_ALBUMS, /**< Albums of artist `id`. */
    TUI_WEB_ALBUM_TRACKS,  /**< Tracks of album `id`. */
    TUI_WEB_PLAYLISTS,     /**< The user's playlists (`id` empty). */
    TUI_WEB_PLAYLIST_ITEMS,/**< Items of playlist `id`. */
    TUI_WEB_SHOWS,         /**< Saved shows (`id` empty). */
    TUI_WEB_SHOW_EPISODES, /**< Episodes of show `id`. */
    TUI_WEB_SEARCH,        /**< Search for `query` (all six types, `offset`); never cached, see tui_search.h. */
    TUI_WEB_EPISODE_SHOW,  /**< The show of episode `id` (a search result does not say). */
    TUI_WEB_GET_ARTIST,    /**< One artist `id` (the Add dialog asking for its name). */
    TUI_WEB_GET_PLAYLIST,  /**< One playlist `id`. */
    TUI_WEB_GET_SHOW,      /**< One show `id`. */
    TUI_WEB_KIND_COUNT
} tui_web_kind_t;

/** One page to fetch. */
typedef struct {
    uint64_t request_id;
    tui_web_kind_t kind;
    char id[SPOTIFY_ID_CAP];    /**< Entity id (Base62); empty for the three root lists. */
    uint32_t offset;            /**< First item (every kind except TUI_WEB_ARTISTS). */
    char after[SPOTIFY_ID_CAP]; /**< Cursor of TUI_WEB_ARTISTS (empty for the first page). */
    spotify_album_groups_t groups; /**< TUI_WEB_ARTIST_ALBUMS only: which `include_groups` (0 = none: every group). */
    char query[SPOTIFY_SEARCH_QUERY_MAX + 1U]; /**< TUI_WEB_SEARCH only: the (untrusted) query text. */
} tui_web_request_t;

/**
 * The answer to one request. When `status` is SPOTIFY_OK the matching member of `page` owns a heap
 * array of items: release it with tui_web_result_free().
 */
typedef struct {
    uint64_t request_id;
    tui_web_kind_t kind;
    char id[SPOTIFY_ID_CAP];
    uint32_t offset;
    char after[SPOTIFY_ID_CAP];
    spotify_status_t status;
    long http_status;         /**< HTTP status of a failed answer (403, 429, ...); 0 when none. */
    uint32_t retry_after_s;   /**< Seconds to wait after a 429. */
    char error[TUI_WEB_ERROR_CAP];
    union {
        spotify_artist_page_t artists;
        spotify_album_page_t albums;
        spotify_track_page_t tracks;
        spotify_playlist_page_t playlists;
        spotify_playlist_item_page_t items;
        spotify_show_page_t shows;
        spotify_episode_page_t episodes;
        spotify_search_result_t search;
        spotify_episode_show_t episode_show;
        spotify_artist_t artist;     /**< TUI_WEB_GET_ARTIST (no heap: nothing to free). */
        spotify_playlist_t playlist; /**< TUI_WEB_GET_PLAYLIST. */
        spotify_show_t show;         /**< TUI_WEB_GET_SHOW. */
    } page;
} tui_web_result_t;

/** The worker. Treat as opaque; start with tui_web_start(), end with tui_web_stop(). */
typedef struct {
    spotify_config_t config;
    spotify_error_info_t error_info;
    platform_mutex_t mutex;
    platform_cond_t cond;
    platform_thread_t thread;
    uint32_t min_gap_ms;
    bool started;
    bool stop; /* under mutex */
    tui_web_request_t queue[TUI_WEB_QUEUE_CAP];
    unsigned queue_head;
    unsigned queue_count;
    tui_web_result_t results[TUI_WEB_RESULT_CAP];
    unsigned result_head;
    unsigned result_count;
} tui_web_t;

/** @brief Bytes of one item of `kind` (0 for an invalid kind). */
size_t tui_web_item_size(tui_web_kind_t kind);

/**
 * @brief Items asked per page: SPOTIFY_ARTIST_ALBUMS_MAX_LIMIT for artist albums, SPOTIFY_SEARCH_DEFAULT_LIMIT
 *        (per type) for a search, SPOTIFY_MAX_LIMIT otherwise.
 */
uint32_t tui_web_page_limit(tui_web_kind_t kind);

/**
 * @brief Pagination info and item array of a successful result of a list kind.
 * @return false when `res` failed, or is a search or an episode lookup (their payloads are not one list), or
 *         `kind` is invalid; the outputs are untouched then.
 */
bool tui_web_result_page(const tui_web_result_t *res, const spotify_page_info_t **info, const void **items);

/** @brief Frees the page of `res` and clears it (NULL-safe, idempotent). */
void tui_web_result_free(tui_web_result_t *res);

/**
 * @brief Starts the thread.
 * @param w Worker (initialised here).
 * @param config Web API configuration, copied. Its `error_info` is replaced by the worker's own.
 * @param min_gap_ms Pause between two requests to Spotify (TUI_WEB_MIN_GAP_MS; 0 = none, for tests); values above
 *        TUI_WEB_MIN_GAP_MAX_MS are cut to it.
 * @return 0 on success, -1 when the thread cannot be created.
 */
int tui_web_start(tui_web_t *w, const spotify_config_t *config, uint32_t min_gap_ms);

/**
 * @brief Queues a request.
 * @return 0 queued, -1 when the queue is full, the request is invalid (kind, over-long id or query) or the worker
 *         is not running.
 */
int tui_web_post(tui_web_t *w, const tui_web_request_t *req);

/**
 * @brief Takes the oldest finished answer, if any (never blocks).
 * @param out Receives it (the caller must tui_web_result_free() it).
 * @return true when `*out` was filled.
 */
bool tui_web_take_result(tui_web_t *w, tui_web_result_t *out);

/**
 * @brief Stops the worker: aborts a transfer in progress, joins the thread, frees unread answers.
 *        Idempotent; the credentials were already wiped by the thread.
 */
void tui_web_stop(tui_web_t *w);

#endif /* SPOTIC_TUI_WEB_H */
