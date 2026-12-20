#ifndef SPOTIC_TUI_QUICK_H
#define SPOTIC_TUI_QUICK_H

/**
 * @file tui_quick.h
 * @brief The local search of the TUI (Iteration 5.7): `G` opens a popup that finds, while the user types,
 *        anything the TUI has saved (the library and every list in the webcache), and `Enter` goes to it.
 *
 * It is a mode like the Spotify search of Iteration 4.4 (tui_search.h) but it never asks Spotify anything: the
 * text is looked for in the index of local_index.h, which the app builds at the first `G` (the UI waits) and
 * drops whenever a list is saved or the library changes. While the popup is open every printable key is text, and
 * only Esc, Enter, F1, Ctrl+C, the arrows, PgUp/PgDn and the editing keys do anything.
 *
 * Everything here is pure and single-threaded (the UI thread): no terminal, no network, no disk. The results are
 * copies (li_hit_t), so they stay valid when the index is dropped under them. What Enter does is decided by
 * tui_quick_enter(): open the entity in its place of the library (always with `local` set: a copy that is old is
 * used, not downloaded again) or, for a track whose artist cannot be found, play it.
 */

#include "local_index.h"
#include "platform_tui.h"
#include "tui_views.h"

#include <stdbool.h>
#include <stddef.h>

/** Longest query in bytes. */
#define TUI_QUICK_TEXT_MAX 120U
/** Results kept and shown (the index itself has no limit). */
#define TUI_QUICK_MAX_HITS 200U
#define TUI_QUICK_NOTICE_CAP 160U

/** State of the popup. Initialise with tui_quick_init(), release with tui_quick_free(). */
typedef struct {
    bool open;
    bool indexing;  /**< The index is not there: the loop builds it, then tui_quick_search() runs. */
    char text[TUI_QUICK_TEXT_MAX + 1U]; /**< What the user typed (valid UTF-8). */
    size_t cursor;                      /**< Byte offset in `text`, always on a character boundary. */
    li_hit_t *hits;                     /**< Heap array of TUI_QUICK_MAX_HITS (allocated by the first search). */
    size_t count;
    size_t selected;
    size_t scroll_top;
    unsigned viewport;                  /**< Result rows that fit (0 when the terminal is too small). */
} tui_quick_t;

/** What Enter does. */
typedef enum {
    TUI_QA_NONE = 0,
    TUI_QA_OPEN, /**< Show `target` in its place of the library (the popup closes). */
    TUI_QA_PLAY  /**< Play `uri`, saying `notice` (the artist of the track is unknown: nothing to show it under). */
} tui_qa_kind_t;

typedef struct {
    tui_qa_kind_t kind;
    tui_open_target_t target;
    char uri[SPOTIFY_URI_CAP];
    char notice[TUI_QUICK_NOTICE_CAP];
} tui_quick_action_t;

/** @brief Clears `q` (closed, no results). */
void tui_quick_init(tui_quick_t *q);

/** @brief Frees the results and resets `q` (idempotent). */
void tui_quick_free(tui_quick_t *q);

/** @brief Opens the popup with an empty text for a terminal of `cols` x `rows` (nothing happens when it is open). */
void tui_quick_open(tui_quick_t *q, unsigned cols, unsigned rows);

/** @brief Esc: closes the popup and forgets its text and results. */
void tui_quick_close(tui_quick_t *q);

/** @brief Records a new terminal size: the number of rows follows it and the cursor stays visible. */
void tui_quick_resize(tui_quick_t *q, unsigned cols, unsigned rows);

/**
 * @brief Applies an editing key to the text (a character, Space, Backspace, Delete, Left, Right, Home, End).
 * @return true when the text changed (the results are then out of date: call tui_quick_search()).
 */
bool tui_quick_edit(tui_quick_t *q, const tui_input_event_t *ev);

/** @brief Moves the cursor over the results (Up, Down, PgUp, PgDn); true when it moved. */
bool tui_quick_move(tui_quick_t *q, tui_move_t move);

/**
 * @brief Looks for the text in `idx` and replaces the results (the cursor goes to the first one).
 * @return false when the results could not be allocated (they are then empty).
 */
bool tui_quick_search(tui_quick_t *q, const li_index_t *idx);

/** @brief What Enter would do on the selected result (TUI_QA_NONE when there is none). */
tui_quick_action_t tui_quick_enter(const tui_quick_t *q);

/**
 * @brief Popup rectangle for a terminal of `cols` x `rows`: min(cols - 4, 100) x min(rows - 4, 24), centred.
 *        `*list_rows` receives the result rows it can show (what is left after the border, the box, the rule and
 *        the status line).
 */
void tui_quick_geometry(unsigned cols, unsigned rows, unsigned *x, unsigned *y, unsigned *w, unsigned *h,
                        unsigned *list_rows);

#endif /* SPOTIC_TUI_QUICK_H */
