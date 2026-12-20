#ifndef SPOTIC_TUI_VIEWS_H
#define SPOTIC_TUI_VIEWS_H

/**
 * @file tui_views.h
 * @brief What the two panels show and how the user moves through it (Iteration 4.3): the in-memory
 *        cache of Web API lists and the navigation state machine of the four sections.
 *
 * Everything here is pure and single-threaded (the UI thread): no terminal, no network. The module
 * asks for data by queueing tui_web_request_t entries in an outbox that the main loop forwards to the
 * Web API worker (tui_web.h), and it consumes the worker's answers through tui_views_apply_result().
 *
 * Sections and levels:
 *  - Artists: 1 artists | 2 albums of the artist | 3 tracks of the album (the left panel then lists the
 *    albums of the artist).
 *  - Playlists: 1 playlists | 2 items of the playlist.
 *  - Podcasts: 1 shows | 2 episodes of the show.
 *  - Radio: 1 artists (Enter starts the artist's radio and stays on the list).
 * At level 1 both panels show the same list and share one cursor. From level 2 on the right panel starts
 * with a "Play all" row (index 0) where the section has one.
 *
 * Cache: datasets keyed by (kind, id), every page appended as it arrives. At most TUI_CACHE_DETAIL_CAP
 * detail lists are kept in memory (the least recently used is evicted first), each valid for the TTL of its kind
 * (web_cache_ttl_s(), 7 days today). When a cache directory is set (tui_views_set_cache_dir()) every
 * list that is downloaded is also saved there (web_cache.h) and opening a list that is not in memory reads it back
 * while it is younger than its TTL; an older copy is only used when Spotify cannot be asked (the dataset is then
 * `stale`). The three
 * root lists (artists, playlists, shows) are not fetched: they are the local library (library_store.h), loaded
 * by tui_views_load_library(), never evicted and never expired. The TTL is checked only when a view is (re)opened, so a list that expires
 * while it is on screen stays visible. Views refer to datasets by key, never by pointer, so an eviction
 * can never leave a dangling reference. A list on screen is never the least recently used one: Enter
 * marks the list it was pressed on as used before it creates the next one.
 *
 * Stale answers: every request has a unique `request_id` recorded in its dataset; an answer whose id does
 * not match (dataset reset, evicted, requested again) is dropped.
 */

#include "library_store.h"
#include "local_index.h"
#include "platform.h"
#include "spotify_api.h"
#include "tui_web.h"
#include "web_cache.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Sections of the left-hand menu. The search (tui_search.h) is not one: it sits on top of whichever is active. */
typedef enum {
    TUI_SECTION_ARTISTS = 0,
    TUI_SECTION_PLAYLISTS,
    TUI_SECTION_PODCASTS,
    TUI_SECTION_RADIO
} tui_section_t;

/** Which panel has the keyboard focus. The menu is not part of the Tab cycle. Also names a panel. */
typedef enum {
    TUI_FOCUS_LEFT = 0,
    TUI_FOCUS_RIGHT
} tui_focus_t;

/** Cursor moves. */
typedef enum {
    TUI_MOVE_UP = 0,
    TUI_MOVE_DOWN,
    TUI_MOVE_PAGE_UP,
    TUI_MOVE_PAGE_DOWN
} tui_move_t;

#define TUI_CACHE_DETAIL_CAP 32U       /**< Album/track/item/episode lists kept in memory. */
#define TUI_CACHE_ROOT_CAP 3U          /**< The artists, playlists and shows lists (never evicted). */
#define TUI_LIST_MAX_ITEMS 2000U       /**< A list never grows beyond this many items. */
#define TUI_PRELOAD_MARGIN 3U          /**< Next page is requested when the cursor is this close to the end. */
/** A list whose `total` changes while it downloads is started again from zero, at most this many times. */
#define TUI_LIST_MAX_RESTARTS 2U
/** Albums an artist "appears on" that are kept, after the artist's own ones (they can be thousands). */
#define TUI_ALBUMS_APPEARS_MAX 500U
#define TUI_VIEWS_OUTBOX_CAP 8U
#define TUI_VIEWS_NOTICE_CAP 160U
#define TUI_MAX_LEVELS 3U
/** `tui_nav_t::open_idx` of an entity that is not (or not yet) in the list shown on the left. */
#define TUI_IDX_NONE ((size_t)-1)
/** Pages are loaded on their own to reach a wanted item (see tui_nav_t::want_id) up to this many items. */
#define TUI_WANT_MAX_ITEMS 300U

/** Where a dataset stands. */
typedef enum {
    TUI_DS_LOADING = 0, /**< First page requested. */
    TUI_DS_READY,       /**< At least the first page arrived (more may be on the way). */
    TUI_DS_ERROR        /**< The first page failed: `error` says why; Enter retries. */
} tui_ds_state_t;

/** One cached list. `items` holds `count` elements of tui_web_item_size(kind) bytes. */
typedef struct {
    tui_web_kind_t kind;
    char id[SPOTIFY_ID_CAP];
    tui_ds_state_t state;
    unsigned char *items;
    size_t count;
    size_t capacity;
    bool has_next;
    uint32_t next_offset;
    uint32_t total;      /**< `total` of the list as the first page of this download reported it: every later page must agree. */
    bool has_total;      /**< `total` is known (Spotify sent it); without it the list cannot be checked, so no partial copy is saved. */
    bool truncated;      /**< Spotify has more items than were taken (the 2000 cap, an empty page): the list is never `complete`. */
    unsigned restarts;   /**< Times this download started over because `total` changed (at most TUI_LIST_MAX_RESTARTS). */
    bool play_only;      /**< The items of a playlist are not readable (HTTP 403 or 404): play-only. */
    bool loading_more;        /**< A page after the first one is in flight. */
    uint64_t inflight_id;     /**< request_id awaited, 0 when none. */
    uint32_t *orig;           /**< Artists list only: where each item stood in the order Spotify sent it (capacity >= `count`). */
    /* The albums of an artist are never shown page by page: every page goes to `stage`, and when a series is
     * complete the staged albums are sorted (see tui_views_starts_group()) and moved into `items`; `has_next`
     * stays false, the views ask for the next page by themselves. */
    unsigned char *stage;
    size_t stage_count;
    size_t stage_cap;
    spotify_album_groups_t series; /**< Series being loaded: OWN, then APPEARS_ON; SPOTIFY_ALBUM_GROUPS_ALL = none (done, or not an albums list). */
    uint32_t own_total;       /**< Albums: `total` of the artist's own series (known once that series started: see `own_has_total`). */
    bool own_has_total;
    uint32_t appears_total;   /**< Albums: `total` of the "appears on" series once it is done (the baseline of the series being loaded is `total`). */
    bool reloading;           /**< Albums, after `E`: `items` is still the old list; the new one (both series) is staged and replaces it when whole. */
    size_t stage_own;         /**< Albums, while reloading: how many staged albums belong to the own series (0 otherwise). */
    uint64_t loaded_at_ms;    /**< When the first page arrived (TTL; the albums of an artist: the last page). */
    uint64_t aged_ms;         /**< Age of a list read from disk when it was read: it counts against the TTL. */
    int64_t fetched_s;        /**< Unix time of the first page (0 = not yet); what the disk copy is dated with. */
    bool stale;               /**< Shown from an expired disk copy because Spotify could not be asked: never fresh, never saved. */
    bool defer_save;          /**< A forced reload: nothing is written until the whole list is here (the old copy stays meanwhile). */
    char name[SPOTIFY_NAME_CAP]; /**< Albums of an artist: the artist's name, for the messages about its download ("" otherwise). */
    uint64_t last_used;       /**< LRU stamp. */
    char error[TUI_WEB_ERROR_CAP];
} tui_dataset_t;

/** All cached lists. Slots are filled in no particular order. */
typedef struct {
    tui_dataset_t *slots[TUI_CACHE_DETAIL_CAP + TUI_CACHE_ROOT_CAP];
    uint64_t tick;
} tui_cache_t;

/** Cursor of one panel. `selected` counts the "Play all" row when the panel has one. */
typedef struct {
    size_t selected;
    size_t scroll_top; /**< First visible item (an item index, not counting "Play all"). */
} tui_cursor_t;

/** Navigation state of one section. */
typedef struct {
    unsigned level;                           /**< 1..3 (Artists), 1..2 (Playlists, Podcasts), 1 (Radio). */
    tui_cursor_t cur[TUI_MAX_LEVELS][2];      /**< [level - 1][panel]. */
    size_t open_idx[2];                       /**< Index (in the list of that level) of the opened entity, or TUI_IDX_NONE. */
    char open_id[2][SPOTIFY_ID_CAP];
    char open_name[2][SPOTIFY_NAME_CAP];
    bool open_restricted;                     /**< The opened playlist reports its items as not readable. */
    char want_id[SPOTIFY_ID_CAP];             /**< Item to put the right cursor on once its list is loaded (a track or an episode). */
} tui_nav_t;

/** What tui_views_open() opens. */
typedef enum {
    TUI_OPEN_ARTIST = 0, /**< Artists, level 2: the albums of `id`. */
    TUI_OPEN_ALBUM,      /**< Artists, level 3: the tracks of album `id` under artist `artist_id`. */
    TUI_OPEN_PLAYLIST,   /**< Playlists, level 2. */
    TUI_OPEN_SHOW        /**< Podcasts, level 2. */
} tui_open_kind_t;

/** An entity found elsewhere (the search) to be shown in its place of the library. */
typedef struct {
    tui_open_kind_t kind;
    char id[SPOTIFY_ID_CAP];
    char name[SPOTIFY_NAME_CAP];
    char artist_id[SPOTIFY_ID_CAP];    /**< TUI_OPEN_ALBUM: the artist the album is listed under. */
    char artist_name[SPOTIFY_NAME_CAP];
    bool restricted;                   /**< TUI_OPEN_PLAYLIST: its items are not readable (Development Mode). */
    char want_id[SPOTIFY_ID_CAP];      /**< Track or episode to put the cursor on (may be empty). */
    bool local;                        /**< The lists come from the saved copies of any age (the local search): an old copy is used, not asked again. */
} tui_open_target_t;

/** What a panel shows at the current level. */
typedef struct {
    bool valid;               /**< false when `section` is not a valid one. */
    tui_web_kind_t kind;      /**< Dataset shown. */
    char id[SPOTIFY_ID_CAP];  /**< Its entity id (empty for the root lists). */
    bool play_all;            /**< Row 0 is "Play all". */
    const char *play_type;    /**< "artist", "album" or "playlist" when `play_all`. */
    char play_id[SPOTIFY_ID_CAP];
    const char *title;        /**< Title of a left panel ("Artists", "Albums", ...). */
} tui_panel_desc_t;

/** The views. Treat the members as read-only outside tui_views.c (the renderer reads them). */
typedef struct {
    tui_cache_t cache;
    tui_nav_t nav[4];                         /**< Artists, Playlists, Podcasts, Radio. */
    bool artists_sorted;                      /**< The artists list (Artists and Radio) is in A-Z order (the default) instead of the library order. */
    char radio_id[SPOTIFY_ID_CAP];            /**< Artist whose radio was started from the Radio section. */
    char radio_name[SPOTIFY_NAME_CAP];
    unsigned cols;
    unsigned rows;
    uint64_t next_request_id;
    tui_web_request_t outbox[TUI_VIEWS_OUTBOX_CAP];
    unsigned outbox_count;
    char notice[TUI_VIEWS_NOTICE_CAP];        /**< A short message for the user (taken with tui_views_take_notice()). */
    char cache_dir[SPOTIC_PATH_CAP];          /**< Where the lists are kept on disk; empty = nowhere (unit tests). */
    li_index_t index;                         /**< The local search index: built at the first search, dropped whenever a list is saved or the library changes. */
    bool index_held;                          /**< The popup of the local search is open: a drop waits for it to close (tui_views_index_hold()). */
    bool index_stale;                         /**< A drop came while the index was held: it happens at the release. */
    bool open_any_age;                        /**< Only while tui_views_open() runs with a `local` target: a saved copy of any age is good. */
} tui_views_t;

/* ------------------------------------------------------------------- cache */

/** @brief Finds a dataset without touching its LRU stamp or checking its age (NULL when absent). */
tui_dataset_t *tui_cache_peek(const tui_cache_t *cache, tui_web_kind_t kind, const char *id);

/** @brief Like tui_cache_peek() but marks the dataset as used now. */
tui_dataset_t *tui_cache_get(tui_cache_t *cache, tui_web_kind_t kind, const char *id);

/**
 * @brief Creates an empty LOADING dataset, replacing any with the same key and evicting the least
 *        recently used detail list when TUI_CACHE_DETAIL_CAP is reached.
 * @return The dataset (owned by the cache), or NULL when out of memory.
 */
tui_dataset_t *tui_cache_create(tui_cache_t *cache, tui_web_kind_t kind, const char *id, uint64_t now_ms);

/** @brief True when `ds` may be shown again without a new request: LOADING, or READY and younger than the TTL
 *         (a root list, the local library, is always fresh). */
bool tui_cache_fresh(const tui_dataset_t *ds, uint64_t now_ms);

/**
 * @brief Appends `n` items (elements of tui_web_item_size(ds->kind) bytes), never growing a list past
 *        TUI_LIST_MAX_ITEMS (the excess is dropped and `has_next` cleared by the caller's page logic).
 * @return 0 on success, -1 when out of memory (nothing appended).
 */
int tui_dataset_append(tui_dataset_t *ds, const void *items, size_t n);

/** @brief Frees every dataset. */
void tui_cache_free(tui_cache_t *cache);

/**
 * @brief True when item `index` of `ds` is an album that starts a group (Albums, Singles, Compilations, then the
 *        albums the artist only appears on) other than the one of the item before it: the table draws a separator
 *        line above it, and the views count that line. False for any other list, for index 0 and out of range.
 *        The albums list is sorted by that group, then by release date, newest first.
 */
bool tui_views_starts_group(const tui_dataset_t *ds, size_t index);

/** @brief Number of datasets currently stored. */
size_t tui_cache_count(const tui_cache_t *cache);

/* ------------------------------------------------------------------- views */

/**
 * @brief Resets `v` for a terminal of `cols` x `rows`. The three root lists start empty and READY (they are the
 *        local library, see tui_views_load_library()): nothing is requested from the Web API.
 */
void tui_views_init(tui_views_t *v, unsigned cols, unsigned rows, uint64_t now_ms);

/**
 * @brief Fills (or, after a sync, refreshes) the Artists, Playlists and Podcasts lists from the library.
 *
 * The lists shown are updated where they stand and new library entries are appended, so every cursor and every
 * opened entity keeps pointing at the same item; the A-Z order is applied again when it is on. Between two calls
 * the library may only have grown (sync, add) or lost an entry that tui_views_remove_root_item() took off the
 * lists too. It is copied: `lib` need not outlive the call.
 */
void tui_views_load_library(tui_views_t *v, const library_store_t *lib, uint64_t now_ms);

/**
 * @brief The entry of the root list that `focus` is on, when the user may remove it: level 1 (either panel), or
 *        level 2 with the focus on the left panel (which then shows the list). False anywhere else (the right
 *        panel of level 2, level 3, Radio, an empty list).
 * @param index Receives its position in the list shown (may be NULL).
 */
bool tui_views_root_selection(const tui_views_t *v, tui_section_t section, tui_focus_t focus, size_t *index, char *id,
                              size_t id_cap, char *name, size_t name_cap);

/** @brief Position of the entry `id` in the root list of `section`. @return false when it is not listed. */
bool tui_views_find_root(const tui_views_t *v, tui_section_t section, const char *id, size_t *index);

/**
 * @brief Level 1 only: puts the cursor of both panels on the entry `id` of the root list of `section` (centred
 *        when the list scrolls). @return false when `id` is not listed or the section is not at level 1.
 */
bool tui_views_select_root_id(tui_views_t *v, tui_section_t section, const char *id);

/**
 * @brief Takes entry `index` out of the root list of `section` (the app removes it from the library first) and
 *        moves every index that pointed into the list: the cursors stay on their row (now the next entry), the
 *        opened entity and the Radio list follow their items. When the removed entry is the one opened at level 2
 *        the section goes back to level 1 and `*focus` becomes the left panel. A removed Radio artist is forgotten.
 * @return false when `section` has no root list or `index` is out of range.
 */
bool tui_views_remove_root_item(tui_views_t *v, tui_section_t section, size_t index, tui_focus_t *focus);

/**
 * @brief Sets the directory of the on-disk copies of the detail lists (web_cache_dir_path()); "" or NULL = none.
 *        Reading and writing there are best effort: a missing, damaged or unwritable file only means the list is
 *        downloaded (or not kept).
 */
void tui_views_set_cache_dir(tui_views_t *v, const char *dir);

/**
 * @brief Cach(E): downloads again the list of the right panel, ignoring both the memory and the disk copy. The
 *        old copy on disk stays until the new list is complete, and is shown (as stale) if Spotify cannot answer.
 *        Nothing happens (but a notice) at level 1, where the lists are the local library (Y syncs them), for a
 *        playlist whose items cannot be listed and while that list is still loading.
 * @return true when the picture changed (also for a notice).
 */
bool tui_views_refresh(tui_views_t *v, tui_section_t section, uint64_t now_ms);

/**
 * @brief True when the albums of another artist are still downloading (and a notice says so).
 *
 * Only one artist's albums are downloaded at a time: while they are in flight no other artist is opened, copy or not,
 * so Spotify is never asked for a second list meanwhile. `artist_id` is the artist about to be opened; its own albums
 * never count as busy (it can be opened again).
 */
bool tui_views_albums_busy(tui_views_t *v, const char *artist_id);

/** @brief Frees the cache. */
void tui_views_free(tui_views_t *v);

/** @brief True when the local search index exists (it is dropped by every saved list and every change of the library). */
bool tui_views_index_ready(const tui_views_t *v);

/**
 * @brief Builds the local search index from the root lists (the library) and the lists saved in the cache directory
 *        (li_index_build()). Blocks until it is done; the previous index, if any, is replaced.
 * @return true when the index is ready (it may be partial: `index.truncated`).
 */
bool tui_views_index_build(tui_views_t *v);

/**
 * @brief Drops the local search index (a later search builds it again). Idempotent. While the index is held (the
 *        popup is open) the drop waits for the release, so the index is never built again under the popup.
 */
void tui_views_index_drop(tui_views_t *v);

/** @brief `hold` true while the popup of the local search is open; false releases it (a drop that waited happens then). */
void tui_views_index_hold(tui_views_t *v, bool hold);

/** @brief New terminal size: scrolling is recomputed and missing pages are requested. */
void tui_views_resize(tui_views_t *v, tui_section_t section, unsigned cols, unsigned rows);

/** @brief Navigation state of `section`. */
const tui_nav_t *tui_views_nav(const tui_views_t *v, tui_section_t section);

/** @brief Describes what `panel` shows at the current level of `section`. */
bool tui_views_panel(const tui_views_t *v, tui_section_t section, tui_focus_t panel, tui_panel_desc_t *out);

/** @brief Number of selectable rows of `panel` (items plus "Play all"). */
size_t tui_views_rows(const tui_views_t *v, tui_section_t section, tui_focus_t panel);

/**
 * @brief Text of the first header line: "Artists", "<Artist> / Albums", "Radio / <Name>", ...
 */
void tui_views_title(const tui_views_t *v, tui_section_t section, char *out, size_t cap);

/**
 * @brief Switches to level 1 of `section` (cursors of level 1 are kept). The root lists are the local library:
 *        nothing is requested.
 * @return true when the picture changed.
 */
bool tui_views_select_section(tui_views_t *v, tui_section_t section, uint64_t now_ms);

/**
 * @brief Moves the cursor of the focused panel and requests the next page when it gets close to the end
 *        of what is loaded (never plays anything, never goes to the network by itself otherwise).
 * @return true when the cursor or the scroll position changed (at level 1 both panels move together).
 */
bool tui_views_move(tui_views_t *v, tui_section_t section, tui_focus_t focus, tui_move_t move);

/**
 * @brief Enter on the cursor of the focused panel: opens the next level, retries a failed list, or asks for
 *        playback.
 *
 * @param focus In/out: the panel that gets the focus afterwards.
 * @param out_uri Receives the Spotify URI to play when true is returned.
 * @param uri_cap Capacity of `out_uri`.
 * @return true when `out_uri` holds a URI to send to Soloist.
 */
bool tui_views_enter(tui_views_t *v, tui_section_t section, tui_focus_t *focus, uint64_t now_ms, char *out_uri,
                     size_t uri_cap);

/**
 * @brief Switches the artists list (shared by Artists and Radio) between Spotify's order and A-Z order (names
 *        compared without regard to the case of ASCII letters; other characters by their bytes, so accented
 *        letters follow "z"). Every cursor that points into the list follows its artist. The whole list is
 *        loaded in the background (see tui_views_select_section()), and each page that arrives is placed
 *        in the chosen order.
 * @param section The section on screen (Artists or Radio): its cursors are centred on the artist they hold.
 * @return true (the picture changed).
 */
bool tui_views_toggle_artist_order(tui_views_t *v, tui_section_t section);

/**
 * @brief Esc: goes up one level. The cursors return to what was open (the artist on the left, at level 2 also
 *        the album on the right). Returns false at level 1.
 */
bool tui_views_back(tui_views_t *v, tui_section_t section, tui_focus_t *focus);

/**
 * @brief Shows `target` in its section as if the user had navigated there: the section's level becomes 2 (3 for
 *        an album), the opened entity is remembered, its lists are requested and the right panel gets the focus.
 *
 * The entity does not have to be in the list shown on the left (a search finds artists that are not followed):
 * the opened index is then TUI_IDX_NONE (nothing is highlighted on the left, Esc still goes up level by level)
 * and it resolves by itself if the list shows up later. `want_id` puts the right cursor on that item as soon
 * as its list has it (loading more pages meanwhile, up to TUI_WANT_MAX_ITEMS items).
 *
 * @return The section that now shows it.
 */
tui_section_t tui_views_open(tui_views_t *v, const tui_open_target_t *target, tui_focus_t *focus, uint64_t now_ms);

/** @brief Returns a fresh request id (never 0). */
uint64_t tui_views_new_request_id(tui_views_t *v);

/** @brief Queues a request (with its id already set) for the worker. False when the outbox is full. */
bool tui_views_push_request(tui_views_t *v, const tui_web_request_t *req);

/** @brief Pops the oldest request waiting to be sent to the Web API worker. */
bool tui_views_take_request(tui_views_t *v, tui_web_request_t *out);

/** @brief The worker could not take `req` (queue full): the dataset shows an error instead of loading forever. */
void tui_views_request_failed(tui_views_t *v, const tui_web_request_t *req);

/**
 * @brief Merges an answer of the Web API worker into the cache.
 *
 * The caller still owns `res` (and frees it). An answer that does not match the request its dataset is
 * waiting for is ignored. May queue the next page when the viewport is not full yet.
 *
 * @return true when the picture may have changed.
 */
bool tui_views_apply_result(tui_views_t *v, tui_section_t section, const tui_web_result_t *res, uint64_t now_ms);

/** @brief Copies (and clears) the pending notice; returns false when there was none. */
bool tui_views_take_notice(tui_views_t *v, char *out, size_t cap);

/**
 * @brief Lines available to the items of `panel` (the viewport), 0 when the terminal is too small.
 */
unsigned tui_views_viewport_lines(const tui_views_t *v, tui_section_t section, tui_focus_t panel);

#endif /* SPOTIC_TUI_VIEWS_H */
