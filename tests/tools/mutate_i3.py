"""Mutation spot-check for Iteration 3: break one rule at a time and expect the suite to go red."""

import os
import subprocess
import sys
from pathlib import Path

ENV = dict(os.environ)
UNIT = "unit"

# (file, old, new, test selector: "unit" or a pytest -k expression)
MUTANTS = [
    ("src/spotify_auth.c", "if (!crypto_ct_equal(callback.state, login->state)) {", "if (false) {", "state_mismatch or missing_state"),
    ("src/http_client.c", "HTTP_SETOPT(CURLOPT_FOLLOWLOCATION, 0L);", "HTTP_SETOPT(CURLOPT_FOLLOWLOCATION, 1L);", "redirects_are_never_followed"),
    (
        "src/spotify_api.h",
        "#define SPOTIFY_ARTIST_ALBUMS_MAX_LIMIT 10U",
        "#define SPOTIFY_ARTIST_ALBUMS_MAX_LIMIT 50U",
        "artist_albums_limit_cap or artist_albums",
    ),
    (
        "src/uri_parser.c",
        "(uc >= (unsigned char)'a' && uc <= (unsigned char)'z');",
        "(uc >= (unsigned char)'a' && uc <= (unsigned char)'z') || uc == (unsigned char)'/';",
        UNIT,
    ),
    ("src/spotify_api.c", "if (resp->status_code == 401 && !refreshed) {", "if (resp->status_code == 401 && false) {", "reactive_refresh or second_401"),
    ("src/spotify_api.c", "if (resp->status_code == 401 && !refreshed) {", "if (resp->status_code == 401) {", "second_401"),
    (
        "src/spotify_auth.c",
        "} else if (require_refresh_token || updated.refresh_token[0] == '\\0') {",
        "} else if (require_refresh_token || true) {",
        "without_rotation or no_rotation",
    ),
    (
        "src/spotify_common.c",
        "if (c < 0x20U || c == 0x7FU) {\n                out[written++] = '?';",
        "if (c < 0x01U || c == 0x7FU) {\n                out[written++] = c; ",
        "hostile_names",
    ),
    ("src/spotify_api.c", 'cJSON_GetObjectItemCaseSensitive(element, "item");', 'cJSON_GetObjectItemCaseSensitive(element, "itemX");', UNIT),
    (
        "src/http_client.h",
        "#define SPOTIC_MAX_HTTP_BODY_BYTES (2U * 1024U * 1024U)",
        "#define SPOTIC_MAX_HTTP_BODY_BYTES (64U * 1024U * 1024U)",
        "oversized_body",
    ),
    (
        "src/http_client.c",
        "if (strlen(hosts[i]) == len && memcmp(authority, hosts[i], len) == 0) {",
        "if (strlen(hosts[i]) <= len && memcmp(authority, hosts[i], strlen(hosts[i])) == 0) {",
        UNIT,
    ),
    ("src/platform.c", "SO_EXCLUSIVEADDRUSE, (const char *)&exclusive", "SO_REUSEADDR, (const char *)&exclusive", "cannot_be_shared or port_in_use"),
    (
        "src/spotify_auth.c",
        "crypto_sha256((const uint8_t *)login->code_verifier, strlen(login->code_verifier), digest);",
        "crypto_sha256((const uint8_t *)login->state, strlen(login->state), digest);",
        "full_flow",
    ),
    ("src/spotify_auth.c", 'memcpy(out + 6U, "...", 4U);', "memcpy(out + 6U, client_id + 6U, strlen(client_id + 6U) + 1U);", "full_flow"),
    ("src/main.c", "options->command == SPOTIC_CLI_ARTISTS)) {", "false)) {", "artists_offset or invalid_usage"),
    ("src/spotify_api.c", "parsed.has_next = (fetched > 0U) && (has_more_hint || end < (uint64_t)parsed.total);", "parsed.has_next = has_more_hint;", UNIT),
    ("src/spotify_api.c", 'static const spotify_page_spec_t spec = {"artists", true,', "static const spotify_page_spec_t spec = {NULL, true,", UNIT),
    ("src/crypto_util.c", "diff |= (unsigned)(byte_a ^ byte_b);", "diff |= (unsigned)(byte_a ^ byte_b) & 0U;", UNIT),
    (
        "src/spotify_auth.c",
        "!(cJSON_IsString(refresh_item) && refresh_item->valuestring != NULL &&\n                        refresh_item->valuestring[0] == '\\0');",
        "true;",
        UNIT,
    ),
    ("src/spotify_browse.c", 'spotify_put_bool(item, "items_restricted", playlists[i].items_restricted, &ok);', "", "playlists_text_and_json"),
]


def run_selector(selector: str) -> bool:
    """True when the suite fails (the mutant is killed)."""
    if selector == UNIT:
        return subprocess.run(["./tmp/build-debug/test_c_units.exe"], capture_output=True, env=ENV, check=False).returncode != 0
    result = subprocess.run(
        [sys.executable, "-B", "-m", "pytest", "-q", "-x", "tests/test_web_api_integration.py", "-k", selector],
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
            print(f"#{number} {name}: pattern found {text.count(old)} times, skipped")
            continue
        mutated = text.replace(old, new)
        if b"\r\n" in original:
            mutated = mutated.replace("\n", "\r\n")
        path.write_bytes(mutated.encode("utf-8"))
        try:
            build = subprocess.run(["bash", "scripts/build.sh", "debug"], capture_output=True, text=True, env=ENV, check=False)
            if build.returncode != 0:
                print(f"#{number} {name}: BUILD FAILED\n{build.stdout[-400:]}")
                continue
            verdict = "KILLED" if run_selector(selector) else "SURVIVED"
            print(f"#{number} {verdict}  {name}  [{selector}]  {old[:50]!r}", flush=True)
        finally:
            path.write_bytes(original)
    subprocess.run(["bash", "scripts/build.sh", "debug"], capture_output=True, env=ENV, check=False)


if __name__ == "__main__":
    main()
