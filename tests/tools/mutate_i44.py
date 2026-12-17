"""Mutation spot-check for Iteration 4.4 (each mutant must turn the unit tests, or the named pytest, red)."""

import sys

UNIT = ["tmp/build-debug/test_c_units.exe"]


def pytest_cmd(expression: str) -> list[str]:
    return [sys.executable, "-B", "-m", "pytest", "tests/test_tui_pty.py", "-q", "-x", "-k", expression]


A = "src/tui_app.c"
S = "src/tui_search.c"
T = "src/tui_modal.c"
V = "src/tui_views.c"
# (file, old, new, pytest -k expression or None for the unit binary)
MUTANTS = [
    # --- the three of the specification
    (A, "(letter == 'q' && !typing && !dialog)", "(letter == 'q' && !dialog)", None),  # Q quits while typing
    (
        A,
        "    if (typing) {\n        tui_app_search_typing(app, ev);",
        "    if (typing && ev->kind != TUI_KEY_SPACE) {\n        tui_app_search_typing(app, ev);",
        None,
    ),  # Space is a command while typing
    (
        S,
        "    size_t rows = s->has_next ? 1U : 0U;\n    unsigned t;\n\n    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {\n        rows += s->count[t];",
        "    size_t rows = s->has_next ? 1U : 0U;\n    unsigned t;\n\n    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {\n        rows += s->count[t] + (s->count[t] > 0U ? 2U : 0U);",
        None,
    ),  # headings are selectable
    (T, "        const size_t prev = tui_text_prev_boundary(buf, *cursor);", "        const size_t prev = *cursor - 1U;", None),  # Backspace removes one byte
    # --- editing
    (T, "len + n > max_len", "len + n > max_len + 1U", None),
    (T, "        *cursor += tui_text_char_len(buf, *cursor);", "        *cursor += 1U;", None),
    (T, "        n = tui_text_char_len(buf, *cursor);\n        memmove", "        n = 1U;\n        memmove", None),
    (T, "        if (text[pos + i] == '\\0') {\n            return i;", "        if (false) {\n            return i;", None),
    # --- results
    (
        S,
        "    if (!spotify_search_query_valid(s->text)) {\n        return false;\n    }\n    tui_search_clear_results(s);",
        "    tui_search_clear_results(s);",
        None,
    ),
    (S, "s->inflight_id == 0U || res->request_id != s->inflight_id) {", "s->inflight_id == 0U) {", None),
    (S, "    if (s->state != TUI_SEARCH_READY || !s->has_next || s->inflight_id != 0U) {", "    if (s->state != TUI_SEARCH_READY || !s->has_next) {", None),
    (S, "    s->has_next = r->has_next && added > 0U && ok;", "    s->has_next = r->has_next && ok;", None),
    (S, "    want_top = first ? line - 1U : line; /* the heading of the section stays readable */", "    want_top = line;", None),
    (S, "    s->lookup_id = 0U;\n    if (res->status != SPOTIFY_OK) {", "    if (res->status != SPOTIFY_OK) {", None),
    (S, "            if (track->album_id[0] == '\\0' || track->artist_id[0] == '\\0') {", "            if (false) {", None),
    # --- the keyboard
    (A, "    case TUI_KEY_TAB: /* there is no panel to move the focus to */\n        return true;\n", "", None),
    (
        A,
        "    tui_search_close(&app->search);\n    app->focus = TUI_FOCUS_LEFT;\n    app->dirty = true;\n}",
        "    tui_search_close(&app->search);\n    app->dirty = true;\n}",
        None,
    ),
    ("src/tui_search_panel.c", "const unsigned prefix = 18U;", "const unsigned prefix = 16U;", None),
    (A, "    if (app->toast_until_ms != 0U) { /* a key dismisses", "    if (false) { /* a key dismisses", None),
    (
        A,
        "static void tui_app_select(tui_app_t *app, tui_section_t section)\n{\n    tui_search_close(&app->search);",
        "static void tui_app_select(tui_app_t *app, tui_section_t section)\n{",
        None,
    ),
    (A, "    if (ev->kind == TUI_KEY_F1 || (letter == 'h' && !typing)) {", "    if (ev->kind == TUI_KEY_F1 || letter == 'h') {", None),
    (
        "src/tui_render.c",
        "const char *text = typing ? tui_search_footer_text(lay->cols) : tui_footer_text(lay->cols);",
        "const char *text = (typing && false) ? tui_search_footer_text(lay->cols) : tui_footer_text(lay->cols);",
        None,
    ),
    # --- opening a result in the library
    (
        V,
        "        nav->level = 3U;\n        (void)tui_ensure_artist(v, target->artist_id, target->artist_name, now_ms);",
        "        nav->level = 2U;\n        (void)tui_ensure_artist(v, target->artist_id, target->artist_name, now_ms);",
        None,
    ),
    (V, "    nav->open_restricted = (target->kind == TUI_OPEN_PLAYLIST) && target->restricted;", "    nav->open_restricted = false;", None),
    (
        V,
        "    if (focus == TUI_FOCUS_RIGHT) {\n        nav->want_id[0] = '\\0'; /* the user took over",
        "    if (false) {\n        nav->want_id[0] = '\\0'; /* the user took over",
        None,
    ),
    (V, "    } else if (panel == TUI_FOCUS_RIGHT && nav->want_id[0] != '\\0' && ds->count < TUI_WANT_MAX_ITEMS) {", "    } else if (false) {", None),
    (
        V,
        "            nav->cur[nav->level - 1U][TUI_FOCUS_RIGHT].selected = idx + (desc.play_all ? 1U : 0U);",
        "            nav->cur[nav->level - 1U][TUI_FOCUS_RIGHT].selected = idx;",
        None,
    ),
    (V, 'tui_find_id(tui_cache_peek(&v->cache, TUI_WEB_ARTISTS, ""), target->artist_id);', "TUI_IDX_NONE;", None),
    # --- API and worker
    (
        "src/spotify_api.c",
        "    if (track->artist_id[0] == '\\0') {\n        spotify_first_artist(element",
        "    if (false) {\n        spotify_first_artist(element",
        None,
    ),
    ("src/spotify_api.c", "    spotify_first_artist(album, track->artist_id, track->artist_name, sizeof(track->artist_name));", "", None),
    ("src/spotify_api.c", '    (void)spotify_item_identity(album, "album", track->album_id, uri);', "(void)uri;", None),
    (
        "src/spotify_api.c",
        '        !cJSON_IsObject(show) || !spotify_item_identity(show, "show", out->show_id, uri)) {',
        "        !cJSON_IsObject(show)) {",
        None,
    ),
    (
        "src/tui_web.c",
        "        status = spotify_api_search(&w->config, creds, req->query, SPOTIFY_SEARCH_ALL_TYPES, limit, req->offset,",
        '        status = spotify_api_search(&w->config, creds, "fixed", SPOTIFY_SEARCH_ALL_TYPES, limit, req->offset,',
        None,
    ),
    ("src/tui_web.c", "        memchr(req->query, '\\0', sizeof(req->query)) == NULL) {", "        false) {", None),
    # --- the loop (pty)
    (A, "        return tui_search_apply_result(&app->search, res);", "        return false;", "search_paging"),
    (
        A,
        "        if (tui_search_take_lookup(&app->search, res, &target)) {\n            tui_app_open_target(app, &target);",
        "        if (tui_search_take_lookup(&app->search, res, &target)) {",
        "search_opens",
    ),
]

from mutlib import run_mutants  # noqa: E402

run_mutants([(p, o, nw, pytest_cmd(e) if e else None) for p, o, nw, e in MUTANTS])
