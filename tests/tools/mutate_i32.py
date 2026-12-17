"""Mutation spot-check for the artist/station URI iteration (each mutant must turn a test red)."""

import subprocess
import sys

from patchlib import edit

UNIT = ["tmp/build-debug/test_c_units.exe"]
CLI = [sys.executable, "-B", "-m", "pytest", "tests/test_cli_integration.py", "-q", "-x"]

MUTANTS = [
    ("src/uri_parser.c", '"artist", "station:artist", "station:track"};', '"artist", "station:artist", "station:track", "station:album"};', UNIT),
    ("src/uri_parser.c", "separator = strrchr(cursor, ':');", "separator = strchr(cursor, ':');", UNIT),
    ("src/uri_parser.c", "separator = strrchr(cursor, ':');", "separator = strchr(cursor, ':');", CLI),
    (
        "src/uri_parser.c",
        "    if (total_len >= out_cap || total_len >= SPOTIC_MAX_URI_LEN) {",
        "    if (total_len > out_cap || total_len >= SPOTIC_MAX_URI_LEN) {",
        UNIT,
    ),
    ("src/uri_parser.c", "    if (total_len >= out_cap || total_len >= SPOTIC_MAX_URI_LEN) {\n        return -1;\n    }\n", "", UNIT),
    (
        "src/uri_parser.c",
        'static const char *const k_station_seed_types[] = {"artist", "track"};',
        'static const char *const k_station_seed_types[] = {"artist", "track", "album"};',
        UNIT,
    ),
    (
        "src/uri_parser.c",
        '{"track",  "album",          "playlist",     "episode",\n                                               "artist",',
        '{"track",  "album",          "playlist",     "episode",\n                                               "show", "artist",',
        UNIT,
    ),
    ("src/uri_parser.c", "    return (spotic_uri_type(uri) != NULL) ? 0 : -1;", "    return (spotic_uri_type(uri) != NULL || uri != NULL) ? 0 : -1;", UNIT),
    ("src/main.c", '"        or radio station form:   spotify:station:artist|track:<Base62 id>\\n",', '"        x\\n",', None),
]


def build() -> None:
    result = subprocess.run(["bash", "scripts/build.sh", "debug"], capture_output=True, text=True)
    if result.returncode != 0:
        print(result.stdout[-3000:], result.stderr[-2000:])
        raise SystemExit("build failed")


only = {int(a) for a in sys.argv[1:]}
for number, (path, old, new, command) in enumerate(MUTANTS, 1):
    if only and number not in only:
        continue
    original = open(path, "rb").read()
    try:
        edit(path, [(old, new)])
        build()
        if command is None:
            out = subprocess.run(["tmp/build-debug/spotic.exe", "play", "spotify:bad"], capture_output=True, text=True)
            ok = "radio station form" not in out.stderr
            print(f"#{number} {path}: {'KILLED' if ok else 'SURVIVED'} (usage text)")
            continue
        result = subprocess.run(command, capture_output=True, text=True)
        tail = (result.stdout.strip().splitlines() or [""])[-1]
        print(f"#{number} {path}: {'KILLED' if result.returncode != 0 else 'SURVIVED'} ({tail})")
    finally:
        open(path, "wb").write(original)
build()
print("restored and rebuilt")
