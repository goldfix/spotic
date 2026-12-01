#ifndef SPOTIC_TUI_RENDER_H
#define SPOTIC_TUI_RENDER_H

/**
 * @file tui_render.h
 * @brief Draws the 2 x 3 TUI skeleton into a tui_screen_t (no terminal access).
 *
 * @code
 * ╭───────────────────────┬───────────────────────────────────────────╮
 * │ (F)ind / Search:      │ Artists                                   │
 * │ (A)rtist - (P)laylist │    01:12 | Title | 02:54 | ▶ | SHF:OFF | RPT:OFF
 * │ Pod(C)ast - (R)adio   │                                           │
 * ├───────────────────────┼───────────────────────────────────────────┤
 * │ Artists               │ Artist                  Genre             │
 * │ Artist 0              │ Artist 0                Rock / Pop        │
 * ├───────────────────────┴───────────────────────────────────────────┤
 * │ footer shortcuts                                                  │
 * ╰───────────────────────────────────────────────────────────────────╯
 * @endcode
 */

#include "tui_app.h"
#include "tui_screen.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Smallest terminal the layout supports. */
#define TUI_MIN_COLS 60U
#define TUI_MIN_ROWS 16U

/** Frame geometry (outer border at column 0 / cols-1 and row 0 / rows-1). */
typedef struct {
    unsigned cols;
    unsigned rows;
    unsigned left_w;        /**< Inner width of the left column. */
    unsigned divider_x;     /**< Column of the vertical divider. */
    unsigned right_x;       /**< First inner column of the right column. */
    unsigned right_w;       /**< Inner width of the right column. */
    unsigned header_y;      /**< First of the 3 header rows. */
    unsigned header_sep_y;  /**< Row of the line under the header. */
    unsigned body_y;        /**< First row of the two panels. */
    unsigned body_h;        /**< Rows of the panels. */
    unsigned footer_sep_y;  /**< Row of the line above the footer. */
    unsigned footer_y;      /**< The footer row. */
} tui_layout_t;

/**
 * @brief Computes the geometry (left column = clamp(cols / 4, 23, 30); 3 header rows; 1 footer row).
 * @return false (and `*out` untouched) when the terminal is smaller than TUI_MIN_COLS x TUI_MIN_ROWS.
 */
bool tui_layout_compute(unsigned cols, unsigned rows, tui_layout_t *out);

/**
 * @brief Copies `text` into `out`, cutting it so it needs at most `max_cols` columns; a cut text ends
 *        with "…" (one column). Invalid bytes and controls are copied as '?'. Never splits a UTF-8
 *        sequence or a wide character, and always terminates `out` (for `cap` > 0). A text that must
 *        be cut with `cap` < 4 (no room for the ellipsis) gives an empty `out`.
 * @return Columns used by `out`.
 */
unsigned tui_fit_text(const char *text, unsigned max_cols, char *out, size_t cap);

/**
 * @brief Builds the Now Playing line: `MM:SS | <title> | MM:SS | <▶|⏸> | SHF:<ON|OFF> | RPT:<OFF|CTX|TRK>`.
 *
 * `H:MM:SS` replaces `MM:SS` from one hour up; without a track the line reads `00:00 | No Song | 00:00 |`.
 * The icon is ▶ only while the status is "playing" (never a stop symbol); ASCII mode uses `>` and `||`.
 * When `width` is too small only the title is shortened (with "…"); if even that is not enough the
 * separators lose their spaces, and the title is dropped as a last resort. Time, icon, SHF and RPT are
 * never cut.
 *
 * @param app State (snapshot, ascii flag).
 * @param now_ms Local monotonic time for the elapsed counter.
 * @param width Columns available.
 * @param out Output (UTF-8).
 * @param cap Capacity of `out` (use at least 1024).
 * @return Columns used.
 */
unsigned tui_format_now_playing(const tui_app_t *app, uint64_t now_ms, unsigned width, char *out, size_t cap);

/**
 * @brief Footer text for a terminal `cols` wide (three widths: >= 104, >= 80, narrower).
 * @return Static string.
 */
const char *tui_footer_text(unsigned cols);

/**
 * @brief Footer shown while the `Search:` box has the focus (every letter is text then, so the usual
 *        footer, which names Q, S, T and H, would be wrong). Fits `cols - 4` columns from 60 columns up.
 */
const char *tui_search_footer_text(unsigned cols);

/**
 * @brief Draws the whole frame into `scr->back` (the caller presents it).
 *
 * Draws the "Terminal too small (min 60x16)" notice when the grid is below the minimum. Nothing is
 * ever written outside the grid.
 */
void tui_render(const tui_app_t *app, tui_screen_t *scr, uint64_t now_ms);

#endif /* SPOTIC_TUI_RENDER_H */
