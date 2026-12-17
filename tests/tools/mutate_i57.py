"""Mutation spot-check for the lists saved page by page and checked against the `total` of every page (Iteration 5.6):
each mutant must turn the unit tests, or the named pytest, red (`None` = the unit binary)."""

import sys

from mutlib import run_mutants

W = "src/web_cache.c"
V = "src/tui_views.c"
P = "src/tui_panels.c"
HALF = [sys.executable, "-B", "-m", "pytest", "tests/test_tui_pty.py", "-q", "-x", "-k", "half_way or changes_while or saved_half"]
# (file, old, new, command or None for the unit binary)
MUTANTS = [
    # --- the codec: what makes a file whole, partial or refused
    (W, "(l->complete && l->has_next) ||", "false ||", None),  # a list that is whole and has a next page is written
    (W, "    if (out->complete && out->has_next) {", "    if (false) {", None),  # ... and read
    (
        W,
        'cJSON_GetObjectItemCaseSensitive(root, "total") == NULL || cJSON_GetObjectItemCaseSensitive(root, "complete") == NULL) {',
        "false) {",
        None,
    ),  # a file of 5.5 is believed
    (W, ' || cJSON_GetObjectItemCaseSensitive(root, "complete") == NULL) {', ") {", None),  # "complete" may be missing
    (W, "        ok = total > 0U && l->next_offset >= shown && l->next_offset < total;", "        ok = true;", None),  # any place to go on from
    (
        W,
        "        ok = total > 0U && l->next_offset >= shown && l->next_offset < total;",
        "        ok = total > 0U && l->next_offset < total;",
        None,
    ),  # it may repeat items
    (
        W,
        "        ok = total > 0U && l->next_offset >= shown && l->next_offset < total;",
        "        ok = total > 0U && l->next_offset >= shown;",
        None,
    ),  # it may lie beyond the total
    (
        W,
        '    if (count == 0U) {\n        (void)snprintf(why, WC_WHY_CAP, "a partial list needs its items");',
        '    if (false) {\n        (void)snprintf(why, WC_WHY_CAP, "a partial list needs its items");',
        None,
    ),  # a partial list with no items
    (W, "    if (l->series == WEB_CACHE_SERIES_APPEARS_ON && total == 0U) {", "    if (false) {", None),  # a second series not asked yet is refused
    (W, "        if (l->series == WEB_CACHE_SERIES_OWN && appears != 0U) {", "        if (false) {", None),  # an album of the second series in the first
    (W, "            shown = appears;", "            shown = count;", None),  # the place is counted on every album
    (W, "            total = l->appears_total;", "            total = l->total;", None),  # ... against the total of the other series
    (
        W,
        '        if (l->series == WEB_CACHE_SERIES_NONE) {\n            (void)snprintf(why, WC_WHY_CAP, "a partial list of albums needs',
        '        if (false) {\n            (void)snprintf(why, WC_WHY_CAP, "a partial list of albums needs',
        None,
    ),  # no series
    (
        W,
        "(kind == TUI_WEB_ARTIST_ALBUMS && l->has_next != (l->series != WEB_CACHE_SERIES_NONE)) ||",
        "false ||",
        None,
    ),  # a partial album list without series is written
    (W, "(l->series != WEB_CACHE_SERIES_NONE || l->appears_total != 0U)))", "(l->series != WEB_CACHE_SERIES_NONE)))", None),  # appears_total on another list
    # --- the views: the total of every page
    (
        V,
        "    return info->offset > 0U && ds->has_total && info->has_total && info->total != ds->total;",
        "    return (ds->has_total && info->has_total && info->total != ds->total) && false;",
        None,
    ),  # a changed list goes unnoticed
    (
        V,
        "    return info->offset > 0U && ds->has_total && info->has_total && info->total != ds->total;",
        "    return info->offset > 0U && info->has_total && info->total != ds->total;",
        None,
    ),  # compared with a base that was never known
    (
        V,
        "    return info->offset > 0U && ds->has_total && info->has_total && info->total != ds->total;",
        "    return info->offset > 0U && ds->has_total && info->total != ds->total;",
        None,
    ),  # compared with a total that was not sent
    (V, "        ds->truncated = info->has_next && !ds->has_next;", "        ds->truncated = false;", None),  # a list cut at the cap is whole
    (V, "        list.complete = !ds->has_next && !ds->truncated;", "        list.complete = !ds->has_next;", None),  # ... and saved as whole
    (
        V,
        "        if (partial && !ds->has_total) {\n            return; /* without Spotify's total",
        "        if (false) {\n            return; /* without Spotify's total",
        None,
    ),  # a half list that cannot be checked is kept
    (
        V,
        "        list.total = ds->has_total ? ds->total : (uint32_t)ds->count;",
        "        list.total = ds->total;",
        None,
    ),  # a whole list without a total says 0
    (
        V,
        "    if (ds->restarts >= TUI_LIST_MAX_RESTARTS) {\n        ds->state = TUI_DS_ERROR;",
        "    if (false) {\n        ds->state = TUI_DS_ERROR;",
        None,
    ),  # a list that never settles starts over for ever
    (
        V,
        "    if (ds->restarts >= TUI_LIST_MAX_RESTARTS) {\n        ds->state = TUI_DS_ERROR;",
        "    if (ds->restarts > TUI_LIST_MAX_RESTARTS) {\n        ds->state = TUI_DS_ERROR;",
        None,
    ),  # three restarts
    (V, "    ++ds->restarts;\n    ds->state = TUI_DS_LOADING;", "    ds->state = TUI_DS_LOADING;", None),  # restarts are not counted
    (
        V,
        "static void tui_list_restart(tui_views_t *v, tui_dataset_t *ds)\n{\n    ds->count = 0U;",
        "static void tui_list_restart(tui_views_t *v, tui_dataset_t *ds)\n{",
        None,
    ),  # the old items stay under the new ones
    (
        V,
        "        if (tui_list_changed(ds, info)) {\n            tui_list_restart(v, ds);",
        "        if (false) {\n            tui_list_restart(v, ds);",
        None,
    ),  # a list is never started again
    (
        V,
        "        if (info->offset == 0U) {\n            ds->total = info->total; /* the base every later page",
        "        if (false) {\n            ds->total = info->total; /* the base every later page",
        None,
    ),  # no base
    (V, "    ds->has_total = true; /* the codec refuses a file without it */", "    ds->has_total = false;", None),  # a resumed list is not checked
    (
        V,
        "    ds->truncated = !list->complete && !list->has_next;\n    ds->restarts = 0U;",
        "    ds->truncated = false;\n    ds->restarts = 0U;",
        None,
    ),  # a list cut short is whole when it is read back
    # --- partial copies are not shown
    (
        V,
        "    if (list.has_next) {\n        /* Half a list is never shown",
        "    if (false) {\n        /* Half a list is never shown",
        None,
    ),  # half a list is shown as the copy
    (V, "        if (say_incomplete) {", "        if (say_incomplete || true) {", None),  # the pages that were just staged are called "the saved copy"
    (
        V,
        '        if (say_incomplete) {\n            (void)snprintf(ds->error, sizeof(ds->error), "%s The saved copy of this list is incomplete.", why);\n        }',
        "        (void)say_incomplete;",
        None,
    ),  # no word about the copy
    # --- the albums: both series, page by page
    (
        V,
        "    if (kind == TUI_WEB_ARTIST_ALBUMS && list.has_next) { /* a download that stopped half way goes on */",
        "    if (false) { /* a download that stopped half way goes on */",
        None,
    ),  # a partial albums file is taken for a whole list
    (
        V,
        "        ds->series = SPOTIFY_ALBUM_GROUPS_OWN;\n        ds->state = TUI_DS_LOADING;\n        return true;",
        "        ds->series = SPOTIFY_ALBUM_GROUPS_OWN;\n        return true;",
        None,
    ),  # the staged own albums are shown as the list
    (
        V,
        "    ds->total = list->appears_total; /* the base of the series that goes on",
        "    ds->total = list->total; /* the base of the series that goes on",
        None,
    ),  # the base of the wrong series
    (
        V,
        "        list.series = appears ? WEB_CACHE_SERIES_APPEARS_ON : WEB_CACHE_SERIES_OWN;",
        "        list.series = WEB_CACHE_SERIES_OWN;",
        None,
    ),  # the series is always the first
    (
        V,
        "        list.total = appears ? ds->own_total : ds->total;",
        "        list.total = ds->total;",
        None,
    ),  # the second series says its own total for the first
    (
        V,
        "        list.appears_total = (appears && ds->has_total) ? ds->total : 0U;",
        "        list.appears_total = 0U;",
        None,
    ),  # the total of the second series is lost
    (V, "        list.complete = !ds->truncated;", "        list.complete = true;", None),  # a list of albums cut short is whole
    (
        V,
        "    if (tui_list_changed(ds, info)) {\n        tui_albums_restart(v, ds);",
        "    if (false) {\n        tui_albums_restart(v, ds);",
        None,
    ),  # a change of the albums goes unnoticed
    (V, "    if (info->has_next) {\n        ds->truncated = true;", "    if (false) {\n        ds->truncated = true;", None),  # a series cut short is whole
    (
        V,
        "    ds->stage_count = ds->stage_own; /* the own albums of a reload stay",
        "    ds->stage_count = 0U; /* the own albums of a reload stay",
        None,
    ),  # the first series is lost when the second restarts
    (
        V,
        "        if (ds->reloading) {\n            tui_albums_reload_abort(v, ds, gave_up);",
        "        if (false) {\n            tui_albums_reload_abort(v, ds, gave_up);",
        None,
    ),  # a reload that cannot settle ends as a first download
    (V, "    const size_t base = ds->reloading ? 0U : ds->count;", "    const size_t base = ds->count;", None),  # the new list is added to the old one
    (
        V,
        "    if (ds->reloading && own) { /* nothing is shown until both series",
        "    if (false) { /* nothing is shown until both series",
        None,
    ),  # the first series of a reload replaces the list at once
    (
        V,
        "    ds->reloading = false;\n    ds->defer_save = false;\n    ds->series = SPOTIFY_ALBUM_GROUPS_ALL;\n    ds->state = TUI_DS_READY;",
        "    ds->reloading = false;\n    ds->series = SPOTIFY_ALBUM_GROUPS_ALL;\n    ds->state = TUI_DS_READY;",
        None,
    ),  # an abandoned reload keeps the deferral
    (V, "        ds->stale = false;\n        ds->aged_ms = 0U;", "        ds->aged_ms = 0U;", None),  # the new list is still a copy
    (V, "        ds->stale = false;\n        ds->aged_ms = 0U;", "        ds->stale = false;", None),  # the new list is born old
    (
        V,
        "    ds->fetched_s = 0; /* the first page of the new download dates it */\n    if (!tui_post_page(v, ds)) {\n        ds->reloading = false;",
        "    if (!tui_post_page(v, ds)) {\n        ds->reloading = false;",
        None,
    ),  # the new list keeps the date of the old one
    (
        V,
        "    if (desc.kind == TUI_WEB_ARTIST_ALBUMS && ds != NULL && ds->state == TUI_DS_READY && ds->count > 0U) {",
        "    if (false) {",
        None,
    ),  # E empties the screen as it did
    (V, "        ds->restarts = 0U; /* a new try: it may start over twice again */", "        (void)0;", None),  # the retry has no restarts left
    (
        P,
        "    if (ds != NULL && ds->kind == TUI_WEB_ARTIST_ALBUMS && ds->reloading) {",
        "    if (ds != NULL && ds->kind == TUI_WEB_ARTIST_ALBUMS && ds->reloading && false) {",
        None,
    ),  # a reload says Loading
    (
        V,
        "        added[k].appears_on = (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);",
        "        added[k].appears_on = false;",
        None,
    ),  # (the same mutant as in i53, now on the reload too)
    # --- review of 2026-12-17
    (
        V,
        "    if (ds->inflight_id != 0U) {\n        return true; /* still downloading",
        "    if (ds->inflight_id == 7U) {\n        return true; /* still downloading",
        None,
    ),  # a reopened artist replaces its reload
    (V, "        ds->aged_ms = 0U;\n        tui_albums_replaced(v, ds);", "        ds->aged_ms = 0U;", None),  # the old indices stay on the new list
    (V, "    if (nav->level == 3U) {\n        nav->open_idx[1] = TUI_IDX_NONE;", "    if (nav->level == 3U) {", None),  # the open album keeps its old row
    (
        V,
        "    nav->cur[1][TUI_FOCUS_RIGHT] = (tui_cursor_t){0U, 0U};\n    if (nav->level == 3U) {",
        "    if (nav->level == 3U) {",
        None,
    ),  # the table cursor stays where it was
    (V, "        nav->cur[2][TUI_FOCUS_LEFT] = (tui_cursor_t){0U, 0U};\n    }\n}", "    }\n}", None),  # the left cursor stays on a row of the old list
    (V, "            ds->truncated = true; /* the cap left out", "            (void)0; /* the cap left out", None),  # the cut list is saved complete
    # --- the same, seen through the real program
    (
        V,
        "    if (kind == TUI_WEB_ARTIST_ALBUMS && list.has_next) { /* a download that stopped half way goes on */",
        "    if (false) { /* a download that stopped half way goes on */",
        HALF,
    ),  # (pty) a half list of albums is not resumed
    (
        V,
        "    if (tui_list_changed(ds, info)) {\n        tui_albums_restart(v, ds);",
        "    if (false) {\n        tui_albums_restart(v, ds);",
        HALF,
    ),  # (pty) a changed list of albums goes unnoticed
]

run_mutants(MUTANTS)
