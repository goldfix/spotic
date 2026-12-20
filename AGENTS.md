# AGENTS.md — Development Guidelines for `spotic`

This document defines the architecture, coding standards, compiler flags, security rules, and operational workflow for all developers and AI agents working on the **spotic** repository.

## 1. Project Overview

**`spotic`** is a lightweight, fast, and portable Spotify client written in **pure C**, designed to run without an open desktop application or web browser.

### Development Phases

Every iteration is closed unless it says otherwise. The per-iteration story (why, user decisions, deviations, lessons) is in the log of `MEMORY.md`; user-visible behaviour is in `README.md` and `CHANGELOG.md`; the rules that follow from each iteration are in the sections below (TUI rules 1-32). Iteration specs are removed from `tmp/` when closed.

1. **Phase 1 — CLI prototype (Iteration 1):** `play <canonical_uri>` (resume without a URI), `stop`, `--help`, `--version` against **Spotify Soloist** over its local WebSocket API. Web links are rejected.
2. **Phase 2 — Soloist lifecycle (Iteration 2):** `soloist-download`, `soloist-key` (API key over stdin to `soloist setup-api-key`), `soloist-start`, `soloist-stop`, `soloist-status`, and the supervised foreground `run`.
3. **Phase 3 — Web API plane (Iteration 3):** OAuth 2.0 PKCE login (`auth-login`, `auth-status`, `auth-logout`, bring-your-own client id) and read-only browsing (`albums`, `playlists`, `artists`, `shows` and the drill-downs `album-tracks`, `playlist-items`, `artist-albums`, `show-episodes`) over libcurl, as text tables or `--json`. Independent from Soloist; the two meet only at the canonical Spotify URI.
4. **Iteration 3.1:** `next`, `prev`, `shuffle on|off`, `repeat off|context|track` (no toggle: the value is required and never read from the state) and `search "<query>"` (`GET /v1/search`: six types, `--type`, `--limit` 1-10, `--offset` 0-1000; the query is one quoted argument).
5. **Iteration 3.2:** `play` also accepts `spotify:artist:<id>`, `spotify:station:artist:<id>` and `spotify:station:track:<id>` (verified live); `spotic_build_station_uri()` is a pure helper for the TUI. No other `station:*` seed until verified live.
6. **Iteration 4.1 — TUI foundations (no CLI change):** live Soloist events merged into `soloist_playback_t`, portable threads (`platform_thread.*`), terminal layer (`platform_tui.*`), double-buffered renderer (`tui_screen.*`).
7. **Iteration 4.2 — TUI shell:** `spotic` without a command opens the UI (only `--spotic-dir`, `--data-dir`, `--timeout`, `--addr`, `--port` apply). The preflight (`tui_preflight.c`) runs before the terminal is touched; `tui_soloist.c` owns the WebSocket; `tui_app.c` holds the pure key map and the loop; `tui_render.c` draws the skeleton. Keys: Space play/pause, Left/Right previous/next track, S shuffle, T repeat, A/P/C/R sections, F or / search, G local search, Tab focus, H/F1 Help, Esc closes Help and otherwise does nothing, Q or Ctrl+C quits. The UI is English.
8. **Iteration 4.3 — Web API views:** `tui_web.c` (the one worker thread that owns the libcurl handle), `tui_views.c` (cache + pure navigation: Artists artists>albums>tracks, Playlists, Podcasts, Radio where Enter starts `spotify:station:artist:<id>`), `tui_panels.c`. Cursor keys never play; Enter opens/plays/retries; Esc goes up one level.
9. **Iteration 4.4 — Search in the TUI (closes Iteration 4):** `F` or `/` opens the `Search:` box; Enter on a result opens it in its place of the library (`tui_views_open()`), a second Enter plays. Future candidates: artist biography, `seek`/`volume`, queue.
10. **Iteration 5.1 — Local library:** the three root lists are `<spotic-dir>/library.json` (`library_store.{h,c}`), never fetched by the TUI; `Y` runs a modal, additive, all-or-nothing sync. A damaged file is exit 3 before the terminal.
11. **Iteration 5.2 — Editing the library:** `D` adds (Spotify **Web** URL only; an empty name is asked of Spotify, 403/404 turn into "type a name"; with search results on screen it saves the selected entity), `X` removes with confirmation; writes go through a clone; an id already listed is never changed; Playlists and Podcasts are A-Z once, at the start.
12. **Iteration 5.3 — Albums grouped by type, newest first:** all albums of an artist in two series (own, then `appears_on`, up to `TUI_ALBUMS_APPEARS_MAX` = 500), Albums, Singles, Compilations, "appears on"; separator line above each group. The CLI `artist-albums` is unchanged.
13. **Pacing (after 5.3):** at least `TUI_WEB_MIN_GAP_MS` (10000, `SPOTIC_WEB_MIN_GAP_MS` 0..60000) between two calls to Spotify; an HTTP 429 blocks every request for the **whole** `Retry-After` (in the process only).
14. **Iteration 5.5 — Lists kept on disk:** the four detail lists in `<spotic-dir>/webcache/` (`web_cache.{h,c}`), TTL per kind (7 days); Enter uses a fresh copy in memory, then a young one on disk, else asks Spotify; `E` downloads again; a whole copy, even expired, is shown as stale when Spotify cannot be reached (rule 30).
15. **One artist's albums at a time (after 5.5):** while one artist's albums download, opening another artist is refused with a notice (copies included). The loading line is the reserved last row of the panel.
16. **Iteration 5.6 — Lists checked against `total`:** the first page of a download sets the base `total`; another total later restarts the list (at most `TUI_LIST_MAX_RESTARTS` = 2, then an error). The file carries `total`, `complete`, `has_next`/`next_offset`; a partial copy is resumed while young and **never shown**; a final copy cut short (`truncated`: 2000 cap, 500 "appears on") is shown. Not detected: an addition and a removal in the same download on opposite sides of a page boundary.
17. **Iteration 5.7 — Local search `G`:** a popup (`tui_quick_t`, every printable key is text; not `Ctrl+F`, which some terminals keep) that finds as the user types anything saved on disk (`library.json` and every list of `webcache/`, any age), with **no request to Spotify**. The index (`local_index.{h,c}`) is in memory, built by the loop on the first open (the UI is blocked), **held while the popup is open** (`tui_views_index_hold()`) and dropped by every list saved and every change of the library. Results: [name starts with the first word | other] x [artist, album, playlist, podcast, track, episode], at most `TUI_QUICK_MAX_HITS` = 200. `Enter` opens the entity in its place of the library (`tui_app_open_target()` with `local`; the one-artist-at-a-time rule applies); it does not play, except a track whose artist is not found. Rule 32.

### Target Platforms

* **Desktop:** Windows, Linux, macOS.
* **Mobile (future, for TUI/Web API components):** Android via POSIX environment (Termux).

## 2. Architecture and Language Roles

The repository enforces a strict separation between the core application and supporting tooling:

* **Application Core (`src/`) — Pure C Only (C11 Standard):**
  * No C++ code or heavy external runtimes.
  * Dependencies kept to an absolute minimum: native OS sockets (POSIX / Winsock2), the single-file pure-C library `cJSON` and, since Iteration 3, `libcurl` (both git submodules; `libcurl` may come from the system on Linux/macOS). Nothing else.
  * OS-specific differences must be completely isolated within a dedicated platform abstraction layer (`platform.h` / `platform.c`).
  * **Process boundary (Iteration 2):** `spotic` manages the *local lifecycle* of the official `soloist` binary only: provisioning (`soloist-download`, `soloist-key`), background daemon (`soloist-start`, `soloist-stop`, `soloist-status`) and supervised foreground run (`run`). It stays pure C11 with no external C libraries: child processes are created exclusively through `platform.c` (`CreateProcessA` / `fork`+`execvp`) with explicit `argv[]` arrays, **never** through a shell (`system`, `popen`, `/bin/sh -c`, `cmd.exe /c`). The external tools `curl` and `tar` are invoked the same way. Outside `platform.c` no module may spawn or signal processes.
  * **Web API plane (Iteration 3):** `http_client.c` is the only module that includes `<curl/curl.h>` and the only HTTPS path; `spotify_common`, `spotify_auth` and `spotify_api` return typed structs and `spotify_status_t` and **never print** (the future TUI calls them directly); all presentation (tables, `--json`, messages, exit codes) lives in `spotify_browse.c` and `main.c`. The Web API and Soloist planes never call each other: `play`/`stop` need no login, Web API commands need no Soloist, and `auth-logout` never touches `<data_dir>/credentials/` (Soloist's own key). The submodule `curl/` is **never modified** (that would be a fork): it is configured only through its documented CMake options.
* **Tooling, Testing, and Automation (`tests/`, helper scripts) — Python:**
  * Used as a *Swiss-army knife* for functional and integration tests, mock WebSocket/HTTP servers (to simulate Spotify Soloist and Spotify Web APIs offline), environment simulation, packaging scripts, and agent skills.
  * Environment managed exclusively via **`uv`** (`pyproject.toml`, `uv.lock`, `py_env.sh`) and linted/formatted with **`ruff`** (`ruff.toml`).

## 3. Repository Structure (Struttura)

```text
spotic/
├── .agents/
│   └── skills/
│       ├── code-bundler/
│       ├── docs-mcp/
│       ├── kroki-diagrams/
│       ├── memory-updater/
│       └── release-packager/
├── .pi/
│   └── allowlist-gate.json
├── source_app/
│   ├── cJSON/              # upstream cJSON clone (git submodule, built as spotic_cjson)
│   └── curl/               # upstream curl clone (git submodule; static libcurl + Schannel on Windows, never patched)
├── scripts/
│   ├── build.sh            # configure + build into tmp/build-{debug,release}
│   └── check_posix.sh      # compile-only check of the Linux/macOS code paths (zig cc via uvx)
├── src/
│   ├── main.c              # CLI parsing, directory/endpoint resolution, dispatch
│   ├── exit_codes.h        # exit codes 0-4 shared by every command
│   ├── platform.h / platform.c   # sockets, CSPRNG, clock, files/directories, paths
│   ├── platform_proc.c                     # child processes, TTY secret input, termination signals (the only place that spawns/signals processes)
│   ├── platform_thread.h / platform_thread.c   # threads, mutexes, condition variables (Win32 / pthreads)
│   ├── platform_tui.h / platform_tui.c     # terminal layer: raw mode, alternate screen, key decoder, UTF-8 codec
│   ├── tui_screen.h / tui_screen.c         # double-buffered cell renderer, Unicode widths, word wrap, ANSI diff (no I/O except tui_screen_present)
│   ├── tui_soloist.h / tui_soloist.c       # worker thread that owns the Soloist WebSocket (command queue, snapshot, reconnection)
│   ├── tui_web.h / tui_web.c               # the Web API worker: the only thread that calls spotify_api_* after the preflight (queue, pacing, 429 block, abort)
│   ├── tui_views.h / tui_views.c           # RAM cache of the lists, disk cache glue, the pure navigation state machine (no terminal, no network)
│   ├── tui_panels.h / tui_panels.c         # draws the left list and the right table/status (column widths, cell text, row heights)
│   ├── tui_modal.h / tui_modal.c           # the one-line UTF-8 text input and the Add / Delete dialogs (pure state machines)
│   ├── tui_search.h / tui_search.c         # the Spotify search: text editing, the flat list of results, what Enter does (pure)
│   ├── web_cache.h / web_cache.c           # the saved lists (<spotic-dir>/webcache/): TTL per kind, strict codec, atomic save, trimming to 1000 files (never prints, no network)
│   ├── library_store.h / library_store.c   # the local library (<spotic-dir>/library.json): strict loader, additive merge, add/remove by id, A-Z of Playlists and Podcasts, atomic save + .bak (never prints, no network)
│   ├── tui_search_panel.h / tui_search_panel.c  # draws the `Search:` box and the results area
│   ├── local_index.h / local_index.c       # the index of the local search (`G`): library + saved lists, `li_fold()`, matching (never prints, no network)
│   ├── tui_quick.h / tui_quick.c           # the popup of the local search: text, results, what Enter does (pure)
│   ├── tui_render.h / tui_render.c         # draws the 2x3 skeleton into a tui_screen_t (pure: layout, Now Playing line, footer, Help, popup)
│   ├── tui_app.h / tui_app.c               # TUI state machine (pure key map), Help text, ASCII-mode decision, main loop
│   ├── tui_preflight.h / tui_preflight.c   # checks before the terminal is taken over (binary, library, Web API login, Soloist, session)
│   ├── endpoint.h / endpoint.c   # ws.addr / ws.port parsing and validation
│   ├── soloist_install.h / soloist_install.c  # binary check, download, API key
│   ├── soloist_proc.h / soloist_proc.c     # daemon start/stop/status, supervised run, supervisor API shared with the TUI preflight
│   ├── uri_parser.h / uri_parser.c         # playable URIs, spotic_build_station_uri(), spotic_extract_entity_id(), spotic_parse_web_url()
│   ├── ws_client.h / ws_client.c
│   ├── soloist_proto.h / soloist_proto.c   # Soloist commands, live events and the accumulated playback state
│   ├── crypto_util.h / crypto_util.c   # SHA-256, Base64URL, percent-encoding, constant-time compare
│   ├── http_client.h / http_client.c   # libcurl HTTPS client (origin allow-list, no redirects, 2 MiB cap)
│   ├── spotify_common.h / spotify_common.c  # status codes, sanitizing, bounded JSON parse, `spotify_format_wait()`
│   ├── spotify_auth.h / spotify_auth.c  # OAuth PKCE, token refresh, web_auth.json
│   ├── spotify_api.h / spotify_api.c    # Web API parsers and fetches (no printing)
│   └── spotify_browse.h / spotify_browse.c  # CLI presentation of the Web API plane
├── tests/
│   ├── test_c_units.c
│   ├── mock_soloist.py
│   ├── mock_soloist_launcher.c   # tiny native `soloist` stand-in that runs the Python mock
│   ├── spotic_harness.py   # shared helpers (binary lookup, run_spotic, process utilities)
│   ├── test_cli_integration.py   # playback commands and WebSocket robustness
│   ├── test_playback_controls.py # next, prev, shuffle, repeat
│   ├── test_soloist_lifecycle.py # download, key, daemon and run commands
│   ├── test_tui_preflight.py     # what `spotic` (no command) checks before the UI opens (SPOTIC_TUI_PREFLIGHT_ONLY hook)
│   ├── pty_harness.py            # Windows ConPTY session + virtual screen for driving the real TUI
│   ├── test_tui_pty.py           # the interactive TUI inside a pseudo console (Windows only)
│   ├── mock_web_api.py     # mock Spotify accounts service + Web API (quirks)
│   ├── tools/                              # not part of the suite: mutation spot-checks (mutlib.py, mutate_i*.py, mutate_dry.py), patchlib.py, pty_view.py, pty_search_view.py
│   └── test_web_api_integration.py # auth flows, library views, quirks, CLI validation
├── tmp/                    # temporary workspace directory (git-ignored)
│   └── soloist/            # local Soloist binary (e.g., soloist.exe) and third-party licenses
├── .env                    # Local environment variables and API keys (NEVER commit)
├── .gitignore
├── .gitmodules
├── AGENTS.md               # This file: project rules and conventions
├── CHANGELOG.md            # Release notes, written by hand before each release
├── CMakeLists.txt          # Cross-platform C11 build definition
├── LICENSE
├── MEMORY.md               # Persistent architectural state for AI agents
├── py_env.sh               # Python environment bootstrap/activation script
├── pyproject.toml          # Python project metadata and tooling dependencies
├── README.md               # User-facing build/usage documentation
├── ruff.toml               # Python linting and formatting rules
└── uv.lock
```

### Special Directory Rules

* **`tmp/`**: Use this directory for temporary files, test logs, intermediate build artifacts, and local Soloist binaries (`tmp/soloist/`). Never leave temporary files in the repository root or `src/`.
* **`.env`**: Stores local credentials and environment configuration. Must never be tracked by Git or printed in logs/stdout.
* **`~/.spotic/`**: Runtime working directories provisioned by `spotic` itself (`~/.spotic/data` for Soloist discovery files, `~/.spotic/cache`). They live outside the repository and must never be committed. Soloist should be started with `-D ~/.spotic/data` and `-C ~/.spotic/cache` so both tools agree on the discovery location.

## 3.1 Stack e Dipendenze

**Application core (`src/`)** — pure C11 plus OS libraries only:

* Standard C11 library (`stdio`, `stdlib`, `string`, `stdint`, `stdbool`).
* Native sockets: Winsock2 (`ws2_32`) + `bcrypt` on Windows, POSIX sockets on Linux/macOS.
* `cJSON` (MIT license) as a git submodule in `source_app/cJSON/`, compiled as a dedicated CMake target (`spotic_cjson`). Builds fail with a clear message when the submodule is not initialised.
* `libcurl` (curl license) as a git submodule in `source_app/curl/` (`spotic` links `CURL::libcurl`): on Windows it is built as a minimal static library over Schannel (HTTP(S) only, no zlib/psl/idn/ssh/ldap, static CRT matching spotic's) so `spotic.exe` stays one file; `SPOTIC_USE_SYSTEM_CURL` (default ON on Linux/macOS, OFF on Windows) selects `find_package(CURL)` instead. Only `http_client.c` uses it; the submodule needs CMake >= 3.18 when it is built (the project minimum stays 3.16). The old `HTTP_ONLY` switch no longer exists in curl: protocols are disabled one by one.
* No OpenSSL/libwebsockets in our own code: Soloist is reached over plaintext loopback only, and every TLS connection (Spotify Web API / accounts) goes through libcurl.

**Python tooling (`tests/`, helper scripts)** — declared in `pyproject.toml` and managed with `uv`:

* `python-dotenv` — loads local `.env` configuration for scripts/tests.
* `ruff` — linting and formatting (`ruff.toml`).
* `pytest`, `pytest-asyncio` and `pytest-xdist` (`-n N`, parallel runs) — end-to-end CLI tests against the mock Soloist.
* `cmake` and `ninja` — project dependencies, used for the Windows/MSVC build because the standalone toolset does not ship them.

## 3.2 Skill Disponibili

| Skill | Quando usarla |
| :--- | :--- |
| **code-bundler** | Unisce i sorgenti di `src/` in file `.txt` per gruppo (`tui_views`, `tui_search`, `tui_workers`, `tui_shell`, `library`, `spotify`, `soloist`, `platform`; il resto in `other.txt`) in `tmp/review/`, per darli a un altro modello per una verifica. `python -B .agents/skills/code-bundler/scripts/bundle.py [--list] [--only G] [--max-kb N]`. |
| **docs-mcp** | Documentazione aggiornata tramite il server MCP `docs-mcp-server`, sempre via `codemode`. Indicizzati e rilevanti qui: `spotify_soloist` (protocollo WebSocket, `soloist ctl`, directory dati/cache, scadenza build), `cjson`, `c-language`, `c-run-time-library-reference` (CRT MSVC), `c-cpp-building-reference` (opzioni `cl`/`link`), `spotify_web-api` (contratto di febbraio 2026), `libcurl` (opzioni `curl_easy_setopt`). `cmake` (comandi, proprietà, policy: verificare qui le scelte di `CMakeLists.txt`). **Non indicizzati:** uv, pytest, ruff. Prima di toccare il protocollo Soloist consultare `spotify_soloist`: una specifica di iterazione (quando presente in `tmp/`) non lo sostituisce. |
| **kroki-diagrams** | Diagrammi e mappe per la documentazione (C4-PlantUML, Mermaid, PlantUML, ecc.) tramite Kroki. Non usarla nel codice dell'applicazione. |
| **memory-updater** | Dopo modifiche rilevanti ad architettura, moduli o comandi, e obbligatoriamente prima di comprimere la sessione, per allineare `AGENTS.md`, `MEMORY.md` e `README.md`. |
| **release-packager** | Release e versioning: bump di `CMakeLists.txt`/`src/main.c`/`pyproject.toml`, test completi e ZIP `tmp/dist/spotic-<ver>-<windows\|linux\|macos>-<arch>.zip`, uno per piattaforma e costruito sulla propria macchina (nessuna cross-compilazione). Richiede la sezione `## [x.y.z]` in `CHANGELOG.md`, scritta a mano. Mai il binario di Soloist nel pacchetto. |

## 3.3 Comandi di Build e Test

```bash
source py_env.sh activate            # carica .env e attiva .venv
uv sync                              # ruff, pytest, cmake, ninja
git submodule update --init --recursive   # una tantum: cJSON e curl
bash scripts/build.sh debug          # -> tmp/build-debug/spotic.exe
bash scripts/build.sh release        # -> tmp/build-release/spotic.exe
./tmp/build-debug/test_c_units.exe   # unit test C
bash scripts/check_posix.sh          # compila i rami POSIX (Linux/macOS) con zig cc, senza eseguirli
python -B -m pytest tests/ -v         # end-to-end; -B evita __pycache__ fuori da tmp/
python -B -m pytest tests/ -q -n 16   # in parallelo (pytest-xdist): ~20 s invece di ~4 minuti
uv run ruff check tests/
uv run ruff format --check tests/
```

Windows specifiche: `.env` definisce `PATH`/`INCLUDE`/`LIB` con path in stile POSIX, mentre `cl.exe` e `link.exe` richiedono path nativi; `scripts/build.sh` li converte con `cygpath`. CMake e Ninja sono in `.venv/Scripts`.

## 4. Coding and Documentation Standards

### C Code (`src/`)

* **Standard:** C11 (`-std=c11`), avoiding compiler-specific extensions outside the platform abstraction layer.
* **Naming Conventions:**
  * `snake_case` for functions, variables, structs, and file names (e.g., `ws_client.c`, `spotic_parse_uri`).
  * `UPPER_SNAKE_CASE` for macros, constants, and enum values.
  * Consistent module prefixes for all non-`static` symbols (e.g., `ws_`, `soloist_`, `platform_`).
* **Resource Management:**
  * Every function that allocates resources (memory, sockets, file descriptors) must have a deterministic cleanup path (use the *single-exit / goto cleanup* pattern where appropriate to prevent leaks).
  * Keep data parsing cleanly decoupled from network I/O and CLI/UI presentation logic.
* **Balanced Documentation:**
  * **Header files (`.h`):** Document every public type and function with a concise `/** ... */` block specifying purpose, preconditions, pointer ownership (who allocates and who frees), and return values.
  * **Source files (`.c`):** Avoid redundant comments that merely restate the code. Comment *why* non-obvious technical decisions were made (e.g., WebSocket framing details, endianness handling, Winsock vs. POSIX quirks).

### Python Code (`tests/` and Tooling)

* Use `type hints` on all primary function signatures.
* Keep scripts compatible with `pyproject.toml` and formatted according to `ruff.toml` (`uv run ruff check` and `uv run ruff format`).
* Run pytest with `python -B` so no `__pycache__` appears outside `tmp/`.

### Test Strategy

* **Unit (`tests/test_c_units.c`):** free of external programs and network access (loopback sockets only; `CHECK()` macro). Parsing must stay separable from I/O so it can be tested here (e.g. `soloist_parse_event()`). Filesystem scratch data goes under `tmp/` (or `$SPOTIC_TEST_TMPDIR`, set by CTest) and is removed afterwards. Each iteration has its own `run_iteration_*_tests()` group (`test_v43_*`, `test_w55_*`, `test_x56_*`, `test_y57_*`, ...): the names say what they cover. Loops that move a cursor must be bounded (a mutant that breaks the key hangs the binary); a cursor clamped to `count - 1` hides a missing shift, so test with an item after the one in question.
* **Integration (`tests/test_cli_integration.py`, `tests/test_soloist_lifecycle.py`):** the real binary against `tests/mock_soloist.py`, with an isolated `HOME`/`USERPROFILE` (`tmp/test-home`) or a per-test `--spotic-dir` under `tmp/lifecycle`. Every spec item of an iteration spec must map to at least one test. Lifecycle tests run a mock `soloist` executable (`tests/mock_soloist_launcher.c` + `MOCK_SOLOIST_EMULATE=1`); never test against the user's real `~/.spotic` or a Soloist they are running, and never assume that no other `soloist` process exists on the machine (assert on the test's own PIDs and paths).
* **Web API (`tests/test_web_api_integration.py`):** the real binary against `tests/mock_web_api.py` (accounts + API on loopback, selected through `SPOTIC_ACCOUNTS_URL` / `SPOTIC_WEB_API_URL`), one directory per test under `tmp/webapi`. Every API/OAuth rule needs a quirk and a test of the accepted *and* the rejected side. TLS certificate verification cannot be tested offline (the allow-list forbids HTTPS to loopback): check it by hand against the real endpoints after touching `http_client.c`.
* **Playback controls (`tests/test_playback_controls.py`):** the mock Soloist validates what Soloist validates (`enabled` must be a JSON boolean), keeps the shuffle/repeat state and can make chosen commands fail (`failing_commands`); tests assert both the exact commands sent and the resulting state.
* **Wire-level behaviour is tested with mock "quirks"** (`--quirk`/`quirk=`): any new protocol rule in `ws_client.c` or `soloist_proto.c` needs a matching quirk plus a test for the accepted *and* the rejected side. Behaviours of the real `soloist` binary (e.g. its crashpad helper) are reproduced in the mock via `MOCK_SOLOIST_*` variables, never by special cases in `src/`.
* Process-handling code (`platform_proc.c`) is tested through the unit binary re-running itself as the child program (`--child-*` modes), so no shell or external tool is needed (`--child-request-stop`, `--child-tui-no-tty`).
* **TUI, three layers.** (1) **Unit, no TTY:** the key decoder and the renderer are pure (`platform_tui_decode_bytes`, `tui_screen_build_diff` compose into a buffer; nothing writes escape sequences to the console running the tests); the Soloist worker runs against a scriptable in-test WebSocket server, the Web API worker against a tiny loopback HTTP server (`hs_srv_t`); the state machines are fed with generated lists exactly as the loop does (`tui_views_apply_result()`, `tui_app_apply_result()`); `tui_render` is drawn into in-memory grids at 120x30, 80x24, 60x16, too small, UTF-8 and ASCII. (2) **Preflight, `tests/test_tui_preflight.py`:** through pipes with `SPOTIC_TUI_PREFLIGHT_ONLY=1`. (3) **pty, `tests/test_tui_pty.py`:** the real binary inside a Windows ConPTY (`tests/pty_harness.py` follows the escape sequences into a virtual screen) against `MockWebApi` through an autouse fixture — **a TUI test must never reach the real Spotify**; no POSIX back end exists, so on Linux/macOS those tests skip. The `sdir` fixture seeds `library.json` from `library_document()`, every pty test has its own `webcache/` and runs with `SPOTIC_WEB_MIN_GAP_MS=0` (`web_env()`; a test that needs the pause asks for it). `CHECK_STR(actual, ...)` evaluates `actual` twice: never pass it a call with side effects.
* **Fixtures to know:** `v43_app_init()` (unit app with the library order, since the artists default is A-Z; `library_order()` in pty), `v43_feed()` (answers a request; sends `info.offset`, `g_v43_total`, `g_v43_has_total`: put them back if a test changes them), `v43_item`, `w55_save()`, `x56_save()`, `y57_files()`/`y57_save()` (saved lists with a chosen `fetched_at`; a boundary test uses "a week", not "a week minus one second"), `s51_*`/`s52_*`, `playlist_row()` (never assume `Playlist N` is row N). A fresh `web_cache_list_t` or `li_index_t` must be `memset`; a test that needs the disk calls `tui_views_set_cache_dir()` itself. Opening an artist makes 3 requests to the mock (two own pages, one `appears_on`).
* **Where each area is tested:** pacing and 429 (`test_web_pacing`, `test_format_wait`, preflight `test_tui_*_web_pause`, pty tests reading `RecordedRequest.at`, mock quirks `rate_limited_429`/`rate_limited_long`); lists on disk (`test_w55_*`, `test_x56_*`, pty tests for the disk cache, the stale copy, a damaged file, a resumed half list, a list that changes while loading; mock `artist_album_total`, `artist_album_total_later`, `delay_s`); albums (`run_iteration_5_3_tests`, `test_album_columns_render`, `test_one_artist_*`, `test_loading_row_*`); library (`run_iteration_5_1_tests`, `run_iteration_5_2_tests`, preflight `test_preflight_library_*` where every corruption exits 3 with the files untouched, pty `test_library_*`, `test_sync_*`, `test_add_*`, `test_delete_*`; mock routes `GET /v1/{artists|playlists|shows}/{id}` and the `playlist_*` quirks; after a 429 the worker answers locally, so test an invalid id *before* it); Spotify search (unit for editing, keys, list, Enter actions, parsers and worker; pty against the mock quirks `search_nulls`, `search_omits_sections`, `hostile_ansi_names`, `episode_without_show`); local search (`run_iteration_5_7_tests`: `test_y57_*` for folding, the index, the cache visit, the popup, Enter, the drop and the hold, old copies, the list and the rendering; pty `test_g_finds_what_is_saved_and_goes_there_without_asking_spotify`). `cJSON_Print` writes `"key":<TAB>value`.
* **Parallel runs:** `pytest -n N` is supported: every test already works in its own directory (named after the test), and the scratch roots (`tmp/test-home`, `tmp/lifecycle`, `tmp/tui`, `tmp/tui-pty`, `tmp/webapi`) come from `scratch_root()` in `tests/spotic_harness.py`, which adds a suffix per xdist worker (`-gwN`) and per `SPOTIC_TEST_SLOT`. A new test must keep that rule: never a fixed path or a fixed port shared by two tests, never `ROOT / "tmp" / "..."` written by hand. Delete `tmp/*-gw*` after a run.
* **Mutation spot-checks:** check that a new test can fail by temporarily breaking the code under test. The tooling lives in **`tests/tools/`** (tracked, not collected by pytest): `mutate_i41.py`...`mutate_i58.py` only list their mutants (`(path, old, new, cmd or None)`, `None` = the unit binary) and call `mutlib.py`, which builds each mutant, keeps a copy of the executables and runs up to 8 at once (`--jobs N`, `--serial`). From the repository root: `python -B tests/tools/mutate_i58.py [numbers]` (`SPOTIC_MUT_CONFIG=release` when a running Debug `spotic.exe` blocks the link). **Every mutant must be killed**: a survivor means redundant code or a missing test (a timeout counts as killed). `mutate_i3`, `i31` and `i32` have a runner of their own. **Never run a `mutate_*.py` just to read it** (it edits `src/`) and never through `exec`. After a refactor run `python -B tests/tools/mutate_dry.py` (every pattern must still match exactly once). A mutant that removes the only use of a variable fails with C4100/C4189/C4456/C4701: keep `(void)x`.
* Do not write counts of tests or checks in documentation; they go stale immediately.

## 5. C Compiler Flags

Every build target must compile with **zero warnings**.

### Mandatory Warning Flags (GCC / Clang)

```text
-std=c11 -Wall -Wextra -Wpedantic -Werror \
-Wshadow -Wconversion -Wformat=2 -Wformat-security \
-Wnull-dereference -Wdouble-promotion -Wundef \
-Wstrict-prototypes -Wmissing-prototypes
```

### Development & Debug Profile (with Sanitizers)

Use during local development and test execution on Linux/macOS to catch memory leaks, buffer overflows, and undefined behavior:

```text
-O1 -g3 -fno-omit-frame-pointer -fsanitize=address,undefined
```

In `CMakeLists.txt` sanitizer and hardening flags are attached **per target** (`target_compile_options` / `target_link_options`, generator expressions for `Release`). Never use `add_compile_options()` / `add_link_options()` after the targets are defined: the directory `COMPILE_OPTIONS` property only *initialises* a target's property when the target is created (documented under `COMPILE_OPTIONS` in the `cmake` docs, and verified empirically). Keep `cmake_minimum_required` at 3.16: avoid features newer than that (e.g. `ctest --test-dir` needs 3.20; use `cmake --build <dir> --target test`).

### Release & Hardening Profiles

* **Linux (GCC / Clang):**
  ```text
  -O2 -DNDEBUG -D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE -pie -Wl,-z,relro,-z,now
  ```
* **macOS (Clang):**
  ```text
  -O2 -DNDEBUG -D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE
  ```
* **Windows (MinGW / Clang):**
  ```text
  -O2 -DNDEBUG -D_FORTIFY_SOURCE=2 -fstack-protector-strong -lws2_32
  ```
* **Windows (MSVC):**
  ```text
  /std:c11 /W4 /WX /sdl /GS /guard:cf /O2 ws2_32.lib
  ```
  The C runtime is linked statically (`CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded[Debug]`), so the
  produced `spotic.exe` runs outside the MSVC environment and does not need `ucrtbased.dll` or the
  VC++ redistributable. Disable with `-DSPOTIC_STATIC_MSVC_RUNTIME=OFF` only when a dynamic CRT is
  required (for example by an MSVC sanitizer runtime).

## 6. Security Guidelines

### Secrets and Third-Party Asset Protection

1. **Zero Secrets in Code or Logs:** Spotify API keys, session tokens, and `.env` values must never be hardcoded in source files, embedded in error messages, or printed to the terminal.
2. **Soloist Binaries (`tmp/soloist/`):** The Spotify Soloist executable is governed by Spotify's proprietary license (with a 90-day binary expiration) and must never be redistributed or committed to the repository.

### Memory Safety and Defensive C Programming (SEI CERT C)

1. **Banned Unsafe Functions:** Do not use `strcpy`, `strcat`, `sprintf`, `vsprintf`, `gets`, or unbounded `scanf("%s", ...)`. Always use bounds-checked alternatives (`snprintf`, `memcpy` with explicit length validation) and verify that silent truncation did not occur.
2. **Allocation Checks:** Always verify that `malloc`, `calloc`, and `realloc` do not return `NULL`. When calling `realloc`, assign to a temporary pointer first so the original pointer is not leaked on failure. Set pointers to `NULL` immediately after `free()`.
3. **Integer Overflow Prevention:** Before computing buffer sizes (`count * size` or `header_len + payload_len`), validate against `SIZE_MAX` to prevent integer wraparound.
4. **Format String Safety:** Never pass strings originating from user input, files, or network sockets as the format string argument to `printf`, `fprintf`, or `snprintf` (always use `"%s", str`).

### Process Management and Secrets (Iteration 2)

1. **Zero Shell Execution:** Never call `system()`, `popen()`, `/bin/sh -c` or `cmd.exe /c`. Every external program (`soloist`, `curl`, `tar`) is started with an explicit `argv[]` through `platform_exec_sync` / `platform_spawn_child`. On Windows the system tools are resolved to `%SystemRoot%\System32` so the current directory or a foreign `tar` on `PATH` is never picked up.
2. **API Key Hygiene:** The key is only ever streamed over `stdin` to `soloist setup-api-key` (never `-k`, which is visible in the process list). It is never printed or logged, and its buffers are wiped with `platform_secure_zero()` right after use.
3. **PID Reuse Safety:** Before signalling or killing the PID found in `soloist.pid`, `platform_pid_is_soloist()` must confirm that the process is alive and that its executable name contains `soloist`. The orphan sweep of `soloist-stop` (`platform_list_processes`) may only kill processes whose executable path is the managed `<spotic_dir>/soloist[.exe]` (`platform_same_file_path`, which resolves symlinks/junctions); every other process named `soloist` belongs to the user and is only reported. A reaped child handle is invalidated so it cannot be signalled twice. Helper processes of the daemon (Soloist's crashpad handler, a copy of the same binary) are stopped with it: on Windows only children created after the daemon and running the same image, on POSIX the daemon's own process group.
4. **Archive Extraction:** Extract only into `<spotic_dir>/tmp/extract`, install only the expected hard-coded file name, and delete `tmp/` afterwards. Download URLs must be `https://` (or `http://127.0.0.1:` / `http://localhost:` for tests) and are restricted with `curl --proto`.

### Web API Plane (Iteration 3)

1. **Secrets:** access/refresh tokens, the PKCE `code_verifier`, the authorization `code` and the `Authorization` header never reach stdout, stderr, logs, `argv` or messages; every buffer that held one (tokens, form bodies, the `web_auth.json` text, the curl header copy) is wiped with `platform_secure_zero()` on every exit path. `web_auth.json` is written atomically with `0600` and read with a 64 KiB cap.
2. **Origins and redirects:** requests go only to `https://api.spotify.com/` and `https://accounts.spotify.com/` (plus `http://127.0.0.1|localhost:<port>/` when a test override is set); `http_validate_url()` runs before every transfer, `CURLOPT_FOLLOWLOCATION` is `0L`, TLS verification is on (>= 1.2). Never request a `next` URL returned by Spotify: pagination is built from endpoint + `limit` + `offset`/`after`.
3. **Ids in URLs:** entity ids and cursors are Base62 (1..64) and validated (`spotic_extract_entity_id`) before they reach a path; OAuth parameters are percent-encoded (`crypto_url_encode`).
4. **Bounds:** responses are capped at 2 MiB, JSON nesting at 32, pages at 50 items; the OAuth callback reads at most 4 KiB per request with a 2 s per-connection limit and binds `127.0.0.1` only (`SO_EXCLUSIVEADDRUSE` on Windows so the port cannot be shared).
5. **Terminal safety:** every Spotify-supplied string is sanitized (`spotify_sanitize_copy`: control bytes and C1 become `?`) before it is stored in a struct, so nothing printed or serialized can carry an escape sequence.
6. **No browser launching** and no shell: the authorization URL is only printed.
7. **JSON output:** every `cJSON_Add*` / `cJSON_AddItemTo*` result is checked through the `spotify_put_*` helpers and a sticky `ok` flag in `spotify_browse.c`; a document with any failure is discarded ("out of memory", exit 3), never printed incomplete with exit 0. New `--json` fields must use the same helpers.
8. **Search (3.1):** the query (1..200 bytes, no control characters, not only spaces) is percent-encoded with `crypto_url_encode` and can never add or change a parameter; `limit` is 1..10 and `offset` 0..1000 (checked before any request, Spotify's 2026 values, not those of the library views); `market` is not sent. On Windows the query is taken from the wide command line with `platform_arg_utf8()` (argv is ANSI and loses characters); use that function only for text sent to Unicode-aware services, never for file paths. Paging facts (`fetched`, `has_next`, `next_offset` = offset + limit, no hint past offset 1000) are computed by `spotify_parse_search_json()`, so they are unit-testable; the presentation only prints them.

### TUI Layers (Iterations 4.1, 4.2, 4.3, 4.4, 5.1, 5.2 and 5.7)

1. **Terminal safety:** `tui_screen` is the only way text reaches the TUI: control characters (C0, DEL, C1) and invalid UTF-8 are drawn as `?`, so no escape sequence can come from Spotify or Soloist. `soloist_copy_bounded()` applies the same rule (plus a cut on a character boundary) to every string of a Soloist event; the decoders (`platform_utf8_decode`, `platform_tui_decode_bytes`) are strict.
2. **Terminal restore:** `platform_tui_enter()` installs the *flag-only* stop handlers of `platform_stop_signals_install()`: the event loop must watch `platform_stop_requested()` and call `platform_tui_leave()` (idempotent, also `atexit`). Ctrl+C in the TUI is `TUI_KEY_CTRL_C` (raw mode has no signal keys); `platform_request_stop()` raises the same flag from code.
3. **Threads:** only through `platform_thread.*`. A `spotic_ws_t` is not thread-safe (the receiver also sends Pongs): one thread owns the socket and the others hand it commands through a queue.
4. **Size and bounds:** the grid is limited to `TUI_MAX_COLS` x `TUI_MAX_ROWS` before any allocation; key decoding never consumes zero bytes on a non-empty buffer and gives up on a sequence after 32 bytes; at most 16 creators and one level of `item`/`context` are read from an event.
5. **Position is derived, not stored:** only an anchor (`position_ms`, speed, local time) is kept; the UI computes the current value with `soloist_playback_position_at()`. The anchor is corrected for latency with the server `timestamp_ms` only when it is not in the future and at most `SOLOIST_POSITION_MAX_LAG_MS` old.
6. **Limits accepted:** one code point per cell (combining marks, ZWJ and variation selectors are dropped), approximate emoji widths (`tui_screen_build_diff` repositions the cursor after a wide character), the ANSI 16 palette.
7. **Robustness rules (4.1 review):** `platform_tui_poll_event()` returns -1 unless the TUI is entered; the POSIX Esc wait (`TUI_ESC_TIMEOUT_MS`) counts from the arrival of the prefix, not from the caller's deadline; drawing helpers clamp lengths/sizes to the grid before adding them to coordinates (no unsigned wrap-around); styles are normalised (`tui_effective_style`) before they index a table; any event that changes the item restarts the position anchor unless it carries its own position.
8. **One thread owns the socket (4.2):** `tui_soloist.c` is the only reader/writer of the TUI's `spotic_ws_t`; the UI thread only calls `tui_soloist_post()` (bounded queue, refused while the session is down) and `tui_soloist_snapshot()`. Shared data sits behind one mutex; nothing is printed from the worker.
9. **Preflight before the terminal:** every check that can fail runs before `platform_tui_enter()` and reports on stderr with an exit code (2 binary missing/network, 3 not logged in/Soloist failure, 4 build expired, 1 usage), so a failure never leaves the alternate screen behind. Soloist started by the preflight is stopped on every failure path (`tui_preflight_release`); a daemon that was already running, or an explicit `--addr/--port` endpoint, is never stopped. The Web API credentials are wiped as soon as the login is verified. One connection per check: `soloist_find_daemon` and the supervised start already settle the login (3 s grace) and hand back `auth`; only an explicit endpoint opens its own session.
10. **Exit and cleanup order (main.c):** `tui_app_run` returns after `platform_tui_leave()`; then the worker is stopped (join), then the owned Soloist, then `platform_stop_signals_done()`, then curl and the network layer. Messages for the user are printed only after the terminal was restored.
11. **Test hooks stay tiny:** the only test hook in `src/` is `SPOTIC_TUI_PREFLIGHT_ONLY` (in `main.c`). `SPOTIC_WEB_MIN_GAP_MS` (the pause between two requests; the pty tests set it to 0) and `SPOTIC_ASCII=1|0` (forces ASCII glyphs/borders or UTF-8; otherwise `TERM=linux|dumb` or a non-UTF-8 POSIX locale selects ASCII) are user switches. The UI is English everywhere.
12. **The key map is data, not behaviour spread around:** a new key goes into `tui_app_handle_key()` (pure, at most one `tui_scmd_t`), into the Help text (`k_help_lines`, every line at most 50 columns, ASCII) and into the footers if it matters, with a unit test and, for anything the user sees, a pty test. Help is modal: it blocks every key except Q and Ctrl+C. Footer labels follow the key map: Left/Right are always `(←/→)Track`; every tier must fit `cols - 4` columns at its lowest width (104, 80, 60).
13. **Buffers of the text helpers:** `tui_fit_text` and friends terminate inside `cap` in every case (no room for the ellipsis = empty text); `tui_soloist_post` refuses a `PLAY_URI` not terminated inside its buffer. Test new helpers with a canary buffer.
14. **One thread owns the HTTPS handle (4.3):** after the preflight only the worker of `tui_web.c` calls `spotify_api_*` / `spotify_auth_*`; the UI thread posts `tui_web_request_t` (bounded queue, unique `request_id`) and takes `tui_web_result_t` (bounded ring) without ever blocking. Credentials are loaded (and refreshed) inside the thread and wiped with `spotify_credentials_wipe()` on its way out. `http_client_set_abort_check()` (installed by the thread that performs the requests) lets `tui_web_stop()` abort a transfer in flight. After an HTTP 429 the worker answers locally (`spotify_format_wait()`: "waiting 4h 44m") until the **whole** `Retry-After` has passed (already limited to 24 hours by `http_parse_retry_after_header()`), for **every** kind of request: the block is global, so a retry cannot renew the penalty. **Every call to Spotify is paced:** `tui_web_pace()` waits until the end of the previous call (the token refresh counts) plus `min_gap_ms` (default `TUI_WEB_MIN_GAP_MS` = 10000, at most `TUI_WEB_MIN_GAP_MAX_MS`) with a condition wait that `tui_web_stop()` wakes; a new request path must go through that loop. `spotify_config_t::error_info` (NULL for the CLI) carries the HTTP status and `Retry-After` of a failed request.
15. **`tui_views.c` is pure and refers to everything by key:** datasets are looked up by `(kind, id)` every time (never keep a `tui_dataset_t *` across a call: eviction would dangle it), and Enter marks the list it was pressed on as used (`tui_cache_get`) before it creates the next one, so a list on screen is never the LRU victim; an answer is applied only when its `request_id` equals the dataset's `inflight_id`; the TTL is checked only when a view is opened, and a list with a request in flight (`inflight_id != 0`) is always fresh, so reopening it never replaces it half way; a failed request never queues another one by itself (the next user action does); a page without items ends the list; "Play all" needs no data. URIs to play are always rebuilt from the type and the Base62 id (never taken from Spotify's `uri`), radio ones through `spotic_build_station_uri()`. `tui_app_handle_key()` stays pure: web requests wait in `tui_views_t::outbox` and are sent by `tui_app_pump_web()` in the loop; a local, non-playback message travels as a notice and becomes a toast.
16. **Panel geometry is shared:** `tui_views.c` (cursor, scrolling, paging) and `tui_panels.c` (drawing) must agree on the viewport: left = title + blank line + one name per line; right = optional "Play all" + blank line, header, rule, rows; the shows table wraps its description over 2 lines (3 from a 30-row terminal) plus a blank separator and scrolls by variable height (`tui_panels_row_height`, `tui_views_viewport_lines`). At level 1 the two panels show the same list and share one cursor. Albums of an artist: `Title | Type | Tracks | Year` (a narrow panel drops Tracks, then Type, never the Title, minimum 10 columns: width 0 in `tui_panels_columns()` hides a column), grouped with a separator line above each group, which the viewport math counts (rule 29). Dates as Spotify gives them, durations `MM:SS`; the markers `[play only]`, `[played]`, `(local)` survive the cut of their text. While a list has pages to come its last row (both panels) is the grey `Loading...` / `Loading albums... N` / `Loading appearances... N` line (`tui_loading_text()`): `tui_geometry()` leaves that row out of the viewport. `tui_pump()` is the only place that fixes the scroll (`tui_pump_panel()`, then `tui_fix_scroll()` on both panels): a page asked for now takes that row, so the cursor may have to move.
17. **A TUI test never touches the real Spotify:** the pty tests run against `MockWebApi` (autouse fixture, `SPOTIC_WEB_API_URL`/`SPOTIC_ACCOUNTS_URL`), because the UI now requests the Artists list at start.
18. **Search is a mode, not a section (4.4):** `tui_search_t` (pure) has three modes (OFF, INPUT, RESULTS) beside `app->section`. While the box has the focus every printable key is text and no shortcut is active: a new global key must be checked against that rule, the Help text and the typing footer (`tui_search_footer_text`), which must not name keys that are text there. Esc always closes the search and puts the focus on the left panel. The local search popup (rule 32) follows the same rules.
19. **The query is the one untrusted text of the UI:** edited only on UTF-8 character boundaries, never over `SPOTIFY_SEARCH_QUERY_MAX` bytes, checked by `spotify_search_query_valid()` before a request is built, carried in `tui_web_request_t::query` (terminated, checked by `tui_web_post`) and percent-encoded as one value by `spotify_api_search()` (`&type=x` inside it stays text).
20. **Ids that open an entity come from the API parser:** `artist_id`, `album_id` and the show id are Base62-validated by `spotify_item_identity()` (an invalid id is empty and the result is played instead of opened). `tui_views_open()` treats the opened entity as maybe-not-listed (`TUI_IDX_NONE`, filled by `tui_resolve_open()`; `tui_views_back()` never reads it). A request answered after the search was closed or replaced is dropped (`inflight_id` / `lookup_id`); the answers of `TUI_WEB_SEARCH` / `TUI_WEB_EPISODE_SHOW` are never cached.
21. **The artists list can be sorted in place:** `tui_dataset_t::orig` (the position of each artist in the local library) lets `tui_views_toggle_artist_order()` / `tui_artists_reorder()` sort A-Z (stable merge sort, ASCII case folded) and undo it; A-Z is the default (`tui_views_init()` sets `artists_sorted`, `tui_views_load_library()` sorts what the preflight loads and re-applies the order after a sync). Every index that points into the list (`nav[0].cur[0]`, `cur[1][LEFT]`, `open_idx[0]`, `nav[3].cur[0]`) is remapped with the permutation, and a new input of the artists list must be added to that remap. The list and the flag are one for Artists and Radio. `A`/`R` toggle only when that section is already open (and, for `A`, at level 1) and the search is not active. `library.json` is never reordered.

22. **The root lists are the local library (5.1, 5.2):** `tui_views_init()` makes the Artists, Playlists and Shows datasets READY and empty and nothing ever requests them (`tui_root_ensure()`; `tui_cache_fresh()` is always true for them); `tui_views_load_library()` is the way in: it refreshes the entries already shown where they stand and appends the new ones, so every cursor, `open_idx` and the A-Z order stay valid. The library only grows through it **or** loses an entry through `tui_views_remove_root_item()`, which keeps `orig` equal to the library positions and moves every index that points into the list (level-1 cursors and level-2 left cursor of Artists, Playlists or Podcasts, the cursors of Radio, `open_idx[0]`, `radio_id`); a removed entity that is open at level 2 sends the section back to level 1. Any new input of a root list must be added to that remap (like rule 21). **Playlists and Podcasts are alphabetical, but only from the start:** `tui_preflight_library()` calls `library_store_sort_names()` (stable, `library_name_cmp()`, shared with the artists' A-Z order) right after a successful load; `D`, `X` and `Y` do not re-sort (an added entry sits at the end until the next start). Do not sort anywhere else without adding that remap. `tui_app_t::library` owns the library (`tui_app_set_library()` moves it in), `tui_app_t::spotic_dir` is where it is saved (empty = never, unit tests only).
23. **`library.json` is untrusted and the user's (5.1):** `library_store_from_json()` accepts only version 1 with the three arrays, bare Base62 ids (a `spotify:` URI or any `:` is refused), non-empty names, optional members of the right type, at most `LIBRARY_MAX_ITEMS` per list and `LIBRARY_FILE_MAX_BYTES`, all texts through `spotify_sanitize_copy()`, the `uri` rebuilt from the id. Anything else is `SPOTIFY_ERR_PROTOCOL` (the preflight turns it into exit 3 before the terminal); nothing is silently dropped, a damaged file is never rewritten, and an id repeated inside a list is an error (`<list>[<position>]: duplicate id <id>`: the user removes it by hand; the same id in two lists is fine). `library_store_add_*()` appends unless the id is listed (`LIBRARY_ADD_PRESENT`: nothing changes, not even the name), `library_store_remove_*()` takes an id. `library_store_save()` serializes first (checked `cJSON_Add*`), copies the current file to `.bak` with `platform_write_file_atomic()` (aborting if it cannot), then replaces `library.json`; both owner-only. The module never prints and never touches the network.
24. **The sync is all or nothing and lives in `tui_app.c` (5.1):** `Y` (case-insensitive; text in the search box, ignored with Help open, closes the search results) sets `tui_sync_t::phase` and posts one page request at a time through the views' outbox (`tui_sync_request()`); an answer is the sync's only if `request_id == inflight_id` (`tui_app_apply_result()`; a request the worker refuses goes through `tui_app_request_not_sent()`). Pages go into `staged` (a separate `library_store_t`, deduplicated by id, capped at 2000); only after the last page `tui_sync_commit()` merges into a **clone**, saves it (when `spotic_dir` is set and something changed), and only then swaps it in and calls `tui_views_load_library()`. Every failure calls `tui_sync_abort()`: staged freed, toast, library and files untouched. While `phase != IDLE`, `tui_app_handle_key()` takes only Q, Ctrl+C and a resize.
25. **Preflight and directories (5.1):** `tui_preflight_run()` loads the library right after the binary check (skipped with an explicit endpoint) and before the Web API login and any Soloist start; `tui_preflight_release()` frees it; `main.c` moves it into `tui_app_env_t::library`. `spotic_run_tui()` requires a spotic directory even with `--addr/--port`. HTTP 404 on `TUI_WEB_PLAYLIST_ITEMS` is play-only exactly like 403 (`tui_dataset_t::play_only`).

26. **Editing the library (5.2) is a dialog, not a section:** `tui_app_t::modal` (`tui_modal_t`: NONE/ADD/DELETE) sits above the screen like the sync box. While it is open `tui_app_handle_key()` hands every key to `tui_app_modal_key()` right after the Ctrl+C/resize/sync checks and **before** the quit key and Help: in Add every printable key (Q, S, T, H, Y, X, D, A, P, C, R, F, G, /, Space) is text and F1 does nothing, in Delete only Y/Enter confirm and N/Esc cancel; only Ctrl+C quits. While the lookup is awaited only Esc (and Ctrl+C) act; the answer is matched to `tui_add_modal_t::inflight_id`. A new global key must be checked against this rule and the Help text.
27. **Every library write goes through a clone (5.2):** `tui_library_add()` and `tui_delete_confirm()` clone `app->library`, change the clone, `library_store_save()` it (an add of a listed id writes nothing), and only then swap it in and refresh the views; a failure leaves memory, screen and disk as they were and is shown inside the dialog (add) or as a toast (delete). Names typed by the user pass through `spotify_sanitize_copy()`. The URL is parsed **before** any request (`spotic_parse_web_url()`: exact lower-case `https://open.spotify.com/`, no port or userinfo, optional `intl-<2..16>/`, type artist/playlist/show only, a Base62 id of 1..64, at most one trailing `/` then `?query` or `#fragment`, no spaces or control bytes, at most 1024 bytes) and only the id reaches `GET /v1/{artists|playlists|shows}/{id}` (`spotify_api_get_entity()` validates it again). Web URLs only: `spotify:` URIs and short links are refused with a message.
28. **One text-input helper (5.2):** `tui_text_edit()` (UTF-8 aware, byte limit, never splits a character) edits the search query (200 bytes), the URL (1024) and the name (255); `tui_text_field_draw()` draws `[ text ]`. Do not write a second editor.
29. **The albums of an artist are one list loaded whole (5.3):** they never reach `items` page by page. `tui_albums_page()` stages every page (`tui_stage_append()` sets the flag `appears_on`), asks the next one itself (`tui_post_page()` with `ds->series`) and `tui_albums_series_done()` sorts and appends the staged albums in one pass (`tui_albums_commit()`: `qsort` with the arrival position as the tie-break); `ds->has_next` stays false, so the generic pump never touches this kind, and since the list appears already sorted no cursor needs a remap (the "appears on" albums only join at the end). Every failure goes through `tui_albums_fail()`. The cursor math counts the separator lines through one predicate, `tui_views_starts_group(ds, index)`, used by `tui_item_lines()` (2 lines for the first album of a group) and `tui_draw_right()`. A new input of this list must keep "sorted once, then append only" or remap the cursors like rule 21. Requests continue in the background after Esc. Staged pages are written to disk as they arrive and a reload (`E`) stages both series and replaces the list once (`tui_albums_commit()`, `tui_albums_replaced()`).
30. **The saved lists are untrusted and disposable (5.5, 5.6):** `web_cache_from_json()` accepts only version 1 whose `kind` and `id` are those of the list asked for, a Base62 `id` that equals the text of the member, texts through `spotify_sanitize_copy()`, URIs rebuilt from the ids (a playlist item keeps its playable URI, validated), at most `WEB_CACHE_MAX_ITEMS` items and `WEB_CACHE_FILE_MAX_BYTES`, the members `total` and `complete` (the place a partial list goes on from must follow its items and lie inside the total, `wc_partial_ok()`); anything else is `SPOTIFY_ERR_PROTOCOL` and the views treat that as "no copy" (never an exit code, never printed, never rewritten except by the next download). The only text that builds a file name is a Base62 id (`wc_id_ok()`); only names `<tag>_<Base62 id>.json` are ever counted or removed. A copy dated more than `WEB_CACHE_FUTURE_SLACK_S` in the future is not believed. The views never keep a `tui_dataset_t *` across `tui_disk_*()`; `tui_disk_stale()` takes its `why` from a buffer that `tui_disk_fill()` does not touch (never pass it `ds->error`). The disk is read and written on the UI thread, like `library.json`.

31. **One artist's albums at a time:** `tui_views_albums_busy()` (public, used by the search) and the check in `tui_views_enter()` refuse a second artist while another artist's albums are in flight (`inflight_id != 0` of a different artist). They run **before** any level change, so a refused open leaves the screen as it was and the search keeps its box open (the notice reaches the toast at the next loop). Nothing else needs the check: the only ways to start a download are these two. The artist's name travels in `tui_dataset_t::name` (`tui_ensure_artist()`); when it is empty or the message does not fit `TUI_VIEWS_NOTICE_CAP`, the notice is generic instead of naming half an artist.

32. **The local search reads the same untrusted files (5.7):** `li_index_build()` loads every list of the cache through `web_cache_load()` (so through `web_cache_from_json()`: a damaged file is skipped, texts are sanitised, ids are Base62) and indexes the library as it is in memory; a file name is accepted only if `wc_name_parse()` accepts it (`<tag>_<Base62 id>.json`). Offsets in the pool are 32 bits: more text than 4 GiB, or an allocation that fails, marks the index `truncated` instead of failing. The query is at most `TUI_QUICK_TEXT_MAX` bytes and is never sent anywhere. A result carries ids that came out of the files, and the URI of a track that is played is rebuilt from its id (`spotify:track:<id>`).

### Network Security and Input Validation

1. **Untrusted Input:** Treat all CLI arguments, environment variables, and incoming WebSocket/JSON messages as untrusted.
2. **Strict Spotify URI Validation:** Before building JSON payloads for Soloist, strictly validate track identifiers (e.g., allow only Base62 alphanumeric characters for the track ID in `spotify:track:<id>` or `https://open.spotify.com/track/<id>`) to prevent JSON injection. `spotic_uri_type()` is the single source of truth (`spotic_validate_uri()` only checks that it returns a type); the parser splits at the LAST colon so `station:artist` stays one type token and any extra colon is rejected. `spotify:station:*` is a playable URI but never a Web API entity: `spotic_extract_entity_id()` keeps refusing it.
3. **Socket Limits and Timeouts:** Always configure send and receive timeouts (`SO_RCVTIMEO`, `SO_SNDTIMEO`) and enforce a strict maximum frame size for incoming WebSocket payloads to prevent DoS or memory exhaustion.

## 7. Operational Workflow for AI Agents

1. **Permission Checks:** Always adhere to the command restrictions defined in `.pi/allowlist-gate.json` before executing system commands.
2. **Skill Usage:** Leverage the skills in `.agents/skills/` whenever applicable (`docs-mcp` for technical documentation lookup, `kroki-diagrams` for architectural diagrams, `memory-updater` for memory consistency).
3. **Updating `MEMORY.md`:** Whenever key architectural decisions are made, new modules are added to `src/`, or interfaces change, update `MEMORY.md` and run the consistency verification script provided by the `memory-updater` skill.
4. **Review checklist before declaring a change done (also run `bash scripts/check_posix.sh`: clang flags unused `static` functions that MSVC does not report):** consult `spotify_soloist` docs for any Soloist protocol assumption and `spotify_web-api` (including its February 2026 changelog: renamed/removed endpoints and fields) for any Web API one; look for unreachable/unused code and remove it; verify every untrusted input has a bound; re-read POSIX-only branches by hand when no POSIX toolchain is available (they are not compiled on Windows). Soloist state is asynchronous: the first `auth_state` after a start can be a transient `logged_in=false` (session restore), so never act on it without `soloist_wait_logged_in()`; when a live behaviour is reported, read the real `soloist.log` before forming a hypothesis.
5. **Agent tooling trap (durable):** in the `bash` tool backslashes in heredocs (also quoted ones) and inline Python are altered (`\n`, `\0`, `\\`). Write patch scripts and any code containing backslashes with the `write`/`edit` tools (helper `tests/tools/patchlib.py`: `edit(path, pairs)` requires exactly one match per pair and keeps the line endings; a script in `tmp/` imports it with `PYTHONPATH=tests/tools`; a CRLF file needs the `old`/`new` texts in CRLF), run them from bash, and grep for NUL bytes and build after every scripted patch (a literal newline or NUL in a C string literal only shows up as confusing compiler errors). `release.py` (even with `--no-build`) appends an entry to `MEMORY.md`: never run it as a mere check.
6. **User preferences (durable):** reply in Italian and concisely; take technical documentation from the MCP server first and ask the user to index anything missing; never run git commands that change state (the user handles commits, staging, submodules); sanitizers are explicitly deferred; never touch the user's real `~/.spotic` or a Soloist they are running (use isolated `--spotic-dir` / `SPOTIC_HOME` under `tmp/`); never make real calls to Spotify from the agent; do not print or log `.env` values; a question gets an answer from the code or the docs and no change.
7. **Definition of Done (DoD):** A C code change is considered complete only when:
   * It compiles with zero warnings under the strict flags in Section 5 (MSVC: `/W4 /WX`, first-party targets only).
   * It passes all unit and simulated tests in `tests/` (`test_c_units` and `uv run pytest`).
   * When a GCC/Clang environment is available, it also passes with zero errors reported by AddressSanitizer / UndefinedBehaviorSanitizer (on Windows/MSVC-only hosts this check is deferred to CI or WSL and must be noted in `MEMORY.md`).
   * It leaves no temporary artifacts outside `tmp/`.
