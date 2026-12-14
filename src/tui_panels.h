#ifndef SPOTIC_TUI_PANELS_H
#define SPOTIC_TUI_PANELS_H

/**
 * @file tui_panels.h
 * @brief Draws the two content panels of the TUI from the views (Iteration 4.3), and the text/geometry
 *        helpers the navigation needs to know how tall a row is.
 *
 * Left panel: a title, a blank line and one name per line. Right panel: an optional "Play all" row, then
 * a table (header, rule, rows) or a status text ("Loading...", an error with a retry hint, a notice).
 * While a list still has pages to come, the last row of its panel is kept for the grey loading text (the
 * viewport counts one row less: tui_views_viewport_lines()), so the text is seen even when the list is long.
 * Dates are `YYYY-MM-DD` as Spotify gives them (albums show the year only), durations `MM:SS`
 * (`H:MM:SS` from one hour). Every string comes from Spotify already sanitised and is drawn through
 * tui_screen_put_text(), which turns whatever remains into `?`.
 */

#include "tui_app.h"
#include "tui_render.h"
#include "tui_screen.h"

#include <stddef.h>

/** Gap between two table columns. */
#define TUI_TABLE_GAP 2U

/**
 * @brief Column widths of the table of `kind` for a panel `content_w` columns wide.
 * @param widths Receives up to four widths; `*count` receives how many columns the kind has. A width of 0 is a
 *        column left out because the panel is too narrow (only the albums of an artist do that: Tracks, then Type);
 *        the others are at least 1, and every column that is shown is separated from the next by TUI_TABLE_GAP.
 */
void tui_panels_columns(tui_web_kind_t kind, unsigned content_w, unsigned widths[4], unsigned *count);

/** @brief Header text of column `col` of the table of `kind` (NULL when out of range). */
const char *tui_panels_header(tui_web_kind_t kind, unsigned col);

/** @brief Name of an item, as shown in the left panel (NULL for an invalid kind). */
const char *tui_panels_item_name(tui_web_kind_t kind, const void *item);

/**
 * @brief Lines one table row takes, separator included. 1 for every kind except the shows, whose description
 *        wraps over 1..2 lines (1..3 from a terminal of 30 rows) plus one blank line.
 */
unsigned tui_panels_row_height(tui_web_kind_t kind, const void *item, unsigned content_w, unsigned term_rows);

/**
 * @brief Text of cell `col` of a table row, cut to `width` columns ("…"), with the marker of the row kept
 *        whole (` [play only]`, ` [played]`, ` (local)`). Missing values read `n/a`.
 */
void tui_panels_cell(tui_web_kind_t kind, const void *item, unsigned col, unsigned width, char *out, size_t cap);

/** @brief Draws both panels of the current section (the Search section shows a placeholder). */
void tui_panels_draw(const tui_app_t *app, tui_screen_t *scr, const tui_layout_t *lay);

#endif /* SPOTIC_TUI_PANELS_H */
