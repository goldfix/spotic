"""Mutation spot-check for Iteration 5.3 (albums grouped by type and sorted newest first, loaded whole in two series):
each mutant must turn the unit tests, or the named pytest, red."""

import sys

from mutlib import run_mutants

V = "src/tui_views.c"
P = "src/tui_panels.c"
API = "src/spotify_api.c"
CLI = [sys.executable, "-B", "-m", "pytest", "tests/test_web_api_integration.py", "-q", "-x", "-k", "artist_albums"]
GROUPED = [sys.executable, "-B", "-m", "pytest", "tests/test_tui_pty.py", "-q", "-x", "-k", "grouped or drill_down"]
# (file, old, new, command or None for the unit binary)
MUTANTS = [
    # --- the order of the table
    (
        V,
        '    if (strcmp(a->album_type, "single") == 0) {\n        return 1U;',
        '    if (strcmp(a->album_type, "single") == 0) {\n        return 2U;',
        None,
    ),  # singles after compilations
    (V, "    if (a->appears_on) {\n        return 3U;", "    if (a->appears_on) {\n        return 0U;", None),  # appears-on albums mixed with the albums
    (
        V,
        "    cmp = strcmp(b->album->release_date, a->album->release_date);",
        "    cmp = strcmp(a->album->release_date, b->album->release_date);",
        None,
    ),  # oldest first
    (V, "        return (ga < gb) ? -1 : 1;", "        return (ga < gb) ? 1 : -1;", None),  # groups reversed
    (V, "    return (a->pos < b->pos) ? -1 : 1;", "    return (a->pos < b->pos) ? 1 : -1;", None),  # a tie reverses Spotify's order
    (V, "    qsort(keys, n, sizeof(*keys), tui_album_key_cmp);", "    (void)tui_album_key_cmp;", None),  # not sorted
    (
        V,
        "            added[k].appears_on = (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);",
        "            added[k].appears_on = false;",
        None,
    ),  # the series is not marked
    # --- the two series
    (
        V,
        "    const size_t max = (ds->series == SPOTIFY_ALBUM_GROUPS_OWN) ? TUI_LIST_MAX_ITEMS : ds->stage_own + TUI_ALBUMS_APPEARS_MAX;",
        "    const size_t max = TUI_LIST_MAX_ITEMS;",
        None,
    ),  # no cap on the appears-on series
    (
        V,
        "    if (info->has_next && info->count > 0U && ds->stage_count < max) {",
        "    if (info->has_next && info->count > 0U && ds->stage_count <= max) {",
        None,
    ),  # one request past the cap
    (
        V,
        "    if (info->has_next && info->count > 0U && ds->stage_count < max) {",
        "    if (info->has_next && ds->stage_count < max) {",
        None,
    ),  # an empty page does not end a series
    (
        V,
        "    if (own && !ds->reloading) {\n        ds->series = SPOTIFY_ALBUM_GROUPS_APPEARS_ON;",
        "    if (own && !ds->reloading && false) {\n        ds->series = SPOTIFY_ALBUM_GROUPS_APPEARS_ON;",
        None,
    ),  # the second series never starts
    (
        V,
        "    if (own && !ds->reloading) {\n        ds->series = SPOTIFY_ALBUM_GROUPS_APPEARS_ON;\n        ds->next_offset = 0U;",
        "    if (own && !ds->reloading) {\n        ds->series = SPOTIFY_ALBUM_GROUPS_APPEARS_ON;",
        None,
    ),  # it starts where the first one ended
    (V, "    req->groups = ds->series;\n", "", None),  # every request asks for all the groups
    (
        V,
        "        ds->series = SPOTIFY_ALBUM_GROUPS_OWN;\n    }\n    if (!tui_post_page(v, ds)) {",
        "    }\n    if (!tui_post_page(v, ds)) {",
        None,
    ),  # the first series is not "own"
    (
        V,
        "    if (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON) {\n        (void)tui_albums_commit(ds);\n",
        "    if (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON) {\n",
        None,
    ),  # what the second series brought is lost
    (
        V,
        '    ds->state = TUI_DS_ERROR;\n    (void)snprintf(ds->error, sizeof(ds->error), "%s", text);\n    /* A saved copy, however old, beats an error panel. With',
        '    (void)snprintf(ds->error, sizeof(ds->error), "%s", text);\n    /* A saved copy, however old, beats an error panel. With',
        None,
    ),  # a failure of the first series shows no error
    (
        V,
        "ds->state == TUI_DS_ERROR && ds->series == SPOTIFY_ALBUM_GROUPS_OWN &&\n        ds->inflight_id == 0U) {",
        "ds->state == TUI_DS_ERROR && false &&\n        ds->inflight_id == 0U) {",
        None,
    ),  # a retry starts again instead of going on
    (
        V,
        '        tui_albums_fail(v, ds, "The Web API worker is busy.");\n    } else if (ds->count == 0U) {',
        '        tui_set_notice(v, "The Web API worker is busy.");\n    } else if (ds->count == 0U) {',
        None,
    ),  # a refused request is not a failure of the series
    (
        V,
        "    if (wanted <= *cap) {\n        return 0;\n    }",
        "    if (wanted <= *cap + 16U) {\n        return 0;\n    }",
        None,
    ),  # the list or the stage does not grow in time
    (
        V,
        "    if (tui_grow(&ds->stage, &ds->stage_cap, ds->stage_count + n, sizeof(spotify_album_t)) != 0) {",
        "    if (tui_grow(&ds->stage, &ds->stage_cap, n, sizeof(spotify_album_t)) != 0) {",
        None,
    ),  # the stage keeps its first size
    (
        P,
        '        const char *what = (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON) ? "Loading appearances" : "Loading albums";',
        '        const char *what = "Loading albums";',
        None,
    ),  # the second series says nothing about itself
    # --- the separators
    (
        V,
        "    return (panel == TUI_FOCUS_RIGHT && tui_views_starts_group(ds, index)) ? 2U : 1U;",
        "    return (panel == TUI_FOCUS_RIGHT && tui_views_starts_group(ds, index)) ? 1U : 1U;",
        None,
    ),  # the cursor math ignores them
    (
        V,
        "           tui_album_group(&list[index - 1U]) != tui_album_group(&list[index]);",
        "           tui_album_group(&list[index - 1U]) < tui_album_group(&list[index]) - 1U;",
        None,
    ),  # only some boundaries
    (
        V,
        "    return ds->kind == TUI_WEB_ARTIST_ALBUMS && index > 0U && index < ds->count &&",
        "    return ds->kind == TUI_WEB_ARTIST_ALBUMS && index > 0U &&",
        None,
    ),  # no range check
    (
        P,
        "((ds->kind == TUI_WEB_SHOWS) ? height - 1U : height) + gap;",
        "((ds->kind == TUI_WEB_SHOWS) ? height - 1U : height);",
        None,
    ),  # the panel does not count the line
    (P, "            if (y > table_y) {", "            if (true) {", None),  # a line at the top of the table
    (P, "            y += gap;\n", "", None),  # the line takes no room
    (P, "ds->kind == TUI_WEB_ARTIST_ALBUMS && ds->stage_count > 0U", "ds->kind == TUI_WEB_ARTIST_ALBUMS", None),  # "Loading albums... 0"
    # --- the API
    (API, '"", "&include_groups=album,single,compilation", "&include_groups=appears_on"', '"", "", "&include_groups=appears_on"', GROUPED),  # no own filter
    (
        API,
        '"", "&include_groups=album,single,compilation", "&include_groups=appears_on"',
        '"", "&include_groups=album,single,compilation", "&include_groups=album"',
        GROUPED,
    ),  # wrong group
    ("src/spotify_browse.c", "SPOTIFY_ALBUM_GROUPS_ALL", "SPOTIFY_ALBUM_GROUPS_OWN", CLI),  # the CLI filters the groups
]

run_mutants(MUTANTS)
