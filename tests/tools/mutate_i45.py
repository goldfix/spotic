"""Mutation spot-check for the artists A-Z order (each mutant must turn the unit tests, or the named pytest, red)."""

UNIT = ["tmp/build-debug/test_c_units.exe"]
V = "src/tui_views.c"
A = "src/tui_app.c"
# (file, old, new, command or None for the unit binary)
MUTANTS = [
    (V, "    tui_remap_index(&v->nav[0].open_idx[0], old_to_new, n);\n", "", None),
    (V, "    tui_remap_index(&v->nav[0].cur[1][TUI_FOCUS_LEFT].selected, old_to_new, n);\n", "", None),
    (V, "    tui_remap_index(&v->nav[3].cur[0][TUI_FOCUS_LEFT].selected, old_to_new, n);\n", "", None),
    (V, "    tui_remap_index(&v->nav[0].cur[0][TUI_FOCUS_RIGHT].selected, old_to_new, n);\n", "", None),
    (V, "    return ds->orig[i] < ds->orig[j];", "    return i < j;", None),
    ("src/library_store.c", "        if (ca >= 'A' && ca <= 'Z') {\n            ca += 'a' - 'A';\n        }\n        if (cb", "        if (cb", None),
    (V, "        if (cmp != 0) {\n            return cmp < 0;", "        if (cmp != 0) {\n            return cmp > 0;", None),
    (V, "    v->artists_sorted = !v->artists_sorted;\n    tui_artists_reorder(v);", "    v->artists_sorted = !v->artists_sorted;", None),
    (V, "            ds->orig[ds->count + i] = (uint32_t)(ds->count + i);", "            ds->orig[ds->count + i] = 0U;", None),
    (
        V,
        "            cur->scroll_top = (cur->selected > half) ? cur->selected - half : 0U;\n",
        "            cur->scroll_top = 0U;\n            (void)half;\n",
        None,
    ),
    (V, '    return v->artists_sorted ? "Artists (A-Z)" : "Artists";', '    (void)v;\n    return "Artists";', None),
    (V, '            (void)snprintf(out, cap, "%s", tui_artists_title(v));', '            (void)snprintf(out, cap, "%s", "Artists");', None),
    (
        A,
        "        if (app->section == TUI_SECTION_ARTISTS && !tui_search_active(&app->search) &&\n            tui_views_nav(&app->views, TUI_SECTION_ARTISTS)->level == 1U) {",
        "        if (app->section == TUI_SECTION_ARTISTS && !tui_search_active(&app->search)) {",
        None,
    ),
    (
        A,
        "        if (app->section == TUI_SECTION_ARTISTS && !tui_search_active(&app->search) &&\n            tui_views_nav(&app->views, TUI_SECTION_ARTISTS)->level == 1U) {",
        "        if (app->section == TUI_SECTION_ARTISTS && tui_views_nav(&app->views, TUI_SECTION_ARTISTS)->level == 1U) {",
        None,
    ),
    (A, "        if (app->section == TUI_SECTION_RADIO && !tui_search_active(&app->search)) {", "        if (app->section == TUI_SECTION_RADIO) {", None),
    (
        A,
        "        if (app->section == TUI_SECTION_RADIO && !tui_search_active(&app->search)) {\n            (void)tui_views_toggle_artist_order(&app->views, app->section);",
        "        if (app->section == TUI_SECTION_RADIO && !tui_search_active(&app->search)) {\n            (void)tui_views_toggle_artist_order(&app->views, TUI_SECTION_ARTISTS);",
        None,
    ),
    (A, '    "  R         Radio (again: library order / A-Z)",', '    "  R         Radio",', None),
    (V, "    v->artists_sorted = true; /* A-Z from the start;", "    v->artists_sorted = false; /* A-Z from the start;", None),  # the default
    (
        V,
        "    if (v->artists_sorted) {\n        tui_artists_reorder(v); /* new artists take their place",
        "    if (false) {\n        tui_artists_reorder(v); /* new artists take their place",
        None,
    ),
]

from mutlib import run_mutants  # noqa: E402

run_mutants(MUTANTS)
