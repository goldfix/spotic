"""Mutation spot-check for one artist's albums at a time and the loading row of the panels (after 5.5):
each mutant must turn the unit tests or the named pty test red (`None` = the unit binary)."""

from mutlib import run_mutants

V = "src/tui_views.c"
P = "src/tui_panels.c"
A = "src/tui_app.c"

MUTANTS = [
    (
        V,
        "        if (tui_views_albums_busy(v, a->id)) { /* one artist at a time: the level does not change */",
        "        if (tui_views_albums_busy(v, a->id) && false) { /* one artist at a time: the level does not change */",
        None,
    ),  # Enter opens a second artist
    (
        A,
        "        if (tui_views_albums_busy(&app->views, artist)) {",
        "        if (tui_views_albums_busy(&app->views, artist) && false) {",
        None,
    ),  # the search opens a second artist
    (
        V,
        "|| ds->inflight_id == 0U || strcmp(ds->id, artist_id) == 0) {",
        "|| ds->inflight_id == 0U || (strcmp(ds->id, artist_id) == 0 && false)) {",
        None,
    ),  # the artist in progress is refused too
    (
        V,
        "        if (ds->name[0] == '\\0' || n < 0 || (size_t)n >= sizeof(v->notice)) {",
        "        if (false && n >= 0) {",
        None,
    ),  # a nameless or oversized artist name reaches the notice
    (
        V,
        "    tui_pump_panel(v, section, TUI_FOCUS_LEFT);\n    tui_pump_panel(v, section, TUI_FOCUS_RIGHT);\n    tui_fix_scroll(v, section, TUI_FOCUS_LEFT);\n    tui_fix_scroll(v, section, TUI_FOCUS_RIGHT);\n",
        "    tui_pump_panel(v, section, TUI_FOCUS_LEFT);\n    tui_pump_panel(v, section, TUI_FOCUS_RIGHT);\n",
        None,
    ),  # the cursor may stay under the reserved row
    (
        V,
        "    if (g->lines > 1U) {\n        const tui_dataset_t *ds = tui_cache_peek(&v->cache, d->kind, d->id);",
        "    if (g->lines > 1U && false) {\n        const tui_dataset_t *ds = tui_cache_peek(&v->cache, d->kind, d->id);",
        None,
    ),  # the viewport ignores the row
    (P, "    reserve = ds->loading_more && area.h > 1U;", "    reserve = false;", None),  # the left panel loses its row
    (P, "    reserve = ds->loading_more && area.h > 3U;", "    reserve = false;", None),  # the right panel loses its row
]

run_mutants(MUTANTS)
