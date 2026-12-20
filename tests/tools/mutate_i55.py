"""Mutation spot-check for the lists kept on disk (Iteration 5.5, web_cache.* and their use in tui_views.c / tui_app.c):
each mutant must turn the unit tests, or the named pytest, red."""

import sys

from mutlib import run_mutants

W = "src/web_cache.c"
V = "src/tui_views.c"
A = "src/tui_app.c"
DISK = [sys.executable, "-B", "-m", "pytest", "tests/test_tui_pty.py", "-q", "-x", "-k", "kept_on_disk"]
# (file, old, new, command or None for the unit binary)
MUTANTS = [
    # --- the codec and the rules of the files
    (W, '        return "episodes";', "        return NULL;", None),  # episodes are not cached
    (
        W,
        "    return web_cache_kind_ok(kind) ? WEB_CACHE_TTL_S : 0U;",
        "    return (web_cache_kind_ok(kind) || true) ? WEB_CACHE_TTL_S : 0U;",
        None,
    ),  # every kind has a TTL
    (W, "    if (len == 0U || len >= SPOTIFY_ID_CAP) {", "    if (len >= SPOTIFY_ID_CAP) {", None),  # an empty id names a file
    (W, "(c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {", "(c >= 'a' && c <= 'z'))) {", None),  # capital letters are not Base62
    (W, "|| l == NULL || l->count > WEB_CACHE_MAX_ITEMS ||", "|| l == NULL || l->count >= WEB_CACHE_MAX_ITEMS ||", None),  # a full list is refused
    (W, "|| l->fetched_at < 0 ||", "|| l->fetched_at < -1 ||", None),  # a negative date is written
    (W, "(l->count > 0U && l->items == NULL)", "false", None),  # a count with no items
    (W, "version->valuedouble != (double)WEB_CACHE_SCHEMA_VERSION", "version->valuedouble < (double)WEB_CACHE_SCHEMA_VERSION", None),  # a newer version is read
    (W, "strcmp(file_id->valuestring, id) != 0", "(strcmp(file_id->valuestring, id) != 0 && false)", None),  # the file of another list
    (W, "strcmp(tag->valuestring, wc_tag(kind)) != 0", "(strcmp(tag->valuestring, wc_tag(kind)) != 0 && false)", None),  # the file of another kind
    (
        W,
        "if (!cJSON_IsNumber(fetched) || fetched->valuedouble < 0.0 || fetched->valuedouble > 1.0e12) {",
        "if (!cJSON_IsNumber(fetched) || fetched->valuedouble < 0.0 || fetched->valuedouble > 1.0e14) {",
        None,
    ),  # a date in the year 300000
    (
        W,
        "if (!cJSON_IsNumber(fetched) || fetched->valuedouble < 0.0 || fetched->valuedouble > 1.0e12) {",
        "if (!cJSON_IsNumber(fetched) || fetched->valuedouble < -5.0 || fetched->valuedouble > 1.0e12) {",
        None,
    ),  # a negative date
    (
        W,
        "(size_t)cJSON_GetArraySize(array) > WEB_CACHE_MAX_ITEMS))",
        "(size_t)cJSON_GetArraySize(array) >= WEB_CACHE_MAX_ITEMS))",
        None,
    ),  # a full list is refused
    (W, "    if (ok && count >= WEB_CACHE_MAX_ITEMS) {", "    if (ok && count > WEB_CACHE_MAX_ITEMS) {", None),  # a full list may claim a next page
    (
        W,
        'strcmp(e->item_type, "episode") != 0 && strcmp(e->item_type, "unknown") != 0) {',
        'strcmp(e->item_type, "episode") != 0) {',
        None,
    ),  # "unknown" items are refused
    (W, "spotic_validate_uri(uri->valuestring) != 0) {", "false) {", None),  # any text is a URI
    (W, "|| strcmp(id, item->valuestring) != 0) {", ") {", None),  # a link is taken for an id
    # --- the directory and its limit
    (W, "scan.n <= WEB_CACHE_MAX_FILES", "scan.n < WEB_CACHE_MAX_FILES", None),  # trimmed one file too early
    (W, "scan.v[i].fetched = INT64_MAX;", "scan.v[i].fetched = 0;", None),  # the list just saved may be the one that goes
    (W, "for (i = 0U; i + WEB_CACHE_KEEP_FILES < scan.n; ++i) {", "for (i = 0U; i + WEB_CACHE_KEEP_FILES <= scan.n; ++i) {", None),  # one file too many removed
    (W, "return (a->fetched < b->fetched) ? -1 : 1;", "return (a->fetched < b->fetched) ? 1 : -1;", None),  # the newest go first
    (
        W,
        "        status = SPOTIFY_OK; /* no file: nothing cached */",
        "        status = SPOTIFY_ERR_PROTOCOL; /* no file: nothing cached */",
        None,
    ),  # no file is an error
    (
        W,
        "    } else {\n        if (existed != NULL) {\n            *existed = true;\n        }\n        status = web_cache_from_json(",
        "    } else {\n        status = web_cache_from_json(",
        None,
    ),  # a valid file does not say that it exists
    # --- what tui_views does with them
    (
        V,
        "    if (!v->open_any_age && (age_s >= (int64_t)web_cache_ttl_s(kind) || age_s < -WEB_CACHE_FUTURE_SLACK_S)) {",
        "    if (!v->open_any_age && (age_s >= (int64_t)web_cache_ttl_s(kind) + 100000 || age_s < -WEB_CACHE_FUTURE_SLACK_S)) {",
        None,
    ),  # an expired copy is used
    (
        V,
        "    if (!v->open_any_age && (age_s >= (int64_t)web_cache_ttl_s(kind) || age_s < -WEB_CACHE_FUTURE_SLACK_S)) {",
        "    if (!v->open_any_age && (age_s >= (int64_t)web_cache_ttl_s(kind))) {",
        None,
    ),  # a copy from the future is believed
    (
        V,
        "    ds->aged_ms = (age_s > 0) ? (uint64_t)age_s * 1000U : 0U;",
        "    ds->aged_ms = 0U * (uint64_t)age_s;",
        None,
    ),  # a copy is as young as the day it is read
    (
        V,
        "    ds->has_next = list->has_next && ds->kind != TUI_WEB_ARTIST_ALBUMS; /* the albums go on through tui_albums_resume() */",
        "    ds->has_next = list->has_next; /* the albums go on through tui_albums_resume() */",
        None,
    ),  # the albums may ask for more pages
    (
        V,
        "    ds->has_next = false; /* what the copy has is all there is: more pages would only fail again */",
        "    (void)ds;",
        None,
    ),  # a stale copy asks for more pages
    (V, "    ds->stale = true;\n    tui_age_text", "    tui_age_text", None),  # a stale copy looks fresh
    (
        V,
        "        if (partial) {\n            return; /* a forced reload keeps the old copy until it is complete */\n        }",
        "        (void)0;",
        None,
    ),  # a reload overwrites the copy page by page
    (
        V,
        "        ds->defer_save = false;\n    }\n    memset(&list, 0, sizeof(list));",
        "    }\n    memset(&list, 0, sizeof(list));",
        None,
    ),  # the reload stays deferred forever
    (V, "    ds->defer_save = force;", "    ds->defer_save = false;", None),  # a reload saves at once
    (
        V,
        "    if (!force) {\n        ds = tui_disk_open(v, kind, id, now_ms);",
        "    if (true) {\n        ds = tui_disk_open(v, kind, id, now_ms);",
        None,
    ),  # a reload reads the disk
    (
        V,
        "    if (!force && ds != NULL && (tui_cache_fresh(ds, now_ms) || (v->open_any_age && ds->state != TUI_DS_ERROR))) {",
        "    if (ds != NULL && (tui_cache_fresh(ds, now_ms) || (v->open_any_age && ds->state != TUI_DS_ERROR))) {",
        None,
    ),  # a reload takes what is in memory
    (V, "    if (ds->stale) {\n        return false;", "    if (false) {\n        return false;", None),  # a stale copy is never asked again
    (
        V,
        "    return ds->aged_ms + ((now_ms < ds->loaded_at_ms) ? 0U : now_ms - ds->loaded_at_ms) <",
        "    return ((now_ms < ds->loaded_at_ms) ? 0U : now_ms - ds->loaded_at_ms) <",
        None,
    ),  # the age on disk does not count
    (
        V,
        "            ds->fetched_s = platform_unix_time_s();\n        }\n        if (info->offset == 0U) {",
        "            (void)0;\n        }\n        if (info->offset == 0U) {",
        None,
    ),  # the file is dated 1970
    (V, "    tui_disk_save(v, ds); /* both series are in: the list is whole */", "    (void)0;", None),  # the albums are never saved
    (
        V,
        '            tui_albums_fail(v, ds, "Too many pending requests."); /* the own albums are shown, the rest is missing */\n            return;',
        "            (void)0;",
        None,
    ),  # a series that cannot be asked goes unnoticed
    (V, "    (void)tui_disk_stale(v, ds, text, ds->stage_count == 0U);", "    (void)0;", None),  # no copy for a failed albums series
    (V, '        (void)tui_disk_stale(v, ds, "The Web API worker is busy.", true);', "        (void)0;", None),  # no copy when the worker refuses
    (V, "            if (!tui_disk_stale(v, ds, res->error, true)) {", "            if (true) {", None),  # no copy for a failed first page
    (V, '        (void)tui_disk_stale(v, ds, "Too many pending requests.", true);', "        (void)0;", None),  # no copy when the outbox is full
    (
        V,
        "        ds->next_offset = info->next_offset;\n        tui_disk_save(v, ds);",
        "        ds->next_offset = info->next_offset;",
        None,
    ),  # a page is never saved
    (
        V,
        '    if (ds != NULL && ds->inflight_id != 0U) {\n        tui_set_notice(v, "This list is still loading.");',
        '    if (false) {\n        tui_set_notice(v, "This list is still loading.");',
        None,
    ),  # a second reload while loading
    (
        V,
        "if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && (nav->open_restricted || (ds != NULL && ds->play_only))) {\n        tui_set_notice(",
        "if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && false) {\n        tui_set_notice(",
        None,
    ),  # a playlist that cannot be listed is reloaded
    (
        V,
        "if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && (nav->open_restricted || (ds != NULL && ds->play_only))) {\n        tui_set_notice(",
        "if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && (nav->open_restricted)) {\n        tui_set_notice(",
        None,
    ),  # only a known restriction counts
    (
        V,
        '!web_cache_kind_ok(desc.kind)) {\n        tui_set_notice(v, "Nothing to reload',
        'false) {\n        tui_set_notice(v, "Nothing to reload',
        None,
    ),  # the library lists are "reloaded"
    (
        V,
        "    nav->cur[nav->level - 1U][TUI_FOCUS_RIGHT] = (tui_cursor_t){0U, 0U};\n    tui_pump(v, section);",
        "    tui_pump(v, section);",
        None,
    ),  # the cursor stays where it was
    (V, "    } else if (age_s < 2 * 86400) {", "    } else if (age_s < 86400) {", None),  # a day and a half is "1 days"
    (V, "(unsigned long long)(age_s / 3600));", "(unsigned long long)(age_s / 60));", None),  # hours counted as minutes
    (
        W,
        '    if (len < 6U || strcmp(name + len - 5U, ".json") != 0) {\n        return false;\n    }',
        '    if (len >= 6U && strcmp(name + len - 5U, ".json") == 0) {\n        return true;\n    }\n    if (true) {\n        return false;\n    }',
        None,
    ),  # every .json file is ours
    (
        W,
        "        if (len > tag_len + 6U && strncmp(name, tag, tag_len) == 0 && name[tag_len] == '_' &&",
        "        if (len > tag_len + 6U && strncmp(name, tag, tag_len) == 0 &&",
        None,
    ),  # the underscore is optional
    (
        W,
        "            if (!wc_id_ok(id)) {\n                return false;\n            }\n            if (kind_out != NULL) {",
        "            if (kind_out != NULL) {",
        None,
    ),  # the id part is not checked
    (
        V,
        '    if (age_s < 60) {\n        (void)snprintf(out, cap, "%s", "less than a minute");\n    } else if',
        '    if (false) {\n        (void)snprintf(out, cap, "%s", "less than a minute");\n    } else if',
        None,
    ),  # "0 min ago"
    (
        V,
        "    if (ds->stale) { /* a list that was asking has never been a copy: it has just become one */\n        tui_resolve_open(v);\n        tui_apply_want(v);\n    }",
        "    (void)0;",
        None,
    ),  # a refused request leaves the search's target unresolved
    (
        V,
        "        if (!ds->stale) {\n            return true;\n        }\n    }\n    tui_resolve_open(v);",
        "        return true;\n    }\n    tui_resolve_open(v);",
        None,
    ),  # a failed answer shown from a copy is not resolved
    (
        V,
        "    tui_resolve_open(v); /* a list read from disk is there at once: the entity may be in it */\n",
        "",
        None,
    ),  # a search target read from disk stays unresolved
    # --- the key and the directory
    (
        A,
        "        if (!tui_search_active(&app->search)) {\n            (void)tui_views_refresh",
        "        if (true) {\n            (void)tui_views_refresh",
        None,
    ),  # E acts under the search results
    (A, "            tui_views_set_cache_dir(&app.views, cache_dir);", "            (void)cache_dir;", DISK),  # nothing is kept on disk
]

run_mutants(MUTANTS)
