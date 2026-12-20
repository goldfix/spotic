# spotic

A lightweight, fast and portable Spotify client written in **pure C11**, designed to run without an
open desktop application or web browser.

`spotic` plays through a local
[Spotify Soloist](https://developer.spotify.com/documentation/soloist/tutorials/getting-started)
instance, driven over its loopback WebSocket API. Credentials, pairing and audio playback stay inside
Soloist. Since Iteration 2 `spotic` also **provisions and manages Soloist for you**: it downloads
the official binary, stores the API key and starts, stops and supervises the daemon. Since
Iteration 3 it also browses your library (albums, playlists, followed artists, podcasts and their
contents) through the Spotify Web API, an independent plane that meets playback only at the canonical
Spotify URI.

## Status

**Iteration 1 - playback CLI**

- `spotic play [URI]` plays a canonical Spotify URI, or resumes the current context.
- `spotic stop` pauses playback (the Soloist daemon keeps running).
- Endpoint discovery via CLI flags, environment variables, Soloist's `ws.addr` / `ws.port` files,
  or the default `127.0.0.1:9090`.
- Self-contained RFC 6455 WebSocket client (plaintext loopback: no TLS involved).
- Strict canonical-URI validation (Base62 only) before any network activity.

**Iteration 2 - Soloist lifecycle and provisioning**

- `soloist-download` installs the official build for your OS/architecture (via the system `curl`
  and `tar`, no shell involved) and detects the 90-day build expiry.
- `soloist-key` stores the Soloist API key through `soloist setup-api-key`, over stdin only.
- `soloist-start` / `soloist-stop` / `soloist-status` manage a background daemon.
- `run` runs Soloist in the foreground and **always** stops it when `spotic` ends.

**Iteration 3 - Spotify Web API and library navigation**

- `auth-login` / `auth-status` / `auth-logout`: OAuth 2.0 PKCE with your own client id and a
  loopback callback; tokens are stored in `<data-dir>/web_auth.json` and refreshed transparently.
- `albums`, `playlists`, `artists`, `shows` and the drill-downs `album-tracks`, `playlist-items`,
  `artist-albums`, `show-episodes`, as text tables or `--json`, with client-driven pagination.
- HTTPS through [libcurl](https://curl.se/libcurl/) (the only new dependency), with an origin
  allow-list, no redirects and bounded responses.

**Iteration 3.1 - playback controls and search**

- `next`, `prev`, `shuffle on|off` and `repeat off|context|track` drive Soloist's transport controls.
- `search "<query>"` searches tracks, albums, artists, playlists, shows and episodes through the Web
  API, as text sections or `--json`, with the URI of every hit ready for `spotic play`.

**Iteration 3.2 - artist and radio URIs**

- `spotic play` also accepts `spotify:artist:<id>` and the radio forms `spotify:station:artist:<id>` and
  `spotify:station:track:<id>` (tried against a real Soloist). The Web API no longer offers recommendations
  or related artists, so these URIs are the way to start a radio from the CLI.
- `spotic_build_station_uri()` (`uri_parser.h`) derives a station URI from an artist or track id, ready
  for a future TUI or command; there is no `radio` command yet.

**Iteration 4.1 - TUI foundations** (no user-visible change): live Soloist events merged into a playback
state, a thread and terminal layer, a cell renderer. See [Layout](#layout).

**Iteration 4.2 - the TUI shell**

- `spotic` without a command opens a full-screen terminal UI wired to Soloist in real time: now playing
  line (title and artist, elapsed and total time, play/pause icon, shuffle and repeat), play/pause, previous/next
  track, shuffle and repeat, a scrollable Help popup, resize handling. See [Terminal UI](#terminal-ui).
- Checks before the screen opens (binary, Web API login, Soloist, pairing) report on stderr with the usual
  exit codes; a Soloist that `spotic` starts for the UI is stopped when it ends.

**Iteration 4.3 - the library inside the TUI**

- The panels show your library, fetched from the Web API without ever blocking the UI: followed artists (and their
  albums and tracks), playlists, podcasts (and their episodes) and a Radio list. `Enter` opens the next level or plays,
  `Esc` goes back; every list loads more pages as you scroll, and what was already loaded is kept (in memory and on
  disk, see [Saved lists](#saved-lists-and-e)) so coming back is instant. See [Terminal UI](#terminal-ui).
- `spotic` keeps one Web API thread: slow answers never freeze the screen or the playback keys, an HTTP 429 shows its
  `Retry-After` (also in hours and minutes when it is long) and blocks **every** request to Spotify until it has
  passed, however many hours that is, answering locally with the time left; quitting does not wait for a request in flight. To stay
  well below Spotify's rate limit it also waits at least 10 s between two requests (pages of a long list, a sync,
  anything), which is why an artist with many albums fills in slowly, one page of 10 albums every 10 s (`Loading albums... N`, and
  `Loading appearances... N` while the albums the artist only appears on are fetched after its own). The grey loading line
  stays on the last row of the panel, so it is always visible. While the albums of one artist are still downloading,
  opening another artist that has to be fetched from Spotify is refused with a notice that names the artist in progress:
  wait until its albums are whole, then open it (a copy already on this computer waits too).

**Iteration 4.4 - search inside the TUI (closes Iteration 4)**

- `F` or `/` opens a `Search:` box on top of whatever section is open. Enter sends the query (tracks, artists, albums,
  playlists, podcasts and episodes, five of each) and lists the results grouped by type; `[ Load more results ]` asks
  for the next page. `Enter` on a result opens it in its place of the library (a track or an album: its album under
  its artist; an artist: its albums; a playlist; a podcast; an episode: its podcast, with the cursor on the episode),
  and a second `Enter` plays it. See [Terminal UI](#terminal-ui).
- The UI is now complete: the rest of the keys, the Help popup, messages that disappear with the next key press, and a
  clean exit were checked together (Iteration 4 is closed).

**Iteration 5.1 - your own local library and a manual sync (`Y`)**

- The Artists, Playlists, Podcasts and Radio lists no longer come from Spotify when the UI opens: they are read from
  `<spotic-dir>/library.json`, a plain JSON file you own, so the UI starts at once and nothing depends on the account
  you happen to be logged in with. An empty library shows `No items in local library. Press Y to sync from Spotify.`
- `Y` copies your followed artists, playlists and saved podcasts from Spotify into that file behind a "Syncing
  Library" box. It is additive: what is already in the file is never deleted, entries that match are refreshed and
  new ones are appended. Nothing is written unless every page arrived, and the previous file is kept as
  `library.json.bak`. See [Terminal UI](#terminal-ui).
- A playlist whose items Spotify refuses to list (HTTP 403, or 404 for the playlists Spotify makes) is handled as
  play-only: the notice shows and `Play all` still plays it.

**Iteration 5.2 - editing the local library (`D`, `X`)**

- `D` adds an artist, a playlist or a podcast to the section you are in: paste a Spotify web link
  (`https://open.spotify.com/...`, with or without `intl-xx/` and the `?si=` part) and leave the name empty to get it from
  Spotify, or type a name to save it at once. Playlists Spotify hides (Discover Weekly, Daily Mix...) answer 403/404: the
  dialog then asks you for a name and saves the playlist as play-only, which `Play all` plays all the same.
- With search results on screen `D` saves the selected artist, playlist or podcast to the library without leaving them.
- `X` removes the entry under the cursor after a Yes/No question. Spotify itself is never changed.
- Both write `library.json` and keep the previous file as `library.json.bak`. An `id` already in the library is not
  added again (a message tells so).

Not yet implemented (roadmap): renaming an entry, artist biography, `seek`/`volume`, queue handling and library changes on
Spotify (save, follow).

## Quick start

```bash
spotic soloist-download         # one-time: fetch the official Soloist build
spotic soloist-key              # one-time: paste your key from https://developer.spotify.com/dashboard/soloist
spotic soloist-start            # background daemon; logs go to ~/.spotic/soloist.log
# First run only: open the Spotify app and select the "spotic" device to pair it.
spotic play spotify:track:4cOdK2wGLETKBW3PvgPWqT
spotic play spotify:station:artist:4tZwfgrHOc3mvqYlEYSvVi   # radio based on an artist
spotic stop
spotic soloist-status
spotic soloist-stop
```

Or keep Soloist tied to a terminal: `spotic run` (Ctrl+C stops Soloist and `spotic`).

Or open the interactive UI: `spotic` (needs `auth-login` once; it starts and stops Soloist by itself). Inside it,
`F` searches the catalog and `H` lists every key.

Browse your library and play what you find (needs your own Spotify application, see
[Spotify Web API commands](#spotify-web-api-commands-auth--and-library-browsing)):

```bash
spotic auth-login --client-id <your client id>   # one-time: approve spotic in the browser
spotic albums --limit 5
spotic album-tracks spotify:album:4m2880jivSbbyEGAKfITCa
spotic play spotify:track:0dEIca2nhcxDUV8C5QkPYb
spotic search "daft punk" --type track,album --limit 3
```

Control playback (needs the daemon, not the Web API login):

```bash
spotic next
spotic prev
spotic shuffle on
spotic repeat context      # off | context | track
```

Soloist builds expire 90 days after they were built. When `spotic` reports an expired build
(exit code `4`), run `spotic soloist-download` again.

## Requirements

| Component | Requirement |
| :--- | :--- |
| C compiler | MSVC 2019+ (`/std:c11`), GCC 10+ or Clang 12+ |
| Build system | CMake >= 3.16 with the Ninja generator |
| Python (tests) | 3.11 - 3.12, managed with [uv](https://docs.astral.sh/uv/) |
| Runtime tools | `curl` and `tar` (only for `soloist-download`; built into Windows 10 1803+, `bsdtar` extracts the `.zip`) |
| HTTPS (Web API) | libcurl: built from the `source_app/curl/` submodule on Windows (static, Schannel, no DLL); on Linux/macOS the system libcurl (`libcurl4-openssl-dev` / `libcurl-devel`; macOS ships it) |
| Supported Soloist platforms | Linux x86_64 / AArch64 / ARM32, macOS Apple Silicon, Windows x86_64 |

`cJSON` and `curl` are git submodules (`source_app/cJSON/`, MIT; `source_app/curl/`, the curl license) compiled as dedicated
CMake targets. Initialise them once after cloning:

```bash
git submodule update --init --recursive
```

Windows always builds `source_app/curl/` (a minimal static libcurl: HTTP(S) only, Windows' own TLS stack, no zlib,
no extra DLL; it needs CMake >= 3.18, which `uv sync` provides in `.venv`). Linux/macOS use the system
libcurl by default; `-DSPOTIC_USE_SYSTEM_CURL=OFF` builds the submodule there too (then OpenSSL is
needed). The `source_app/curl/` sources are never patched: every setting is one of curl's documented CMake options.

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
git submodule update --init --recursive   # one-time, fetches cJSON and curl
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
(`/W4 /WX /sdl /GS /guard:cf` on MSVC). The cJSON and curl submodules are built as separate targets
with their own warning settings, so third-party code can never mask or break the strict first-party build.

On MSVC the C runtime is linked **statically** (`MultiThreaded[Debug]`), so both
`tmp/build-debug/spotic.exe` and `tmp/build-release/spotic.exe` run from any shell without the
Visual Studio environment or the VC++ redistributable (`ucrtbased.dll` / `vcruntime140d.dll`).
Their only DLL imports are Windows system libraries (`WS2_32`, `bcrypt`, `CRYPT32`, `Secur32`,
`IPHLPAPI`, `KERNEL32`): libcurl is linked statically. Use
`-DSPOTIC_STATIC_MSVC_RUNTIME=OFF` if a dynamically linked CRT is needed (e.g. MSVC ASan).

The code paths that Windows does not compile (POSIX processes, termios, procfs, macOS libproc) can be
checked from any host with `bash scripts/check_posix.sh`: it cross-compiles every source for Linux
(x86_64, AArch64, ARM32) and macOS (arm64, x86_64) with the strict flags using zig's clang and the
headers of the `source_app/curl/` submodule (`uvx`, compile only; running them still requires a real Linux/macOS
machine).

## Usage

```text
Usage: spotic [OPTIONS] [COMMAND] [ARG]

Without a command spotic opens the interactive terminal UI. It needs a terminal, the Soloist
binary, a Web API login (auth-login) and a paired Soloist; it starts Soloist itself when no
daemon is running and stops it on exit. Press H inside for the keys, Q to quit. Only the
global options --spotic-dir, --data-dir, --timeout, --addr and --port apply to it.

Playback commands (need a running Soloist):
  play [URI]          Play a canonical Spotify URI (spotify:<type>:<id>),
                      or resume playback if no argument is provided.
  stop                Pause playback (the Soloist daemon keeps running).
  next                Skip to the next track.
  prev                Skip to the previous track (or restart the current one).
  shuffle <on|off>    Turn shuffle on or off (also true/false/1/0).
  repeat <off|context|track>
                      Set the repeat mode (context = album/playlist/artist).

Soloist provisioning and lifecycle commands:
  soloist-download    Download and install the official Soloist binary.
  soloist-key         Configure the Soloist API key (read without echo).
  soloist-start       Start Soloist as a background daemon.
  soloist-stop        Stop the background Soloist daemon.
  soloist-status      Show binary, daemon and session status.
  run                 Run Soloist in the foreground; it is stopped when spotic exits.

Spotify Web API commands (no Soloist needed; they list what `play` can play):
  auth-login          Log in to the Web API (OAuth 2.0 PKCE, needs your own client id).
  auth-status         Show the stored Web API login (no network access).
  auth-logout         Delete the stored Web API login.
  albums              Saved albums.
  playlists           Your playlists.
  artists             Followed artists.
  shows               Saved podcast shows.
  album-tracks <ID|URI>     Tracks of an album.
  playlist-items <ID|URI>   Items of a playlist you own or collaborate on.
  artist-albums <ID|URI>    Releases of an artist.
  show-episodes <ID|URI>    Episodes of a podcast show.
  search "<QUERY>"  Search the catalog: tracks, albums, artists, playlists, shows, episodes.

Command options:
  --force             (soloist-download) Re-download even if already installed.
  --stdin             (soloist-key, auth-login) Read the key / client id from stdin.
  --client-id <ID>    (auth-login) Spotify app client id (or $SPOTIC_CLIENT_ID).
  --redirect-port <P> (auth-login) Loopback callback port, 1024-65535
                      (default: 8888, or $SPOTIC_OAUTH_PORT)
  --limit <N>         (Web API lists) Page size, 1-50 (artist-albums, search: 1-10;
                      default 20; artist-albums 10; search 5 per type)
  --offset <N>        (Web API lists except artists) First item, 0-1000000 (search: 0-1000)
  --after <ID>        (artists) Cursor printed by the previous page
  --type <LIST>       (search) Comma-separated types to search: track,album,artist,
                      playlist,show,episode (default: all six)
  --json              (Web API lists, search, auth-status) Machine-readable output

Global options:
  --spotic-dir <DIR>  Base directory for binary, data, cache and log
                      (default: $SPOTIC_HOME or ~/.spotic)
  --addr <IP>         (play, stop, next, prev, shuffle, repeat, TUI) Soloist WebSocket address
                      (default: 127.0.0.1)
  --port <PORT>       (play, stop, next, prev, shuffle, repeat, TUI) Soloist WebSocket port
                      (default: 9090)
  --data-dir <DIR>    Soloist data directory (default: <spotic-dir>/data)
  --timeout <MS>      Network/startup timeout in milliseconds (default: 3000;
                      5000 for soloist-start and run; 10000 for Web API requests;
                      120000 for the auth-login callback wait)
  -h, --help          Show this help message and exit
  -v, --version       Show version information and exit

Exit codes: 0 ok, 1 usage, 2 network/provisioning, 3 protocol/state, 4 Soloist build expired.
```

Options that make no sense for the chosen command are rejected (exit `1`) instead of being silently
ignored: `--force` only with `soloist-download`, `--stdin` only with `soloist-key` and `auth-login`,
`--addr` / `--port` only with the Soloist playback commands (`play`, `stop`, `next`, `prev`, `shuffle`,
`repeat`) and the TUI, `--client-id` / `--redirect-port` only with `auth-login`, `--limit` / `--offset` / `--after` /
`--json` only with the Web API lists and `search` (`--offset` not with `artists`, `--after` only with
`artists`, `--json` also with `auth-status`), `--type` only with `search`.

Only canonical URIs are accepted by `play`, with a Base62 identifier of 1 to 64 characters: `track`,
`album`, `playlist`, `episode` and `artist` (`spotify:<type>:<id>`), plus the radio forms
`spotify:station:artist:<id>` and `spotify:station:track:<id>`. `show` URIs, any other station seed
(`station:album`, `station:playlist`, ...) and web links (`https://open.spotify.com/...`) are rejected.
The playing line names the type, for example `playing spotify:station:artist:<id> (station:artist)`.
Station URIs are not Web API entities: `artist-albums` and the other drill-downs still refuse them.

### Playback controls (`next`, `prev`, `shuffle`, `repeat`)

Soloist exposes the transport controls, so they are plain commands (they need a running, paired
Soloist and accept `--addr` / `--port` like `play` and `stop`):

| Command | Sends | Output |
| :--- | :--- | :--- |
| `spotic next` | `skip_next` | `skipped to the next track` |
| `spotic prev` | `skip_prev` (Soloist may restart the current track instead: it is Spotify's usual "previous" behaviour) | `skipped to the previous track` |
| `spotic shuffle on\|off` | `set_shuffle` with a JSON boolean (`true`/`false`/`1`/`0` also work) | `shuffle on` / `shuffle off` |
| `spotic repeat off\|context\|track` | the two repeat commands, see below | `repeat <mode>` |

Soloist keeps two independent repeat flags, so `repeat` sends both, always turning the one that is
being switched *off* first (the two are never enabled together): `off` = `set_repeat_track false`,
then `set_repeat_context false`; `context` = track `false`, then context `true`; `track` = context
`false`, then track `true`. `context` repeats the current album, playlist or artist. If a step fails
the rest is not sent and the command exits `3` with Soloist's message.

`shuffle` and `repeat` need their value (a missing or unknown one exits `1` before any connection,
there is no toggle) and they do not read the current state. The current values are
`options.shuffle` / `options.repeat` of Soloist's `playback_state`.

### Spotify Web API commands (`auth-*` and library browsing)

Soloist plays but cannot browse. Since Iteration 3 `spotic` also reads your library through the
**Spotify Web API**, so every item it lists can be played with `spotic play <uri>` (or drilled into
with the next command). The Web API plane is independent from Soloist: no daemon is needed, nothing is
sent to Soloist, and `play`/`stop` never call the Web API.

**Login (`auth-login`, OAuth 2.0 Authorization Code with PKCE).** You bring your own application:

1. Create an app at <https://developer.spotify.com/dashboard> and add this exact **Redirect URI**
   in its settings: `http://127.0.0.1:8888/callback` (Spotify rejects `localhost`; use another
   port with `--redirect-port` or `SPOTIC_OAUTH_PORT`, and register that one instead).
2. In *User Management* of a Development Mode app, add your Spotify account.
3. Run `spotic auth-login`. The client id comes from `--client-id`, else `$SPOTIC_CLIENT_ID`, else
   it is asked on the terminal (`--stdin` reads it from stdin without a prompt). It is not a secret.
4. `spotic` listens on `127.0.0.1` only, prints the authorization URL (it never starts a browser),
   waits for the redirect (120 s, `--timeout` changes it), checks the `state`, exchanges the code with
   the PKCE verifier and stores the session in `<data-dir>/web_auth.json` (atomic write, mode `0600`
   on POSIX). Tokens are refreshed automatically: before a request when they are about to expire, and
   once after an unexpected `401`.

`auth-status` shows the stored login without any network access (`--json` available; the client id is
shortened and tokens are never shown). `auth-logout` deletes only `web_auth.json`; Soloist's own
credentials in `<data-dir>/credentials/` are never touched.

**Browsing.** `albums`, `playlists`, `artists` and `shows` list your library; `album-tracks`,
`playlist-items`, `artist-albums` and `show-episodes` take an id or a `spotify:<type>:<id>` URI.
Every row shows its canonical URI:

```text
$ spotic albums --limit 2
1. Random Access Memories — Daft Punk (2013, 13 tracks)  spotify:album:4m2880jivSbbyEGAKfITCa
2. Discovery — Daft Punk (2001, 14 tracks)               spotify:album:2noRn2Aes5aoNVsU6iWThc
Showing 1-2 of 48 (next: --offset 2)

$ spotic album-tracks spotify:album:4m2880jivSbbyEGAKfITCa --limit 1
1. Give Life Back to Music — Daft Punk [04:35]  spotify:track:0dEIca2nhcxDUV8C5QkPYb
Showing 1-1 of 13 (next: --offset 1)

$ spotic play spotify:track:0dEIca2nhcxDUV8C5QkPYb
```

- `--limit` is 1-50 (default 20); `artist-albums` accepts 1-10 (default 10), Spotify's 2026 limit
  (and `search` too, see below).
  `--offset` is 0-1000000. `artists` is cursor-paginated: use the id printed as `next: --after <id>`
  (`--offset` is rejected there). Out-of-range values exit `1` before any request.
- Paging is always built by `spotic` from the endpoint, `limit` and `offset`/`after`; the `next` URLs
  returned by Spotify are never requested (one of them points to a removed endpoint, and following
  server-supplied URLs could send your token elsewhere).
- Text output replaces control characters of every Spotify-supplied string with `?`, so a hostile
  title cannot inject terminal escape sequences. Durations are `MM:SS` (`H:MM:SS` from one hour).
- `--json` prints one compact document built from `spotic`'s own structures, never Spotify's raw body:
  `{"kind":"albums","pagination":{...},"items":[...]}`. `pagination` has `mode` (`offset` or
  `cursor`), `limit`, `count`, `total`, `has_next` and `next_offset` (offset mode, with `offset`) or
  `next_after` (cursor mode); the next position is `null` on the last page. Errors go to stderr only.
- Empty lists print a single friendly line (`No saved albums found.`) and exit `0`.
- In Development Mode Spotify lists the items of playlists you **own or collaborate on** only. Other
  playlists are marked `[restricted: items not listable]` in `playlists`, and `playlist-items` on them
  answers HTTP 403: `spotic` explains it and suggests `spotic play spotify:playlist:<id>`, which still
  works. `playlist-items` uses the 2026 endpoint `GET /v1/playlists/{id}/items` (`items[].item`) and
  lists podcast episodes too; a `null` entry (removed or unavailable content) is skipped, a local file
  is listed without a URI.
- HTTP 429 is reported with its `Retry-After` (`spotic` never sleeps for it); redirects are never
  followed; every other 4xx exits `3`, 5xx and transport failures exit `2`.

**Search.** `spotic search "<query>"` searches the catalog (`GET /v1/search`) and prints one section
per type: tracks, albums, artists, playlists, shows and episodes, each row ending with the canonical URI:

```text
$ spotic search "daft punk" --type track,artist --limit 2
Tracks
1. One More Time — Daft Punk (Discovery) [05:20]  spotify:track:0DiWol3AO6WpXZgp0goxAV
2. Get Lucky — Daft Punk, Pharrell Williams (Random Access Memories) [06:09]  spotify:track:2Foc5Q5nqNiosCNqttzHof

Artists
1. Daft Punk [electro, french house]  spotify:artist:4tZwfgrHOc3mvqYlEYSvVi
2. Thomas Bangalter  spotify:artist:1eVVSuHqUPV9ItLjJdJTBs

Next page: --offset 2

$ spotic play spotify:track:0DiWol3AO6WpXZgp0goxAV
```

- The query is **one argument**: quote it. It has 1 to 200 bytes, no control characters and at least one
  non-space character; Spotify's field filters work as usual (`artist:"Miles Davis" year:1959`).
  A query that starts with `-` is read as an option and cannot be given. On Windows the query is read
  from the wide command line, so accented and non-Latin text arrives intact whatever the code page.
- `--type` takes a comma-separated list of `track`, `album`, `artist`, `playlist`, `show`, `episode`
  (default: all six). The sections always appear in that order, whatever the order given.
- Spotify's 2026 limits apply: `--limit` is 1-10 **per type** (default 5) and `--offset` 0-1000, shared by
  all the types. `Next page: --offset N` appears while any type has more results (`N` = offset + limit);
  a type that has run out simply prints fewer rows. Spotify never serves past offset 1000, so no hint is
  given beyond it. `market` is not sent: with a user token Spotify uses the country of the account.
- `--json` prints `{"kind":"search","query":...,"limit":...,"offset":...,"has_next":...,"next_offset":...,
  "types":[...],"results":{"tracks":{"pagination":{...},"items":[...]},...}}`, one entry in `results` per
  requested type (`tracks`, `albums`, `artists`, `playlists`, `shows`, `episodes`). Each `pagination` is the
  same object as in the library views (with that type's own `total` and `next_offset`); the top-level
  `has_next` / `next_offset` follow the same rule (`next_offset` is `null` on the last page). Track items also carry the `album` title
  (an empty string outside search results, e.g. in `album-tracks`).
- `null` entries (Spotify sometimes returns them) are skipped; a type that Spotify leaves out of the answer
  is reported as `no results`. Nothing found prints `No results for "<query>".` and exits `0`.
- Search results do **not** tell whether the items of a playlist can be listed, so playlists found by
  `search` carry no `[restricted]` marker. **Spotify's own algorithmic and editorial playlists (This Is...,
  Radio, Daily Mix, Discover Weekly) are not served to new apps and will not appear**; if you have such
  a URI (the *Share* menu of the Spotify app), `spotic play spotify:playlist:<id>` still plays it.
- The same Web API plumbing as the library views applies: the stored login is required (`auth-login`),
  an expired token is refreshed once, redirects are never followed and failures exit `2`/`3` as described
  under *Exit codes*. No scope is needed for search.

Environment overrides meant for the test suite: `SPOTIC_WEB_API_URL` and `SPOTIC_ACCOUNTS_URL` replace
the two Spotify origins. Only `https://api.spotify.com`, `https://accounts.spotify.com` and plain-HTTP
`http://127.0.0.1:<port>` / `http://localhost:<port>` origins are accepted (exit `1` otherwise).

`SPOTIC_WEB_MIN_GAP_MS` (0 to 60000, default 10000) sets the pause the TUI keeps between two requests to Spotify; the test
suite sets it to 0. Anything else is refused with exit `1` before the terminal is touched. Lowering it only makes a
429 more likely.

### Terminal UI

```text
spotic [--spotic-dir DIR] [--data-dir DIR] [--timeout MS] [--addr IP --port PORT]
```

Run `spotic` with no command in a real terminal (Windows Terminal, conhost, xterm, Termux, ...; at least
60 x 16 cells). Without a terminal (a pipe, a redirect) it prints
`interactive terminal required for TUI` and exits `1`.

```text
╭───────────────────────┬──────────────────────────────────────────────╮
│ (F)ind / (G)o To:     │ Artists                                      │
│ (A)rtist - (P)laylist │     01:12 | Title | 02:54 | ▶ | SHF:OFF | RPT:OFF
│ Pod(C)ast - (R)adio   │                                              │
├───────────────────────┼──────────────────────────────────────────────┤
│ Artists               │ Artist                      Genre            │
│                       │ ──────────────────────────────────────────── │
│ Artist 0              │ Artist 0                    Rock / Pop       │
│ Artist 1              │ Artist 1                    n/a              │
├───────────────────────┴──────────────────────────────────────────────┤
│ footer shortcuts, shorter on narrow terminals                        │
╰──────────────────────────────────────────────────────────────────────╯
```

| Key | Action |
| :--- | :--- |
| `Space` | Play / Pause (there is no Stop) |
| `Left` / `Right` | Previous / next track |
| `S` | Shuffle on / off |
| `T` | Repeat: off, then context, then track, then off again |
| `D` | Add to the library (Artists, Playlists, Podcasts): a dialog for a Spotify web URL and an optional name; with search results on screen it saves the selected artist, playlist or podcast at once (see [Editing the library](#editing-the-library)) |
| `X` | Remove the entry under the cursor from the local library, after a Yes/No question (level 1, or level 2 with the left panel focused) |
| `E` | Cach(E): download again the list of the right panel, ignoring the saved copy (see [Saved lists](#saved-lists-and-e)); nothing to reload at level 1, where the lists are the local library; in the search box it is a letter, and with search results on screen it does nothing |
| `Y` | Sync the local library from Spotify (see [Local library](#local-library-and-sync)); from the search results it closes the search first; in the search box it is a letter |
| `A` `P` `C` `R` | Artists, Playlists, Podcasts, Radio (focus returns to the left panel). `A` in Artists (level 1) or `R` in Radio again switches the artists between A-Z order (the default; the title reads `Artists (A-Z)`) and the order of the local library; the choice is shared by the two sections |
| `F` or `/` | Open the search box (see below); from the results, go back to the box with the same text |
| `G` | Go to anything saved: opens the local search, which finds anything you have saved (the library and every saved list) as you type, with no request to Spotify (see [Find in saved lists](#find-in-saved-lists-g)); with the Spotify search results open it closes them first; in the `Search:` box, in the popup and in the dialogs `G` is a letter |
| `Tab` | Move the focus between the two panels |
| `Up` `Down` | Move the cursor of the focused panel by one row (nothing is played or fetched, except the next page near the end of what is loaded) |
| `PgUp` `PgDn` | Move it by one visible page |
| `Enter` | Open the next level, play (`Play all`, a track, an episode, a radio), or retry a list that failed |
| `H` or `F1` | Open or close the Help popup (it scrolls with `Up` `Down` `PgUp` `PgDn`; while it is open nothing else reacts) |
| `Esc` | Close Help; close the search; go back one level; at level 1 it does nothing (it never quits) |
| `Q` or `Ctrl+C` | Quit (while you type in the search box only `Ctrl+C` quits: `Q` is a letter there) |

Any key (a resize excepted) also dismisses the message shown in the third header row.

What the panels show (every text is English):

| Section | Levels |
| :--- | :--- |
| Artists | artists (name, genres or `n/a`; the list is the local library, up to 2000, and is A-Z by default, `A` brings back the order of the library; names are compared without regard to the case of ASCII letters, accented letters come after `z`) > albums of the artist (`Play all`; title, type `Album`/`Single`/`Compil.`, number of tracks and year, where a narrow terminal drops Tracks first and then Type; **all** the albums are loaded before they are shown and grouped as Albums, Singles, Compilations and, last, the albums the artist only appears on (at most 100), newest first inside each group, with a line between the groups) > tracks of the album (`Play all`, title, duration); at level 3 the left panel lists the albums, and choosing another one there loads its tracks |
| Playlists | playlists (in alphabetical order since the program started; owner, `[play only]` when Spotify hides the items) > items (`Play all`, title, artist, duration; a local file is shown as `(local)` and cannot be played) |
| Podcasts | shows (in alphabetical order since the program started; title and description over two or three lines) > episodes (title with `[played]`, release date, duration; there is no `Play all`: a show is not playable) |
| Radio | the same artists as Artists; `Enter` starts that artist's radio (`spotify:station:artist:<id>`), stays on the list and marks the artist being listened to in both panels |

At level 1 both panels show the same list and share one cursor (`Tab` only changes which one the keys act on). From
level 2, the right panel starts with a `Play all` row that is selected first: `Enter` plays the whole artist, album or
playlist even before its list has loaded. A playlist whose tracks Spotify will not list (somebody else's: HTTP 403,
or one Spotify made: HTTP 404) shows "Track list not available for this playlist" and `Play all` still plays it. `Enter` on a track plays that track only (Soloist cannot start
inside a context). When a request fails the panel shows Spotify's message and `Enter` retries; with an HTTP 429 the retry
is refused locally until `Retry-After` has passed.

#### Local library and sync

The three root lists (followed artists, playlists, podcasts; Radio shows the artists) are the content of
`<spotic-dir>/library.json` (see [Directory layout](#directory-layout)). Albums, tracks, playlist items and episodes are
read from the Web API when you open them (`Enter`) and then saved, see [Saved lists](#saved-lists-and-e).

#### Saved lists and `E`

Every list that `spotic` downloads (the albums of an artist, the tracks of an album, the items of a playlist, the
episodes of a podcast) is saved as its own file in `<spotic-dir>/webcache/` (next to `library.json`: copy the folder
to back it up). Each kind of list has its own lifetime, today a week for all of them. When you press `Enter` on an
artist, album, playlist or podcast: a saved copy younger than its lifetime is shown at once and Spotify is **not**
asked; no copy, or an older one, is downloaded and saved again. A list is saved **page by page** as the pages arrive and
the file says whether the list is whole (`complete`) or where it stopped, so a long playlist you left half way, or an
artist whose albums you closed `spotic` in the middle of, goes on from the saved pages after a restart and does not
download them again (the albums of an artist come in two series, the artist's own and the ones it "appears on", and the
file remembers which one it was in). The age of a half list is the age of its first page: a week later it is downloaded
from the start. In memory at most 32 lists are kept besides the files.

- **The lists are checked while they download.** Every page of a list says how many items the list has (`total`).
  Spotify does not promise that the order stays the same while you read, so when a page says another total than the
  first page of that download (also the first page asked after a restart, against the one in the file) the list changed:
  what was read is dropped and the list starts again from its first page, with a message. After two restarts the panel
  says that the list kept changing (Esc and Enter ask again). A file without a total (every file saved by an earlier
  version) is not believed and is downloaded again. Not seen: an item added and another removed during the same
  download, on opposite sides of a page boundary, leave the total as it was.
- A list that Spotify has more of than `spotic` takes (the 2000 items of a list, the first 500 albums the artist appears
  on) is saved as final but not `complete`.
- If Spotify cannot be asked (HTTP 429 block, no network, an error) and there is a **whole** saved copy, even an expired
  one, you get that copy with a message (`Showing the copy saved 10 days ago. ...`) instead of an error panel. A half
  list is never shown as if it were the list: the panel says why nothing is there (for instance the rate limit) and that
  the saved copy is incomplete; the file stays and the next download goes on from it. Opening the list again asks once
  more.
- `E` (Cach(E)) downloads the list of the right panel again whatever the age of the copy. The old copy stays on disk
  until the new list is complete, so a reload that fails or is interrupted loses nothing. For the albums of an artist,
  which take minutes, the old list stays on screen (`Reloading... N` in the last row) and the new one, both series,
  replaces it when it is whole (the cursor goes back to the top; an album you opened meanwhile stays open); if it cannot
  be finished a message says why and the old list stays. Opening the artist again meanwhile does not restart it. For
  the other lists the panel says `Loading...` as for a first visit. `E` does nothing while that list is still loading,
  for a playlist whose items cannot be listed, and at level 1 (use `Y` there).
- A saved file is only a copy: it is read as untrusted input (at most 8 MiB and 2000 items, ids validated as Base62, texts
  sanitized, URIs rebuilt) and a damaged or edited file is ignored and downloaded again; no error is shown. Delete the
  folder, or one file, to forget them. At most 1000 files are kept (the oldest go first).

`Y` starts the sync from any section and level (the keys `Q` and `Ctrl+C` still quit; everything else waits until it
finishes, and a box shows `Fetching Artists... (50 loaded)`, then Playlists, then Podcasts). Pages are requested one at a
time. When the last page has arrived the result is merged into a copy of your library:

- entries Spotify returns that are not in the file are appended in the order Spotify gave them;
- entries that are in both are refreshed (name, owner, genres, description, number of items or episodes, the public,
  collaborative and play-only flags), but an empty value from Spotify never wipes a text you have (Spotify often omits
  genres);
- entries only you have are never touched and nothing is removed or reordered.

If anything is added or changed the copy is written to `library.json` (the previous content moves to
`library.json.bak`, which is replaced each time) and the lists update in place, keeping your cursor and the A-Z order. A
message tells the outcome (`Sync complete: +3 artists, +1 playlists, 2 updated`, or `library is up to date`, which
writes nothing). If a request fails (no network, an HTTP 429 with its `Retry-After`, a server error) or the file cannot
be written, the sync stops with the reason, and the library on screen and on disk stays exactly as it was. A list holds at
most 2000 entries; what does not fit is counted in the message.

Playlists and Podcasts are shown in alphabetical order (the case of ASCII letters is ignored, accented letters come after `z`,
equal names keep the order of the file). The order is applied once, when the program starts: an entry added with `D` appears at
the end of its list and one removed with `X` just disappears, and the list is put in order again at the next start (the
file is written in that order the first time something is saved). Artists are A-Z too (`A` shows them in the order of the file).

You may edit `library.json` by hand (a JSON document with `version`, `artists`, `playlists` and `podcasts`, each entry
having an `id` and a `name`; the rest is optional). Entries are listed in file order. An `id` must appear only once in a list (the same
one in two different lists is fine): a repeated one is an error you fix by hand. New entries are added from the program
(`D`), not by hand. A file that is not valid, has another `version`, an `id` that is not a bare Spotify id (Base62, no
`spotify:` prefix), an entry without a `name`, or more than 2000 entries per list is refused at start with a message
naming the problem: `spotic` exits with code `3` before opening the screen and neither the file nor the backup is
touched (fix it, or copy `library.json.bak` over it). Control characters in the texts are shown as `?`.

#### Editing the library

`D` in Artists, Playlists or Podcasts opens a dialog with two fields, `URL:` and `Name:` (`Tab`, `Up` and `Down` move
between them, `Enter` saves, `Esc` cancels). While it is open every key is text (`Q`, `S`, `Y`... are letters there) and
only `Ctrl+C` quits.

- **URL** must be a web link of the kind of the section: `https://open.spotify.com/artist/<id>`, `/playlist/<id>` or
  `/show/<id>`, optionally with a language segment (`/intl-it/`) and a query or fragment (`?si=...`). Anything else is
  refused inside the dialog with a message: `spotify:` URIs, `http://`, `spotify.link` short links, a link of another kind
  (`That is a playlist URL. Switch to Playlists to add it.`).
- **Name** left empty: the name is asked of Spotify (`Fetching details from Spotify...`). If Spotify does not tell
  (HTTP 403 or 404: it hides its own playlists from apps in Development Mode) the dialog asks you for a name, and a
  playlist saved this way is play-only. With a name typed nothing is asked of Spotify.
- The entry is appended to the list (the cursor goes to it when you are at level 1) and `library.json` is rewritten,
  keeping the previous file as `library.json.bak`. If that id is already in the list nothing changes and a message says so;
  to change a name, remove the entry (`X`) and add it again. A list holds at most 2000 entries.

With search results on screen `D` saves the selected **artist, playlist or podcast** immediately (no dialog, no request;
a playlist is saved as readable, opening it finds out whether Spotify refuses its items). Tracks, albums and episodes
cannot be saved.

`X` shows `Remove "<name>" from local library?`; `Y` or `Enter` confirms, `N` or `Esc` cancels (nothing else reacts).
Radio has no list of its own: there `D` and `X` only suggest Artists. The removal changes only your file: a later `Y`
sync adds the entry again if Spotify still has it. The artist whose radio is marked loses the mark; a removed entry that
is open at level 2 takes you back to its list.

**Search.** The search is not a section: it sits on top of the one that is open (the left panel stays as it was, the
section's name is not highlighted) and `Esc` closes it, giving the focus back to the left panel.

| Where | Keys |
| :--- | :--- |
| In the `Search:` box | Every printable key is text (letters, digits, accents, CJK, emoji, `Space`; up to 200 bytes), so `Q`, `S`, `T`, `H`, `A`, `P`, `C`, `R`, `F` and `/` are shortcuts no more. `Left` `Right` `Home` `End` `Delete` `Backspace` edit (always whole characters). `Enter` searches, `Esc` closes, `F1` opens Help, `Ctrl+C` quits. The footer says so. A blank query is refused. |
| On the results | `Up` `Down` `PgUp` `PgDn` select a result (headings are never selected). `Enter` opens it in the library: track or album -> Artists, level 3 (`<artist> / <album> / Tracks`, the cursor on the track or on `Play all`); artist -> Artists, level 2; playlist -> Playlists, level 2; podcast -> Podcasts, level 2; episode -> Podcasts, level 2 of its show, found with one more request (the results do not say), with the cursor on the episode. Then `Enter` plays what is under the cursor, as everywhere. `F` or `/` returns to the box. `A` `P` `C` `R` close the search and choose a section. `Space`, `Left` `Right`, `S`, `T`, `H`, `F1` and `Q` work as usual. |

The results are grouped as Tracks (title, artist, duration), Artists (genres), Albums (artist, year), Playlists (owner,
`[play only]`), Podcasts (description) and Episodes (release date, duration). Only five results of each type are asked
for; `[ Load more results ]` (the last row) asks for the next five of every type, up to the offset 1000 Spotify allows. An
entity opened from the results does not have to be in your library: nothing is highlighted on the left then, `Esc` goes up
one level at a time as usual, and the highlight appears if the list shows it later. A track that is not on the first
pages of its album (more than 300 tracks away) leaves the cursor on `Play all`.

#### Find in saved lists (`G`)

`G` opens a popup that looks, while you type, through everything `spotic` has on disk: the library (artists,
playlists, podcasts) and every list in `webcache/` (the albums of an artist, the tracks of an album, the items of a
playlist, the episodes of a podcast), whatever the age of the copy. Nothing is asked of Spotify, so it also works while
Spotify is rate limiting you. The first `G` builds an index in memory (the screen waits, `Indexing the saved
lists...`; with many large files it can take a moment); it is never saved, and any list that is saved or change of the
library drops it, so the next `G` builds it again (while the popup is open it keeps searching the index it opened
with).

Each result is `[Type] Name — context` (Artist, Album, Playlist, Podcast, Track, Episode; the context is the artists, the
album or the playlist it is in, the show, the year). The same song in an album and in a playlist is two results.
Letters are compared without case and without the accents of the Latin alphabets (`e`, `è`, `É` are the same; `ß` is
`ss`); the text is looked for *inside* words and a query of several words needs all of them, in any order, in the name or
the context (`road abbey` finds `Abbey Road`). The results whose name starts with the first word come first, then the
others; each group is in the order artists, albums, playlists, podcasts, tracks, episodes. At most 200 are shown.

| Key | What it does |
| :--- | :--- |
| Any printable key | Text (so `Q`, `H`, `S`... are letters while the popup is open); the results follow the text |
| `Left` `Right` `Home` `End` `Backspace` `Delete` | Edit the text |
| `Up` `Down` `PgUp` `PgDn` | Select a result |
| `Enter` | Close the popup and go to the result in its place of the library (it does not play): a track opens its album under its artist with the cursor on it, a playlist item or an episode opens its playlist or show, an album opens under its artist. An old copy is used as it is (`E` downloads it again). If another artist's albums are still downloading, the result is refused with the usual message and the popup stays |
| `Esc` | Close the popup |
| `F1` | Help (the popup is still there when it closes); `Ctrl+C` quits |

A track of an album whose artist cannot be found in the saved lists has no screen to show it: `Enter` plays it and says so.
`G` does nothing during a library sync, and is text while a dialog is open; with Help open it does nothing; with the Spotify search results open it closes that
search first.

Before the screen opens, `spotic` checks, in this order, and stops with a message and an exit code if
anything is wrong (the terminal is not touched): the Soloist binary (exit `2` missing, `4` expired, `3`
unusable; skipped when you pass `--addr`/`--port` or set `SPOTIC_WS_ADDR`/`SPOTIC_WS_PORT`), the local library
`<spotic-dir>/library.json` (`3` when it is damaged, nothing is started or contacted before that; a missing file is an
empty library), the Web API
login (`3`, or `2` when the refresh cannot reach Spotify: run `spotic auth-login`), a Soloist to talk to
and its pairing (`3` with the pairing steps). The Soloist it talks to is the explicit endpoint, or the
daemon already running in the data directory, or a new child that `spotic` starts and stops when the UI
ends (also when the terminal window is closed or Soloist dies, which ends the UI with exit `3`). An
endpoint you chose and a daemon you started yourself are never stopped. If the connection drops while
the UI is open it says so and reconnects by itself; errors Soloist reports appear for a few seconds in
the third header row.

Environment: `SPOTIC_ASCII=1` forces ASCII borders and icons (`>` and `||`), `SPOTIC_ASCII=0` forces UTF-8;
without it ASCII is used when `TERM` is `linux` or `dumb`, or on POSIX when `LC_ALL`/`LC_CTYPE`/`LANG`
names a non-UTF-8 locale. `NO_COLOR` removes colours. `SPOTIC_TUI_PREFLIGHT_ONLY=1` runs the checks, prints
`preflight ok: ...` and exits without opening the screen (used by the tests).

### Directory layout

`<spotic-dir>` is `--spotic-dir`, else `$SPOTIC_HOME`, else `~/.spotic` (on Windows
`%USERPROFILE%\.spotic`, with `HOME` only as a fallback because MSYS/Git Bash exports it as a POSIX
path that native Win32 APIs cannot resolve).

```text
<spotic-dir>/              0700 on POSIX
  soloist[.exe]            installed Soloist build
  soloist.log              output of the last daemon / run (truncated at every start)
  library.json             your library: followed artists, playlists, podcasts (written by the TUI's `Y` sync, editable)
  library.json.bak         the previous library.json, kept by every write
  webcache/                the lists downloaded from Spotify, one JSON file each (albums_<id>.json, tracks_<id>.json, ...)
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

### Endpoint discovery (play, stop, next, prev, shuffle, repeat)

For each of address and port, the first available source wins:

1. CLI flags `--addr` / `--port`.
2. Environment variables `SPOTIC_WS_ADDR` / `SPOTIC_WS_PORT`.
3. Soloist discovery files `<data-dir>/ws.addr` and `<data-dir>/ws.port`, where `<data-dir>` comes
   from `--data-dir`, `SPOTIC_SOLOIST_DATA_DIR`, or `<spotic-dir>/data`.
4. Built-in default `127.0.0.1:9090`.

On the Soloist playback commands `spotic` ensures `<spotic-dir>/data` and `<spotic-dir>/cache` exist (owner-only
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
| `0` | Success (command acknowledged, binary installed, key stored, daemon started/stopped, `run` ended by the user, Web API data listed - an empty list included) |
| `1` | Invalid arguments, unknown command, invalid URI/id, out-of-range `--limit`/`--offset`, invalid client id, unsafe `SPOTIC_*_URL`, invalid API key / download URL, unsupported platform |
| `2` | Network failure (Soloist not running, handshake failure, timeout, Web API unreachable, HTTP 5xx, oversized response, OAuth port busy or callback timeout), Soloist binary missing, download or extraction failure |
| `3` | Protocol/state error: Soloist not logged in, `error` event, failed start, unusable binary; Web API not logged in (`auth-login` needed), OAuth denied or `state` mismatch, refresh rejected, HTTP 3xx/401/403/404/429, malformed JSON |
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
# C unit tests (no external programs): URI validation, JSON builders, event parsing, SHA-1/SHA-256/
# Base64 vectors (RFC 7636 PKCE included), frame encoding, endpoint parsing, file/process helpers
# (the test binary re-runs itself as the child program), Web API parsers and the OAuth callback
./tmp/build-debug/test_c_units.exe          # Linux/macOS: ./tmp/build-debug/test_c_units
# or via CTest (scratch files go to the build tree); works with the minimum CMake 3.16
cmake --build tmp/build-debug --target test

# Python integration tests (mock WebSocket Soloist + mock `soloist` executable + mock Web API)
# -B keeps __pycache__ out of tests/ (caches belong under tmp/)
python -B -m pytest tests/ -v
# the same in parallel (pytest-xdist), about 20 seconds instead of 4 minutes
python -B -m pytest tests/ -q -n 16

# Lint and format (Python tooling only)
uv run ruff check tests/
uv run ruff format --check tests/
```

`SPOTIC_BIN=/path/to/spotic` overrides the binary under test (the mock launcher is taken from the
same directory); otherwise the first `tmp/build-*/spotic(.exe)` in alphabetical order is used.
The interactive UI is tested for real inside a Windows pseudo console (`tests/test_tui_pty.py`, against the mock Web API
and the mock Soloist; skipped on Linux/macOS, where it needs a manual check). The playback tests run with an isolated `HOME`/`USERPROFILE` (`tmp/test-home`), the lifecycle tests
with one directory per test under `tmp/lifecycle` and the Web API tests under `tmp/webapi`: your real
`~/.spotic` and any Soloist you run are never touched.

`tests/mock_web_api.py` serves the accounts service (`/api/token`, verifying the PKCE challenge) and the
library endpoints of the 2026 contract on loopback, driven by `SPOTIC_ACCOUNTS_URL` /
`SPOTIC_WEB_API_URL`. Its *quirks* (`expired_token_once`, `refresh_no_rotate`, `refresh_revoked`,
`always_401`, `rate_limited_429`, `playlist_forbidden_403`, `broken_next_url`, `playlist_null_and_mixed`,
`redirect_302`, `oversized_body`, `malformed_json`, `hostile_ansi_names`, `hang`, `server_error_500`,
`empty`, `search_nulls`, `search_omits_sections`, `episode_without_show`) each back a test of one rule; `/v1/search` enforces
the 2026 limits (at most 10 results per type, offset up to 1000) so an over-limit request fails the test. TLS certificate verification cannot be exercised offline (the
allow-list forbids HTTPS to loopback): it was checked once against the real Spotify endpoints.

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

The mock also behaves like Soloist for the playback controls: it rejects an `enabled` that is not a JSON
boolean, keeps the shuffle and the two repeat flags (reported as `options.shuffle` / `options.repeat` by
`get_state`) and can be told that given commands fail (`failing_commands`), which is how the second step
of `repeat` is tested.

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
`LICENSE`, `CHANGELOG.md` and the cJSON and curl licenses, never Soloist. The release notes go in
`CHANGELOG.md` (`## [x.y.z]`) before running the script.

```bash
python .agents/skills/release-packager/scripts/release.py 0.3.0 --dry-run      # preview
python .agents/skills/release-packager/scripts/release.py 0.3.0                # bump + tests + ZIP (dev machine)
python .agents/skills/release-packager/scripts/release.py 0.3.0 --package-only # Linux/macOS after pulling the bump
```

## Layout

```text
source_app/cJSON/     upstream cJSON git submodule (MIT), built as spotic_cjson
source_app/curl/      upstream curl git submodule (libcurl, static on Windows); never patched
src/
  main.c              CLI parsing, directory/endpoint resolution, dispatch
  exit_codes.h        exit codes shared by all commands
  platform.h/.c       sockets, CSPRNG, clock, files/directories, path helpers, UTF-8 arguments
  platform_proc.c     child processes, terminal input, termination signals (POSIX/Win32)
  platform_thread.h/.c  threads, mutexes, condition variables (Win32 / pthreads)
  platform_tui.h/.c   terminal layer for the TUI: raw mode, alternate screen, key decoder, size, output
  tui_screen.h/.c     double-buffered cell renderer: Unicode widths, boxes, word wrap, ANSI diff
  tui_soloist.h/.c    worker thread that owns the Soloist WebSocket for the TUI (queue, snapshot, reconnection)
  tui_web.h/.c        the TUI's Web API worker thread (the only one that calls the Web API once the UI is open)
  library_store.h/.c  the local library (library.json): strict loader, additive merge, atomic save with .bak (never prints)
  web_cache.h/.c      the saved lists (webcache/): per-kind TTL, strict codec, atomic save, trimming (never prints, no network)
  tui_views.h/.c      in-memory cache of the lists and the navigation state machine of the four sections
  tui_panels.h/.c     draws the two panels of the current section (tables, status texts, markers)
  tui_search.h/.c     the search: text box editing (UTF-8), the flat list of results, what Enter does on each type
  tui_search_panel.h/.c  draws the `Search:` box and the results
  local_index.h/.c    the index of the local search (`G`): the library and the saved lists, folding and matching (never prints, no network)
  tui_quick.h/.c      the popup of the local search: text, results, what Enter does (pure)
  tui_render.h/.c     draws the TUI skeleton (menu, Now Playing line, footer, Help popup)
  tui_app.h/.c        TUI key map and state, Help text, main loop
  tui_preflight.h/.c  checks run before the terminal is taken over
  endpoint.h/.c       ws.addr / ws.port parsing and validation
  uri_parser.h/.c     canonical Spotify URI validation (Base62)
  ws_client.h/.c      RFC 6455 client: SHA-1, Base64, handshake, framing, masking
  soloist_proto.h/.c  Soloist JSON commands (play, pause, skip, shuffle, repeat), live events and playback state
  soloist_install.h/.c  binary check, download/extract/install, API key setup
  soloist_proc.h/.c   daemon start/stop/status and supervised run
  crypto_util.h/.c    SHA-256, Base64URL, percent-encoding, constant-time compare (PKCE primitives)
  http_client.h/.c    libcurl HTTPS client: origin allow-list, no redirects, 2 MiB cap, Retry-After
  spotify_common.h/.c status codes, terminal-safe text copies, bounded JSON parsing
  spotify_auth.h/.c   OAuth 2.0 PKCE login, token refresh, web_auth.json storage (never prints)
  spotify_api.h/.c    Web API parsers and fetches: the eight library endpoints and search (never prints)
  spotify_browse.h/.c CLI presentation of the Web API plane: auth commands, tables, --json
tests/
  test_c_units.c      dependency-free C unit tests
  mock_soloist.py     mock Soloist (WebSocket server and `soloist` executable emulation)
  mock_soloist_launcher.c  native stand-in for the soloist executable (tests only)
  spotic_harness.py   shared helpers for the integration tests
  test_cli_integration.py   playback commands and WebSocket robustness
  test_playback_controls.py next, prev, shuffle and repeat
  test_soloist_lifecycle.py download, key, daemon and run commands
  mock_web_api.py     mock Spotify accounts service and Web API (HTTP, with quirks)
  test_web_api_integration.py  auth-login/refresh flows, library views, search, quirks, CLI validation
  test_tui_preflight.py  the checks `spotic` (no command) runs before the UI opens
  pty_harness.py      Windows pseudo-console session and virtual screen for driving the TUI
  test_tui_pty.py     the interactive TUI inside a pseudo console (Windows only)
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
- Web API plane: access/refresh tokens, the PKCE verifier, the authorization code and the
  `Authorization` header are never printed, logged or passed on the command line, and every buffer
  that held one is wiped. `web_auth.json` is written atomically with owner-only permissions and read
  with a 64 KiB cap. HTTPS requests go only to `api.spotify.com` and `accounts.spotify.com`
  (certificate and host verified, TLS >= 1.2), redirects are never followed, responses are capped at
  2 MiB and entity ids are validated as Base62 before they reach a URL. The OAuth callback listener
  binds `127.0.0.1` only (exclusively on Windows, so no other program can share the port), reads at
  most 4 KiB per request, and the `state` is compared in constant time.
- `library.json` holds no secrets (no tokens or keys), only Spotify metadata. It is read as untrusted input
  (capped at 4 MiB, JSON nesting at 32, at most 2000 entries per list, ids validated as bare Base62, texts sanitized,
  the URI rebuilt from the id), a damaged file is never rewritten, and every write is atomic with the previous file kept
  as `library.json.bak`.
- `webcache/` files are copies of public Spotify metadata plus the contents of your playlists (owner-only permissions on
  POSIX). They are read as untrusted input (capped at 8 MiB, 2000 items, ids validated as bare Base62 and the only thing
  that ever builds a file name, texts sanitized, URIs rebuilt) and a bad file is simply ignored.
- No temporary files are created outside `tmp/` (the build and test output) or `<spotic-dir>/tmp`.
