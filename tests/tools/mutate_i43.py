"""Mutation spot-check for Iteration 4.3 (each mutant must turn the unit tests, or the named pytest, red)."""

import sys

UNIT = ["tmp/build-debug/test_c_units.exe"]


def pytest_cmd(expression: str) -> list[str]:
    return [sys.executable, "-B", "-m", "pytest", "tests/test_tui_pty.py", "-q", "-x", "-k", expression]


V = "src/tui_views.c"
P = "src/tui_panels.c"
# (file, old, new, pytest -k expression or None for the unit binary)
MUTANTS = [
    # --- the three required by the specification
    (
        V,
        "        nav->level = 2U;\n        if (nav->open_idx[0] != TUI_IDX_NONE) {",
        "        nav->level = 3U;\n        if (nav->open_idx[0] != TUI_IDX_NONE) {",
        None,
    ),  # Esc from level 3 does not go back
    (
        V,
        "        if (nav->open_idx[0] != TUI_IDX_NONE) {\n            nav->cur[1][TUI_FOCUS_LEFT].selected = nav->open_idx[0];\n        }",
        "",
        None,
    ),  # the left panel does not return to the opened artist
    (
        V,
        "    if (first == 1U && cur->selected == 0U) {",
        "    if (first == 1U && cur->selected == 0U && !nav->open_restricted) {",
        None,
    ),  # no "Play all" on a restricted playlist
    (
        V,
        "        if (section == TUI_SECTION_RADIO) {\n            if (spotic_build_station_uri",
        "        if (false) {\n            if (spotic_build_station_uri",
        None,
    ),  # Radio opens the albums
    # --- cache
    (V, "           (uint64_t)web_cache_ttl_s(ds->kind) * 1000U;", "           (uint64_t)web_cache_ttl_s(ds->kind) * 1000U + 1U;", None),
    (
        V,
        "        if (details >= TUI_CACHE_DETAIL_CAP && lru_slot != TUI_CACHE_SLOTS) {",
        "        if (details > TUI_CACHE_DETAIL_CAP && lru_slot != TUI_CACHE_SLOTS) {",
        None,
    ),
    (
        V,
        "        if (cache->slots[i] != NULL && cache->slots[i]->kind == kind && strcmp(cache->slots[i]->id, id) == 0) {\n            tui_cache_drop_slot(cache, i);",
        "        if (false) {\n            tui_cache_drop_slot(cache, i);",
        None,
    ),
    (
        V,
        "                if (lru_slot == TUI_CACHE_SLOTS || cache->slots[i]->last_used < cache->slots[lru_slot]->last_used) {",
        "                if (lru_slot == TUI_CACHE_SLOTS || cache->slots[i]->last_used > cache->slots[lru_slot]->last_used) {",
        None,
    ),  # evicts the newest
    (V, "    if (n > TUI_LIST_MAX_ITEMS - ds->count) {\n        n = TUI_LIST_MAX_ITEMS - ds->count;\n    }", "", None),
    # --- answers
    (
        V,
        "    if (ds == NULL || ds->inflight_id == 0U || ds->inflight_id != res->request_id) {",
        "    if (ds == NULL || ds->inflight_id == 0U) {",
        None,
    ),  # stale answers are applied
    (
        V,
        "    } else if ((res->http_status == 403L || res->http_status == 404L) && res->kind == TUI_WEB_PLAYLIST_ITEMS) {",
        "    } else if (false && res->kind == TUI_WEB_PLAYLIST_ITEMS) {",
        None,
    ),
    (
        V,
        "        ds->has_next = info->has_next && info->count > 0U && ds->count < TUI_LIST_MAX_ITEMS;",
        "        ds->has_next = info->has_next && ds->count < TUI_LIST_MAX_ITEMS;",
        None,
    ),
    (V, "        ds->next_offset = info->next_offset;\n", "", None),
    (
        V,
        "    tui_pump(v, section);\n    return true;\n}\n\nbool tui_views_take_notice",
        "    return true;\n}\n\nbool tui_views_take_notice",
        None,
    ),  # no automatic next page
    ("src/tui_views.h", "#define TUI_PRELOAD_MARGIN 3U", "#define TUI_PRELOAD_MARGIN 2U", None),
    # --- navigation
    (V, '            (void)snprintf(v->radio_id, sizeof(v->radio_id), "%s", a->id);\n', "", None),
    (
        V,
        "        sel = (sel > 0U) ? sel - 1U : 0U;\n        break;\n    case TUI_MOVE_DOWN:",
        "        sel = sel - 1U;\n        break;\n    case TUI_MOVE_DOWN:",
        None,
    ),
    (V, "        nav->cur[0][1 - (int)focus].selected = sel;\n", "", None),
    (V, "        if (e->is_local || e->id[0] == '\\0') {", "        if (false) {", None),
    (V, "    if (ds == NULL || ds->state == TUI_DS_ERROR) { /* retry */", "    if (ds == NULL) { /* retry */", None),
    (
        V,
        "    nav->level = 1U;\n    nav->want_id[0] = '\\0';\n    (void)tui_ensure(v, tui_root_kind(section), \"\", now_ms);",
        "    nav->want_id[0] = '\\0';\n    (void)tui_ensure(v, tui_root_kind(section), \"\", now_ms);",
        None,
    ),
    (
        V,
        "            nav->cur[0][TUI_FOCUS_LEFT].selected = nav->open_idx[0];\n            nav->cur[0][TUI_FOCUS_RIGHT].selected = nav->open_idx[0];",
        "            nav->cur[0][TUI_FOCUS_LEFT].selected = 0U;\n            nav->cur[0][TUI_FOCUS_RIGHT].selected = 0U;",
        None,
    ),
    ("src/tui_app.c", "        if (tui_views_back(&app->views, app->section, &app->focus)) {", "        if (false) {", None),
    ("src/tui_app.c", "        tui_app_take_notice(app);\n        return false;\n    case TUI_KEY_ESC:", "        return false;\n    case TUI_KEY_ESC:", None),
    # --- review of 4.3
    (
        V,
        "    ds = tui_cache_get(&v->cache, desc.kind, desc.id);\n    first = (*focus",
        "    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);\n    first = (*focus",
        None,
    ),  # the list on screen can be evicted
    (V, '        nav->cur[1][TUI_FOCUS_RIGHT].selected = nav->open_idx[1] + 1U; /* row 0 is "Play all" */\n', "", None),  # Esc from level 3 forgets the album
    (V, "    return cur->selected != before.selected || cur->scroll_top != before.scroll_top;\n}", "    return false;\n}", None),  # a move never redraws
    # --- panels
    ("src/tui_panels.c", "    return ((lines == 0U) ? 1U : lines) + 1U;", "    return ((lines == 0U) ? 1U : lines) + 0U;", None),
    ("src/tui_panels.c", "    if (suffix[0] == '\\0' || width <= suffix_w + 3U) {", "    if (true) {", None),
    (
        "src/tui_panels.c",
        "    if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && (nav->open_restricted || (ds != NULL && ds->play_only))) {\n        tui_draw_restricted_notice(scr, &area);",
        "    if (false) {\n        tui_draw_restricted_notice(scr, &area);",
        None,
    ),
    (
        "src/tui_panels.c",
        "    if (app->section != TUI_SECTION_RADIO || app->views.radio_id[0] == '\\0' || ds->kind != TUI_WEB_ARTISTS) {",
        "    if (true) {",
        None,
    ),
    (
        "src/tui_panels.c",
        '            (void)snprintf(scratch, sizeof(scratch), "%.4s", a->release_date);',
        '            (void)snprintf(scratch, sizeof(scratch), "%.7s", a->release_date);',
        None,
    ),
    # --- the albums table: Type and Tracks columns (after 5.2)
    (P, '                base = "Single";', '                base = "Album";', None),
    (P, '                base = "Compil.";', '                base = "Single";', None),
    (P, "            if (a->total_tracks > 0U) {", "            if (a->total_tracks >= 0U) {", None),  # a missing count reads 0 instead of n/a
    (
        P,
        "        if (content_w >= TUI_ALBUM_TITLE_MIN + 3U * g + TUI_ALBUM_TYPE_W + TUI_ALBUM_TRACKS_W + 4U) {",
        "        if (content_w >= TUI_ALBUM_TITLE_MIN + 2U * g + TUI_ALBUM_TYPE_W + TUI_ALBUM_TRACKS_W + 4U) {",
        None,
    ),  # Tracks kept one step too long
    (
        P,
        "        } else if (content_w >= TUI_ALBUM_TITLE_MIN + 2U * g + TUI_ALBUM_TYPE_W + 4U) {",
        "        } else if (content_w >= TUI_ALBUM_TITLE_MIN + 1U * g + TUI_ALBUM_TYPE_W + 4U) {",
        None,
    ),  # Type kept one step too long
    (
        P,
        "        if (widths[col] == 0U) { /* a column the panel is too narrow for */\n            continue;\n        }\n",
        "",
        None,
    ),  # a hidden column is drawn
    (
        P,
        "        if (widths[col] == 0U) {\n            continue;\n        }\n        (void)tui_screen_put_text(scr, x, y, widths[col], tui_panels_header",
        "        (void)tui_screen_put_text(scr, x, y, widths[col], tui_panels_header",
        None,
    ),  # a hidden header is drawn
    (P, '{"Title", "Type", "Tracks", "Year"}', '{"Title", "Tracks", "Type", "Year"}', None),
    # --- worker and client
    (
        "src/tui_web.c",
        "    platform_mutex_unlock(&w->mutex);\n    return stop;\n}",
        "    platform_mutex_unlock(&w->mutex);\n    return stop && false;\n}",
        None,
    ),  # stopping does not abort the request
    (
        "src/tui_web.c",
        "                    blocked_until_ms = platform_now_ms() + (uint64_t)block_s * 1000U;",
        "                    blocked_until_ms = 0U;",
        None,
    ),  # no back-off after a 429
    (
        "src/http_client.c",
        "    if (g_abort_fn != NULL) {\n        HTTP_SETOPT(CURLOPT_NOPROGRESS, 0L);",
        "    if (false) {\n        HTTP_SETOPT(CURLOPT_NOPROGRESS, 0L);",
        None,
    ),
    ("src/tui_web.c", "        res->http_status = w->error_info.http_status;", "        res->http_status = 0L;", None),
    # --- the loop (pty)
    ("src/tui_app.c", "            (void)tui_app_pump_web(&app, env->web);", "            (void)env;", "artists_drill_down"),
    (
        "src/main.c",
        "                tui_web_stop(&web); /* aborts a request in flight; the credentials are wiped by the thread */",
        "                tui_web_stop(&web);\n                http_client_set_abort_check(NULL, NULL);",
        None,
    )
    if False
    else ("src/tui_web.c", "    http_client_set_abort_check(tui_web_abort_check, w);", "    http_client_set_abort_check(NULL, NULL);", "quit_does_not_wait"),
]

from mutlib import run_mutants  # noqa: E402

run_mutants([(p, o, nw, pytest_cmd(e) if e else None) for p, o, nw, e in MUTANTS])
