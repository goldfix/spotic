"""Mutation spot-check for Iteration 3.1 (playback controls and search): break one rule, expect red."""

import os
import subprocess
import sys
from pathlib import Path

ENV = dict(os.environ)
UNIT = "unit"
PLAY = "tests/test_playback_controls.py"
WEB = "tests/test_web_api_integration.py"

# (file, old, new, selector: UNIT or (pytest file, -k expression))
MUTANTS = [
    ("src/soloist_proto.c", 'return "skip_next";', 'return "skip_nex";', (PLAY, "next_and_prev")),
    (
        "src/soloist_proto.c",
        '        cJSON_AddBoolToObject(root, "enabled", enabled) == NULL) {',
        '        cJSON_AddBoolToObject(root, "enabled", !enabled) == NULL) {',
        (PLAY, "shuffle or repeat"),
    ),
    (
        "src/soloist_proto.c",
        "        second = SOLOIST_CMD_SET_REPEAT_CONTEXT;\n        second_enabled = false;\n",
        "        second = SOLOIST_CMD_SET_REPEAT_CONTEXT;\n",
        (PLAY, "repeat"),
    ),
    (
        "src/soloist_proto.c",
        "        first = SOLOIST_CMD_SET_REPEAT_CONTEXT;\n        second = SOLOIST_CMD_SET_REPEAT_TRACK;",
        "        first = SOLOIST_CMD_SET_REPEAT_TRACK;\n        second = SOLOIST_CMD_SET_REPEAT_TRACK;",
        (PLAY, "repeat"),
    ),
    (
        "src/soloist_proto.c",
        "    rc = soloist_execute_toggle(ws, first, false, err_buf, err_cap);\n    if (rc != SOLOIST_OK) {\n        return rc;\n    }",
        "    rc = soloist_execute_toggle(ws, first, false, err_buf, err_cap);",
        (PLAY, "first_command_fails"),
    ),
    (
        "src/soloist_proto.c",
        'if (name == NULL || soloist_command_is_toggle(cmd)) {\n        return NULL;\n    }\n\n    root = cJSON_CreateObject();\n    if (root == NULL) {\n        return NULL;\n    }\n    if (cJSON_AddStringToObject(root, "type", "command") == NULL ||\n        cJSON_AddStringToObject(root, "command", name) == NULL) {',
        'if (name == NULL) {\n        return NULL;\n    }\n\n    root = cJSON_CreateObject();\n    if (root == NULL) {\n        return NULL;\n    }\n    if (cJSON_AddStringToObject(root, "type", "command") == NULL ||\n        cJSON_AddStringToObject(root, "command", name) == NULL) {',
        UNIT,
    ),
    ("src/soloist_proto.c", 'strcmp(text, "off") == 0 || strcmp(text, "false")', 'strcmp(text, "of") == 0 || strcmp(text, "false")', UNIT),
    ("src/main.c", "if (options->type != NULL && options->command != SPOTIC_CLI_SEARCH) {", "if (false) {", (WEB, "invalid_usage")),
    (
        "src/main.c",
        "command == SPOTIC_CLI_PREV || command == SPOTIC_CLI_SHUFFLE || command == SPOTIC_CLI_REPEAT;",
        "command == SPOTIC_CLI_PREV || command == SPOTIC_CLI_SHUFFLE;",
        (PLAY, "repeat"),
    ),
    ("src/main.c", "        options.arg = query_utf8;\n", "", (WEB, "percent_encoded or longest_query")),
    (
        "src/platform.c",
        "WideCharToMultiByte(CP_UTF8, 0, wide_argv[index]",
        "WideCharToMultiByte(CP_ACP, 0, wide_argv[index]",
        (WEB, "percent_encoded or longest_query"),
    ),
    (
        "src/spotify_api.c",
        "if (len >= SPOTIFY_SEARCH_QUERY_MAX || c < 0x20U || c == 0x7FU) {",
        "if (len >= SPOTIFY_SEARCH_QUERY_MAX || c < 0x10U || c == 0x7FU) {",
        UNIT,
    ),
    (
        "src/spotify_api.c",
        "if (strlen(spotify_search_types[i].name) == len && strncmp(cursor, spotify_search_types[i].name, len) == 0) {",
        "if (strncmp(cursor, spotify_search_types[i].name, len) == 0) {",
        UNIT,
    ),
    ("src/spotify_api.h", "#define SPOTIFY_SEARCH_MAX_LIMIT 10U", "#define SPOTIFY_SEARCH_MAX_LIMIT 50U", UNIT),
    ("src/spotify_api.h", "#define SPOTIFY_SEARCH_MAX_OFFSET 1000U", "#define SPOTIFY_SEARCH_MAX_OFFSET 10000U", UNIT),
    ("src/spotify_api.c", "info->next_offset > SPOTIFY_SEARCH_MAX_OFFSET) {", "info->next_offset >= SPOTIFY_SEARCH_MAX_OFFSET) {", UNIT),
    ("src/spotify_api.c", "    if (!found) {", "    if (false) {", UNIT),
    (
        "src/spotify_api.c",
        "        status = SPOTIFY_ERR_PROTOCOL;\n        goto cleanup;\n    }\n    /* One --offset",
        "        goto cleanup;\n    }\n    /* One --offset",
        UNIT,
    ),
    (
        "src/spotify_api.c",
        '"/v1/search?q=%s&type=%s&limit=%u&offset=%u", encoded, type_list,',
        '"/v1/search?q=%s&type=%s&limit=%u&offset=%u", query, type_list,',
        (WEB, "percent_encoded"),
    ),
    (
        "src/spotify_browse.c",
        'printf("\\nNext page: --offset %u\\n", (unsigned)r->next_offset);',
        'printf("\\nNext page: --offset %u\\n", (unsigned)(r->offset + 1U));',
        (WEB, "paging_and_end"),
    ),
    (
        "src/spotify_browse.c",
        'in_search ? "" : "[restricted: items not listable]"',
        '(in_search && false) ? "" : "[restricted: items not listable]"',
        (WEB, "search_all_types"),
    ),
    ("src/spotify_api.c", '(void)spotify_json_copy_string(album, "name", track->album, sizeof(track->album));', "", UNIT),
]


def run_selector(selector: object) -> bool:
    """True when the suite fails (the mutant is killed)."""
    if selector == UNIT:
        return subprocess.run(["./tmp/build-debug/test_c_units.exe"], capture_output=True, env=ENV, check=False).returncode != 0
    test_file, expression = selector  # type: ignore[misc]
    result = subprocess.run(
        [sys.executable, "-B", "-m", "pytest", "-q", "-x", test_file, "-k", expression],
        capture_output=True,
        text=True,
        env=ENV,
        check=False,
    )
    return result.returncode != 0


def main() -> None:
    only = set(sys.argv[1:])
    for number, (name, old, new, selector) in enumerate(MUTANTS, 1):
        if only and str(number) not in only:
            continue
        path = Path(name)
        original = path.read_bytes()
        text = original.decode("utf-8").replace("\r\n", "\n")
        if text.count(old) != 1:
            print(f"#{number} {name}: pattern found {text.count(old)} times, skipped", flush=True)
            continue
        mutated = text.replace(old, new)
        if b"\r\n" in original:
            mutated = mutated.replace("\n", "\r\n")
        path.write_bytes(mutated.encode("utf-8"))
        try:
            build = subprocess.run(["bash", "scripts/build.sh", "debug"], capture_output=True, text=True, env=ENV, check=False)
            if build.returncode != 0:
                print(f"#{number} {name}: BUILD FAILED\n{build.stdout[-400:]}", flush=True)
                continue
            verdict = "KILLED" if run_selector(selector) else "SURVIVED"
            print(f"#{number} {verdict}  {name}  [{selector}]  {old[:50]!r}", flush=True)
        finally:
            path.write_bytes(original)
    subprocess.run(["bash", "scripts/build.sh", "debug"], capture_output=True, env=ENV, check=False)


if __name__ == "__main__":
    main()
