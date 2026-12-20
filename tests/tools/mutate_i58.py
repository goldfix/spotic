"""Mutation spot-check for the local search (Iteration 5.7: local_index.*, tui_quick.*, the G key in tui_app.c, the
views that serve it): each mutant must turn the unit tests, or the named pty test, red (`None` = the unit binary)."""

import sys

from mutlib import run_mutants

L = "src/local_index.c"
Q = "src/tui_quick.c"
A = "src/tui_app.c"
V = "src/tui_views.c"
W = "src/web_cache.c"
R = "src/tui_render.c"
FIND = [sys.executable, "-B", "-m", "pytest", "tests/test_tui_pty.py", "-q", "-x", "-k", "test_g_finds"]

MUTANTS = [
    # -- the folding of letters
    (
        L,
        "(c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : (char)c;",
        "(c >= 'A' && c < 'Z') ? (char)(c + ('a' - 'A')) : (char)c;",
        None,
    ),  # Z stays upper case
    (L, "        if (cp >= 0x300U && cp <= 0x36FU) {", "        if (cp >= 0x302U && cp <= 0x36FU) {", None),  # a combining acute is a letter
    (L, '{0xDFU, 0xDFU, "ss"}', '{0xDFU, 0xDFU, "s"}', None),  # the sharp s
    (L, '{0xC6U, 0xC6U, "ae"}', '{0xC6U, 0xC6U, "a"}', None),
    (L, '{0x152U, 0x153U, "oe"}', '{0x152U, 0x153U, "o"}', None),
    (L, '{0x139U, 0x142U, "l"}', '{0x139U, 0x140U, "l"}', None),  # the Polish L with a stroke
    (L, "        } else if (cp >= 0x391U && cp <= 0x3A9U) {", "        } else if (cp >= 0x391U && cp < 0x3A9U) {", None),  # the last Greek capital
    (L, "        } else if (cp >= 0x410U && cp <= 0x42FU) {", "        } else if (cp >= 0x411U && cp <= 0x42FU) {", None),
    (
        L,
        "        } else if (cp >= 0x400U && cp <= 0x40FU) {\n            cp += 0x50U;",
        "        } else if (cp >= 0x400U && cp <= 0x40FU) {\n            cp += 0x20U;",
        None,
    ),
    (L, "        if (cp >= 0xC0U && cp <= 0x17FU) {", "        if (cp >= 0xC1U && cp <= 0x17FU) {", None),  # the first accented capital
    # -- the index
    (
        L,
        "        if (!li_add(idx, LI_ALBUM, LI_IN_ARTIST, a->appears_on ? LI_FLAG_APPEARS_ON : 0U,",
        "        if (!li_add(idx, LI_ALBUM, LI_IN_ARTIST, 0U,",
        None,
    ),  # the flag of an album that only lists the artist
    (L, "        if (a->appears_on && artist_name[0] != '\\0') {", "        if (false && artist_name[0] != '\\0') {", None),  # "(appears on ...)"
    (L, "        li_join(first, sizeof(first), a->artists, year);", '        li_join(first, sizeof(first), a->artists, "");', None),  # the year
    (
        L,
        "    for (i = 0U; artist_name[0] == '\\0' && i < l->count; ++i) {",
        "    for (i = 0U; false && artist_name[0] == '\\0' && i < l->count; ++i) {",
        None,
    ),  # an artist the library does not know
    (L, "            artist_name = albums[i].artist_name;", "            artist_name = albums[0].artist_name;", None),  # its own album, not the first one
    (
        L,
        "        li_join(context, sizeof(context), t->artists, album_name);",
        '        li_join(context, sizeof(context), t->artists, "");',
        None,
    ),  # the album in the context of a track
    (
        L,
        "        } else {\n            continue; /* not something the TUI can play or show */",
        "        } else {\n            type = LI_TRACK; /* not something the TUI can play or show */",
        None,
    ),
    (L, "p->items_restricted ? LI_FLAG_RESTRICTED : 0U, p->name, p->owner,", "0U, p->name, p->owner,", None),  # a hidden playlist
    (L, "a->name, a->genres, a->id,", 'a->name, "", a->id,', None),  # the genres
    (L, "show_name, eps[i].release_date);", 'show_name, "");', None),  # the date of an episode
    (
        L,
        "        if (pass == 1U) { /* the albums are all in",
        "        if (pass == 2U) { /* the albums are all in",
        None,
    ),  # the artists of the tracks are looked for too late
    (
        L,
        "    if (a->appears_on != b->appears_on) {\n        return (a->appears_on < b->appears_on) ? -1 : 1;",
        "    if (a->appears_on != b->appears_on) {\n        return (a->appears_on > b->appears_on) ? -1 : 1;",
        None,
    ),  # the artist's own album wins
    (L, "            if (strstr(text, words[w]) == NULL) {", "            if (strstr(text, words[0]) == NULL) {", None),  # every word must be there
    (
        L,
        "        rank = (strncmp(text, words[0], word_len[0]) == 0 ? 0U : (unsigned)LI_TYPE_COUNT) + e->type;",
        "        rank = (strncmp(text, words[0], word_len[0]) == 0 ? (unsigned)LI_TYPE_COUNT : 0U) + e->type;",
        None,
    ),  # the names that start with the word first
    (
        L,
        "    if (idx == NULL || !idx->built || query == NULL || out == NULL || max == 0U || max > LI_MAX_HITS_CAP) {",
        "    if (idx == NULL || !idx->built || query == NULL || out == NULL || max == 0U) {",
        None,
    ),
    (L, "        if (counts[rank] < max) {", "        if (counts[rank] < max / 2U + 1U) {", None),  # a bucket keeps fewer than asked
    # -- the popup
    (Q, "    if (bw > 100U) {", "    if (bw > 101U) {", None),
    (Q, "    if (bh > 24U) {", "    if (bh > 25U) {", None),
    (Q, "    *list_rows = (bh > 5U) ? bh - 5U : 0U;", "    *list_rows = (bh > 4U) ? bh - 4U : 0U;", None),
    (
        Q,
        "    } else if (q->selected >= q->scroll_top + q->viewport) {",
        "    } else if (q->selected > q->scroll_top + q->viewport) {",
        None,
    ),  # the cursor slips under the last row
    (Q, "    const size_t page = (q->viewport > 1U) ? q->viewport - 1U : 1U;", "    const size_t page = (q->viewport > 1U) ? q->viewport : 1U;", None),
    (
        Q,
        "        q->selected = (q->selected + 1U < q->count) ? q->selected + 1U : q->count - 1U;",
        "        q->selected = q->selected + 1U;",
        None,
    ),  # Down past the last result
    (
        Q,
        "    if (h->place == LI_IN_ALBUM && h->artist_id[0] == '\\0') {",
        "    if (false && h->place == LI_IN_ALBUM && h->artist_id[0] == '\\0') {",
        None,
    ),  # a track with no artist
    (Q, "    t->local = true;", "    t->local = false;", None),  # an old copy is asked of Spotify again
    (
        Q,
        '        (void)snprintf(t->want_id, sizeof(t->want_id), "%s", h->id);\n        break;\n    case LI_IN_PLAYLIST:',
        "        break;\n    case LI_IN_PLAYLIST:",
        None,
    ),  # the cursor on the track of an album
    (
        Q,
        '        (void)snprintf(t->want_id, sizeof(t->want_id), "%s", h->id);\n        break;\n    case LI_IN_SHOW:',
        "        break;\n    case LI_IN_SHOW:",
        None,
    ),  # ... of a playlist
    (
        Q,
        '(void)snprintf(t->artist_id, sizeof(t->artist_id), "%s", h->parent_id);',
        '(void)snprintf(t->artist_id, sizeof(t->artist_id), "%s", h->id);',
        None,
    ),  # an album under another artist
    (Q, "    return strcmp(before, q->text) != 0;", "    return true;", None),  # every key searches again
    # -- the key in the app
    (
        A,
        "    const bool typing = (app->search.mode == TUI_SEARCH_INPUT || app->quick.open) && !app->help_open;",
        "    const bool typing = (app->search.mode == TUI_SEARCH_INPUT) && !app->help_open;",
        None,
    ),  # Q quits while typing
    (
        A,
        "    tui_search_close(&app->search);\n    tui_quick_open(&app->quick, app->cols, app->rows);",
        "    tui_quick_open(&app->quick, app->cols, app->rows);",
        None,
    ),  # the Spotify search stays open
    (
        A,
        "        if (tui_app_open_target(app, &act.target)) {\n            tui_app_close_quick(app);\n        } else {",
        "        if (tui_app_open_target(app, &act.target) || true) {\n            tui_app_close_quick(app);\n        } else {",
        None,
    ),  # the popup closes when it could not open
    (A, "    tui_quick_resize(&app->quick, cols, rows);\n    max_scroll", "    max_scroll", None),
    (
        A,
        "    if (!tui_views_index_ready(&app->views)) {\n        app->quick.indexing = true;",
        "    if (true) {\n        app->quick.indexing = true;",
        None,
    ),  # the index is built at every key
    (
        A,
        "        tui_app_close_quick(app);\n        tui_app_set_toast(app, act.notice, app->now_ms);",
        "        tui_app_set_toast(app, act.notice, app->now_ms);",
        None,
    ),  # the popup stays after a play
    (A, "        if (tui_app_pump_index(&app)) {", "        if (false) {", FIND),  # the loop never builds the index
    (A, "    case 'g':\n        tui_app_open_quick(app);", "    case 'g':\n        (void)0;", None),  # the letter G
    # -- the index is held while the popup is open
    (V, "    if (v->index_held) {\n        v->index_stale = true;", "    if (false) {\n        v->index_stale = true;", None),  # rebuilt under the popup
    (V, "    if (!hold && v->index_stale) {", "    if (!hold && !v->index_stale) {", None),
    (V, "    v->index_stale = false; /* what is on disk now is what goes in */", "", None),  # a fresh index dropped at the release
    (A, "    tui_quick_close(&app->quick);\n    tui_views_index_hold(&app->views, false);", "    tui_quick_close(&app->quick);", None),  # never released
    (A, "    tui_views_index_hold(&app->views, true); /* the popup searches", "    (void)0; /* the popup searches", None),
    # -- what serves it
    (V, "        tui_views_index_drop(v); /* a file changed", "        (void)v; /* a file changed", None),  # a saved list leaves the index as it was
    (V, "    tui_views_index_drop(v);\n    if (v->artists_sorted) {", "    if (v->artists_sorted) {", None),  # a change of the library
    (V, "    tui_views_index_drop(v);\n    elem = tui_web_item_size(ds->kind);", "    elem = tui_web_item_size(ds->kind);", None),  # a removed entry
    (
        V,
        "(tui_cache_fresh(ds, now_ms) || (v->open_any_age && ds->state != TUI_DS_ERROR))",
        "(tui_cache_fresh(ds, now_ms))",
        None,
    ),  # a copy in memory that is old
    (
        V,
        "    if (!v->open_any_age && (age_s >= (int64_t)web_cache_ttl_s(kind)",
        "    if ((age_s >= (int64_t)web_cache_ttl_s(kind)",
        None,
    ),  # a copy on disk that is old
    (V, "    v->open_any_age = target->local;", "    v->open_any_age = false;", None),
    (V, "    v->open_any_age = false;\n    *focus = TUI_FOCUS_RIGHT;", "    *focus = TUI_FOCUS_RIGHT;", None),  # it stays on after the open
    (
        V,
        "    case TUI_WEB_PLAYLIST_ITEMS:\n        return ((const spotify_playlist_item_t *)item)->id;",
        "    case TUI_WEB_PLAYLIST_ITEMS:\n        return NULL;",
        None,
    ),
    (
        V,
        "desc.kind != TUI_WEB_SHOW_EPISODES && desc.kind != TUI_WEB_PLAYLIST_ITEMS)) {",
        "desc.kind != TUI_WEB_SHOW_EPISODES)) {",
        None,
    ),  # the cursor on an item of a playlist
    (V, "        lib.playlists = (spotify_playlist_t *)(void *)playlists->items;\n        lib.playlist_count = playlists->count;", "", None),
    (V, "        lib.podcasts = (spotify_show_t *)(void *)shows->items;\n        lib.podcast_count = shows->count;", "", None),
    (
        W,
        "    return (rc < 0) ? SPOTIFY_ERR_PROTOCOL : SPOTIFY_OK;",
        "    return (rc != 0) ? SPOTIFY_ERR_PROTOCOL : SPOTIFY_OK;",
        None,
    ),  # no directory yet is an error
    (
        W,
        "    if (dir == NULL || dir[0] == '\\0' || fn == NULL) {\n        return SPOTIFY_ERR_USAGE;",
        "    if (dir == NULL || fn == NULL) {\n        return SPOTIFY_ERR_USAGE;",
        None,
    ),
    (W, "                *kind_out = kinds[k];", "                *kind_out = kinds[0];", None),
    # -- the key
    (R, '    const char *sep = app->ascii ? " - " : " \\xE2\\x80\\x94 ";', '    const char *sep = app->ascii ? " \\xE2\\x80\\x94 " : " - ";', None),
    (
        R,
        '        (void)snprintf(status, sizeof(status), "%u result%s%s", (unsigned)q->count, (q->count == 1U) ? "" : "s",',
        '        (void)snprintf(status, sizeof(status), "%u result%s%s", (unsigned)q->count, "s",',
        None,
    ),
]

run_mutants(MUTANTS)
