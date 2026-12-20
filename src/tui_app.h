#ifndef SPOTIC_TUI_APP_H
#define SPOTIC_TUI_APP_H

/**
 * @file tui_app.h
 * @brief State machine and main loop of the TUI (Iteration 4.2).
 *
 * tui_app_t holds everything the UI shows besides what Soloist reports: active section, focus, Help
 * popup and a toast. tui_app_handle_key() is a pure function of (state, key): it never touches the
 * terminal or the network and returns at most one playback command for the caller to queue, so the
 * whole key map is testable without a terminal. tui_app_run() is the thin loop around it.
 *
 * Key map (letters are case-insensitive):
 *   Space play/pause, Left/Right previous/next track, S shuffle, T repeat (off > context > track),
 *   A P C R choose a section, F or / open the search, Tab moves the focus, Up/Down/PgUp/PgDn move the
 *   cursor of the focused panel, Enter opens / plays / retries, Esc goes back one level (at level 1 it does
 *   nothing and it never quits), H or F1 toggles Help, Q or Ctrl+C quits. While Help is open it is modal:
 *   Up/Down/PgUp/PgDn/Home/End scroll it, Esc/H/F1 close it, Q quits and every other key is ignored.
 *   Any key (but a resize) clears a toast.
 *
 * Search (Iteration 4.4, tui_search.h): while the `Search:` box has the focus every printable key is text
 * (Q, S, T, H, A, P, C, R, F, /, Space included) and only Enter (search), Esc (close), F1 (Help), Ctrl+C
 * (quit) and the editing keys (Left/Right/Home/End/Delete/Backspace) do anything. While the results have it,
 * Up/Down/PgUp/PgDn select, Enter opens the result in its place of the library (the search closes), F or /
 * returns to the box, Esc closes, A/P/C/R close and choose a section, and Space, Left/Right, S, T, H, F1, Q
 * keep working. Esc always leaves the focus on the left panel of the section underneath.
 *
 * Local search (Iteration 5.7, tui_quick.h): G opens a popup that finds, as the user types, anything saved on
 * disk (the library and the lists of the webcache) with no request to Spotify. The first G builds the index
 * (tui_app_pump_index(), the loop waits for it); a saved list or a change of the library drops it. While the popup
 * is open every printable key is text; Up/Down/PgUp/PgDn select, Enter shows the result in its place of the library
 * (the popup closes) and Esc closes it. It does nothing during a sync, a dialog or Help; G in the
 * `Search:` box or in a dialog is a letter, and with search results open it closes the search first.
 *
 * Library sync (Iteration 5.1): Y starts a manual, additive sync of the followed artists, the playlists and the
 * saved podcasts from the Web API into the local library (library.json, see library_store.h) behind a modal
 * "Syncing Library" box. Pages are fetched one at a time (artists, playlists, podcasts); only when all of
 * them arrived is the library merged and written, so a failure at any point (network, 429, ...) changes
 * nothing. While it runs only Q / Ctrl+C (quit; nothing is written) and a resize are taken. Y in the search
 * box is text; Y with results open closes the search and syncs.
 *
 * Editing the library (Iteration 5.2, tui_modal.h): D opens the Add dialog (a Spotify Web URL and an optional name)
 * in Artists, Playlists and Podcasts; with search results on screen it saves the selected artist, playlist or
 * podcast at once. X asks for confirmation and removes the entry under the cursor of the root list (level 1, or
 * level 2 with the left panel focused). Both write library.json (with its .bak) before the screen changes; an
 * id already listed changes nothing and says so. While a dialog is open every printable key is its text (Add) or
 * ignored (Delete); only Ctrl+C quits.
 *
 * What the panels show (Iteration 4.3) lives in tui_views_t: tui_app_handle_key() moves its cursors and
 * queues Web API requests in its outbox; tui_app_pump_web() forwards them to the worker and merges the
 * answers. Nothing here blocks.
 */

#include "library_store.h"
#include "platform.h"
#include "platform_tui.h"
#include "soloist_proc.h"
#include "tui_modal.h"
#include "tui_quick.h"
#include "tui_search.h"
#include "tui_soloist.h"
#include "tui_views.h"
#include "tui_web.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** How long a toast stays visible. */
#define TUI_TOAST_MS 4000U

/** Where a library sync stands (TUI_SYNC_IDLE: no sync, no modal). */
typedef enum {
    TUI_SYNC_IDLE = 0,
    TUI_SYNC_ARTISTS,
    TUI_SYNC_PLAYLISTS,
    TUI_SYNC_PODCASTS
} tui_sync_phase_t;

/** State of a library sync: what has been fetched so far lives in `staged`, apart from the library. */
typedef struct {
    tui_sync_phase_t phase;
    uint64_t inflight_id;              /**< request_id awaited; an answer with another id is not ours. */
    uint32_t next_offset;              /**< Where the next page of an offset-paged list starts. */
    char next_after[SPOTIFY_ID_CAP];   /**< Cursor of the next page of the artists. */
    library_store_t staged;            /**< Remote items received (valid while `phase` is not IDLE). */
} tui_sync_t;

/** UI state. Initialise with tui_app_init(). */
typedef struct {
    tui_section_t section; /**< The section shown (also the one underneath an open search). */
    tui_focus_t focus;
    tui_views_t views;     /**< Cache and navigation of the four sections. */
    library_store_t library; /**< The local library the three root lists show (see tui_app_set_library()). */
    char spotic_dir[SPOTIC_PATH_CAP]; /**< Where library.json is saved; empty = never written (unit tests). */
    tui_sync_t sync;       /**< The manual library sync (phase IDLE when none runs). */
    tui_modal_t modal;     /**< The Add / Delete dialog of the library (kind NONE when none is open). */
    tui_search_t search;   /**< The search box and its results (mode OFF when closed). */
    tui_quick_t quick;     /**< The local search popup (G), closed when `quick.open` is false. */
    uint64_t now_ms;       /**< Clock of the loop, refreshed before every key (the views age their cache by it). */
    bool help_open;
    unsigned help_scroll;  /**< First visible Help line. */
    bool should_quit;
    unsigned cols;         /**< Terminal size, kept up to date by the caller (Help geometry depends on it). */
    unsigned rows;
    bool ascii;            /**< ASCII-only glyphs and borders. */
    tui_soloist_snapshot_t snap; /**< Last state copied from the worker. */
    char toast[TUI_SOLOIST_ERROR_CAP];
    uint64_t toast_until_ms;     /**< 0 when there is no toast. */
    uint64_t seen_error_seq;
    bool dirty;            /**< The next frame must be drawn. */
    uint32_t drawn_second; /**< Elapsed second shown by the last frame. */
    bool drawn_toast;      /**< The last frame showed a toast. */
} tui_app_t;

/** Dependencies of tui_app_run(). */
typedef struct {
    tui_soloist_t *worker;              /**< Started worker (the caller stops it afterwards). */
    tui_web_t *web;                     /**< Started Web API worker (the caller stops it afterwards). */
    soloist_supervisor_t *supervisor;   /**< Soloist owned by spotic, or NULL when it is somebody else's. */
    library_store_t *library;           /**< The library loaded by the preflight: the app takes it over (it is left
                                             empty), or NULL for an empty one. */
    const char *spotic_dir;             /**< Directory of library.json (the app keeps a copy). */
} tui_app_env_t;

/**
 * @brief Resets `app` to the start screen: section Artists, focus left, Help closed. The Artists list is
 *        requested (pending in the views' outbox). Release with tui_app_free().
 */
void tui_app_init(tui_app_t *app, unsigned cols, unsigned rows, bool ascii);

/** @brief Frees what tui_app_init() allocated (the cache of the views and the search results). Idempotent. */
void tui_app_free(tui_app_t *app);

/**
 * @brief Gives the app its library: `*lib` is moved in (it is left empty, the previous one is freed), the
 *        three root lists show it and `spotic_dir` (copied; NULL or "" = never written to disk) is where a
 *        sync saves it.
 */
void tui_app_set_library(tui_app_t *app, library_store_t *lib, const char *spotic_dir);

/** @brief True while a library sync runs (the modal is shown and the keys are ignored). */
bool tui_library_sync_active(const tui_app_t *app);

/** @brief Text of the modal: "Fetching Artists... (50 loaded)" for the phase running (empty when idle). */
void tui_library_sync_text(const tui_app_t *app, char *out, size_t cap);

/**
 * @brief Routes one finished Web API answer: to the library sync when it is the page it waits for, otherwise to
 *        the search or the views. The caller frees `res` (tui_web_result_free()). Used by tui_app_pump_web().
 * @return true when the picture may have changed.
 */
bool tui_app_apply_result(tui_app_t *app, const tui_web_result_t *res);

/** @brief The worker could not take `req`: the sync it belonged to ends, or its panel shows an error. */
void tui_app_request_not_sent(tui_app_t *app, const tui_web_request_t *req);

/**
 * @brief Moves Web API traffic between the views and the worker: merges every finished answer and sends
 *        every pending request. A request the worker cannot take shows as an error in its panel.
 * @return true when the picture may have changed.
 */
bool tui_app_pump_web(tui_app_t *app, tui_web_t *web);

/**
 * @brief Builds the local search index when the popup waits for it (the UI is blocked until it is done: the frame that
 *        says "Indexing..." was drawn before), then runs the search. Does nothing otherwise.
 * @return true when it did something (the screen changed).
 */
bool tui_app_pump_index(tui_app_t *app);

/** @brief Records a new terminal size (Help geometry follows it; a scrolled Help is clamped). */
void tui_app_resize(tui_app_t *app, unsigned cols, unsigned rows);

/**
 * @brief Applies one key to the state.
 *
 * @param app State, updated in place (`dirty` is set when the screen changes).
 * @param ev Input event.
 * @param out_cmd Receives the command to send when true is returned.
 * @return true when `*out_cmd` holds a command for the worker.
 */
bool tui_app_handle_key(tui_app_t *app, const tui_input_event_t *ev, tui_scmd_t *out_cmd);

/**
 * @brief Copies a new worker snapshot into the state when its version changed (or on the first call).
 *
 * A new `error_seq` raises a toast with the error text. Marks the state dirty when anything changed.
 *
 * @return true when the state changed.
 */
bool tui_app_sync(tui_app_t *app, const tui_soloist_snapshot_t *snap, uint64_t now_ms);

/** @brief Shows `text` (sanitised at draw time) for TUI_TOAST_MS. */
void tui_app_set_toast(tui_app_t *app, const char *text, uint64_t now_ms);

/**
 * @brief Marks the state dirty when time alone changes the picture: the elapsed second advanced
 *        while playing, or a toast expired.
 */
void tui_app_tick(tui_app_t *app, uint64_t now_ms);

/** @brief Records what the frame just drawn showed, and clears `dirty`. */
void tui_app_mark_drawn(tui_app_t *app, uint64_t now_ms);

/** @brief True while a toast is visible at `now_ms`. */
bool tui_app_toast_active(const tui_app_t *app, uint64_t now_ms);

/** @brief Elapsed playback time in whole seconds at `now_ms` (0 without a position). */
uint32_t tui_app_elapsed_second(const tui_app_t *app, uint64_t now_ms);

/** @name Help popup content and geometry */
/**@{*/
/** @brief Number of lines of the Help text. */
unsigned tui_help_line_count(void);
/** @brief Help line `index` (UTF-8, NULL when out of range). Every line fits 50 columns. */
const char *tui_help_line(unsigned index);
/**
 * @brief Popup rectangle for a terminal of `cols` x `rows`: min(cols - 4, 84) x min(rows - 4, 24),
 *        centred. `*content_rows` receives the lines of text it can show (height minus the borders
 *        and the indicator row).
 */
void tui_help_geometry(unsigned cols, unsigned rows, unsigned *x, unsigned *y, unsigned *w, unsigned *h,
                       unsigned *content_rows);
/** @brief Largest valid `help_scroll` for the current terminal size. */
unsigned tui_app_help_max_scroll(const tui_app_t *app);
/**@}*/

/**
 * @brief Decides whether the UI must use ASCII glyphs and borders (pure; see tui_ascii_wanted()).
 *
 * `spotic_ascii` ("1" forces ASCII, "0" forces UTF-8) wins; then TERM "linux" or "dumb"; then, on
 * POSIX only, the first set variable of LC_ALL, LC_CTYPE, LANG must name UTF-8 (a "C"/"POSIX" locale
 * means ASCII; with none set UTF-8 is assumed, as in Termux). Windows is always UTF-8 (the console
 * code page is switched on entry). Any argument may be NULL.
 */
bool tui_ascii_mode(const char *spotic_ascii, const char *term, const char *lc_all, const char *lc_ctype,
                    const char *lang, bool windows);

/** @brief tui_ascii_mode() applied to the real environment and platform. */
bool tui_ascii_wanted(void);

/**
 * @brief Runs the interactive loop until the user quits, a termination request arrives or the
 *        supervised Soloist dies.
 *
 * Enters the terminal (alternate screen, raw input), polls keys every 100 ms, redraws when something
 * changed (including the elapsed-seconds counter) and always leaves the terminal before returning.
 * Messages for the user are printed on stderr only after the terminal was restored.
 *
 * @return 0 on a normal exit (`Q`, Ctrl+C, termination signal); 3 when the supervised Soloist exited,
 *         the terminal failed or the screen could not be allocated (4 for an expired Soloist build);
 *         1 when the terminal could not be taken over.
 */
int tui_app_run(const tui_app_env_t *env);

#endif /* SPOTIC_TUI_APP_H */
