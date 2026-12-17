"""Mutation spot-check for Iteration 5.1 (local library + manual sync): each mutant must turn a test red."""

import sys

UNIT = ["tmp/build-debug/test_c_units.exe"]
PRE = [sys.executable, "-B", "-m", "pytest", "tests/test_tui_preflight.py", "-q", "-x", "-k", "library or spotic_directory"]
L = "src/library_store.c"
V = "src/tui_views.c"
A = "src/tui_app.c"
P = "src/tui_panels.c"
PF = "src/tui_preflight.c"
M = "src/main.c"
# (file, old, new, command or None for the unit binary)
MUTANTS = [
    (
        L,
        "    if (!cJSON_IsString(id_item) || id_item->valuestring == NULL || strchr(id_item->valuestring, ':') != NULL ||\n        spotic_extract_entity_id(id_item->valuestring, type, id, SPOTIFY_ID_CAP) != 0) {",
        "    if (!cJSON_IsString(id_item) || id_item->valuestring == NULL) {",
        None,
    ),
    (L, "id_item->valuestring == NULL || strchr(id_item->valuestring, ':') != NULL ||", "id_item->valuestring == NULL ||", None),
    (L, " || version->valuedouble != (double)LIBRARY_SCHEMA_VERSION", "", None),
    (L, "    if ((size_t)cJSON_GetArraySize(array) > LIBRARY_MAX_ITEMS) {", "    if ((size_t)cJSON_GetArraySize(array) > 2U * LIBRARY_MAX_ITEMS) {", None),
    (L, "    if (platform_file_exists(lib_path)) {\n        old_buf", "    if (false) {\n        old_buf", None),
    (L, "        if (rc != 0 || platform_write_file_atomic(bak_path, old_buf, old_len, true) != 0) {", "        if (false) {", None),
    (L, "            if (refresh(library_at(&l, at), remote)) {", "            if (refresh(library_at(&l, at), remote) && false) {", None),
    (L, "    if (src[0] == '\\0' || strncmp(dst, src, cap) == 0) {", "    if (strncmp(dst, src, cap) == 0) {", None),
    (L, "        if (at < *l.count) {\n            if (refresh", "        if (false) {\n            if (refresh", None),
    (L, "                (*skipped)++;", "                (*skipped) += 0U;", None),
    (L, "        } else if (library_list_find(&l, (const char *)&entry) < *l.count) {", "        } else if (false) {", None),
    (L, "    (*l->count)--;\n    return true;", "    return true;", None),
    (L, "    if (rc == 1) {\n        status = SPOTIFY_OK; /* no file", "    if (false) {\n        status = SPOTIFY_OK; /* no file", None),
    (L, "    if (platform_ensure_dir(spotic_dir) != 0) {", "    if (false) {", None),
    (
        V,
        "        if (ds != NULL) {\n            ds->state = TUI_DS_READY;\n        }\n    }\n    return ds;",
        "        if (ds != NULL) {\n            ds->state = TUI_DS_LOADING;\n            (void)tui_post_page(v, ds);\n        }\n    }\n    return ds;",
        None,
    ),
    (
        V,
        "    } else if ((res->http_status == 403L || res->http_status == 404L) && res->kind == TUI_WEB_PLAYLIST_ITEMS) {",
        "    } else if (res->http_status == 403L && res->kind == TUI_WEB_PLAYLIST_ITEMS) {",
        None,
    ),
    (V, "    if (tui_kind_is_root(ds->kind)) {\n        return true; /* the root lists", "    if (false) {\n        return true; /* the root lists", None),
    (
        V,
        "    if (v->artists_sorted) {\n        tui_artists_reorder(v); /* new artists take their place",
        "    if (false) {\n        tui_artists_reorder(v); /* new artists take their place",
        None,
    ),
    (V, "    tui_resolve_open(v); /* an entity opened from the search may be in the library now */", "", None),
    (
        V,
        "    if (count > ds->count) {\n        (void)tui_dataset_append(ds, from_lib + ds->count * elem, count - ds->count);",
        "    if (false) {\n        (void)tui_dataset_append(ds, from_lib + ds->count * elem, count - ds->count);",
        None,
    ),
    (
        V,
        "        if (at < count) {\n            memcpy(ds->items + i * elem, from_lib + at * elem, elem);",
        "        if (false) {\n            memcpy(ds->items + i * elem, from_lib + at * elem, elem);",
        None,
    ),
    (
        A,
        "        tui_sync_abort(app, (res->error[0] != '\\0') ? res->error : \"The sync failed.\");\n        return;",
        "        tui_sync_commit(app);\n        return;",
        None,
    ),
    (A, "    if (typing) {\n        tui_app_search_typing(app, ev);", "    if (typing && letter != 'y') {\n        tui_app_search_typing(app, ev);", None),
    (A, "    if (tui_library_sync_active(app)) {\n        return false; /* modal", "    if (false) {\n        return false; /* modal", None),
    (A, "    if (changed && app->spotic_dir[0] != '\\0') {", "    if (app->spotic_dir[0] != '\\0') {", None),
    (
        A,
        "    more = info->has_next && info->count > 0U && tui_sync_loaded(s) < LIBRARY_MAX_ITEMS;",
        "    more = info->has_next && tui_sync_loaded(s) < LIBRARY_MAX_ITEMS;",
        None,
    ),
    (
        A,
        "        if (tui_search_active(&app->search)) {\n            tui_app_close_search(app); /* like a section key",
        "        if (false) {\n            tui_app_close_search(app); /* like a section key",
        None,
    ),
    (
        A,
        "    if (tui_library_sync_active(app) && res->request_id == app->sync.inflight_id) {\n        tui_sync_apply(app, res);",
        "    if (false) {\n        tui_sync_apply(app, res);",
        None,
    ),
    (
        A,
        '    if (tui_library_sync_active(app) && req->request_id == app->sync.inflight_id) {\n        tui_sync_abort(app, "The Web API worker is busy.");',
        '    if (false) {\n        tui_sync_abort(app, "The Web API worker is busy.");',
        None,
    ),
    (A, "    app->sync.phase = TUI_SYNC_IDLE;\n    app->sync.inflight_id = 0U;", "    app->sync.inflight_id = 0U;", None),
    (
        A,
        "    library_store_free(&app->library);\n    app->library = *lib;\n    library_store_init(lib); /* moved",
        "    library_store_free(&app->library);\n    app->library = *lib; /* moved",
        None,
    ),
    (P, "    } else if (ds->kind == TUI_WEB_ARTISTS || ds->kind == TUI_WEB_PLAYLISTS || ds->kind == TUI_WEB_SHOWS) {", "    } else if (false) {", None),
    (
        PF,
        "    rc = tui_preflight_library(cfg, &res->library);\n    if (rc != 0) {\n        return rc;\n    }",
        "    rc = tui_preflight_library(cfg, &res->library);\n    if (false) {\n        return rc;\n    }",
        PRE,
    ),
    (
        PF,
        "    status = library_store_load(cfg->spotic_dir, library, NULL, err, sizeof(err));\n    if (status == SPOTIFY_OK) {",
        "    status = library_store_load(cfg->spotic_dir, library, NULL, err, sizeof(err));\n    if (true) {",
        PRE,
    ),
    (M, "    if (!have_data || !have_root) {", "    if (!have_data || (!explicit_endpoint && !have_root)) {", PRE),
]

from mutlib import run_mutants  # noqa: E402

run_mutants(MUTANTS)
