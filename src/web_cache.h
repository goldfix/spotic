#ifndef SPOTIC_WEB_CACHE_H
#define SPOTIC_WEB_CACHE_H

/**
 * @file web_cache.h
 * @brief The lists the TUI downloads from the Web API, kept on disk so a later run does not ask Spotify again.
 *
 * One file per list, `<spotic-dir>/webcache/<kind>_<id>.json`, next to `library.json` (a backup is a copy of both).
 * The lists that are cached are the four detail lists of tui_web.h: the albums of an artist, the tracks of an
 * album, the items of a playlist and the episodes of a show. Search results, the lookups of the Add dialog and
 * errors never are, and the three root lists are the local library (library_store.h).
 *
 * A list is written as each page arrives, so a download that stops (a restart, a failure) is resumed from the file:
 * `has_next` and `next_offset` say where, `complete` says whether every item of `total` is there (a list cut short by a
 * cap is final but not complete), and the albums of an artist, which come in two series, add `series` and
 * `appears_total`. `total` is what Spotify reported with the first page: the views compare every later page with it,
 * and a file without `total` and `complete` (an older file) is refused and downloaded again.
 *
 * A file is a copy of what the Web API returned, nothing more: it is *untrusted* (the user may edit or damage it) and
 * it is *disposable*. A file that cannot be read or does not pass the checks of web_cache_from_json() is ignored
 * and the list is downloaded again; nothing here is ever fatal (unlike library.json, which is the user's own).
 * Every string passes through spotify_sanitize_copy(), every id must be Base62, URIs are rebuilt from the ids, and
 * a list never holds more than WEB_CACHE_MAX_ITEMS items.
 *
 * The module never prints and never touches the network. Writing is atomic (a sibling `.tmp`, then a rename) and
 * owner-only. When the directory holds more than WEB_CACHE_MAX_FILES files the oldest ones are removed.
 */

#include "spotify_api.h"
#include "tui_web.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WEB_CACHE_DIR_NAME "webcache"
#define WEB_CACHE_SCHEMA_VERSION 1
/** How long a downloaded list is trusted: 7 days for every kind (web_cache_ttl_s() is the one place to change). */
#define WEB_CACHE_TTL_S 604800U
#define WEB_CACHE_MAX_ITEMS 2000U
#define WEB_CACHE_FILE_MAX_BYTES (8U * 1024U * 1024U)
/** More files than this and the oldest are removed until WEB_CACHE_KEEP_FILES are left. */
#define WEB_CACHE_MAX_FILES 1000U
#define WEB_CACHE_KEEP_FILES 900U
/** A file saying it was downloaded more than this many seconds in the future is not believed (the clock went back). */
#define WEB_CACHE_FUTURE_SLACK_S 3600

/** Albums of an artist only: which of the two downloads (see tui_views.h) a partial file stopped in. */
typedef enum {
    WEB_CACHE_SERIES_NONE = 0,   /**< Not an albums list, or a list that is not partial. */
    WEB_CACHE_SERIES_OWN,        /**< Still in the artist's own albums: `items` are the pages so far, in arrival order. */
    WEB_CACHE_SERIES_APPEARS_ON  /**< In the albums the artist appears on: the own albums (sorted) come first, then the pages so far. */
} web_cache_series_t;

/** A cached list. `items` is a heap array of `count` elements of tui_web_item_size(kind) bytes. */
typedef struct {
    int64_t fetched_at;     /**< Unix time (seconds) when the first page was downloaded. */
    bool has_next;          /**< The list is partial: the next page starts at `next_offset`. */
    uint32_t next_offset;
    uint32_t total;         /**< The `total` Spotify reported for the list when it was downloaded (the base of the coherence check). */
    bool complete;          /**< Every item of `total` is here. false: partial (`has_next`) or cut short (a cap, an empty page). */
    uint32_t appears_total; /**< Albums of an artist only: the `total` of the "appears on" series (0 = not asked yet or none). */
    web_cache_series_t series; /**< Albums of an artist only, and only with `has_next`: where the download stopped. */
    void *items;
    size_t count;
} web_cache_list_t;

/** @brief True for the kinds that are cached on disk (the four detail lists). */
bool web_cache_kind_ok(tui_web_kind_t kind);

/** @brief Seconds a list of `kind` is trusted (0 for a kind that is not cached). */
uint32_t web_cache_ttl_s(tui_web_kind_t kind);

/** @brief `<spotic_dir>/webcache` into `out`. @return false when it does not fit or `spotic_dir` is empty. */
bool web_cache_dir_path(const char *spotic_dir, char *out, size_t cap);

/** @brief Frees `l->items` and clears `l` (NULL-safe, idempotent). */
void web_cache_list_free(web_cache_list_t *l);

/**
 * @brief Serializes a list. `l->items` is only read.
 * @return A malloc'ed, terminated document (release with free()) or NULL when out of memory, when `kind`/`id` are not
 *         cacheable or when `l->count` exceeds WEB_CACHE_MAX_ITEMS. `*out_len` receives its length.
 */
char *web_cache_to_json(tui_web_kind_t kind, const char *id, const web_cache_list_t *l, size_t *out_len);

/**
 * @brief Parses and validates a document for the list (`kind`, `id`).
 * @param out Receives the list on SPOTIFY_OK (the caller frees it); empty otherwise.
 * @param err Optional message (why the file was refused).
 * @return SPOTIFY_OK, or SPOTIFY_ERR_PROTOCOL when the document is not a valid cache file of that very list.
 */
spotify_status_t web_cache_from_json(const char *json, size_t len, tui_web_kind_t kind, const char *id,
                                     web_cache_list_t *out, char *err, size_t err_cap);

/**
 * @brief Reads the file of a list from `dir` (the webcache directory).
 * @param existed Optional: true when a file was there, whether valid or not.
 * @return SPOTIFY_OK with `*out` filled, or with `*existed == false` and an empty `*out` (count 0, items NULL) when
 *         there is no file; SPOTIFY_ERR_PROTOCOL for a file that is unreadable or invalid.
 */
spotify_status_t web_cache_load(const char *dir, tui_web_kind_t kind, const char *id, web_cache_list_t *out,
                                bool *existed, char *err, size_t err_cap);

/** Called by web_cache_visit() for each saved list; a non-zero return stops the walk. */
typedef int (*web_cache_visit_fn)(tui_web_kind_t kind, const char *id, void *ctx);

/**
 * @brief Calls `fn` for every file of `dir` that is a saved list (`<tag>_<Base62 id>.json`; other files are skipped),
 *        in no particular order. The files are not opened (see web_cache_load()). A directory that does not exist is
 *        an empty cache.
 * @return SPOTIFY_OK, SPOTIFY_ERR_USAGE (no directory or no callback) or SPOTIFY_ERR_PROTOCOL (the directory cannot be read).
 */
spotify_status_t web_cache_visit(const char *dir, web_cache_visit_fn fn, void *ctx);

/**
 * @brief Writes the file of a list into `dir` (created when needed) and trims the directory.
 * @return SPOTIFY_OK, or an error status (nothing was changed when it fails; a failure is not important: the list is
 *         just not cached).
 */
spotify_status_t web_cache_save(const char *dir, tui_web_kind_t kind, const char *id, const web_cache_list_t *l,
                                char *err, size_t err_cap);

#endif /* SPOTIC_WEB_CACHE_H */
