# spotic

A lightweight, fast and portable Spotify client written in **pure C11**, designed to run without an
open desktop application or web browser.

`spotic` does not talk to the Spotify Web API itself: it drives a local
[Spotify Soloist](https://developer.spotify.com/documentation/soloist/tutorials/getting-started)
instance through its loopback WebSocket API. Credentials, pairing and audio playback stay inside
Soloist. Since Iteration 2 `spotic` also **provisions and manages Soloist for you**: it downloads
the official binary, stores the API key and starts, stops and supervises the daemon.

## Status

**Iteration 1 - playback CLI**

- `spotic play [URI]` plays a canonical Spotify URI, or resumes the current context.
- `spotic stop` pauses playback (the Soloist daemon keeps running).
- Endpoint discovery via CLI flags, environment variables, Soloist's `ws.addr` / `ws.port` files,
  or the default `127.0.0.1:9090`.
- Self-contained RFC 6455 WebSocket client with no TLS, OpenSSL, libcurl or libwebsockets dependency.
- Strict canonical-URI validation (Base62 only) before any network activity.

**Iteration 2 - Soloist lifecycle and provisioning**

- `soloist-download` installs the official build for your OS/architecture (via the system `curl`
  and `tar`, no shell involved) and detects the 90-day build expiry.
- `soloist-key` stores the Soloist API key through `soloist setup-api-key`, over stdin only.
- `soloist-start` / `soloist-stop` / `soloist-status` manage a background daemon.
- `run` runs Soloist in the foreground and **always** stops it when `spotic` ends.

Not yet implemented (roadmap): web URL parsing, TUI, Spotify Web API search, artist biography,
`next`/`prev`/`seek`/`volume`/`shuffle`/`repeat`.

## Quick start

```bash
spotic soloist-download         # one-time: fetch the official Soloist build
spotic soloist-key              # one-time: paste your key from https://developer.spotify.com/dashboard/soloist
spotic soloist-start            # background daemon; logs go to ~/.spotic/soloist.log
# First run only: open the Spotify app and select the "spotic" device to pair it.
spotic play spotify:track:4cOdK2wGLETKBW3PvgPWqT
spotic stop
spotic soloist-status
spotic soloist-stop
```

Or keep Soloist tied to a terminal: `spotic run` (Ctrl+C stops Soloist and `spotic`).

Soloist builds expire 90 days after they were built. When `spotic` reports an expired build
(exit code `4`), run `spotic soloist-download` again.

## Requirements

| Component | Requirement |
| :--- | :--- |
| C compiler | MSVC 2019+ (`/std:c11`), GCC 10+ or Clang 12+ |
| Build system | CMake >= 3.16 with the Ninja generator |
| Python (tests) | 3.11 - 3.12, managed with [uv](https://docs.astral.sh/uv/) |
| Runtime tools | `curl` and `tar` (only for `soloist-download`; built into Windows 10 1803+, `bsdtar` extracts the `.zip`) |
| Supported Soloist platforms | Linux x86_64 / AArch64 / ARM32, macOS Apple Silicon, Windows x86_64 |

`cJSON` is provided as a git submodule in `cJSON/` (MIT) and compiled as a dedicated CMake
target. Initialise it once after cloning:

```bash
git submodule update --init --recursive
```

### Windows toolchain notes

This workspace ships a standalone MSVC toolset configured through `.env` (`PATH`, `INCLUDE`, `LIB`,
`VCToolsVersion`, `SPOTIFY_KEY`). The `.env` values use POSIX-style paths, while `cl.exe` and
`link.exe` require native paths, so `scripts/build.sh` converts them with `cygpath` before invoking
CMake.

CMake and Ninja themselves are declared as project dependencies (the standalone MSVC toolset does not
ship them) and are installed by `uv` together with the Python tooling.

```bash
source py_env.sh activate          # loads .env and activates .venv
uv sync                            # installs ruff, pytest, cmake, ninja
git submodule update --init --recursive   # one-time, fetches cJSON
```

## Build

```bash
# Debug build (ASan/UBSan on GCC/Clang; plain /W4 /WX on MSVC)
bash scripts/build.sh debug        # -> tmp/build-debug/spotic.exe

# Optimized, hardened build
bash scripts/build.sh release      # -> tmp/build-release/spotic.exe
```

Equivalent manual invocation (Linux / macOS, or Windows with `INCLUDE`/`LIB` already native):

```bash
cmake -S . -B tmp/build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build tmp/build-debug
```

All build output lives under `tmp/`, which is git-ignored. First-party sources are compiled with
`-Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wformat=2 -Wformat-security
-Wnull-dereference -Wdouble-promotion -Wundef -Wstrict-prototypes -Wmissing-prototypes`
(`/W4 /WX /sdl /GS /guard:cf` on MSVC). The cJSON submodule is built as a separate target with
warnings disabled so third-party code can never mask or break the strict first-party build.

On MSVC the C runtime is linked **statically** (`MultiThreaded[Debug]`), so both
`tmp/build-debug/spotic.exe` and `tmp/build-release/spotic.exe` run from any shell without the
Visual Studio environment or the VC++ redistributable (`ucrtbased.dll` / `vcruntime140d.dll`).
Their only DLL imports are `WS2_32.dll`, `bcrypt.dll` and `KERNEL32.dll`. Use
`-DSPOTIC_STATIC_MSVC_RUNTIME=OFF` if a dynamically linked CRT is needed (e.g. MSVC ASan).

The code paths that Windows does not compile (POSIX processes, termios, procfs, macOS libproc) can be
checked from any host with `bash scripts/check_posix.sh`: it cross-compiles every source for Linux
(x86_64, AArch64, ARM32) and macOS (arm64, x86_64) with the strict flags using zig's clang
(`uvx`, compile only; running them still requires a real Linux/macOS machine).

## Usage

```text
Usage: spotic [OPTIONS] <COMMAND> [ARG]

Playback commands (need a running Soloist):
  play [URI]          Play a canonical Spotify URI (spotify:<type>:<id>),
                      or resume playback if no argument is provided.
  stop                Pause playback (the Soloist daemon keeps running).

Soloist provisioning and lifecycle commands:
  soloist-download    Download and install the official Soloist binary.
  soloist-key         Configure the Soloist API key (read without echo).
  soloist-start       Start Soloist as a background daemon.
  soloist-stop        Stop the background Soloist daemon.
  soloist-status      Show binary, daemon and session status.
  run                 Run Soloist in the foreground; it is stopped when spotic exits.

Command options:
  --force             (soloist-download) Re-download even if already installed.
  --stdin             (soloist-key) Read the key from stdin without a terminal prompt.

Global options:
  --spotic-dir <DIR>  Base directory for binary, data, cache and log
                      (default: $SPOTIC_HOME or ~/.spotic)
  --addr <IP>         (play, stop) Soloist WebSocket address (default: 127.0.0.1)
  --port <PORT>       (play, stop) Soloist WebSocket port (default: 9090)
  --data-dir <DIR>    Soloist data directory (default: <spotic-dir>/data)
  --timeout <MS>      Network/startup timeout in milliseconds
                      (default: 3000; 5000 for soloist-start and run)
  -h, --help          Show this help message and exit
  -v, --version       Show version information and exit
```

Options that make no sense for the chosen command are rejected (exit `1`) instead of being silently
ignored: `--force` only with `soloist-download`, `--stdin` only with `soloist-key`, `--addr` /
`--port` only with `play` and `stop`.

Only canonical URIs of type `track`, `album`, `playlist` or `episode` are accepted, with a Base62
identifier of 1 to 64 characters. Web links (`https://open.spotify.com/...`) are rejected.

### Directory layout

`<spotic-dir>` is `--spotic-dir`, else `$SPOTIC_HOME`, else `~/.spotic` (on Windows
`%USERPROFILE%\.spotic`, with `HOME` only as a fallback because MSYS/Git Bash exports it as a POSIX
path that native Win32 APIs cannot resolve).

```text
<spotic-dir>/              0700 on POSIX
  soloist[.exe]            installed Soloist build
  soloist.log              output of the last daemon / run (truncated at every start)
  data/                    Soloist state (-D): soloist.pid, ws.addr, ws.port, stored API key, session
  cache/                   Soloist cache (-C)
  tmp/                     download staging area, removed after every download
```

`--data-dir` / `SPOTIC_SOLOIST_DATA_DIR` move only the `data/` folder; every command, including
`soloist-key`, then uses it consistently. Because Soloist keeps the API key *inside its data
directory* (and demands the same `--data-dir` for `setup-api-key` and for the daemon), a key stored
for one data directory is not visible from another.

### `soloist-download`

Picks the official archive for the platform `spotic` was built for
(`soloist_release_<arch>.tar.gz`, or `soloist_release_windows_x86_64.zip`) from
`https://soloist-builds.spotifycdn.com/`, downloads it with `curl`, extracts it with `tar`, replaces
`<spotic-dir>/soloist[.exe]` atomically and verifies it by running `--version`.

- Already installed and valid: prints a notice and exits `0`; `--force` downloads anyway.
- Missing, expired or not runnable binaries are replaced.
- `SPOTIC_SOLOIST_DOWNLOAD_URL` overrides the URL (tests, mirrors). Accepted: `https://...`,
  `http://127.0.0.1:<port>/...`, `http://localhost:<port>/...`; anything else exits `1`.
- On Windows the daemon must be stopped first: a running executable cannot be replaced.
- Soloist's licence forbids redistributing the binary: `spotic` never ships it, it downloads it from
  Spotify on demand.

### `soloist-key`

Prints the dashboard link, reads the key **without echo** (or from a pipe with `--stdin`) and hands
it to `soloist setup-api-key --data-dir <data-dir>` through the child's stdin. Empty keys, keys with
whitespace or control characters and keys longer than 512 characters are rejected (exit `1`). The
key never appears in arguments, output or `soloist.log`, and the buffers are wiped after use.

```bash
echo "$MY_KEY" | spotic soloist-key --stdin
```

### `soloist-start`, `soloist-stop`, `soloist-status`

`soloist-start` launches `soloist -n spotic -D <data> -C <cache> -v -w 127.0.0.1:0 -i 100`
detached from the terminal (it keeps running after the shell closes), with stdout/stderr in
`<spotic-dir>/soloist.log`, then waits (default 5 s) until `ws.addr`/`ws.port` exist **and** a
WebSocket handshake plus `auth_state` succeed. Files left by a dead daemon are ignored and removed.
A daemon that is already running is reported (exit `0`). If Soloist exits during startup, the log is
referenced; a hung start is killed after the timeout.

`soloist-stop` reads `<data>/soloist.pid` and terminates that process only if it is alive **and its
executable name contains `soloist`** (so a recycled PID is never killed). It then also searches the
process list for *orphans* (for example when the PID file was lost) and stops every process that runs
exactly `<spotic-dir>/soloist[.exe]`; processes with the same name but another executable path are
never touched, only listed as "left untouched". Finally it removes `soloist.pid`, `ws.addr` and
`ws.port`. On POSIX it sends `SIGTERM` and escalates to `SIGKILL`
after 2 s; a detached Windows process has no console, so it is terminated directly.
Soloist runs a helper copy of itself (its crash handler): it is stopped together with the daemon
(Windows: child processes with the same image created after the daemon; POSIX: the daemon's process
group), so it never shows up as an orphan or as "left untouched".

`soloist-status` is read-only. It prints the binary (path, version, `OK`/`MISSING`/`EXPIRED`), the
daemon (`RUNNING (PID n)` / `STOPPED`), the WebSocket endpoint and, when reachable, `logged_in`,
`is_active`, `device_name` and the playback status. Exit `0` only when the binary is valid and the
daemon answers.

### `run`

Starts the same Soloist command line as a *supervised* child and prints the endpoint and
`logged_in` state. While it runs, other terminals can use `spotic play` / `spotic stop`. Soloist is
stopped on every exit path:

| Platform | Mechanism |
| :--- | :--- |
| Windows | Job Object with kill-on-close (even if `spotic.exe` is killed from Task Manager), console handler for Ctrl+C, Ctrl+Break, console close, logoff and shutdown |
| Linux | handlers for `SIGINT`, `SIGTERM`, `SIGHUP`, `SIGQUIT`, `prctl(PR_SET_PDEATHSIG, SIGKILL)` for a crash, `atexit` cleanup |
| macOS | signal handlers and `atexit` cleanup (no parent-death signal exists: a `kill -9` of `spotic` can leave Soloist running) |

`run` refuses to start while a background daemon holds `soloist.pid`. If Soloist dies on its own,
`run` reports it and exits `3` (`4` for an expired build).

### Endpoint discovery (play, stop)

For each of address and port, the first available source wins:

1. CLI flags `--addr` / `--port`.
2. Environment variables `SPOTIC_WS_ADDR` / `SPOTIC_WS_PORT`.
3. Soloist discovery files `<data-dir>/ws.addr` and `<data-dir>/ws.port`, where `<data-dir>` comes
   from `--data-dir`, `SPOTIC_SOLOIST_DATA_DIR`, or `<spotic-dir>/data`.
4. Built-in default `127.0.0.1:9090`.

On `play` and `stop` `spotic` ensures `<spotic-dir>/data` and `<spotic-dir>/cache` exist (owner-only
permissions on POSIX). Informational commands (`--help`, `--version`) and rejected commands create
nothing.

Addresses are restricted to `[A-Za-z0-9.:-]` and ports to `1..65535`; anything else (including an
explicitly empty `--addr ""`) exits with code 1 before a socket is opened. Discovery files may carry
surrounding whitespace/newlines. Since `ws.addr` holds Soloist's *bind* address, a wildcard
(`0.0.0.0` / `::`) is connected to as `127.0.0.1` / `::1`.

The timeout (`--timeout`) bounds connect, send and every receive; for a hostname that resolves to
several addresses it is one shared deadline. Name resolution itself is a blocking OS call outside
that bound (IP literals skip it).

### Protocol behaviour

- After the handshake `spotic` waits for `auth_state`; `logged_in: false` exits `3` without sending
  any command.
- While waiting for `command_result` of the command it sent, `spotic` skips asynchronous events
  (`playback_state`, `playback_changed`, `position_sync`, ...), acknowledgements of other commands
  and malformed frames, up to 64 frames; then it gives up with exit `3`.
- `soloist-status` asks for a playback snapshot with `get_state` and shows its `status`.
- `error` messages from Soloist are printed with control characters replaced by `?`.
- Strict RFC 6455 client: the handshake must return `101` with `Upgrade: websocket`, a
  `Connection` header containing `upgrade` and the exact `Sec-WebSocket-Accept`; masked server
  frames, RSV bits, binary frames and frames above 64 KiB fail the session (exit `2`). Pings are
  answered with a Pong and fragmented messages are reassembled.

### Exit codes

| Code | Meaning |
| :--- | :--- |
| `0` | Success (command acknowledged, binary installed, key stored, daemon started/stopped, `run` ended by the user) |
| `1` | Invalid arguments, unknown command, invalid URI, invalid API key / download URL, unsupported platform |
| `2` | Network failure (Soloist not running, handshake failure, timeout), Soloist binary missing, download or extraction failure |
| `3` | Soloist protocol/state error: not logged in, `error` event, failed or unfinished start, daemon stopped/unreachable (`soloist-status`), unusable binary |
| `4` | Soloist build expired (90-day limit): run `spotic soloist-download` |

Soloist opens its WebSocket before the stored session has finished restoring, so a "not logged in" answer is
re-checked (`get_auth_state`, every 200 ms) for up to 3 s before it is believed; a paired Soloist therefore
never asks for pairing again after a restart, and a really unpaired one answers 3 s later.

If Soloist is not logged in, `soloist-start`, `run`, `soloist-status` and `play`/`stop` print the pairing
steps: open the Spotify app (Premium, same network as the computer), play any song, tap the
"Connect to a device" icon and choose the `spotic` device. This is a one-time step: the login is
remembered in the data directory. Then retry.

## Testing

```bash
# C unit tests (no sockets or external programs): URI validation, JSON builders, event parsing,
# SHA-1/Base64 vectors, frame encoding, endpoint parsing, file/process helpers (the test binary
# re-runs itself as the child program)
./tmp/build-debug/test_c_units.exe          # Linux/macOS: ./tmp/build-debug/test_c_units
# or via CTest (scratch files go to the build tree); works with the minimum CMake 3.16
cmake --build tmp/build-debug --target test

# Python integration tests (mock WebSocket Soloist + mock `soloist` executable)
# -B keeps __pycache__ out of tests/ (caches belong under tmp/)
python -B -m pytest tests/ -v

# Lint and format (Python tooling only)
uv run ruff check tests/
uv run ruff format --check tests/
```

`SPOTIC_BIN=/path/to/spotic` overrides the binary under test (the mock launcher is taken from the
same directory); otherwise the first `tmp/build-*/spotic(.exe)` in alphabetical order is used.
The playback tests run with an isolated `HOME`/`USERPROFILE` (`tmp/test-home`), the lifecycle tests
with one directory per test under `tmp/lifecycle`: your real `~/.spotic` and any Soloist you run are
never touched.

`tests/mock_soloist.py` is a standard-library-only RFC 6455 server. Two knobs configure it:

- `--mode normal|unauthenticated|error`: which Soloist state is simulated.
- `--quirk <name>`: a wire-level misbehaviour used to stress the C client, e.g. `bad_accept`,
  `non_101`, `masked_server_frame`, `oversized_frame`, `limit_frame`, `fragmented`,
  `ping_before_result`, `split_writes`, `noise_events`, `event_flood`, `silent`, `no_result`,
  `close_after_handshake`. See the constants at the top of the file for the complete list.

With `MOCK_SOLOIST_EMULATE=1` the same script behaves like the `soloist` executable (`--version`,
`setup-api-key`, `-n -D -C -v -w -i`); `tests/mock_soloist_launcher.c` is the tiny native program
copied to `<spotic-dir>/soloist[.exe]` that starts it. Environment switches such as
`MOCK_SOLOIST_EXPIRED`, `MOCK_SOLOIST_EXPIRED_AT_START`, `MOCK_SOLOIST_EXIT_CODE`,
`MOCK_SOLOIST_HANG` and `MOCK_SOLOIST_START_DELAY_MS` simulate the failure modes (see
`emulate_soloist`).

It also fails the test run if the client ever sends an unmasked, fragmented or oversized frame, and
the WebSocket part can be run standalone:

```bash
python tests/mock_soloist.py --mode normal --quirk fragmented --data-dir tmp/mock-state
```

## Releases

Version and packaging are handled by the `release-packager` skill
(`.agents/skills/release-packager/scripts/release.py`). It bumps the version in `CMakeLists.txt`,
`src/main.c` and `pyproject.toml`, runs the whole test suite and writes
`tmp/dist/spotic-<version>-<windows|linux|macos>-<arch>.zip` plus a `.sha256`. Every package is built
on its own operating system (no cross-compilation); the ZIP contains the executable, `README.md`,
`LICENSE`, `CHANGELOG.md` and the cJSON license, never Soloist. The release notes go in
`CHANGELOG.md` (`## [x.y.z]`) before running the script.

```bash
python .agents/skills/release-packager/scripts/release.py 0.3.0 --dry-run      # preview
python .agents/skills/release-packager/scripts/release.py 0.3.0                # bump + tests + ZIP (dev machine)
python .agents/skills/release-packager/scripts/release.py 0.3.0 --package-only # Linux/macOS after pulling the bump
```

## Layout

```text
cJSON/                upstream cJSON git submodule (MIT), built as spotic_cjson
src/
  main.c              CLI parsing, directory/endpoint resolution, dispatch
  exit_codes.h        exit codes shared by all commands
  platform.h/.c       sockets, CSPRNG, clock, files/directories, path helpers
  platform_proc.c     child processes, terminal input, termination signals (POSIX/Win32)
  endpoint.h/.c       ws.addr / ws.port parsing and validation
  uri_parser.h/.c     canonical Spotify URI validation (Base62)
  ws_client.h/.c      RFC 6455 client: SHA-1, Base64, handshake, framing, masking
  soloist_proto.h/.c  Soloist JSON commands and event parsing
  soloist_install.h/.c  binary check, download/extract/install, API key setup
  soloist_proc.h/.c   daemon start/stop/status and supervised run
tests/
  test_c_units.c      dependency-free C unit tests
  mock_soloist.py     mock Soloist (WebSocket server and `soloist` executable emulation)
  mock_soloist_launcher.c  native stand-in for the soloist executable (tests only)
  spotic_harness.py   shared helpers for the integration tests
  test_cli_integration.py   playback commands and WebSocket robustness
  test_soloist_lifecycle.py download, key, daemon and run commands
CHANGELOG.md          release notes (one `## [x.y.z]` section per version)
scripts/
  build.sh            configure + build into tmp/build-{debug,release}
  check_posix.sh      compile-only check of the Linux/macOS code paths
```

## Security

- The API key is read without echo, sent to `soloist setup-api-key` over stdin only (never as `-k`),
  never printed or logged, and wiped from memory. `.env` is never read by `spotic`.
- No shell is ever used: `soloist`, `curl` and `tar` are started from explicit argument vectors; on
  Windows `curl`/`tar` come from `System32`, never from the current directory or `PATH`.
- Downloads are limited to `https://` (plus loopback `http://` for tests) and extracted only into
  `<spotic-dir>/tmp/extract`; only the hard-coded binary name is installed, looked up at the archive
  root or in any first-level folder, and it must be a regular file (a symlink is refused).
- `soloist-stop` verifies the process name before signalling the PID read from disk; the orphan
  sweep only kills processes whose executable path is exactly the managed binary.
- All CLI input, environment values, discovery files and inbound JSON are treated as untrusted.
- Outbound client frames are always masked with a fresh CSPRNG mask key; inbound frames are capped
  at 64 KiB and control frames are validated per RFC 6455.
- Socket connect/send/receive timeouts are mandatory and configurable via `--timeout`.
- No temporary files are created outside `tmp/` (the build and test output) or `<spotic-dir>/tmp`.
