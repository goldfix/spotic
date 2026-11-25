# AGENTS.md — Development Guidelines for `spotic`

This document defines the architecture, coding standards, compiler flags, security rules, and operational workflow for all developers and AI agents working on the **spotic** repository.

## 1. Project Overview

**`spotic`** is a lightweight, fast, and portable Spotify client written in **pure C**, designed to run without an open desktop application or web browser.

### Development Phases

1. **Phase 1 — CLI Prototype (Completed for Iteration 1):** Minimal command-line executable supporting `play <canonical_uri>` (resume when no URI is given), `stop`, `--help` and `--version`, communicating locally with **Spotify Soloist** via its WebSocket API. Web links are intentionally rejected in this iteration.
2. **Phase 2 — Soloist Lifecycle & Provisioning (Completed for Iteration 2):** `spotic` downloads and installs the official Soloist binary (`soloist-download`), configures the API key through `soloist setup-api-key` over stdin (`soloist-key`), and manages the daemon (`soloist-start`, `soloist-stop`, `soloist-status`) or a supervised foreground session (`run`). The iteration specs are closed and no longer kept in `tmp/`: `MEMORY.md` and `README.md` record the implemented behaviour and its deviations.
3. **Phase 3 — Full TUI (Target):** Interactive terminal user interface featuring track search, play/pause, next/previous, track metadata (title, artist, duration, progress bar), short artist biography, shuffle, and repeat.

### Target Platforms

* **Desktop:** Windows, Linux, macOS.
* **Mobile (future, for TUI/Web API components):** Android via POSIX environment (Termux).

## 2. Architecture and Language Roles

The repository enforces a strict separation between the core application and supporting tooling:

* **Application Core (`src/`) — Pure C Only (C11 Standard):**
  * No C++ code or heavy external runtimes.
  * Dependencies kept to an absolute minimum: native OS sockets (POSIX / Winsock2) and single-file pure-C libraries (`cJSON`, tracked as a git submodule).
  * OS-specific differences must be completely isolated within a dedicated platform abstraction layer (`platform.h` / `platform.c`).
  * **Process boundary (Iteration 2):** `spotic` manages the *local lifecycle* of the official `soloist` binary only: provisioning (`soloist-download`, `soloist-key`), background daemon (`soloist-start`, `soloist-stop`, `soloist-status`) and supervised foreground run (`run`). It stays pure C11 with no external C libraries: child processes are created exclusively through `platform.c` (`CreateProcessA` / `fork`+`execvp`) with explicit `argv[]` arrays, **never** through a shell (`system`, `popen`, `/bin/sh -c`, `cmd.exe /c`). The external tools `curl` and `tar` are invoked the same way. Outside `platform.c` no module may spawn or signal processes.
* **Tooling, Testing, and Automation (`tests/`, helper scripts) — Python:**
  * Used as a *Swiss-army knife* for functional and integration tests, mock WebSocket/HTTP servers (to simulate Spotify Soloist and Spotify Web APIs offline), environment simulation, packaging scripts, and agent skills.
  * Environment managed exclusively via **`uv`** (`pyproject.toml`, `uv.lock`, `py_env.sh`) and linted/formatted with **`ruff`** (`ruff.toml`).

## 3. Repository Structure (Struttura)

```text
spotic/
├── .agents/
│   └── skills/
│       ├── docs-mcp/
│       ├── kroki-diagrams/
│       ├── memory-updater/
│       └── release-packager/
├── .pi/
│   └── allowlist-gate.json
├── cJSON/                  # upstream cJSON clone (git submodule, built as spotic_cjson)
├── scripts/
│   ├── build.sh            # configure + build into tmp/build-{debug,release}
│   └── check_posix.sh      # compile-only check of the Linux/macOS code paths (zig cc via uvx)
├── src/
│   ├── main.c              # CLI parsing, directory/endpoint resolution, dispatch
│   ├── exit_codes.h        # exit codes 0-4 shared by every command
│   ├── platform.h / platform.c   # sockets, CSPRNG, clock, files/directories, paths
│   ├── platform_proc.c     # child processes, TTY secret input, termination signals (the only place that spawns/signals processes)
│   ├── endpoint.h / endpoint.c   # ws.addr / ws.port parsing and validation
│   ├── soloist_install.h / soloist_install.c  # binary check, download, API key
│   ├── soloist_proc.h / soloist_proc.c        # daemon start/stop/status, supervised run
│   ├── uri_parser.h / uri_parser.c
│   ├── ws_client.h / ws_client.c
│   └── soloist_proto.h / soloist_proto.c
├── tests/
│   ├── test_c_units.c
│   ├── mock_soloist.py
│   ├── mock_soloist_launcher.c   # tiny native `soloist` stand-in that runs the Python mock
│   ├── spotic_harness.py   # shared helpers (binary lookup, run_spotic, process utilities)
│   ├── test_cli_integration.py   # playback commands and WebSocket robustness
│   └── test_soloist_lifecycle.py # download, key, daemon and run commands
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
* `cJSON` (MIT license) as a git submodule in `cJSON/`, compiled as a dedicated CMake target (`spotic_cjson`). Builds fail with a clear message when the submodule is not initialised.
* No TLS/OpenSSL/libcurl/libwebsockets: Soloist is reached over plaintext loopback only.

**Python tooling (`tests/`, helper scripts)** — declared in `pyproject.toml` and managed with `uv`:

* `python-dotenv` — loads local `.env` configuration for scripts/tests.
* `ruff` — linting and formatting (`ruff.toml`).
* `pytest` and `pytest-asyncio` — end-to-end CLI tests against the mock Soloist.
* `cmake` and `ninja` — project dependencies, used for the Windows/MSVC build because the standalone toolset does not ship them.

## 3.2 Skill Disponibili

| Skill | Quando usarla |
| :--- | :--- |
| **docs-mcp** | Documentazione aggiornata tramite il server MCP `docs-mcp-server`, sempre via `codemode`. Indicizzati e rilevanti qui: `spotify_soloist` (protocollo WebSocket, `soloist ctl`, directory dati/cache, scadenza build), `cjson`, `c-language`, `c-run-time-library-reference` (CRT MSVC), `c-cpp-building-reference` (opzioni `cl`/`link`), `spotify_web-api`. `cmake` (comandi, proprietà, policy: verificare qui le scelte di `CMakeLists.txt`). **Non indicizzati:** uv, pytest, ruff. Prima di toccare il protocollo Soloist consultare `spotify_soloist`: una specifica di iterazione (quando presente in `tmp/`) non lo sostituisce. |
| **kroki-diagrams** | Diagrammi e mappe per la documentazione (C4-PlantUML, Mermaid, PlantUML, ecc.) tramite Kroki. Non usarla nel codice dell'applicazione. |
| **memory-updater** | Dopo modifiche rilevanti ad architettura, moduli o comandi, e obbligatoriamente prima di comprimere la sessione, per allineare `AGENTS.md`, `MEMORY.md` e `README.md`. |
| **release-packager** | Release e versioning: bump di `CMakeLists.txt`/`src/main.c`/`pyproject.toml`, test completi e ZIP `tmp/dist/spotic-<ver>-<windows\|linux\|macos>-<arch>.zip`, uno per piattaforma e costruito sulla propria macchina (nessuna cross-compilazione). Richiede la sezione `## [x.y.z]` in `CHANGELOG.md`, scritta a mano. Mai il binario di Soloist nel pacchetto. |

## 3.3 Comandi di Build e Test

```bash
source py_env.sh activate            # carica .env e attiva .venv
uv sync                              # ruff, pytest, cmake, ninja
git submodule update --init --recursive   # una tantum: cJSON
bash scripts/build.sh debug          # -> tmp/build-debug/spotic.exe
bash scripts/build.sh release        # -> tmp/build-release/spotic.exe
./tmp/build-debug/test_c_units.exe   # unit test C
bash scripts/check_posix.sh          # compila i rami POSIX (Linux/macOS) con zig cc, senza eseguirli
python -B -m pytest tests/ -v         # end-to-end; -B evita __pycache__ fuori da tmp/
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

* **Unit (`tests/test_c_units.c`):** socket-free and dependency-free (`CHECK()` macro). Parsing must stay separable from I/O so it can be tested here (e.g. `soloist_parse_event()`). Filesystem scratch data goes under `tmp/` (or `$SPOTIC_TEST_TMPDIR`, set by CTest) and is removed afterwards.
* **Integration (`tests/test_cli_integration.py`, `tests/test_soloist_lifecycle.py`):** the real binary against `tests/mock_soloist.py`, with an isolated `HOME`/`USERPROFILE` (`tmp/test-home`) or a per-test `--spotic-dir` under `tmp/lifecycle`. Every spec item of an iteration spec must map to at least one test (Iterations 1 and 2 are covered; the coverage maps sit in the docstrings of the test modules). Lifecycle tests run a mock `soloist` executable (`tests/mock_soloist_launcher.c` + `MOCK_SOLOIST_EMULATE=1`); never test against the user's real `~/.spotic` or a Soloist they are running.
* **Wire-level behaviour is tested with mock "quirks"** (`--quirk`/`quirk=`): any new protocol rule in `ws_client.c` or `soloist_proto.c` (strictness, tolerance, limits) needs a matching quirk plus a test for the accepted *and* the rejected side.
* Process-handling code (`platform_proc.c`) is tested through the unit binary re-running itself as the child program (`--child-*` modes), so no shell or external tool is needed.
* Check a new test can fail: temporarily break the code under test and confirm the suite goes red (mutation spot-check).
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

### Network Security and Input Validation

1. **Untrusted Input:** Treat all CLI arguments, environment variables, and incoming WebSocket/JSON messages as untrusted.
2. **Strict Spotify URI Validation:** Before building JSON payloads for Soloist, strictly validate track identifiers (e.g., allow only Base62 alphanumeric characters for the track ID in `spotify:track:<id>` or `https://open.spotify.com/track/<id>`) to prevent JSON injection.
3. **Socket Limits and Timeouts:** Always configure send and receive timeouts (`SO_RCVTIMEO`, `SO_SNDTIMEO`) and enforce a strict maximum frame size for incoming WebSocket payloads to prevent DoS or memory exhaustion.

## 7. Operational Workflow for AI Agents

1. **Permission Checks:** Always adhere to the command restrictions defined in `.pi/allowlist-gate.json` before executing system commands.
2. **Skill Usage:** Leverage the skills in `.agents/skills/` whenever applicable (`docs-mcp` for technical documentation lookup, `kroki-diagrams` for architectural diagrams, `memory-updater` for memory consistency).
3. **Updating `MEMORY.md`:** Whenever key architectural decisions are made, new modules are added to `src/`, or interfaces change, update `MEMORY.md` and run the consistency verification script provided by the `memory-updater` skill.
4. **Review checklist before declaring a change done:** consult `spotify_soloist` docs for any protocol assumption; look for unreachable/unused code and remove it; verify every untrusted input has a bound; re-read POSIX-only branches by hand when no POSIX toolchain is available (they are not compiled on Windows). Soloist state is asynchronous: the first `auth_state` after a start can be a transient `logged_in=false` (session restore), so never act on it without `soloist_wait_logged_in()`; when a live behaviour is reported, read the real `soloist.log` before forming a hypothesis.
5. **User preferences (durable):** reply in Italian and concisely; take technical documentation from the MCP server first and ask the user to index anything missing; never run git commands that change state (the user handles commits, staging, submodules); sanitizers are explicitly deferred; Soloist process management is in scope since Iteration 2 (never touch the user's real `~/.spotic` or a Soloist they are running: use isolated `--spotic-dir` / `SPOTIC_HOME` under `tmp/`); do not print or log `.env` values.
6. **Definition of Done (DoD):** A C code change is considered complete only when:
   * It compiles with zero warnings under the strict flags in Section 5 (MSVC: `/W4 /WX`, first-party targets only).
   * It passes all unit and simulated tests in `tests/` (`test_c_units` and `uv run pytest`).
   * When a GCC/Clang environment is available, it also passes with zero errors reported by AddressSanitizer / UndefinedBehaviorSanitizer (on Windows/MSVC-only hosts this check is deferred to CI or WSL and must be noted in `MEMORY.md`).
   * It leaves no temporary artifacts outside `tmp/`.
