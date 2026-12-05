#ifndef SPOTIC_TUI_SEARCH_H
#define SPOTIC_TUI_SEARCH_H

/**
 * @file tui_search.h
 * @brief The integrated search of the TUI (Iteration 4.4): the text box and the scrollable results.
 *
 * Search is not a section: `tui_app_t::section` keeps naming the section underneath, and this state sits
 * beside it. It has three modes:
 *  - OFF: nothing is drawn, no key is taken.
 *  - INPUT: the user types in the `Search:` box (every printable key is text, the global shortcuts are off).
 *  - RESULTS: the results of one query are listed, grouped by type, in a flat list of lines
 *    (heading, items, blank) that the cursor walks item by item (headings are never selectable), ending with
 *    a `[ Load more results ]` row when Spotify has a next page.
 *
 * Everything here is pure and single-threaded (the UI thread): no terminal, no network. A request is handed
 * back as a tui_web_request_t that the caller queues (the answer comes back through
 * tui_search_apply_result()); the query text is checked with spotify_search_query_valid() before any request
 * is built, and percent-encoded later by spotify_api_search().
 *
 * What Enter does on a result is decided by tui_search_enter(): open the item in its place of the library
 * (a track or an album: its album under its artist; an artist: its albums; a playlist; a podcast), look up
 * the podcast of an episode (the results do not say), play it when the ids needed to open it are missing,
 * or load the next page.
 */

#include "platform_tui.h"
#include "spotify_api.h"
#include "tui_views.h"
#include "tui_web.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TUI_SEARCH_TYPES 6U
#define TUI_SEARCH_NOTICE_CAP 160U

/** Result types, in display order. */
typedef enum {
    TUI_SR_TRACKS = 0,
    TUI_SR_ARTISTS,
    TUI_SR_ALBUMS,
    TUI_SR_PLAYLISTS,
    TUI_SR_SHOWS,
    TUI_SR_EPISODES
} tui_sr_type_t;

typedef enum {
    TUI_SEARCH_OFF = 0,
    TUI_SEARCH_INPUT,
    TUI_SEARCH_RESULTS
} tui_search_mode_t;

/** What the results area has to say. */
typedef enum {
    TUI_SEARCH_IDLE = 0, /**< No query sent yet. */
    TUI_SEARCH_LOADING,  /**< The first page is on its way. */
    TUI_SEARCH_READY,    /**< A page arrived (possibly with no item at all). */
    TUI_SEARCH_ERROR     /**< The first page failed: `error` says why; Enter retries. */
} tui_search_state_t;

/** State of the search. Initialise with tui_search_init(), release with tui_search_free(). */
typedef struct {
    tui_search_mode_t mode;
    char text[SPOTIFY_SEARCH_QUERY_MAX + 1U]; /**< What the user is typing (valid UTF-8). */
    size_t cursor;                            /**< Byte offset in `text`, always on a character boundary. */
    char submitted[SPOTIFY_SEARCH_QUERY_MAX + 1U]; /**< The query the results belong to. */
    tui_search_state_t state;
    uint64_t inflight_id;   /**< request_id of the search page awaited (0: none). */
    bool loading_more;      /**< The awaited page is not the first one. */
    bool has_next;
    uint32_t next_offset;
    unsigned char *items[TUI_SEARCH_TYPES]; /**< Per type, elements of the matching spotify_*_t. */
    size_t count[TUI_SEARCH_TYPES];
    size_t capacity[TUI_SEARCH_TYPES];
    size_t selected;        /**< Index among the selectable rows (items, then "Load more"). */
    size_t scroll_top;      /**< First visible line. */
    unsigned viewport;      /**< Lines of the results area (0 when the terminal is too small). */
    char error[TUI_WEB_ERROR_CAP];
    uint64_t lookup_id;     /**< request_id of an episode lookup awaited (0: none). */
    char lookup_episode[SPOTIFY_ID_CAP];
    char notice[TUI_SEARCH_NOTICE_CAP]; /**< Pending message for the user (tui_search_take_notice()). */
} tui_search_t;

/** One line of the flat results list. */
typedef enum {
    TUI_SL_HEADING = 0, /**< Section title and column headers. */
    TUI_SL_ITEM,
    TUI_SL_BLANK,
    TUI_SL_MORE         /**< "[ Load more results ]" */
} tui_sl_kind_t;

typedef struct {
    tui_sl_kind_t kind;
    tui_sr_type_t type;
    size_t index;  /**< Item index within its type (TUI_SL_ITEM). */
    size_t row;    /**< Selectable row of the line (TUI_SL_ITEM, TUI_SL_MORE). */
} tui_search_line_t;

/** What Enter does. */
typedef enum {
    TUI_SA_NONE = 0,
    TUI_SA_OPEN,    /**< Open `target` in the library (the search closes). */
    TUI_SA_PLAY,    /**< Play `uri` (the ids needed to open the item are missing). */
    TUI_SA_LOOKUP,  /**< Ask for the show of episode `id`, then open it. */
    TUI_SA_MORE,    /**< Load the next page. */
    TUI_SA_RETRY    /**< The first page failed: send it again. */
} tui_sa_kind_t;

typedef struct {
    tui_sa_kind_t kind;
    tui_open_target_t target;
    char uri[SPOTIFY_URI_CAP];
    char id[SPOTIFY_ID_CAP];
} tui_search_action_t;

/** @brief Clears `s` (mode OFF, no results). */
void tui_search_init(tui_search_t *s);

/** @brief Frees the results and resets `s` (idempotent). */
void tui_search_free(tui_search_t *s);

/** @brief True unless the mode is OFF. */
bool tui_search_active(const tui_search_t *s);

/**
 * @brief `F` or `/`: from OFF starts with an empty box; from RESULTS goes back to INPUT keeping the text (and
 *        the results, which stay until the next query is sent); in INPUT it does nothing.
 */
void tui_search_open(tui_search_t *s);

/** @brief Esc: closes the search and forgets its text and results (an answer still on its way is dropped). */
void tui_search_close(tui_search_t *s);

/** @brief Records the terminal size (the results area follows it; the scroll position is kept valid). */
void tui_search_resize(tui_search_t *s, unsigned cols, unsigned rows);

/**
 * @brief Applies an editing key to the text: a character or Space (inserted at the cursor, refused when the
 *        text would exceed SPOTIFY_SEARCH_QUERY_MAX bytes), Backspace and Delete (one whole character), Left,
 *        Right, Home, End. Any other key is ignored.
 * @return true when the text or the cursor changed.
 */
bool tui_search_edit(tui_search_t *s, const tui_input_event_t *ev);

/**
 * @brief Enter in the box: when the text is a valid query, switches to RESULTS, forgets the old results and
 *        builds the request of the first page.
 * @param request_id Fresh id for the request.
 * @return false when the text is not a valid query (nothing changes).
 */
bool tui_search_submit(tui_search_t *s, uint64_t request_id, tui_web_request_t *req);

/** @brief Builds the request of the next page (the submitted query, `next_offset`). False when there is none. */
bool tui_search_more(tui_search_t *s, uint64_t request_id, tui_web_request_t *req);

/** @brief Builds the request of the first page again after a failure. False when the state is not ERROR. */
bool tui_search_retry(tui_search_t *s, uint64_t request_id, tui_web_request_t *req);

/**
 * @brief The answer to a TUI_WEB_SEARCH request: merges its six pages. An answer that does not match the
 *        request awaited (search closed, another query sent) is dropped. A failed later page leaves what is
 *        loaded and sets a notice; a failed first page sets the ERROR state.
 * @return true when the picture may have changed.
 */
bool tui_search_apply_result(tui_search_t *s, const tui_web_result_t *res);

/** @brief The request of a search page could not be sent (the worker is busy). */
void tui_search_request_failed(tui_search_t *s, const tui_web_request_t *req);

/** @brief Builds the request that asks for the show of `episode_id`; remembers it for tui_search_take_lookup(). */
bool tui_search_start_lookup(tui_search_t *s, const char *episode_id, uint64_t request_id, tui_web_request_t *req);

/**
 * @brief The answer to a TUI_WEB_EPISODE_SHOW request.
 * @return true when it matched and succeeded: `*target` then opens the show with the cursor on the episode.
 *         A failure of the awaited request sets a notice and returns false; an answer that does not match is dropped.
 */
bool tui_search_take_lookup(tui_search_t *s, const tui_web_result_t *res, tui_open_target_t *target);

/** @brief Copies (and clears) the pending notice; returns false when there was none. */
bool tui_search_take_notice(tui_search_t *s, char *out, size_t cap);

/** @brief Number of selectable rows: every item plus the "Load more" row. */
size_t tui_search_rows(const tui_search_t *s);

/** @brief Number of lines of the flat list. */
size_t tui_search_line_count(const tui_search_t *s);

/** @brief Describes line `line` of the flat list (false when out of range). */
bool tui_search_line(const tui_search_t *s, size_t line, tui_search_line_t *out);

/** @brief The item of type `type` at `index` (NULL when out of range). */
const void *tui_search_item(const tui_search_t *s, tui_sr_type_t type, size_t index);

/** @brief Moves the cursor over the selectable rows (headings are skipped) and scrolls to keep it visible. */
bool tui_search_move(tui_search_t *s, tui_move_t move);

/** @brief What Enter would do on the current row. */
tui_search_action_t tui_search_enter(const tui_search_t *s);

/** What the selected row of the results is. */
typedef enum {
    TUI_SEL_NONE = 0, /**< Nothing selectable: no results yet, loading, or an error. */
    TUI_SEL_ITEM,     /**< A result: `*out_type` and `*out_item` are set. */
    TUI_SEL_MORE      /**< The `[ Load more results ]` row. */
} tui_sel_t;

/**
 * @brief The selected row, for the keys that act on a result without opening it (`D`, save to the library).
 * @param out_type Receives the type of the result (TUI_SEL_ITEM).
 * @param out_item Receives the matching spotify_*_t, owned by `s` (TUI_SEL_ITEM).
 */
tui_sel_t tui_search_selected(const tui_search_t *s, tui_sr_type_t *out_type, const void **out_item);

#endif /* SPOTIC_TUI_SEARCH_H */
