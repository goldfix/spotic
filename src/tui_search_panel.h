#ifndef SPOTIC_TUI_SEARCH_PANEL_H
#define SPOTIC_TUI_SEARCH_PANEL_H

/**
 * @file tui_search_panel.h
 * @brief Draws the search of the TUI (Iteration 4.4): the `Search:` box of the header and the results area.
 *
 * The results area replaces the right panel while a search is open; the left panel stays on the screen as
 * it was. Each type is a section: a heading line (the type's name and the names of its other columns, in
 * bold), one line per result, a blank line. The selected result is highlighted; the `[ Load more results ]`
 * row closes the list when Spotify has another page. Dates, durations and missing values read as in the other
 * panels (`MM:SS`, `n/a`). Every string comes from Spotify already sanitised and goes through
 * tui_screen_put_text(), which turns whatever remains into `?`.
 */

#include "tui_app.h"
#include "tui_render.h"
#include "tui_screen.h"
#include "tui_search.h"

/**
 * @brief Draws `Search: [ text ]` into the `w` columns starting at (x, y). The text scrolls so that the cursor
 *        (a highlighted cell) is always visible.
 */
void tui_search_draw_box(const tui_app_t *app, tui_screen_t *scr, unsigned x, unsigned y, unsigned w);

/** @brief Draws the results area (or its status text) in the right panel. */
void tui_search_draw_results(const tui_app_t *app, tui_screen_t *scr, const tui_layout_t *lay);

#endif /* SPOTIC_TUI_SEARCH_PANEL_H */
