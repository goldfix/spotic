# spotic

A lightweight, fast and portable Spotify client written in **pure C11**, designed to run without an
open desktop application or web browser.

`spotic` does not talk to the Spotify Web API itself: it drives a local
[Spotify Soloist](https://github.com/Spotify/soloist) instance through its loopback WebSocket API.
Credentials, pairing and audio playback stay inside Soloist; `spotic` only sends commands.

`spotic` does **not** start, stop or supervise Soloist: the daemon must already be running (ideally
with `-D ~/.spotic/data -C ~/.spotic/cache`) and paired. Process integration is planned for a
future iteration.

## Status — Iteration 1 (CLI prototype)

Implemented:

- `spotic play [URI]` — play a canonical Spotify URI, or resume the current context.
- `spotic stop` — pause playback.
- `spotic --help` / `spotic --version`.
- Endpoint discovery via CLI flags, environment variables, Soloist's `ws.addr` / `ws.port`
  files, or the default `127.0.0.1:9090`.
- Self-contained RFC 6455 WebSocket client (HTTP Upgrade handshake, SHA-1/Base64, masked frames,
  Ping/Pong, Close) with no TLS, OpenSSL, libcurl or libwebsockets dependency.
- Strict canonical-URI validation (Base62 only) before any network activity.
- C unit tests and a Python mock Soloist with end-to-end CLI tests.

Not in Iteration 1 (roadmap): web URL parsing, TUI, Spotify Web API search, artist biography,
`next`/`prev`/`seek`/`volume`/`shuffle`/`repeat`.

## Requirements

| Component | Requirement |
| :--- | :--- |
| C compiler | MSVC 2019+ (`/std:c11`), GCC 10+ or Clang 12+ |
| Build system | CMake >= 3.16 with the Ninja generator |
| Python (tests) | 3.11 - 3.12, managed with [uv](https://docs.astral.sh/uv/) |
| Runtime | A running, paired Spotify Soloist instance |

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

## Usage

```text
Usage: spotic [OPTIONS] <COMMAND> [ARG]

Commands:
  play [URI]        Start playing a canonical Spotify URI (spotify:<type>:<id>),
                    or resume playback if no argument is provided.
  stop              Pause/stop current playback.

Options:
  --addr <IP>       Soloist WebSocket bind address (default: 127.0.0.1)
  --port <PORT>     Soloist WebSocket port (default: 9090)
  --data-dir <DIR>  Soloist data directory for ws.addr / ws.port discovery
  --timeout <MS>    Socket I/O timeout in milliseconds (default: 3000)
  -h, --help        Show this help message and exit
  -v, --version     Show version information and exit
```

Examples:

```bash
spotic play spotify:track:4cOdK2wGLETKBW3PvgPWqT
spotic play spotify:album:4aawyAB9vmqN3uQ7FjRGTy
spotic play                      # resume current playback
spotic stop                      # pause playback
spotic play --data-dir ~/.spotic/data
```

Only canonical URIs of type `track`, `album`, `playlist` or `episode` are accepted, with a Base62
identifier of 1 to 64 characters. Web links (`https://open.spotify.com/...`) are rejected in
Iteration 1.

### Endpoint discovery

For each of address and port, the first available source wins:

1. CLI flags `--addr` / `--port`.
2. Environment variables `SPOTIC_WS_ADDR` / `SPOTIC_WS_PORT`.
3. Soloist discovery files `<data-dir>/ws.addr` and `<data-dir>/ws.port`, where `<data-dir>` comes
   from `--data-dir`, `SPOTIC_SOLOIST_DATA_DIR`, or the built-in default `~/.spotic/data`
   (`$HOME/.spotic/data`, or `%USERPROFILE%\.spotic\data` on Windows).
4. Built-in default `127.0.0.1:9090`.

On every real command `spotic` also ensures the Soloist working directories exist:
`~/.spotic/data` and `~/.spotic/cache` (created with owner-only permissions on POSIX). Start
Soloist against them so its discovery files land where `spotic` looks:

```bash
soloist -n "spotic device" -w 127.0.0.1:0 -D ~/.spotic/data -C ~/.spotic/cache
```

Informational commands (`--help`, `--version`) do not create directories.

Addresses are restricted to `[A-Za-z0-9.:-]` and ports to `1..65535`; anything else exits with
code 1 before a socket is opened.

### Exit codes

| Code | Meaning |
| :--- | :--- |
| `0` | Command acknowledged by Soloist (`command_result` received) |
| `1` | Invalid arguments, unknown command or invalid Spotify URI |
| `2` | Network failure: Soloist not running, connection refused, handshake failure or timeout |
| `3` | Soloist protocol/state error: `logged_in: false` or an `error` event |

If Soloist is not logged in, pair it with the Spotify app first (Soloist prints the device name and
waits for the login), then retry.

## Testing

```bash
# C unit tests: URI validation, JSON builders, SHA-1/Base64, frame/masking encoding
./tmp/build-debug/test_c_units.exe          # Linux/macOS: ./tmp/build-debug/test_c_units

# Python integration tests against the in-process mock Soloist
# -B keeps __pycache__ out of tests/ (caches belong under tmp/)
python -B -m pytest tests/ -v

# Lint and format (Python tooling only)
uv run ruff check tests/
uv run ruff format --check tests/
```

`SPOTIC_BIN=/path/to/spotic` overrides the binary under test; otherwise the newest
`tmp/build-*/spotic(.exe)` is used.

`tests/mock_soloist.py` is a standard-library-only RFC 6455 server with three modes (`normal`,
`unauthenticated`, `error`). It rejects unmasked client frames and can also be run standalone:

```bash
uv run python tests/mock_soloist.py --mode normal --data-dir tmp/mock-state
```

## Layout

```text
cJSON/               upstream cJSON git submodule (MIT), built as spotic_cjson
src/
  main.c             CLI parsing, endpoint discovery, exit codes, ~/.spotic provisioning
  platform.h/.c      POSIX/Winsock2 sockets, CSPRNG, monotonic clock, file reads, mkdir -p
  uri_parser.h/.c    canonical Spotify URI validation (Base62)
  ws_client.h/.c     RFC 6455 client: SHA-1, Base64, handshake, framing, masking
  soloist_proto.h/.c Soloist JSON commands, auth_state and command_result handling
tests/
  test_c_units.c     dependency-free C unit tests
  mock_soloist.py    mock WebSocket Soloist server (asyncio)
  test_cli_integration.py  end-to-end CLI tests
scripts/build.sh     configure + build into tmp/build-{debug,release}
```

## Security

- No secrets are read, stored or printed by `spotic`; `SPOTIFY_KEY` is only used by Soloist itself.
- All CLI input, environment values and inbound JSON are treated as untrusted.
- Outbound client frames are always masked with a fresh CSPRNG mask key; inbound frames are capped
  at 64 KiB (`SPOTIC_MAX_WS_FRAME_BYTES`) and control frames are validated per RFC 6455.
- Socket connect/send/receive timeouts are mandatory and configurable via `--timeout`.
- No temporary files are created outside `tmp/`.
