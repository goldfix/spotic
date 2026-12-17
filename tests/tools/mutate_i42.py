"""Mutation spot-check for Iteration 4.2 (each mutant must turn the unit tests, or the named pytest, red)."""

import sys

UNIT = ["tmp/build-debug/test_c_units.exe"]


def pytest_cmd(expression: str) -> list[str]:
    return [sys.executable, "-B", "-m", "pytest", "tests/test_tui_preflight.py", "-q", "-x", "-k", expression]


# (file, old, new, pytest -k expression or None for the unit binary)
MUTANTS = [
    # --- the three required by the specification
    (
        "src/tui_app.c",
        "    case TUI_KEY_ESC: /* level 1: nothing to go back to, and Esc never quits */\n        if (tui_views_back",
        "    case TUI_KEY_ESC:\n        app->should_quit = true;\n        if (tui_views_back",
        None,
    ),  # Esc quits
    ("src/tui_app.c", "(soloist_repeat_t)(((int)pb->repeat + 1) % 3)", "(soloist_repeat_t)(((int)pb->repeat + 1) % 2)", None),  # T never reaches TRACK
    (
        "src/tui_preflight.c",
        "    rc = tui_preflight_check_login(&auth, res);\n    if (rc != 0) {\n        tui_preflight_release(res);\n    }\n    return rc;",
        "    rc = tui_preflight_check_login(&auth, res);\n    return rc;",
        "unpaired",
    ),  # supervised Soloist left running
    # --- key map
    (
        "src/tui_app.c",
        '(strcmp(pb->status, "playing") == 0) ? TUI_SCMD_PAUSE : TUI_SCMD_PLAY_RESUME',
        '(strcmp(pb->status, "playing") != 0) ? TUI_SCMD_PAUSE : TUI_SCMD_PLAY_RESUME',
        None,
    ),
    (
        "src/tui_app.c",
        "            tui_app_scroll_help(app, ev);\n        }\n        return false;",
        "            tui_app_scroll_help(app, ev);\n        }",
        None,
    ),  # Help is not modal
    (
        "src/tui_app.c",
        "app->help_scroll = (app->help_scroll < max_scroll) ? app->help_scroll + 1U : max_scroll;",
        "app->help_scroll = app->help_scroll + 1U;",
        None,
    ),
    ("src/tui_app.c", "        out_cmd->enabled = !pb->shuffle;", "        out_cmd->enabled = pb->shuffle;", None),
    (
        "src/tui_app.c",
        "        app->focus = (app->focus == TUI_FOCUS_LEFT) ? TUI_FOCUS_RIGHT : TUI_FOCUS_LEFT;\n        app->dirty = true;\n        return false;",
        "        app->dirty = true;\n        return false;",
        None,
    ),
    ("src/tui_app.c", "    app->section = section;\n    app->focus = TUI_FOCUS_LEFT;", "    app->section = section;", None),
    ("src/tui_app.c", "    if (ev->kind == TUI_KEY_CTRL_C || (letter == 'q' && !typing && !dialog)) {", "    if (ev->kind == TUI_KEY_CTRL_C) {", None),
    (
        "src/tui_app.c",
        "    if (tui_app_elapsed_second(app, now_ms) != app->drawn_second ||\n        tui_app_toast_active(app, now_ms) != app->drawn_toast) {",
        "    if (tui_app_elapsed_second(app, now_ms) != app->drawn_second) {",
        None,
    ),
    ("src/tui_app.c", "    if (snap->error_seq != app->seen_error_seq) {", "    if (snap->error_seq > 1000U) {", None),
    ("src/tui_app.c", '        return strcmp(spotic_ascii, "0") != 0;', "        return true;", None),
    # --- worker
    (
        "src/tui_soloist.c",
        "        *first = SOLOIST_CMD_SET_REPEAT_TRACK;\n        *first_enabled = false;\n        *second = SOLOIST_CMD_SET_REPEAT_CONTEXT;\n        *second_enabled = true;\n        return true;\n    case SOLOIST_REPEAT_TRACK:",
        "        *first = SOLOIST_CMD_SET_REPEAT_TRACK;\n        *first_enabled = false;\n        *second = SOLOIST_CMD_SET_REPEAT_CONTEXT;\n        *second_enabled = false;\n        return true;\n    case SOLOIST_REPEAT_TRACK:",
        None,
    ),
    (
        "src/tui_soloist.c",
        "    rc = tui_soloist_wait_ack(w, ws, soloist_command_name(first));\n    if (rc != 0) {",
        "    rc = tui_soloist_wait_ack(w, ws, soloist_command_name(first));\n    if (false) {",
        None,
    ),  # the second repeat command is sent even when the first was refused
    (
        "src/tui_soloist.c",
        "        tui_soloist_set_error(w, event->message[0] != '\\0' ? event->message : \"Soloist reported an error\");\n        return false;",
        "        return false;",
        None,
    ),
    (
        "src/tui_soloist.c",
        "    if (auth.logged_in && soloist_send_command(ws, SOLOIST_CMD_GET_STATE, NULL) != SOLOIST_OK) {",
        "    if (false && soloist_send_command(ws, SOLOIST_CMD_GET_STATE, NULL) != SOLOIST_OK) {",
        None,
    ),
    (
        "src/tui_soloist.c",
        "            } else if (rc == SOLOIST_OK && tui_soloist_handle_event(w, &event)) {",
        "            } else if (rc == SOLOIST_OK && (tui_soloist_handle_event(w, &event) && false)) {",
        None,
    ),  # no get_state after a late login
    (
        "src/tui_soloist.c",
        "    if (w->shared.connected && w->queue_count < TUI_SOLOIST_QUEUE_CAP) {",
        "    if (w->queue_count < TUI_SOLOIST_QUEUE_CAP) {",
        None,
    ),
    (
        "src/tui_soloist.c",
        "        if (endpoint_load(w->config.data_dir, &found) == 0) {\n            endpoint = found;",
        "        if (endpoint_load(w->config.data_dir, &found) == 0 && false) {\n            endpoint = found;",
        None,
    )
    if False
    else (
        "src/tui_soloist.c",
        "        if (endpoint_load(w->config.data_dir, &found) == 0) {",
        "        if (endpoint_load(w->config.data_dir, &found) == 7) {",
        None,
    ),
    # --- renderer
    ("src/tui_render.c", "    if (width < fixed + TUI_MIN_TITLE_COLS) {", "    if (false) {", None),
    (
        "src/tui_render.c",
        '    const char *icon = playing ? (app->ascii ? ">" : "\\xE2\\x96\\xB6") : (app->ascii ? "||" : "\\xE2\\x8F\\xB8");',
        '    const char *icon = !playing ? (app->ascii ? ">" : "\\xE2\\x96\\xB6") : (app->ascii ? "||" : "\\xE2\\x8F\\xB8");',
        None,
    ),
    ("src/tui_render.c", "    if (cols < TUI_MIN_COLS || rows < TUI_MIN_ROWS) {", "    if (cols < TUI_MIN_COLS && rows < TUI_MIN_ROWS) {", None),
    (
        "src/tui_render.c",
        "    left = (left < TUI_LEFT_MIN) ? TUI_LEFT_MIN : (left > TUI_LEFT_MAX ? TUI_LEFT_MAX : left);",
        "    left = (left < TUI_LEFT_MIN) ? TUI_LEFT_MIN : left;",
        None,
    ),
    (
        "src/tui_render.c",
        '    if (!searching && app->section == TUI_SECTION_PLAYLISTS) {\n        tui_menu_entry(scr, lx, 2U, lw, "(A)rtist - (P)laylist", 11U, 10U, true);\n    }',
        "",
        None,
    ),
    (
        "src/tui_render.c",
        "    if (app->ascii) {\n        tui_fold_ascii(text, folded, sizeof(folded));\n        text = folded;\n    }",
        "    if (!app->ascii) {\n        tui_fold_ascii(text, folded, sizeof(folded));\n        text = folded;\n    }",
        None,
    ),
    ("src/tui_render.c", '        return "(Space)Play|(', '        return "(Space)Play | (', None)
    if False
    else ("src/tui_render.c", "    if (cols >= 104U) {", "    if (cols >= 105U) {", None),
    ("src/tui_render.c", "    if (app->help_open) {\n        tui_draw_help(app, scr);\n    }", "", None),
    (
        "src/tui_render.c",
        "    if (scroll > max_scroll) {\n        scroll = max_scroll;\n    }",
        "    if (scroll > max_scroll + 1000U) {\n        scroll = max_scroll;\n    }",
        None,
    ),
    # --- preflight and CLI (pytest)
    ("src/main.c", "    if (!preflight_only && !platform_tui_is_tty()) {", "    if (false) {", "refuses"),
    ("src/tui_preflight.c", "    rc = tui_preflight_web(cfg);\n    if (rc != 0) {\n        return rc;\n    }", "", "login_missing"),
    (
        "src/tui_preflight.c",
        "    if (!cfg->have_endpoint) {\n        rc = soloist_require_binary",
        "    if (true) {\n        rc = soloist_require_binary",
        "explicit_endpoint_needs_no_binary",
    ),
    (
        "src/soloist_proc.c",
        "    soloist_remove_runtime_files(&sup->paths);\n    sup->active = false;",
        "    sup->active = false;",
        "supervised_start_and_cleanup",
    ),
    (
        "src/tui_preflight.c",
        "        if (found < 0) {\n            return SPOTIC_EXIT_PROTOCOL;\n        }\n        if (found == 0) {",
        "        if (found < 0) {\n            return SPOTIC_EXIT_PROTOCOL;\n        }\n        if (found == 0 || true) {",
        "attaches_to_a_running_daemon",
    ),
    # --- review of 4.2
    (
        "src/soloist_proc.c",
        "soloist_probe(out_endpoint, timeout_ms, true, out_auth",
        "soloist_probe(out_endpoint, timeout_ms, false, out_auth",
        "restoring_session_is_accepted",
    ),
    ("src/tui_preflight.c", "    if (!auth->logged_in) {", "    if (false) {", "attached_daemon_without_login"),
    ("src/tui_render.c", "    if (!fits && cap < 4U) {", "    if (false) {", None),
    ("src/tui_soloist.c", "    if (cmd->kind == TUI_SCMD_PLAY_URI && memchr(cmd->uri, '\\0', sizeof(cmd->uri)) == NULL) {", "    if (false) {", None),
    ("src/tui_soloist.c", "        return (rc > 0) ? SOLOIST_OK : SOLOIST_ERR_IO;", "        return SOLOIST_OK;", None),  # a silent Soloist keeps the session
    ("src/tui_soloist.c", '        tui_soloist_set_error(w, "Soloist did not answer the repeat command");', "", None),
]

from mutlib import run_mutants  # noqa: E402

run_mutants([(p, o, nw, pytest_cmd(e) if e else None) for p, o, nw, e in MUTANTS])
