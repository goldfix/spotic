"""Mutation spot-check for Iteration 4.1 (each mutant must turn test_c_units red)."""

UNIT = ["tmp/build-debug/test_c_units.exe"]

MUTANTS = [
    # --- the three required by the specification
    ("src/tui_screen.c", "{0x3041U, 0x33FFU},", "{0x3041U, 0x3040U},"),  # katakana no longer wide
    (
        "src/platform_tui.c",
        "        if (len == 1U) {\n            return tui_incomplete(buf, esc_timeout_elapsed, out, consumed);",
        "        if (len == 1U) {\n            return tui_incomplete(buf, false, out, consumed);",
    ),  # a lone Esc never resolves
    (
        "src/soloist_proto.c",
        "    if (state->duration_ms > 0U && position > state->duration_ms) {\n        position = state->duration_ms;\n    }\n",
        "",
    ),  # no clamp
    # --- transport and protocol
    (
        "src/ws_client.c",
        "            if (idle_on_control && !fragmented) {\n                return 2;\n            }\n            continue;\n        }\n        if (opcode == WS_OPCODE_PONG)",
        "            continue;\n        }\n        if (opcode == WS_OPCODE_PONG)",
    ),
    (
        "src/platform.c",
        "        if (ready == 0) {\n            return 0;\n        }\n        /* POLLHUP",
        "        if (ready == 0) {\n            return 1;\n        }\n        /* POLLHUP",
    ),
    ("src/soloist_proto.c", "            if (lag <= SOLOIST_POSITION_MAX_LAG_MS) {", "            if (lag < SOLOIST_POSITION_MAX_LAG_MS) {"),
    (
        "src/soloist_proto.c",
        "            state->position_ms = soloist_playback_position_at(state, now_ms);\n            state->position_updated_ms = now_ms;\n        }\n        soloist_copy_bounded(state->status",
        "        }\n        soloist_copy_bounded(state->status",
    ),
    (
        "src/soloist_proto.c",
        "    if (event->kind == SOLOIST_EVENT_TRACK_CHANGED || strcmp(before.track_uri, state->track_uri) != 0) {",
        "    if (event->kind == SOLOIST_EVENT_TRACK_CHANGED) {",
    ),
    (
        "src/soloist_proto.c",
        "    if (event->kind == SOLOIST_EVENT_TRACK_CHANGED || strcmp(before.track_uri, state->track_uri) != 0) {",
        "    if (strcmp(before.track_uri, state->track_uri) != 0) {",
    ),
    # --- review fixes
    ("src/tui_screen.c", "            has_cursor = (b->width == 1U);", "            has_cursor = true;"),
    ("src/tui_screen.c", "    style.attr &= TUI_ATTR_MASK;\n", ""),
    ("src/tui_screen.c", "    if ((unsigned)style.bg > (unsigned)TUI_COLOR_GRAY) {\n        style.bg = TUI_COLOR_DEFAULT;\n    }\n", ""),
    ("src/tui_screen.c", "    if (len > scr->cols - x) {\n        len = scr->cols - x; /* also keeps x + i from wrapping around */\n    }\n", ""),
    ("src/tui_screen.c", "    if (w > scr->cols - x + 1U) {\n        w = scr->cols - x + 1U;\n    }\n", ""),
    ("src/platform_tui.c", "    if (!g_active) {\n        return -1; /* the console is not in TUI mode: its handles are not ours to read */\n    }\n", ""),
    ("src/tui_screen.c", "{0x1160U, 0x11FFU},   ", ""),
    ("src/soloist_proto.c", "            } else if (c == 0xC2U && (unsigned char)src[i + 1U] <= 0x9FU) {", "            } else if (false) {"),
    (
        "src/soloist_proto.c",
        "            } else if (written + seq >= cap) {\n                break; /* the whole character does not fit: cut before it */",
        "            } else if (written + seq > cap) {\n                break; /* the whole character does not fit: cut before it */",
    ),
    # --- threads
    ("src/platform_thread.c", "    return (GetLastError() == ERROR_TIMEOUT) ? 1 : -1;", "    return (GetLastError() == ERROR_TIMEOUT) ? 0 : -1;"),
    # --- terminal layer
    ("src/platform_tui.c", "        if ((fd.revents & POLLNVAL) != 0) {", "        if (false) {")
    if False
    else ("src/platform_tui.c", "(s[0] == 0xEDU && s[1] > 0x9FU)", "(false)"),
    (
        "src/platform_tui.c",
        "            case '~':\n                switch (params[0]) {\n                case 1U:\n                case 7U:",
        "            case '~':\n                switch (params[0]) {\n                case 7U:",
    ),
    # --- renderer
    ("src/tui_screen.c", "    budget = (ellipsis && !fits) ? limit - 1U : limit;", "    budget = limit;"),
    ("src/tui_screen.c", "            } else if (tui_cell_equal(scr, &scr->front[index], b)) {\n                continue;\n            }", "            }"),
    ("src/tui_screen.c", "    if (cell->width == 0U && x > 0U) {", "    if (false) {"),
    ("src/tui_screen.c", "        style.fg = TUI_COLOR_DEFAULT;\n        style.bg = TUI_COLOR_DEFAULT;\n", "        style.fg = TUI_COLOR_DEFAULT;\n"),
    (
        "src/tui_screen.c",
        "    if (w->line + 1U >= w->max_lines) {\n        w->truncated = true;",
        "    if (w->line + 1U > w->max_lines) {\n        w->truncated = true;",
    ),
]

from mutlib import run_mutants  # noqa: E402

run_mutants([(p, o, nw, None) for p, o, nw in MUTANTS])
