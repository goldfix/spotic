"""Mutation spot-check for Iteration 5.2 (library editing: Add by web URL, quick add, Delete): each mutant must turn a test red."""

import sys

from mutlib import run_mutants

U = "src/uri_parser.c"
T = "src/tui_modal.c"
A = "src/tui_app.c"
V = "src/tui_views.c"
L = "src/library_store.c"
API = "src/spotify_api.c"
R = "src/tui_render.c"
SORT = [sys.executable, "-B", "-m", "pytest", "tests/test_tui_pty.py", "-q", "-x", "-k", "alphabetical or stays_at_the_end"]
# (file, old, new, command or None for the unit binary)
MUTANTS = [
    # --- the Web URL parser
    (
        U,
        "    if (strncmp(url, SPOTIC_WEB_PREFIX, SPOTIC_WEB_PREFIX_LEN) != 0) {\n        return -1;\n    }\n    p = url + SPOTIC_WEB_PREFIX_LEN;",
        '    if (strncmp(url, "spotify:artist:", 15U) == 0) {\n        if (out_type != NULL) {\n            *out_type = "artist";\n        }\n        return spotic_extract_entity_id(url + 15U, "artist", out_id, out_cap);\n    }\n'
        "    if (strncmp(url, SPOTIC_WEB_PREFIX, SPOTIC_WEB_PREFIX_LEN) != 0) {\n        return -1;\n    }\n    p = url + SPOTIC_WEB_PREFIX_LEN;",
        None,
    ),  # a canonical URI is accepted
    (
        U,
        "    if (strncmp(url, SPOTIC_WEB_PREFIX, SPOTIC_WEB_PREFIX_LEN) != 0) {\n        return -1;\n    }\n    p = url + SPOTIC_WEB_PREFIX_LEN;",
        '    if (strncmp(url, "http://open.spotify.com/", 24U) == 0) {\n        p = url + 24U;\n    } else if (strncmp(url, SPOTIC_WEB_PREFIX, SPOTIC_WEB_PREFIX_LEN) != 0) {\n        return -1;\n    } else {\n        p = url + SPOTIC_WEB_PREFIX_LEN;\n    }',
        None,
    ),  # http:// is accepted
    (U, "    if (*p != '\\0' && *p != '?' && *p != '#') {", "    if (false) {", None),  # an extra path segment is accepted
    (
        U,
        "        if (loc_len < SPOTIC_WEB_LOCALE_MIN || loc_len > SPOTIC_WEB_LOCALE_MAX || p[loc_len] != '/') {",
        "        if (loc_len > SPOTIC_WEB_LOCALE_MAX || p[loc_len] != '/') {",
        None,
    ),
    (
        U,
        "        if (loc_len < SPOTIC_WEB_LOCALE_MIN || loc_len > SPOTIC_WEB_LOCALE_MAX || p[loc_len] != '/') {",
        "        if (loc_len < SPOTIC_WEB_LOCALE_MIN || p[loc_len] != '/') {",
        None,
    ),
    (
        U,
        "    if (!spotic_id_is_valid(p, id_len) || id_len >= out_cap) {\n        return -1;\n    }\n    p += id_len;",
        "    if (!spotic_id_is_valid(p, id_len) || id_len > out_cap) {\n        return -1;\n    }\n    p += id_len;",
        None,
    ),
    (
        U,
        "c <= 0x20U || c == 0x7FU || total >= SPOTIC_MAX_WEB_URL_LEN",
        "c < 0x20U || c == 0x7FU || total >= SPOTIC_MAX_WEB_URL_LEN",
        None,
    ),  # a space inside is accepted
    (U, "c <= 0x20U || c == 0x7FU || total >= SPOTIC_MAX_WEB_URL_LEN", "c <= 0x20U || c == 0x7FU || total > SPOTIC_MAX_WEB_URL_LEN", None),  # one byte too many
    # --- the Add dialog
    (T, "    if (strcmp(type, tui_modal_section_type(a->section)) != 0) {", "    if (false) {", None),  # the kind of the URL is not compared with the section
    (A, "(letter == 'q' && !typing && !dialog)", "(letter == 'q' && !typing)", None),  # Q quits while typing in the dialog
    (
        T,
        "    a->force_play_only = (a->section == TUI_SECTION_PLAYLISTS);",
        "    a->force_play_only = false;",
        None,
    ),  # a hidden playlist is not saved as play-only
    (T, "    if (a->name_required && strcmp(a->pending_id, id) == 0) {", "    if (false) {", None),  # a second Enter with no name asks again
    (
        T,
        "    if (m->add.lookup_inflight) {\n        return TUI_MODAL_ACT_NONE;",
        "    if (false) {\n        return TUI_MODAL_ACT_NONE;",
        None,
    ),  # editing while the answer is awaited
    (
        T,
        "    while (start < end && (src[start] == ' ' || src[start] == '\\t')) {\n        ++start;",
        "    while (false) {\n        ++start;",
        None,
    ),  # leading spaces are kept
    (T, "            a->name_required = false;\n", "", None),  # editing the URL keeps "name required"
    (
        A,
        "    if (app->modal.kind != TUI_MODAL_ADD || !a->lookup_inflight || res->request_id != a->inflight_id) {",
        "    if (app->modal.kind != TUI_MODAL_ADD || !a->lookup_inflight) {",
        None,
    ),  # a stale answer is taken
    (
        A,
        "        if (res->http_status == 403L || res->http_status == 404L) {",
        "        if (res->http_status == 404L) {",
        None,
    ),  # 403 is an error, not "hidden"
    (
        A,
        '    if (app->section == TUI_SECTION_RADIO) {\n        tui_app_set_toast(app, "Switch to Artists (A) to add artists.", app->now_ms);',
        '    if (false) {\n        tui_app_set_toast(app, "Switch to Artists (A) to add artists.", app->now_ms);',
        None,
    ),
    (A, "    } else if (added == LIBRARY_ADD_NEW && app->spotic_dir[0] != '\\0') {", "    } else if (false) {", None),  # an add is not written (no .bak either)
    (
        L,
        "    if (library_list_find(&l, (const char *)item) < *l.count) {\n        return LIBRARY_ADD_PRESENT;",
        "    if (false) {\n        return LIBRARY_ADD_PRESENT;",
        None,
    ),  # an id already listed is added again
    # --- quick add from the search
    (
        A,
        "        copy.p.items_restricted = false; /* a search never says: opening the playlist finds out (403/404) */",
        "        copy.p.items_restricted = true;",
        None,
    ),
    (
        A,
        "    if (sel == TUI_SEL_MORE || (type != TUI_SR_ARTISTS && type != TUI_SR_PLAYLISTS && type != TUI_SR_SHOWS)) {",
        "    if (sel == TUI_SEL_MORE) {",
        None,
    ),
    (
        A,
        "    if (letter == 'd') {\n        tui_app_quick_add(app);\n        return true;\n    }",
        "    if (false) {\n        tui_app_quick_add(app);\n        return true;\n    }",
        None,
    ),  # D on a result opens the dialog instead
    # --- Delete
    (
        A,
        "        tui_modal_open_delete(&app->modal, app->section, id, name);\n        app->dirty = true;",
        "        tui_modal_open_delete(&app->modal, app->section, id, name);\n        tui_delete_confirm(app);\n        app->dirty = true;",
        None,
    ),  # no confirmation
    (
        T,
        "        if (ev->kind == TUI_KEY_ESC || tui_key_is_letter(ev, 'n')) {\n            return TUI_MODAL_ACT_CANCEL;",
        "        if (ev->kind == TUI_KEY_ESC || tui_key_is_letter(ev, 'n')) {\n            return TUI_MODAL_ACT_CONFIRM;",
        None,
    ),  # N / Esc remove
    (
        A,
        "    if (dialog) {\n        tui_app_modal_key(app, ev);",
        "    if (dialog && letter != 'y') {\n        tui_app_modal_key(app, ev);",
        None,
    ),  # Y in the dialog is the sync
    (
        A,
        "    if (app->spotic_dir[0] != '\\0') {\n        why[0] = '\\0';\n        if (library_store_save(app->spotic_dir, &copy, why, sizeof(why)) != SPOTIFY_OK) {\n            library_store_free(&copy);",
        "    if (false) {\n        why[0] = '\\0';\n        if (library_store_save(app->spotic_dir, &copy, why, sizeof(why)) != SPOTIFY_OK) {\n            library_store_free(&copy);",
        None,
    ),  # a removal is not written
    (V, "        if (nav->level >= 2U && strcmp(nav->open_id[0], id) == 0) {", "        if (false) {", None),  # the removed entity stays open at level 2
    (
        V,
        "                *focus = TUI_FOCUS_LEFT;\n            }\n        } else {",
        "                *focus = TUI_FOCUS_RIGHT;\n            }\n        } else {",
        None,
    ),
    (V, "    if (!(nav->level == 1U || (nav->level == 2U && focus == TUI_FOCUS_LEFT))) {", "    if (false) {", None),  # X on the albums of level 2
    (
        V,
        "    if (cur->selected > removed) {\n        --cur->selected;",
        "    if (false) {\n        --cur->selected;",
        None,
    ),  # a cursor after the removed row does not follow its entry
    (
        V,
        "            if (ds->orig[j] > removed) {\n                --ds->orig[j];",
        "            if (ds->orig[j] > removed && false) {\n                --ds->orig[j];",
        None,
    ),  # the A-Z undo order loses track of the library
    (V, "            tui_shift_index(&nav->open_idx[0], index);", "            (void)index;", None),  # the opened entity moves with its row
    (V, "    if (section == TUI_SECTION_ARTISTS && strcmp(v->radio_id, id) == 0) {", "    if (false) {", None),  # the Radio mark of a removed artist stays
    (V, "    if (nav->level != 1U) {\n        return false;\n    }\n    for (panel", "    if (false) {\n        return false;\n    }\n    for (panel", None),
    # --- the text input and the dialogs
    (
        T,
        "    while (start < cursor && shown + cursor_w > inner_w) {",
        "    while (start < cursor && shown + 1U > inner_w) {",
        None,
    ),  # a wide character at the edge hides the cursor
    (
        T,
        "        if (cursor_w == 0U) { /* a combining mark: nothing to show of it, so the cursor is a blank cell */",
        "        if (false) { /* a combining mark: nothing to show of it, so the cursor is a blank cell */",
        None,
    ),
    (
        R,
        "    if (app->modal.kind != TUI_MODAL_NONE) {\n        text = tui_modal_footer_text(app->modal.kind);\n    }",
        "    if (false) {\n        text = tui_modal_footer_text(app->modal.kind);\n    }",
        None,
    ),
    # --- alphabetical Playlists and Podcasts (sorted once, at the start)
    (L, "        if (ca >= 'A' && ca <= 'Z') {\n            ca += 'a' - 'A';\n        }\n", "", None),  # the case is not ignored
    (
        L,
        "library_name_cmp((const char *)(base + order[j - 1U] * elem + name_off), name) > 0",
        "library_name_cmp((const char *)(base + order[j - 1U] * elem + name_off), name) >= 0",
        None,
    ),  # not stable
    (
        L,
        "    if (count < 2U) {\n        return true;\n    }\n    if (count > SIZE_MAX / elem",
        "    if (count < 3U) {\n        return true;\n    }\n    if (count > SIZE_MAX / elem",
        None,
    ),
    (L, "    memcpy(base, copy, count * elem);\n", "", None),  # the sorted copy is never put back
    (
        L,
        "library_sort_list(lib->podcasts, lib->podcast_count, sizeof(*lib->podcasts), offsetof(spotify_show_t, name))",
        "library_sort_list(lib->podcasts, lib->podcast_count, sizeof(*lib->podcasts), offsetof(spotify_show_t, id))",
        None,
    ),  # podcasts sorted by id
    ("src/tui_preflight.c", "        (void)library_store_sort_names(library);\n", "", SORT),  # nothing is sorted at the start
    # --- the Web API
    (API, '"playlist", "playlists", out, sizeof(*out)', '"playlist", "shows", out, sizeof(*out)', None),
]

run_mutants(MUTANTS)
