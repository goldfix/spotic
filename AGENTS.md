# AGENTS.md — Development Guidelines for `spotic`

This document defines the architecture, coding standards, compiler flags, security rules, and operational workflow for all developers and AI agents working on the **spotic** repository.

## 1. Project Overview

**`spotic`** is a lightweight, fast, and portable Spotify client written in **pure C**, designed to run without an open desktop application or web browser.

### Development Phases

1. **Phase 1 — CLI Prototype (Completed for Iteration 1):** Minimal command-line executable supporting `play <canonical_uri>` (resume when no URI is given), `stop`, `--help` and `--version`, communicating locally with **Spotify Soloist** via its WebSocket API. Web links are intentionally rejected in this iteration.
2. **Phase 2 — Soloist Lifecycle & Provisioning (Completed for Iteration 2):** `spotic` downloads and installs the official Soloist binary (`soloist-download`), configures the API key through `soloist setup-api-key` over stdin (`soloist-key`), and manages the daemon (`soloist-start`, `soloist-stop`, `soloist-status`) or a supervised foreground session (`run`). The iteration specs are closed and no longer kept in `tmp/`: `MEMORY.md` and `README.md` record the implemented behaviour and its deviations.
3. **Phase 3 — Spotify Web API & Library Navigation (Iteration 3, Completed; spec removed from `tmp/`):** OAuth 2.0 PKCE login (`auth-login`, `auth-status`, `auth-logout`, bring-your-own client id) and read-only browsing of the user's library (`albums`, `playlists`, `artists`, `shows` and the drill-downs `album-tracks`, `playlist-items`, `artist-albums`, `show-episodes`) over HTTPS (libcurl), as text tables or `--json`. The plane is independent from Soloist and meets playback only at the canonical Spotify URI. `MEMORY.md` and `README.md` record the implemented behaviour and its deviations.
4. **Iteration 3.1 — Playback controls & Search (Completed, verified live by the user; no spec file, tracked here and in `MEMORY.md`):** `next`, `prev`, `shuffle on|off`, `repeat off|context|track` through Soloist's `skip_next`, `skip_prev`, `set_shuffle` and the two `set_repeat_*` commands (no toggle: the value is required and never read from the state), and `search "<query>"` (`GET /v1/search`: six types, `--type`, `--limit` 1-10 per type, `--offset` 0-1000, text or `--json`). The query is a single quoted argument (the CLI parser was deliberately left unchanged).
5. **Iteration 3.2 — Artist & radio URIs (Completed, verified live by the user; spec removed from `tmp/` when closed):** `play` also accepts `spotify:artist:<id>`, `spotify:station:artist:<id>` and `spotify:station:track:<id>` (verified against a real Soloist); the pure helper `spotic_build_station_uri()` prepares radio URIs for the future TUI. No new CLI command, no web links, no other `station:*` seeds until verified live.
6. **Iteration 4.1 — TUI foundations (no CLI change; `src/main.c` untouched):** the layers the TUI of Iteration 4.2 will stand on, all covered by unit tests and with no new dependency: live Soloist events (`playback_state`, `track_changed`, `playback_changed`, `position_sync`, `options_changed`, `context_changed`, `volume_changed`) merged into a `soloist_playback_t` by `soloist_playback_apply_event()`, `soloist_playback_position_at()`, `soloist_send_command()`/`soloist_send_toggle()` (no wait for `command_result`) and `soloist_poll_event()` over `ws_recv_text_timeout()` and `platform_tcp_wait_readable()`; portable threads (`platform_thread.*`); the terminal layer (`platform_tui.*`: raw mode, alternate screen, key decoder, size, output); the double-buffered renderer (`tui_screen.*`: cell grid, Unicode widths, boxes, word wrap, ANSI diff). The spec (and the PNG mock-ups of the TUI screens meant for 4.2) lives in `tmp/specifiche_iterazione/` while the iteration is open.
7. **Iteration 4.2 — TUI shell (Completed, committed):** `spotic` without a command opens the interactive UI (the only CLI change: the old "missing command" error is gone; options `--spotic-dir`, `--data-dir`, `--timeout`, `--addr`, `--port` apply to it, every other option is refused). Before the terminal is touched the preflight (`tui_preflight.c`) checks the Soloist binary (skipped with an explicit endpoint), the Web API login in `web_auth.json` (the token is refreshed, then wiped: the Web API views arrive in 4.3), then attaches to an explicit endpoint or to a running daemon (never stopped by spotic) or starts a *supervised* Soloist that spotic owns and stops (`soloist_supervisor_start/poll/stop`, shared with `run`), and finally requires `logged_in`. `tui_soloist.c` is a worker thread that owns the WebSocket (command queue in, versioned snapshot out, reconnection with backoff, the two `set_repeat_*` commands sent in order with an acknowledgement between them); `tui_app.c` holds the pure key map (`tui_app_handle_key`) and the loop; `tui_render.c` draws the 2x3 skeleton (menu, breadcrumb, Now Playing line, two panels, adaptive footer, modal scrollable Help, "Terminal too small (min 60x16)"). Keys: Space play/pause (never stop), Left/Right previous/next track, S shuffle, T repeat off>context>track, A/P/C/R/F or / sections, Tab focus, H/F1 Help, Esc closes Help and otherwise does nothing, Q or Ctrl+C quits. The Help text, the UI and every message are English. The section contents arrived with 4.3.
8. **Iteration 4.3 — Web API views in the panels (Completed, committed `bf8c3dc`; the fixes of its code review `d076a61`):** the four sections are filled from the Web API without ever blocking the UI or the Soloist controls. `tui_web.c` is the single worker thread that owns the libcurl handle (request queue with `request_id`, bounded result ring, credentials loaded and wiped inside the thread, local back-off after an HTTP 429, abort of a transfer in flight on quit through `http_client_set_abort_check()`); `tui_views.c` holds the in-memory cache (32 detail lists LRU + the 3 root lists, TTL 5 minutes, 2000 items per list) and the pure navigation state machine (Artists: artists > albums > tracks, Playlists: playlists > items, Podcasts: shows > episodes, Radio: artists, Enter starts `spotify:station:artist:<id>`); `tui_panels.c` draws the two panels (left list, right "Play all" row and table, status texts). Keys: Up/Down/PgUp/PgDn move the cursor of the focused panel (never play, never fetch except the next page), Enter opens/plays/retries, Esc goes up one level. Search (`F`, `/`) is deliberately left for Iteration 4.4 (the Find section shows a placeholder). `MEMORY.md`, `README.md` and `CHANGELOG.md` record the details and the deviations from the spec.
9. **Iteration 4.4 — Search in the TUI (Completed and code-reviewed, closes Iteration 4; not yet committed):** `F` or `/` opens the `Search:` box on top of the open section (the search is not a section: `app->section` keeps naming the one underneath, the state is `tui_search_t` in `tui_app_t::search`). Typing: every printable key is text and only Enter, Esc, F1, Ctrl+C and the editing keys do anything; results: six types, five each, a flat list of lines (heading, items, blank) the cursor walks item by item, `[ Load more results ]`; Enter opens the result in its place of the library (`tui_views_open()`: Artists level 3 for a track or album, level 2 for an artist, playlist or podcast; an episode first asks `GET /v1/episodes/{id}` for its show, because search results do not carry it) and a second Enter plays. An entity that is not in the list on the left is opened with `open_idx == TUI_IDX_NONE`. `tui_nav_t::want_id` puts the cursor on the wanted track/episode when its list has it. Any key dismisses the toast. `MEMORY.md`, `README.md` and `CHANGELOG.md` record the details.
10. **Phase 5 — Full TUI (Iteration 4 completed):** interactive terminal user interface with search, play/pause, next/previous, track metadata (title, artist, duration), shuffle and repeat, library browsing and radio. Short artist biography, `seek`/`volume`, queue handling and library changes remain future candidates.
11. **Iteration 5.1 — Local library & manual sync (implemented and tested, not yet committed; the spec lives in `tmp/specifiche_iterazione/` while the iteration is open):** the three root lists (followed artists, playlists, podcasts; Radio shares the artists) are `<spotic-dir>/library.json` (`library_store.{h,c}`: strict untrusted loader, additive merge, atomic save with `library.json.bak`; an id is unique in its list) and the TUI no longer fetches them: `tui_views_init()` makes three empty READY datasets, `tui_views_load_library()` fills/refreshes them, they never expire. `Y` (`tui_app.c`, `tui_sync_t`) starts a modal, additive, all-or-nothing sync (artists > playlists > podcasts, one page at a time, staged apart; merge into a clone, save, swap). The preflight loads the library after the binary check and before the Web API login (a damaged file is exit 3 before the terminal); the TUI now always needs a spotic directory. HTTP 404 on playlist items is play-only like 403 (`play_only`).
12. **Iteration 5.2 — Editing the local library (completed and verified; not yet committed; Playlists and Podcasts are sorted A-Z once, at the start; the spec lives in `tmp/specifiche_iterazione/` while the iteration is open):** `D` opens the Add dialog (`tui_modal.{h,c}`: URL + optional Name) in Artists, Playlists and Podcasts; the URL is a Spotify **Web** URL only (`spotic_parse_web_url()`, `https://open.spotify.com/[intl-xx/]artist|playlist|show/<id>[/][?q][#f]`), a name left empty is asked of Spotify (`GET /v1/artists|playlists|shows/{id}`, worker kinds `TUI_WEB_GET_*`) and a 403/404 turns into "type a name" (a playlist is then saved play-only). With search results on screen `D` saves the selected artist, playlist (always `items_restricted = false`) or podcast with no request. `X` asks for confirmation (Yes/No) and removes the entry under the cursor of the root list (level 1, or level 2 with the left panel focused). Both write `library.json` (+ `.bak`) through a clone and only then change the screen. An id already listed is never changed: a toast says so (a name is changed by removing and adding again). Duplicate ids in a file are now a corrupt file (exit 3, fix by hand); there is no `uid` any more.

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
│   ├── platform_proc.c     # child processes, TTY secret input, termination signals (the only place that spawns/signals processes)
│   ├── platform_thread.h / platform_thread.c   # threads, mutexes, condition variables (Win32 / pthreads)
│   ├── platform_tui.h / platform_tui.c   # terminal layer of the TUI: raw mode, alternate screen, key decoder, UTF-8 codec
│   ├── tui_screen.h / tui_screen.c   # double-buffered cell renderer, Unicode widths, word wrap, ANSI diff (no I/O except tui_screen_present)
│   ├── tui_soloist.h / tui_soloist.c   # worker thread that owns the Soloist WebSocket for the TUI (command queue, snapshot, reconnection)
│   ├── tui_web.h / tui_web.c           # the Web API worker of the TUI: the only thread that calls spotify_api_* after the preflight (queue, request_id, back-off, abort)
│   ├── tui_views.h / tui_views.c       # in-memory cache of the lists and the pure navigation state machine of the four sections, incl. the A-Z order of the artists list (no terminal, no network)
│   ├── tui_panels.h / tui_panels.c     # draws the left list and the right table/status of the current section (column widths, cell text, row heights)
│   ├── tui_modal.h / tui_modal.c       # the one-line UTF-8 text input (shared with the search box) and the Add / Delete dialogs of the library (pure state machines; only tui_text_field_draw() writes into a tui_screen_t)
│   ├── tui_search.h / tui_search.c     # the search: UTF-8 text editing, the flat list of results, what Enter does (pure: no terminal, no network)
│   ├── library_store.h / library_store.c  # the local library (<spotic-dir>/library.json): strict loader (an id is unique in its list), additive merge, add/remove by id, `library_store_sort_names()` (Playlists and Podcasts A-Z, once at the start), `library_name_cmp()`, atomic save + .bak (never prints, no network)
│   ├── tui_search_panel.h / tui_search_panel.c  # draws the `Search:` box and the results area
│   ├── tui_render.h / tui_render.c     # draws the 2x3 skeleton into a tui_screen_t (pure: layout, Now Playing line `Title - Artist`, footer, Help popup)
│   ├── tui_app.h / tui_app.c           # TUI state machine (pure key map), Help text, ASCII-mode decision, main loop
│   ├── tui_preflight.h / tui_preflight.c  # checks before the terminal is taken over (binary, Web API login, Soloist, session)
│   ├── endpoint.h / endpoint.c   # ws.addr / ws.port parsing and validation
│   ├── soloist_install.h / soloist_install.c  # binary check, download, API key
│   ├── soloist_proc.h / soloist_proc.c        # daemon start/stop/status, supervised run, supervisor API shared with the TUI preflight
│   ├── uri_parser.h / uri_parser.c   # playable URIs (incl. artist and station), spotic_build_station_uri(), spotic_extract_entity_id() for the Web API ids, spotic_parse_web_url() for the Add dialog
│   ├── ws_client.h / ws_client.c
│   ├── soloist_proto.h / soloist_proto.c   # Soloist commands (play, pause, skip, shuffle, repeat), live events and the accumulated playback state
│   ├── crypto_util.h / crypto_util.c   # SHA-256, Base64URL, percent-encoding, constant-time compare
│   ├── http_client.h / http_client.c   # libcurl HTTPS client (origin allow-list, no redirects, 2 MiB cap)
│   ├── spotify_common.h / spotify_common.c  # status codes, sanitizing, bounded JSON parse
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
| **code-bundler** | Unisce i sorgenti di `src/` in file `.txt` per prefisso (`tui_*` -> `tui.txt`, ecc.; i file senza prefisso in `other.txt`) in `tmp/review/`, per darli a un altro modello per una verifica. `python -B .agents/skills/code-bundler/scripts/bundle.py [--list] [--only G] [--max-kb N]`. |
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

* **Unit (`tests/test_c_units.c`):** free of external programs and network access (loopback sockets only; `CHECK()` macro). Parsing must stay separable from I/O so it can be tested here (e.g. `soloist_parse_event()`). Filesystem scratch data goes under `tmp/` (or `$SPOTIC_TEST_TMPDIR`, set by CTest) and is removed afterwards.
* **Integration (`tests/test_cli_integration.py`, `tests/test_soloist_lifecycle.py`):** the real binary against `tests/mock_soloist.py`, with an isolated `HOME`/`USERPROFILE` (`tmp/test-home`) or a per-test `--spotic-dir` under `tmp/lifecycle`. Every spec item of an iteration spec must map to at least one test (Iterations 1 and 2 are covered; the coverage maps sit in the docstrings of the test modules). Lifecycle tests run a mock `soloist` executable (`tests/mock_soloist_launcher.c` + `MOCK_SOLOIST_EMULATE=1`); never test against the user's real `~/.spotic` or a Soloist they are running, and never assume that no other `soloist` process exists on the machine (assert on the test's own PIDs and paths instead).
* **Web API (`tests/test_web_api_integration.py`):** the real binary against `tests/mock_web_api.py` (accounts + API on loopback, selected through `SPOTIC_ACCOUNTS_URL` / `SPOTIC_WEB_API_URL`), one directory per test under `tmp/webapi`. Every API/OAuth rule needs a quirk and a test of the accepted *and* the rejected side. TLS certificate verification cannot be tested offline (the allow-list forbids HTTPS to loopback): check it by hand against the real endpoints after touching `http_client.c`.
* **Playback controls (`tests/test_playback_controls.py`):** the mock Soloist validates what Soloist validates (`enabled` must be a JSON boolean), keeps the shuffle/repeat state and can make chosen commands fail (`failing_commands`); tests assert both the exact commands sent and the resulting state.
* **Wire-level behaviour is tested with mock "quirks"** (`--quirk`/`quirk=`): any new protocol rule in `ws_client.c` or `soloist_proto.c` (strictness, tolerance, limits) needs a matching quirk plus a test for the accepted *and* the rejected side.
* Process-handling code (`platform_proc.c`) is tested through the unit binary re-running itself as the child program (`--child-*` modes), so no shell or external tool is needed. The same modes check what must not happen in the test process itself (`--child-request-stop` raises the process-wide stop flag, `--child-tui-no-tty` enters the TUI without a terminal).
* **TUI layers (4.1):** only unit tests, no TTY: the key decoder and the renderer are pure (`platform_tui_decode_bytes`, `tui_screen_build_diff` compose into a buffer and `tui_screen_present` is never called with output), and `ws_recv_text_timeout()` / `soloist_poll_event()` run against a tiny in-test WebSocket server on a `platform_thread` (steps driven by a condition variable). Nothing writes escape sequences to the console running the tests. `tmp/mutate_i41.py` holds the mutation spot-check.
* **TUI shell (4.2):** three layers. (1) Unit tests of the pure parts: the key map (`tui_app_handle_key`), Help geometry and scrolling, the Now Playing text at every width, `tui_render` into in-memory grids (120x30, 80x24, 60x16, too small, ASCII), and the worker thread against a scriptable in-test WebSocket server (commands, events, errors, reconnection, the discovery files, an unpaired Soloist). (2) `tests/test_tui_preflight.py`: the preflight through pipes, using the test hook `SPOTIC_TUI_PREFLIGHT_ONLY=1` (skips the TTY check, prints `preflight ok ...` and exits without opening the terminal). (3) `tests/test_tui_pty.py`: the real binary inside a Windows ConPTY (`tests/pty_harness.py` follows the escape sequences into a virtual screen); there is no POSIX back end yet, so on Linux/macOS those tests skip and the interactive layer needs a manual check. `MockSoloist` can push events (`broadcast`) and report a current `item`.
* **TUI views (4.3):** three layers again. (1) Unit tests: the cache (LRU, TTL, replacement, 2000-item cap), the state machine fed with generated lists through `tui_views_apply_result()` exactly as the loop does (drill-down and Esc at every level, left-panel choices, "Play all" and the played URIs, Radio, restricted playlists, 403, local files, empty/one/long lists, paging by cursor and by offset, stale `request_id`, TTL, retry), the panels' text and column widths, `tui_render` of every view into grids (UTF-8, ASCII, hostile names), the variable-height scrolling of the shows table, and the Web API worker against a tiny HTTP server on loopback written in the test (`hs_srv_t`: statuses, `Retry-After`, a slow answer for the abort). (2) `tests/test_tui_pty.py`: the real binary in a ConPTY against `MockWebApi` through an autouse fixture (`SPOTIC_WEB_API_URL`): a TUI test must never reach the real Spotify. (3) `tmp/mutate_i43.py` (every mutant must be killed). `CHECK_STR(actual, ...)` evaluates `actual` twice: never pass it a call with side effects (e.g. a key press).
* **TUI artists order (after 4.4):** unit `test_artist_order` (order, ties, non-ASCII, artists added while another section is open, Radio, level 2, search, centring, Help), the pty test `test_a_and_r_again_switch_between_a_z_and_spotify_order` and `tmp/mutate_i45.py` (every mutant must be killed).
* **Local library and sync (5.1):** (1) Unit (`run_iteration_5_1_tests`): the codec (every field, defaults, the rejected documents one by one, 2000/2001 entries, control characters, a repeated id is corrupt), disk (absent, first save, `.bak` byte for byte, damaged and oversized file, a backup that cannot be written, paths too long), merge (order, refresh rules, an empty text never wipes, the cap and its counter), the views (no request at start, root lists never expire, refresh in place keeps cursors/open entity/A-Z order), the sync state machine fed through `tui_app_apply_result()` with generated pages (`s51_answer`/`s51_fail`: flow, summary, failures in every phase, nothing written on error, save failure, cap, keys while syncing, Y from every place), 403/404 play-only, the modal and the footer widths. The test helper `v43_feed` puts root-list items into the library (`v43_feed_library`) instead of answering a request. (2) `tests/test_tui_preflight.py` (`test_preflight_library_*`: absent, valid, a repeated id, every kind of corruption exits 3 with the files untouched and nothing started, before the Web API login, with an explicit endpoint, `--data-dir` does not hide it). (3) `tests/test_tui_pty.py`: the `sdir` fixture seeds `library.json` from `library_document()` (what a sync of the mock would save), so the screens look like before; `test_library_*` and `test_sync_*` cover the empty start with zero requests, local-only items, play-only/404, the corrupt file (exit 3, no alternate screen), the multi-page sync with `.bak` rotation (`MockWebApi.artist_total/playlist_total/show_total/name_suffix/delay_s`), 429/500 leaving the file untouched, quitting mid-sync. (4) `tmp/mutate_i51.py` (every mutant must be killed).
* **Editing the library (5.2):** (1) Unit (`run_iteration_5_2_tests`): the Web URL parser (whole acceptance/rejection matrix, canary on the output buffer, 1024/1025 bytes, id of 64), the entity parsers and `TUI_WEB_GET_*` against the loopback server (`hs_srv_t`: 200/403/404/429; after a 429 the worker answers locally, so test an invalid id *before* it), the text editor and `tui_text_field_draw()` (wide character at the edge, combining mark), the dialogs as pure state machines (`modal_press`), the flows through the app (`s52_*` helpers: keys are text, lookup, hidden 403/404, manual name, late answer and answer of another request, listed id writes nothing, failing save, 2000 limit, add at level 2, quick add on every result type, `X` at every level, the index remap with A-Z order and Radio) and the rendering at 120x30, 80x24, 60x16, UTF-8 and ASCII. Loops that move a cursor must be bounded (a mutant that breaks the key hangs the binary). A cursor clamped to `count - 1` hides a missing shift: test with an item after the one in question. (2) `tests/test_tui_pty.py` (`test_add_*`, `test_search_quick_add_d`, `test_delete_*`) against `MockWebApi` (`GET /v1/{artists|playlists|shows}/{id}`, quirks `playlist_hidden_404`/`_403`); `tests/test_tui_preflight.py` (a repeated id in each list is exit 3). `cJSON_Print` writes `"key":<TAB>value`. Playlists and Podcasts are sorted at the start only: unit `test_library_sort_names`, pty `test_playlists_and_podcasts_are_alphabetical_*` and `test_a_playlist_added_later_stays_at_the_end_*` (a test must not assume that `Playlist N` is row N: `playlist_row()`). (3) `tmp/mutate_i52.py` (every mutant must be killed; `SPOTIC_MUT_CONFIG=release` when a running Debug `spotic.exe` blocks the link).
* **TUI search (4.4):** (1) Unit tests: UTF-8 editing (every width, the 200-byte limit never cuts a character), the keys while typing (no shortcut, no command, Ctrl+C still quits), the flat list and its cursor (never on a heading, always visible with its heading), every result type's Enter action, opening each kind in the library (also an entity that is not listed, a later page for the wanted item, the user taking the cursor over), errors and the busy worker, the toast, rendering at 120x30, 80x24 and 60x16 (also ASCII, hostile names, no results), resizing with every state open, the new parsers and the worker against a loopback server (the query stays one encoded value). (2) `tests/test_tui_pty.py`: the real binary against `MockWebApi` (quirks `search_nulls`, `search_omits_sections`, `hostile_ansi_names`, `episode_without_show`, `rate_limited_429`; `GET /v1/episodes/{id}` for the episode lookup). (3) `tmp/mutate_i44.py` (every mutant must be killed; the one that removes the `TUI_IDX_NONE` guard in `tui_views_back` is equivalent because `SIZE_MAX + 1` wraps to 0, and was left out).
* **Parallel runs:** `pytest -n N` is supported: every test already works in its own directory (named after the test), and the scratch roots (`tmp/test-home`, `tmp/lifecycle`, `tmp/tui`, `tmp/tui-pty`, `tmp/webapi`) come from `scratch_root()` in `tests/spotic_harness.py`, which adds a suffix per xdist worker (`-gwN`) and per `SPOTIC_TEST_SLOT`. A new test must keep that rule: never a fixed path or a fixed port shared by two tests, never `ROOT / "tmp" / "..."` written by hand. Delete `tmp/*-gw*` after a run.
* Check a new test can fail: temporarily break the code under test and confirm the suite goes red (mutation spot-check). The scripts `tmp/mutate_i41.py`...`tmp/mutate_i52.py` only list their mutants and call `tmp/mutlib.py`, which builds each mutant in turn, keeps a copy of the executables and runs the tests of up to 8 mutants at once (`--jobs N`, `--serial`; an unmutated copy is run under the same load first and a warning says when it fails). Numbers on the command line select mutants. After a refactor run `python -B tmp/mutate_dry.py`: it checks, without building, that every pattern of every `tmp/mutate_i*.py` still matches exactly once.
* The mock `soloist` is the native `tests/mock_soloist_launcher.c` running `tests/mock_soloist.py` in emulation mode; behaviours of the real binary (e.g. its crashpad helper process) are reproduced there via `MOCK_SOLOIST_*` variables, never by special cases in `src/`.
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

### TUI Layers (Iterations 4.1, 4.2, 4.3, 4.4, 5.1 and 5.2)

1. **Terminal safety:** `tui_screen` is the only way text reaches the TUI: control characters (C0, DEL, C1 U+0080..U+009F) and bytes that are not valid UTF-8 are drawn as `?`, so no escape sequence can come from Spotify or Soloist. `soloist_copy_bounded()` already applies the same rule (plus a cut on a character boundary) to every string taken from a Soloist event; the decoders (`platform_utf8_decode`, `platform_tui_decode_bytes`) are strict (no overlong forms, surrogates, C1).
2. **Terminal restore:** `platform_tui_enter()` installs the *flag-only* stop handlers of `platform_stop_signals_install()` (no second set of handlers, no work in a signal handler): the event loop must watch `platform_stop_requested()` and call `platform_tui_leave()` (idempotent, also `atexit`). Ctrl+C typed in the TUI is `TUI_KEY_CTRL_C` (raw mode has no signal keys); `platform_request_stop()` raises the same flag from code.
3. **Threads:** only through `platform_thread.*` (`platform_` prefix, not `spotic_`, like the rest of the platform layer). A `spotic_ws_t` is not thread-safe (the receiver also sends Pongs): in 4.2 one thread owns the socket, and other threads hand it commands through a queue.
4. **Size and bounds:** the grid is limited to `TUI_MAX_COLS` x `TUI_MAX_ROWS` before any allocation; key decoding never consumes zero bytes on a non-empty buffer (no loop) and gives up on a sequence after 32 bytes; at most 16 creators and one level of `item`/`context` are read from an event.
5. **Position is derived, not stored:** only an anchor (`position_ms`, speed, local time) is kept; the UI computes the current value with `soloist_playback_position_at()`. The anchor is corrected for latency with the server `timestamp_ms` only when it is not in the future and at most `SOLOIST_POSITION_MAX_LAG_MS` old.
6. **Limits accepted:** one code point per cell (combining marks, ZWJ and variation selectors are dropped), emoji widths are approximate (so `tui_screen_build_diff` always repositions the cursor after a wide character), colours are the ANSI 16 palette (no truecolor).
7. **Robustness rules from the 4.1 review:** `platform_tui_poll_event()` returns -1 unless the TUI is entered (it must never read a cooked terminal); the POSIX Esc wait (`TUI_ESC_TIMEOUT_MS`) is counted from the arrival of the prefix, not from the caller's deadline, so a caller polling with timeout 0 never sees a split sequence as Esc + characters; drawing helpers clamp lengths/sizes to the grid before adding them to coordinates (no unsigned wrap-around); styles are normalised (`tui_effective_style`: unknown colours = default, unknown attribute bits dropped) before they index a table or decide a repaint; any event that changes the item restarts the position anchor unless it carries its own position.
8. **One thread owns the socket (4.2):** `tui_soloist.c` is the only reader/writer of the TUI's `spotic_ws_t`; the UI thread only calls `tui_soloist_post()` (bounded queue, refused while the session is down: a command for a dead session would be stale) and `tui_soloist_snapshot()`. Shared data sits behind one mutex; nothing is printed from the worker.
9. **Preflight before the terminal:** every check that can fail runs before `platform_tui_enter()` and reports on stderr with an exit code (2 binary missing/network, 3 not logged in/Soloist failure, 4 build expired, 1 usage), so a failure never leaves the alternate screen behind. Soloist started by the preflight is stopped on every failure path (`tui_preflight_release`); a daemon that was already running, or an explicit `--addr/--port` endpoint, is never stopped. The Web API credentials are wiped as soon as the login is verified. One connection per check: the daemon probe (`soloist_find_daemon`) and the supervised start already settle the login (3 s grace) and hand back `auth`, so the preflight never reconnects to wait again; only an explicit endpoint opens its own session.
10. **Exit and cleanup order (main.c):** `tui_app_run` returns after `platform_tui_leave()`; then the worker is stopped (join), then the owned Soloist, then `platform_stop_signals_done()` (Windows waits for it when the console window is closed), then curl and the network layer. Messages for the user are printed only after the terminal was restored.
11. **Test hooks stay tiny:** the only test hook in `src/` is `SPOTIC_TUI_PREFLIGHT_ONLY` (in `main.c`); `SPOTIC_ASCII=1|0` is a user switch (forces ASCII glyphs/borders or UTF-8; otherwise `TERM=linux|dumb` or a non-UTF-8 POSIX locale selects ASCII). The UI is English everywhere.
12. **The key map is data, not behaviour spread around:** a new key goes into `tui_app_handle_key()` (pure, returns at most one `tui_scmd_t`), into the Help text (`k_help_lines`, every line at most 50 columns, ASCII) and into the footers if it matters, with a unit test and, for anything the user sees, a pty test. Help is modal: it blocks every other key except Q and Ctrl+C. Footer labels follow the key map, not the mock-ups: Left/Right are always `(←/→)Track` (they change the track, Esc is the "back" key); every tier must fit `cols - 4` columns at its lowest width (104, 80, 60).
13. **Buffers of the text helpers:** `tui_fit_text` and friends must terminate inside `cap` in every case (a cut that has no room for the 3-byte ellipsis gives an empty text); `tui_soloist_post` refuses a `PLAY_URI` whose `uri` is not terminated inside its buffer. Test new helpers with a canary buffer.
14. **One thread owns the HTTPS handle (4.3):** after the preflight only the worker of `tui_web.c` calls `spotify_api_*` / `spotify_auth_*`; the UI thread posts `tui_web_request_t` (bounded queue, unique `request_id`) and takes `tui_web_result_t` (bounded ring) without ever blocking. The credentials are loaded (and refreshed before they expire) inside the thread and wiped with `spotify_credentials_wipe()` on its way out; the preflight wipes its own copy. `http_client_set_abort_check()` lets `tui_web_stop()` abort a transfer in flight (libcurl polls the check about once a second) so `Q` never waits for a slow answer; it must be installed by the thread that performs the requests. After an HTTP 429 the worker answers locally ("waiting N s", at most `TUI_WEB_MAX_BLOCK_S`) until `Retry-After` has passed. `spotify_config_t::error_info` is the optional out-parameter (NULL for the CLI) that carries the HTTP status and `Retry-After` of a failed request, so no fetch signature had to change.
15. **`tui_views.c` is pure and refers to everything by key:** datasets are looked up by `(kind, id)` every time (never keep a `tui_dataset_t *` across a call: eviction would dangle it), and Enter marks the list it was pressed on as used (`tui_cache_get`) before it creates the next one, so a list on screen is never the LRU victim; an answer is applied only when its `request_id` equals the dataset's `inflight_id`; the TTL is checked only when a view is opened (a list that expires while on screen stays visible); a failed request never queues another one by itself (the next user action does: a key that moves the cursor, or Enter on a failed list); a page without items ends the list; "Play all" needs no data at all. URIs to play are always rebuilt from the type and the Base62 id (never taken from Spotify's `uri`), radio ones through `spotic_build_station_uri()`. `tui_app_handle_key()` stays pure: web requests wait in `tui_views_t::outbox` and are sent by `tui_app_pump_web()` in the loop; a local, non-playback message (a local file that cannot be played) travels as a notice and becomes a toast.
16. **Panel geometry is shared:** `tui_views.c` (cursor, scrolling, paging, pre-loading) and `tui_panels.c` (drawing) must agree on the viewport: left = title + blank line + one name per line; right = optional "Play all" + blank line, header, rule, rows; the shows table wraps its description over 2 lines (3 from a 30-row terminal) plus a blank separator and scrolls by variable height (`tui_panels_row_height`, `tui_views_viewport_lines`). At level 1 the two panels show the same list and share one cursor. Dates are shown as Spotify gives them (albums: year only), durations `MM:SS` (`H:MM:SS` from an hour), a missing value `n/a`; the markers `[play only]`, `[played]`, `(local)` survive the cut of their text. Every string is English.
17. **A TUI test never touches the real Spotify:** the pty tests run against `MockWebApi` (autouse fixture, `SPOTIC_WEB_API_URL`/`SPOTIC_ACCOUNTS_URL`), because the UI now requests the Artists list at start.
18. **Search is a mode, not a section (4.4):** `tui_search_t` (pure, UI thread) has three modes (OFF, INPUT, RESULTS) and lives beside `app->section`. While the box has the focus (`typing` in `tui_app_handle_key`) every printable key is text and no shortcut is active: a new global key must be checked against that rule and against the Help text (`k_help_lines`, at most 50 columns per line), and the typing footer (`tui_search_footer_text`) must not name keys that are text there. Esc always closes the search and puts the focus on the left panel.
19. **The query is the one untrusted text of the UI:** it is edited only on UTF-8 character boundaries, never exceeds `SPOTIFY_SEARCH_QUERY_MAX` bytes, passes `spotify_search_query_valid()` before a request is built, travels in `tui_web_request_t::query` (terminated, checked by `tui_web_post`) and is percent-encoded as one value by `spotify_api_search()` (the worker test proves that `&type=x` inside it stays text). Nothing of a token or of the query is kept in a render buffer longer than a frame.
20. **Ids that open an entity come from the API parser:** `artist_id`, `album_id` and the show id are Base62-validated by `spotify_item_identity()` (an id that is not valid is empty and the result is then played instead of opened). `tui_views_open()` treats the opened entity as maybe-not-listed (`TUI_IDX_NONE`, `tui_resolve_open()` fills it when the list arrives; `tui_views_back()` never reads a `TUI_IDX_NONE`). A request answered after the search was closed or replaced is dropped (`inflight_id` / `lookup_id`), and the answers of `TUI_WEB_SEARCH` / `TUI_WEB_EPISODE_SHOW` are never cached.
21. **The artists list can be sorted in place (improvement after 4.4):** `tui_dataset_t::orig` (artists only) keeps the order Spotify sent, so `tui_views_toggle_artist_order()` / `tui_artists_reorder()` can sort A-Z (stable merge sort, ASCII case folded) and undo it; every index that points into the list (`nav[0].cur[0]`, `cur[1][LEFT]`, `open_idx[0]`, `nav[3].cur[0]`) is remapped with the permutation, and a new input of the artists list must be added to that remap. The list is one for Artists and Radio, so is the flag `artists_sorted`; since 5.1 `orig` is the position of each artist in the local library and `tui_views_load_library()` re-applies the order after a sync. `A`/`R` toggle only when that section is already open (and, for `A`, at level 1) and the search is not active.

22. **The root lists are the local library (5.1, 5.2):** `tui_views_init()` makes the Artists, Playlists and Shows datasets READY and empty and nothing ever requests them (`tui_root_ensure()`; `tui_cache_fresh()` is always true for them); `tui_views_load_library()` is the way in: it refreshes the entries already shown where they stand (for the artists, `orig[i]` is the library position) and appends the new ones, so every cursor, `open_idx` and the A-Z order stay valid. That works because the library only grows through it **or** loses an entry through `tui_views_remove_root_item()`, which takes the item out of the dataset, keeps `orig` equal to the library positions, and moves every index that points into the list (the level-1 cursors and the level-2 left cursor of Artists, Playlists or Podcasts and, for the artists, the cursors of Radio too; `open_idx[0]`; `radio_id`); a removed entity that is open at level 2 sends the section back to level 1, focus left. Any new input of a root list must be added to that remap (like rule 21). **Playlists and Podcasts are alphabetical, but only from the start:** `tui_preflight_library()` calls `library_store_sort_names()` (stable, `library_name_cmp()`, shared with the artists' A-Z order) right after a successful load, so the datasets are built already sorted and no cursor needs a remap; `D`, `X` and `Y` do not re-sort (an added entry sits at the end until the next start, and the file is written in the sorted order from the first save). Do not sort anywhere else without adding that remap. `tui_app_t::library` owns the library (`tui_app_set_library()` moves it in), `tui_app_t::spotic_dir` is where it is saved (empty = never, unit tests only).
23. **`library.json` is untrusted and the user's (5.1):** `library_store_from_json()` accepts only version 1 with the three arrays, bare Base62 ids (a `spotify:` URI or any `:` is refused), non-empty names, optional members of the right type, at most `LIBRARY_MAX_ITEMS` per list and `LIBRARY_FILE_MAX_BYTES` in total, all texts through `spotify_sanitize_copy()`, the `uri` rebuilt from the id. Anything else is `SPOTIFY_ERR_PROTOCOL` (the preflight turns it into exit 3 before the terminal); nothing is silently dropped, a damaged file is never rewritten, and an id repeated inside a list is an error (`<list>[<position>]: duplicate id <id>`: the user removes the copy by hand; the same id in two lists is fine). An id is the key of an entry: `library_store_add_*()` appends unless it is listed (`LIBRARY_ADD_PRESENT`: nothing changes, not even the name), `library_store_remove_*()` takes an id. `library_store_save()` serializes first (checked `cJSON_Add*`), copies the current file to `.bak` with `platform_write_file_atomic()` (and aborts if it cannot), then replaces `library.json`; both owner-only. The module never prints and never touches the network.
24. **The sync is all or nothing and lives in `tui_app.c` (5.1):** `Y` (case-insensitive; text in the search box, ignored with Help open, closes the search results) sets `tui_sync_t::phase` and posts one page request at a time through the views' outbox (`tui_sync_request()`); an answer is the sync's only if `request_id == inflight_id` (`tui_app_apply_result()`, also used by `tui_app_pump_web()`; a request the worker refuses goes through `tui_app_request_not_sent()`). Pages go into `staged` (a separate `library_store_t`, deduplicated by id, capped at 2000); only after the last page `tui_sync_commit()` merges into a **clone**, saves it (when `spotic_dir` is set and something changed), and only then swaps it in and calls `tui_views_load_library()`. Every failure path calls `tui_sync_abort()`: staged freed, toast, library and files untouched. While `phase != IDLE`, `tui_app_handle_key()` takes only Q, Ctrl+C and a resize. A page without items ends its list; the cap counts what did not fit (`library_merge_stats_t::*_skipped`).
25. **Preflight and directories (5.1):** `tui_preflight_run()` loads the library right after the binary check (skipped with an explicit endpoint) and before the Web API login and any Soloist start; `tui_preflight_release()` frees it; `main.c` moves it into `tui_app_env_t::library`. `spotic_run_tui()` requires a spotic directory even with `--addr/--port`. HTTP 404 on `TUI_WEB_PLAYLIST_ITEMS` is play-only exactly like 403 (`tui_dataset_t::play_only`).

26. **Editing the library (5.2) is a dialog, not a section:** `tui_app_t::modal` (`tui_modal_t`, one of NONE/ADD/DELETE) sits above the screen like the sync box. While it is open `tui_app_handle_key()` hands every key to `tui_app_modal_key()` right after the Ctrl+C/resize/sync checks and **before** the quit key and Help: in Add every printable key (Q, S, T, H, Y, X, D, A, P, C, R, F, /, Space) is text and F1 does nothing, in Delete only Y/Enter confirm and N/Esc cancel (Q too does nothing); only Ctrl+C quits. While the lookup is awaited only Esc (and Ctrl+C) act. The answer is matched to `tui_add_modal_t::inflight_id`; Esc, or an edit, drops it. A new global key must be checked against this rule and against the Help text.
27. **Every library write goes through a clone (5.2):** `tui_library_add()` and `tui_delete_confirm()` clone `app->library`, change the clone, `library_store_save()` it (when `spotic_dir` is set and something changed: an add of a listed id writes nothing), and only then swap it in and refresh the views; a failure leaves memory, screen and disk as they were and is shown inside the dialog (add) or as a toast (delete). Names typed by the user pass through `spotify_sanitize_copy()`. The URL is parsed (`spotic_parse_web_url()`: exact lower-case `https://open.spotify.com/`, no port or userinfo, optional `intl-<2..16>/`, type artist/playlist/show only, a Base62 id of 1..64, at most one trailing `/` then `?query` or `#fragment`, no spaces or control bytes, at most 1024 bytes) **before** any request, and only the id reaches `GET /v1/{artists|playlists|shows}/{id}` (`spotify_api_get_entity()` validates it again). Web URLs only: `spotify:` URIs and short links are refused with a message.
28. **One text-input helper (5.2):** `tui_text_edit()` (UTF-8 aware, byte limit, never splits a character) edits the search query (200 bytes), the URL (1024) and the name (255); `tui_text_field_draw()` draws `[ text ]` and scrolls so that the whole character under the cursor (two columns for a wide one) is visible. Do not write a second editor.

### Network Security and Input Validation

1. **Untrusted Input:** Treat all CLI arguments, environment variables, and incoming WebSocket/JSON messages as untrusted.
2. **Strict Spotify URI Validation:** Before building JSON payloads for Soloist, strictly validate track identifiers (e.g., allow only Base62 alphanumeric characters for the track ID in `spotify:track:<id>` or `https://open.spotify.com/track/<id>`) to prevent JSON injection. `spotic_uri_type()` is the single source of truth (`spotic_validate_uri()` only checks that it returns a type); the parser splits at the LAST colon so `station:artist` stays one type token and any extra colon is rejected. `spotify:station:*` is a playable URI but never a Web API entity: `spotic_extract_entity_id()` keeps refusing it.
3. **Socket Limits and Timeouts:** Always configure send and receive timeouts (`SO_RCVTIMEO`, `SO_SNDTIMEO`) and enforce a strict maximum frame size for incoming WebSocket payloads to prevent DoS or memory exhaustion.

## 7. Operational Workflow for AI Agents

1. **Permission Checks:** Always adhere to the command restrictions defined in `.pi/allowlist-gate.json` before executing system commands.
2. **Skill Usage:** Leverage the skills in `.agents/skills/` whenever applicable (`docs-mcp` for technical documentation lookup, `kroki-diagrams` for architectural diagrams, `memory-updater` for memory consistency).
3. **Updating `MEMORY.md`:** Whenever key architectural decisions are made, new modules are added to `src/`, or interfaces change, update `MEMORY.md` and run the consistency verification script provided by the `memory-updater` skill.
4. **Review checklist before declaring a change done (also run `bash scripts/check_posix.sh`: clang flags unused `static` functions that MSVC does not report):** consult `spotify_soloist` docs for any Soloist protocol assumption and `spotify_web-api` (including its February 2026 changelog: renamed/removed endpoints and fields) for any Web API one; look for unreachable/unused code and remove it; verify every untrusted input has a bound; re-read POSIX-only branches by hand when no POSIX toolchain is available (they are not compiled on Windows). Soloist state is asynchronous: the first `auth_state` after a start can be a transient `logged_in=false` (session restore), so never act on it without `soloist_wait_logged_in()`; when a live behaviour is reported, read the real `soloist.log` before forming a hypothesis.
5. **Agent tooling trap (durable):** in the `bash` tool backslashes in heredocs (also quoted ones, `<<'EOF'`) and inline Python are altered (`\n`, `\0`, `\\`). Write patch scripts and any code containing backslashes with the `write`/`edit` tools (helper `tmp/patchlib.py`), run them from bash, and check for NUL bytes afterwards. A patch that slips a literal newline or NUL into a C string literal only shows up as confusing compiler errors: grep for NUL bytes and build after every scripted patch. `release.py` (even with `--no-build`) appends an entry to `MEMORY.md`: never run it as a mere check.
6. **User preferences (durable):** reply in Italian and concisely; take technical documentation from the MCP server first and ask the user to index anything missing; never run git commands that change state (the user handles commits, staging, submodules); sanitizers are explicitly deferred; Soloist process management is in scope since Iteration 2 (never touch the user's real `~/.spotic` or a Soloist they are running: use isolated `--spotic-dir` / `SPOTIC_HOME` under `tmp/`); do not print or log `.env` values.
7. **Definition of Done (DoD):** A C code change is considered complete only when:
   * It compiles with zero warnings under the strict flags in Section 5 (MSVC: `/W4 /WX`, first-party targets only).
   * It passes all unit and simulated tests in `tests/` (`test_c_units` and `uv run pytest`).
   * When a GCC/Clang environment is available, it also passes with zero errors reported by AddressSanitizer / UndefinedBehaviorSanitizer (on Windows/MSVC-only hosts this check is deferred to CI or WSL and must be noted in `MEMORY.md`).
   * It leaves no temporary artifacts outside `tmp/`.
