"""Mutation spot-check for the pacing of the Web API worker and the one-hour cache (Iteration 5.4):
each mutant must turn the unit tests, or the named pytest, red."""

import sys

from mutlib import run_mutants

W = "src/tui_web.c"
M = "src/main.c"
C = "src/spotify_common.c"
A = "src/spotify_api.c"
PAUSE = [sys.executable, "-B", "-m", "pytest", "tests/test_tui_pty.py", "-q", "-x", "-k", "keep_a_pause"]
LONG = [sys.executable, "-B", "-m", "pytest", "tests/test_web_api_integration.py", "-q", "-x", "-k", "long_rate_limit"]
GAP = [sys.executable, "-B", "-m", "pytest", "tests/test_tui_preflight.py", "-q", "-x", "-k", "web_pause"]
# (file, old, new, command or None for the unit binary)
MUTANTS = [
    (W, "            if (!tui_web_pace(w, ready_at_ms)) {", "            if (!tui_web_pace(w, 0U)) {", None),  # no pause at all
    (
        W,
        "            ready_at_ms = platform_now_ms() + w->min_gap_ms;",
        "            ready_at_ms = platform_now_ms();",
        None,
    ),  # the pause is not added after a call
    (W, "            ready_at_ms = platform_now_ms() + w->min_gap_ms;", "            ready_at_ms = now + w->min_gap_ms;", None),  # counted from before the call
    (
        W,
        "        if (now >= ready_at_ms) {\n            break;\n        }",
        "        if (now > ready_at_ms + 10000U) {\n            break;\n        }",
        None,
    ),  # waits too long
    (
        W,
        "        if (w->stop) {\n            go = false;\n            break;\n        }",
        "        if (w->stop && false) {\n            go = false;\n            break;\n        }",
        None,
    ),  # a stop does not end the pause
    (
        W,
        "    w->min_gap_ms = (min_gap_ms > TUI_WEB_MIN_GAP_MAX_MS) ? TUI_WEB_MIN_GAP_MAX_MS : min_gap_ms;",
        "    w->min_gap_ms = min_gap_ms;",
        None,
    ),  # no upper bound
    (
        W,
        "    w->min_gap_ms = (min_gap_ms > TUI_WEB_MIN_GAP_MAX_MS) ? TUI_WEB_MIN_GAP_MAX_MS : min_gap_ms;",
        "    w->min_gap_ms = 0U * min_gap_ms;",
        None,
    ),  # the pause is ignored
    ("src/tui_web.h", "#define TUI_WEB_MIN_GAP_MS 10000U", "#define TUI_WEB_MIN_GAP_MS 9000U", None),  # below the 10 s asked for
    ("src/web_cache.h", "#define WEB_CACHE_TTL_S 604800U", "#define WEB_CACHE_TTL_S 604799U", None),  # not a week exactly
    (M, '    const char *text = getenv("SPOTIC_WEB_MIN_GAP_MS");', "    const char *text = NULL;", GAP),  # the variable is ignored
    (M, "    *out = (uint32_t)TUI_WEB_MIN_GAP_MS;\n    if (text", "    *out = 0U;\n    if (text", PAUSE),  # the default is no pause
    (M, '"SPOTIC_WEB_MIN_GAP_MS", text, 0UL, (unsigned long)TUI_WEB_MIN_GAP_MAX_MS', '"SPOTIC_WEB_MIN_GAP_MS", text, 0UL, 600000UL', GAP),  # a larger maximum
    (M, "tui_web_start(&web, &web_config, web_gap_ms)", "tui_web_start(&web, &web_config, 0U)", PAUSE),  # the value never reaches the worker
    (
        W,
        "blocked_until_ms = platform_now_ms() + (uint64_t)block_s * 1000U;",
        "blocked_until_ms = platform_now_ms() + (uint64_t)(block_s > 300U ? 300U : block_s) * 1000U;",
        None,
    ),  # the block is cut to 5 minutes again
    (
        W,
        "spotify_format_wait(wait_text, sizeof(wait_text), wait_s);",
        "spotify_format_wait(wait_text, sizeof(wait_text), wait_s / 60U);",
        None,
    ),  # the local message shows a wrong time
    (C, "    if (seconds < 60U) {", "    if (seconds < 61U) {", None),  # 60 s is a minute
    (C, "    } else if (seconds < 3600U) {", "    } else if (seconds <= 3600U) {", None),  # an hour is 60 minutes
    (C, "(unsigned)((seconds % 3600U) / 60U));", "(unsigned)(seconds / 60U));", None),  # minutes of the hour
    (A, "        if (resp->retry_after_s >= 60U) {", "        if (resp->retry_after_s >= 90000U) {", LONG),  # the message never shows the readable time
]

run_mutants(MUTANTS)
