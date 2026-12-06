/** @file main.c
 *  @brief spotic CLI entry point: argument parsing, path/endpoint resolution, dispatch.
 */

#include "endpoint.h"
#include "exit_codes.h"
#include "http_client.h"
#include "platform.h"
#include "soloist_install.h"
#include "soloist_proc.h"
#include "soloist_proto.h"
#include "spotify_api.h"
#include "spotify_auth.h"
#include "spotify_browse.h"
#include "tui_app.h"
#include "tui_preflight.h"
#include "tui_soloist.h"
#include "uri_parser.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPOTIC_VERSION "0.2.0"

#define SPOTIC_DEFAULT_ADDR "127.0.0.1"
#define SPOTIC_DEFAULT_PORT 9090U
#define SPOTIC_DEFAULT_TIMEOUT_MS 3000U
#define SPOTIC_STARTUP_TIMEOUT_MS 5000U
#define SPOTIC_MAX_TIMEOUT_MS 600000U
#define SPOTIC_WEB_TIMEOUT_MS 10000U
#define SPOTIC_LOGIN_TIMEOUT_MS 120000U

typedef enum {
    SPOTIC_CLI_NONE = 0,
    SPOTIC_CLI_PLAY,
    SPOTIC_CLI_STOP,
    SPOTIC_CLI_SOLOIST_DOWNLOAD,
    SPOTIC_CLI_SOLOIST_KEY,
    SPOTIC_CLI_SOLOIST_START,
    SPOTIC_CLI_SOLOIST_STOP,
    SPOTIC_CLI_SOLOIST_STATUS,
    SPOTIC_CLI_RUN,
    SPOTIC_CLI_AUTH_LOGIN,
    SPOTIC_CLI_AUTH_STATUS,
    SPOTIC_CLI_AUTH_LOGOUT,
    SPOTIC_CLI_ALBUMS,
    SPOTIC_CLI_PLAYLISTS,
    SPOTIC_CLI_ARTISTS,
    SPOTIC_CLI_SHOWS,
    SPOTIC_CLI_ALBUM_TRACKS,
    SPOTIC_CLI_PLAYLIST_ITEMS,
    SPOTIC_CLI_ARTIST_ALBUMS,
    SPOTIC_CLI_SHOW_EPISODES,
    SPOTIC_CLI_SEARCH,
    SPOTIC_CLI_NEXT,
    SPOTIC_CLI_PREV,
    SPOTIC_CLI_SHUFFLE,
    SPOTIC_CLI_REPEAT
} spotic_cli_command_t;

typedef struct {
    spotic_cli_command_t command;
    int arg_index;          /**< Position of `arg` in argv (to re-read it as UTF-8). */
    const char *arg;        /**< Positional argument, validated later: play URI, drill-down id/URI, shuffle/repeat value, search query. */
    const char *type;       /**< --type value (search), NULL when absent. */
    const char *spotic_dir; /**< --spotic-dir value, NULL when absent. */
    const char *addr;       /**< --addr value, NULL when absent. */
    const char *port;       /**< --port value, NULL when absent. */
    const char *data_dir;   /**< --data-dir value, NULL when absent. */
    const char *client_id;  /**< --client-id value (auth-login), NULL when absent. */
    const char *redirect_port; /**< --redirect-port value (auth-login), NULL when absent. */
    const char *limit;      /**< --limit value, NULL when absent. */
    const char *offset;     /**< --offset value, NULL when absent. */
    const char *after;      /**< --after value (artists), NULL when absent. */
    uint32_t timeout_ms;
    bool timeout_given;
    bool force;     /**< --force (soloist-download). */
    bool use_stdin; /**< --stdin (soloist-key, auth-login). */
    bool json;      /**< --json (Web API views, auth-status). */
    bool show_help;
    bool show_version;
} spotic_cli_options_t;

/** Directories derived from the base directory (`~/.spotic` by default). */
typedef struct {
    char root[SPOTIC_PATH_CAP];
    char data[SPOTIC_PATH_CAP];
    char cache[SPOTIC_PATH_CAP];
} spotic_dirs_t;

/* ----------------------------------------------------------------- helpers */

static void spotic_print_usage(FILE *stream)
{
    fprintf(stream,
            "Usage: spotic [OPTIONS] [COMMAND] [ARG]\n"
            "\n"
            "Without a command spotic opens the interactive terminal UI. It needs a terminal, the Soloist\n"
            "binary, a Web API login (auth-login) and a paired Soloist; it starts Soloist itself when no\n"
            "daemon is running and stops it on exit. Press H inside for the keys, Q to quit. Only the\n"
            "global options --spotic-dir, --data-dir, --timeout, --addr and --port apply to it.\n"
            "\n"
            "Playback commands (need a running Soloist):\n"
            "  play [URI]          Play a canonical Spotify URI (track, album, playlist,\n"
            "                      episode, artist, station:artist or station:track),\n"
            "                      or resume playback if no argument is provided.\n"
            "  stop                Pause playback (the Soloist daemon keeps running).\n"
            "  next                Skip to the next track.\n"
            "  prev                Skip to the previous track (or restart the current one).\n"
            "  shuffle <on|off>    Turn shuffle on or off (also true/false/1/0).\n"
            "  repeat <off|context|track>\n"
            "                      Set the repeat mode (context = album/playlist/artist).\n"
            "\n"
            "Soloist provisioning and lifecycle commands:\n"
            "  soloist-download    Download and install the official Soloist binary.\n"
            "  soloist-key         Configure the Soloist API key (read without echo).\n"
            "  soloist-start       Start Soloist as a background daemon.\n"
            "  soloist-stop        Stop the background Soloist daemon.\n"
            "  soloist-status      Show binary, daemon and session status.\n"
            "  run                 Run Soloist in the foreground; it is stopped when spotic exits.\n"
            "\n"
            "Spotify Web API commands (no Soloist needed; they list what `play` can play):\n"
            "  auth-login          Log in to the Web API (OAuth 2.0 PKCE, needs your own client id).\n"
            "  auth-status         Show the stored Web API login (no network access).\n"
            "  auth-logout         Delete the stored Web API login.\n"
            "  albums              Saved albums.\n"
            "  playlists           Your playlists.\n"
            "  artists             Followed artists.\n"
            "  shows               Saved podcast shows.\n"
            "  album-tracks <ID|URI>     Tracks of an album.\n"
            "  playlist-items <ID|URI>   Items of a playlist you own or collaborate on.\n"
            "  artist-albums <ID|URI>    Releases of an artist.\n"
            "  show-episodes <ID|URI>    Episodes of a podcast show.\n"
            "  search \"<QUERY>\"  Search the catalog: tracks, albums, artists, playlists, shows, episodes.\n"
            "\n");
    /* Two calls: one literal would exceed the 4095 bytes that ISO C compilers must accept. */
    fprintf(stream,
            "Command options:\n"
            "  --force             (soloist-download) Re-download even if already installed.\n"
            "  --stdin             (soloist-key, auth-login) Read the key / client id from stdin.\n"
            "  --client-id <ID>    (auth-login) Spotify app client id (or $SPOTIC_CLIENT_ID).\n"
            "  --redirect-port <P> (auth-login) Loopback callback port, 1024-65535\n"
            "                      (default: 8888, or $SPOTIC_OAUTH_PORT)\n"
            "  --limit <N>         (Web API lists) Page size, 1-50 (artist-albums, search: 1-10;\n"
            "                      default 20; artist-albums 10; search 5 per type)\n"
            "  --offset <N>        (Web API lists except artists) First item, 0-1000000 (search: 0-1000)\n"
            "  --after <ID>        (artists) Cursor printed by the previous page\n"
            "  --type <LIST>       (search) Comma-separated types to search: track,album,artist,\n"
            "                      playlist,show,episode (default: all six)\n"
            "  --json              (Web API lists, search, auth-status) Machine-readable output\n"
            "\n"
            "Global options:\n"
            "  --spotic-dir <DIR>  Base directory for binary, data, cache and log\n"
            "                      (default: $SPOTIC_HOME or ~/.spotic)\n"
            "  --addr <IP>         (play, stop, next, prev, shuffle, repeat, TUI) Soloist WebSocket address\n"
            "                      (default: 127.0.0.1)\n"
            "  --port <PORT>       (play, stop, next, prev, shuffle, repeat, TUI) Soloist WebSocket port\n"
            "                      (default: 9090)\n"
            "  --data-dir <DIR>    Soloist data directory (default: <spotic-dir>/data)\n"
            "  --timeout <MS>      Network/startup timeout in milliseconds (default: 3000;\n"
            "                      5000 for soloist-start and run; 10000 for Web API requests;\n"
            "                      120000 for the auth-login callback wait)\n"
            "  -h, --help          Show this help message and exit\n"
            "  -v, --version       Show version information and exit\n"
            "\n"
            "Exit codes: 0 ok, 1 usage, 2 network/provisioning, 3 protocol/state, "
            "4 Soloist build expired.\n");
}

/** Copies `text` into `out` when it fits. */
static bool spotic_copy(char *out, size_t cap, const char *text)
{
    const size_t len = strlen(text);

    if (len >= cap) {
        return false;
    }
    memcpy(out, text, len + 1U);
    return true;
}

/**
 * Resolves the base directory (--spotic-dir > $SPOTIC_HOME > <home>/.spotic) and the
 * Soloist data directory (--data-dir > $SPOTIC_SOLOIST_DATA_DIR > <base>/data).
 *
 * @param have_root Receives whether a base directory could be determined; the
 *                  data directory is still valid when an explicit one was given.
 * @param have_data Receives whether `dirs->data` is usable.
 * @return 0 on success, -1 on an invalid (empty or over-long) explicit value.
 */
static int spotic_resolve_dirs(const spotic_cli_options_t *options, spotic_dirs_t *dirs,
                               bool *have_root, bool *have_data)
{
    const char *env_home = getenv("SPOTIC_HOME");
    const char *env_data = getenv("SPOTIC_SOLOIST_DATA_DIR");
    const char *base = NULL;

    memset(dirs, 0, sizeof(*dirs));
    *have_root = false;
    *have_data = false;

    if (options->spotic_dir != NULL) {
        if (options->spotic_dir[0] == '\0' || !spotic_copy(dirs->root, sizeof(dirs->root), options->spotic_dir)) {
            fputs("spotic: invalid --spotic-dir value\n", stderr);
            return -1;
        }
        *have_root = true;
    } else if (env_home != NULL && env_home[0] != '\0') {
        if (!spotic_copy(dirs->root, sizeof(dirs->root), env_home)) {
            fputs("spotic: SPOTIC_HOME is too long\n", stderr);
            return -1;
        }
        *have_root = true;
    } else {
#if defined(_WIN32)
        /* USERPROFILE is authoritative for native Windows programs. HOME is only a
         * fallback: under MSYS/Git Bash it can hold a POSIX-style path ("/c/Users/x")
         * that Win32 file APIs would resolve relative to the current drive. */
        base = getenv("USERPROFILE");
        if (base == NULL || base[0] == '\0') {
            base = getenv("HOME");
        }
#else
        base = getenv("HOME");
#endif
        if (base != NULL && base[0] != '\0') {
            if (platform_path_join(dirs->root, sizeof(dirs->root), base, ".spotic") != 0) {
                fputs("spotic: the home directory path is too long\n", stderr);
                return -1;
            }
            *have_root = true;
        }
    }

    if (*have_root) {
        if (platform_path_join(dirs->cache, sizeof(dirs->cache), dirs->root, "cache") != 0 ||
            platform_path_join(dirs->data, sizeof(dirs->data), dirs->root, "data") != 0) {
            fputs("spotic: the spotic directory path is too long\n", stderr);
            return -1;
        }
        *have_data = true;
    }
    if (options->data_dir != NULL) {
        if (options->data_dir[0] == '\0') {
            fputs("spotic: invalid --data-dir value\n", stderr);
            return -1;
        }
        if (!spotic_copy(dirs->data, sizeof(dirs->data), options->data_dir)) {
            fputs("spotic: --data-dir path is too long\n", stderr);
            return -1;
        }
        *have_data = true;
    } else if (env_data != NULL && env_data[0] != '\0') {
        if (!spotic_copy(dirs->data, sizeof(dirs->data), env_data)) {
            fputs("spotic: SPOTIC_SOLOIST_DATA_DIR is too long\n", stderr);
            return -1;
        }
        *have_data = true;
    }
    return 0;
}

/**
 * Creates the Soloist working directories when missing. Failures are reported as
 * warnings: an explicitly configured endpoint can still work without them.
 */
static void spotic_ensure_dirs(const spotic_dirs_t *dirs)
{
    if (platform_ensure_dir(dirs->data) != 0) {
        fprintf(stderr, "spotic: warning: cannot create %s\n", dirs->data);
    }
    if (platform_ensure_dir(dirs->cache) != 0) {
        fprintf(stderr, "spotic: warning: cannot create %s\n", dirs->cache);
    }
}

/**
 * Resolves (addr, port) with the precedence: CLI flag > environment > discovery
 * files > built-in default. Each field is resolved independently.
 *
 * @return 0 on success, -1 on invalid input/endpoint.
 */
static int spotic_resolve_endpoint(const spotic_cli_options_t *options, const char *data_dir,
                                   endpoint_t *endpoint)
{
    const char *env_addr = NULL;
    const char *env_port = NULL;

    memset(endpoint, 0, sizeof(*endpoint));

    if (options->addr != NULL) {
        if (strlen(options->addr) > (size_t)ENDPOINT_MAX_ADDR_LEN) {
            fputs("spotic: --addr is too long\n", stderr);
            return -1;
        }
        if (options->addr[0] == '\0') {
            /* An explicit empty value must not silently fall back to the default. */
            fputs("spotic: invalid endpoint address: (empty)\n", stderr);
            return -1;
        }
        (void)snprintf(endpoint->addr, sizeof(endpoint->addr), "%s", options->addr);
    } else if ((env_addr = getenv("SPOTIC_WS_ADDR")) != NULL && env_addr[0] != '\0') {
        if (strlen(env_addr) > (size_t)ENDPOINT_MAX_ADDR_LEN) {
            fputs("spotic: SPOTIC_WS_ADDR is too long\n", stderr);
            return -1;
        }
        (void)snprintf(endpoint->addr, sizeof(endpoint->addr), "%s", env_addr);
    } else if (data_dir != NULL) {
        char path[SPOTIC_PATH_CAP];
        char value[ENDPOINT_ADDR_CAP];
        int rc;

        if (platform_path_join(path, sizeof(path), data_dir, "ws.addr") != 0) {
            fputs("spotic: data directory path is too long\n", stderr);
            return -1;
        }
        rc = endpoint_read_value(path, value, sizeof(value));
        if (rc < 0) {
            fprintf(stderr, "spotic: cannot read %s\n", path);
            return -1;
        }
        if (rc == 0) {
            if (!endpoint_validate_addr(value)) {
                fprintf(stderr, "spotic: invalid address in %s\n", path);
                return -1;
            }
            (void)snprintf(endpoint->addr, sizeof(endpoint->addr), "%s", value);
        }
    }

    if (endpoint->addr[0] == '\0') {
        (void)snprintf(endpoint->addr, sizeof(endpoint->addr), "%s", SPOTIC_DEFAULT_ADDR);
    }
    if (!endpoint_validate_addr(endpoint->addr)) {
        fprintf(stderr, "spotic: invalid endpoint address: %s\n", endpoint->addr);
        return -1;
    }
    endpoint_map_wildcard(endpoint->addr, sizeof(endpoint->addr));

    if (options->port != NULL) {
        if (!endpoint_parse_port(options->port, &endpoint->port)) {
            fputs("spotic: invalid --port value (expected 1-65535)\n", stderr);
            return -1;
        }
    } else if ((env_port = getenv("SPOTIC_WS_PORT")) != NULL && env_port[0] != '\0') {
        if (!endpoint_parse_port(env_port, &endpoint->port)) {
            fputs("spotic: invalid SPOTIC_WS_PORT value (expected 1-65535)\n", stderr);
            return -1;
        }
    } else if (data_dir != NULL) {
        char path[SPOTIC_PATH_CAP];
        char value[ENDPOINT_FILE_CAP];
        int rc;

        if (platform_path_join(path, sizeof(path), data_dir, "ws.port") != 0) {
            fputs("spotic: data directory path is too long\n", stderr);
            return -1;
        }
        rc = endpoint_read_value(path, value, sizeof(value));
        if (rc < 0) {
            fprintf(stderr, "spotic: cannot read %s\n", path);
            return -1;
        }
        if (rc == 0 && !endpoint_parse_port(value, &endpoint->port)) {
            fprintf(stderr, "spotic: invalid port in %s\n", path);
            return -1;
        }
    }

    if (endpoint->port == 0U) {
        endpoint->port = (uint16_t)SPOTIC_DEFAULT_PORT;
    }
    return 0;
}

static int spotic_parse_timeout(const char *text, uint32_t *out_timeout)
{
    unsigned long value = 0UL;

    if (text == NULL ||
        !endpoint_parse_uint(text, (unsigned long)SPOTIC_MAX_TIMEOUT_MS, &value) || value == 0UL) {
        return -1;
    }
    *out_timeout = (uint32_t)value;
    return 0;
}

static spotic_cli_command_t spotic_lookup_command(const char *name)
{
    static const struct {
        const char *name;
        spotic_cli_command_t command;
    } table[] = {
        {"play", SPOTIC_CLI_PLAY},
        {"stop", SPOTIC_CLI_STOP},
        {"soloist-download", SPOTIC_CLI_SOLOIST_DOWNLOAD},
        {"soloist-key", SPOTIC_CLI_SOLOIST_KEY},
        {"soloist-start", SPOTIC_CLI_SOLOIST_START},
        {"soloist-stop", SPOTIC_CLI_SOLOIST_STOP},
        {"soloist-status", SPOTIC_CLI_SOLOIST_STATUS},
        {"run", SPOTIC_CLI_RUN},
        {"auth-login", SPOTIC_CLI_AUTH_LOGIN},
        {"auth-status", SPOTIC_CLI_AUTH_STATUS},
        {"auth-logout", SPOTIC_CLI_AUTH_LOGOUT},
        {"albums", SPOTIC_CLI_ALBUMS},
        {"playlists", SPOTIC_CLI_PLAYLISTS},
        {"artists", SPOTIC_CLI_ARTISTS},
        {"shows", SPOTIC_CLI_SHOWS},
        {"album-tracks", SPOTIC_CLI_ALBUM_TRACKS},
        {"playlist-items", SPOTIC_CLI_PLAYLIST_ITEMS},
        {"artist-albums", SPOTIC_CLI_ARTIST_ALBUMS},
        {"show-episodes", SPOTIC_CLI_SHOW_EPISODES},
        {"search", SPOTIC_CLI_SEARCH},
        {"next", SPOTIC_CLI_NEXT},
        {"prev", SPOTIC_CLI_PREV},
        {"shuffle", SPOTIC_CLI_SHUFFLE},
        {"repeat", SPOTIC_CLI_REPEAT},
    };
    size_t i;

    for (i = 0U; i < sizeof(table) / sizeof(table[0]); ++i) {
        if (strcmp(name, table[i].name) == 0) {
            return table[i].command;
        }
    }
    return SPOTIC_CLI_NONE;
}

/** Commands that talk to Soloist's WebSocket and therefore accept --addr / --port. */
static bool spotic_is_playback_command(spotic_cli_command_t command)
{
    return command == SPOTIC_CLI_PLAY || command == SPOTIC_CLI_STOP || command == SPOTIC_CLI_NEXT ||
           command == SPOTIC_CLI_PREV || command == SPOTIC_CLI_SHUFFLE || command == SPOTIC_CLI_REPEAT;
}

/** Commands that take one positional argument (optional for play, required for the others). */
static bool spotic_takes_argument(spotic_cli_command_t command)
{
    return command == SPOTIC_CLI_PLAY || command == SPOTIC_CLI_SHUFFLE || command == SPOTIC_CLI_REPEAT ||
           command == SPOTIC_CLI_SEARCH || command == SPOTIC_CLI_ALBUM_TRACKS ||
           command == SPOTIC_CLI_PLAYLIST_ITEMS || command == SPOTIC_CLI_ARTIST_ALBUMS ||
           command == SPOTIC_CLI_SHOW_EPISODES;
}

/** The four commands that take an entity id or URI. */
static bool spotic_is_drill_command(spotic_cli_command_t command)
{
    return command == SPOTIC_CLI_ALBUM_TRACKS || command == SPOTIC_CLI_PLAYLIST_ITEMS ||
           command == SPOTIC_CLI_ARTIST_ALBUMS || command == SPOTIC_CLI_SHOW_EPISODES;
}

/** The eight paginated Web API views (library lists and drill-downs). */
static bool spotic_is_browse_command(spotic_cli_command_t command)
{
    return command == SPOTIC_CLI_ALBUMS || command == SPOTIC_CLI_PLAYLISTS || command == SPOTIC_CLI_ARTISTS ||
           command == SPOTIC_CLI_SHOWS || spotic_is_drill_command(command);
}

static bool spotic_is_web_command(spotic_cli_command_t command)
{
    return spotic_is_browse_command(command) || command == SPOTIC_CLI_SEARCH || command == SPOTIC_CLI_AUTH_LOGIN ||
           command == SPOTIC_CLI_AUTH_STATUS || command == SPOTIC_CLI_AUTH_LOGOUT;
}

/** The Entity type a drill-down command expects (for spotic_extract_entity_id). */
static const char *spotic_drill_entity(spotic_cli_command_t command)
{
    switch (command) {
    case SPOTIC_CLI_ALBUM_TRACKS:
        return "album";
    case SPOTIC_CLI_PLAYLIST_ITEMS:
        return "playlist";
    case SPOTIC_CLI_ARTIST_ALBUMS:
        return "artist";
    default:
        return "show";
    }
}

/**
 * Parses argv into `options`.
 * @return 0 on success, -1 on malformed arguments.
 */
static int spotic_parse_args(int argc, char **argv, spotic_cli_options_t *options)
{
    int i;

    memset(options, 0, sizeof(*options));
    options->timeout_ms = (uint32_t)SPOTIC_DEFAULT_TIMEOUT_MS;

    for (i = 1; i < argc; ++i) {
        const char *arg = argv[i];

        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            options->show_help = true;
        } else if (strcmp(arg, "-v") == 0 || strcmp(arg, "--version") == 0) {
            options->show_version = true;
        } else if (strcmp(arg, "--force") == 0) {
            options->force = true;
        } else if (strcmp(arg, "--stdin") == 0) {
            options->use_stdin = true;
        } else if (strcmp(arg, "--json") == 0) {
            options->json = true;
        } else if (strcmp(arg, "--addr") == 0 || strcmp(arg, "--port") == 0 ||
                   strcmp(arg, "--data-dir") == 0 || strcmp(arg, "--spotic-dir") == 0 ||
                   strcmp(arg, "--client-id") == 0 || strcmp(arg, "--redirect-port") == 0 ||
                   strcmp(arg, "--limit") == 0 || strcmp(arg, "--offset") == 0 ||
                   strcmp(arg, "--after") == 0 || strcmp(arg, "--type") == 0 ||
                   strcmp(arg, "--timeout") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "spotic: option %s requires a value\n", arg);
                return -1;
            }
            if (strcmp(arg, "--addr") == 0) {
                options->addr = argv[++i];
            } else if (strcmp(arg, "--port") == 0) {
                options->port = argv[++i];
            } else if (strcmp(arg, "--data-dir") == 0) {
                options->data_dir = argv[++i];
            } else if (strcmp(arg, "--spotic-dir") == 0) {
                options->spotic_dir = argv[++i];
            } else if (strcmp(arg, "--client-id") == 0) {
                options->client_id = argv[++i];
            } else if (strcmp(arg, "--redirect-port") == 0) {
                options->redirect_port = argv[++i];
            } else if (strcmp(arg, "--limit") == 0) {
                options->limit = argv[++i];
            } else if (strcmp(arg, "--offset") == 0) {
                options->offset = argv[++i];
            } else if (strcmp(arg, "--after") == 0) {
                options->after = argv[++i];
            } else if (strcmp(arg, "--type") == 0) {
                options->type = argv[++i];
            } else if (spotic_parse_timeout(argv[++i], &options->timeout_ms) != 0) {
                fprintf(stderr, "spotic: invalid --timeout value (expected 1-%u ms)\n",
                        (unsigned)SPOTIC_MAX_TIMEOUT_MS);
                return -1;
            } else {
                options->timeout_given = true;
            }
        } else if (arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "spotic: unknown option: %s\n", arg);
            return -1;
        } else if (options->command == SPOTIC_CLI_NONE) {
            options->command = spotic_lookup_command(arg);
            if (options->command == SPOTIC_CLI_NONE) {
                fprintf(stderr, "spotic: unknown command: %s\n", arg);
                return -1;
            }
        } else if (spotic_takes_argument(options->command) && options->arg == NULL) {
            options->arg = arg;
            options->arg_index = i;
        } else {
            fprintf(stderr, "spotic: unexpected argument: %s\n", arg);
            return -1;
        }
    }
    return 0;
}

/** Rejects options that make no sense for the selected command (never silently ignore them). */
static int spotic_check_option_scope(const spotic_cli_options_t *options)
{
    if (options->force && options->command != SPOTIC_CLI_SOLOIST_DOWNLOAD) {
        fputs("spotic: --force is only valid with soloist-download\n", stderr);
        return -1;
    }
    if (options->use_stdin && options->command != SPOTIC_CLI_SOLOIST_KEY &&
        options->command != SPOTIC_CLI_AUTH_LOGIN) {
        fputs("spotic: --stdin is only valid with soloist-key and auth-login\n", stderr);
        return -1;
    }
    if ((options->client_id != NULL || options->redirect_port != NULL) &&
        options->command != SPOTIC_CLI_AUTH_LOGIN) {
        fputs("spotic: --client-id and --redirect-port are only valid with auth-login\n", stderr);
        return -1;
    }
    if (options->limit != NULL && !spotic_is_browse_command(options->command) &&
        options->command != SPOTIC_CLI_SEARCH) {
        fputs("spotic: --limit is only valid with the Web API list commands and search\n", stderr);
        return -1;
    }
    if (options->offset != NULL &&
        ((!spotic_is_browse_command(options->command) && options->command != SPOTIC_CLI_SEARCH) ||
         options->command == SPOTIC_CLI_ARTISTS)) {
        fputs(options->command == SPOTIC_CLI_ARTISTS
                  ? "spotic: --offset is not valid with artists (it pages with --after)\n"
                  : "spotic: --offset is only valid with the Web API list commands and search\n",
              stderr);
        return -1;
    }
    if (options->after != NULL && options->command != SPOTIC_CLI_ARTISTS) {
        fputs("spotic: --after is only valid with artists\n", stderr);
        return -1;
    }
    if (options->type != NULL && options->command != SPOTIC_CLI_SEARCH) {
        fputs("spotic: --type is only valid with search\n", stderr);
        return -1;
    }
    if (options->json && !spotic_is_browse_command(options->command) && options->command != SPOTIC_CLI_SEARCH &&
        options->command != SPOTIC_CLI_AUTH_STATUS) {
        fputs("spotic: --json is only valid with the Web API list commands, search and auth-status\n", stderr);
        return -1;
    }
    if (spotic_is_drill_command(options->command) && options->arg == NULL) {
        fprintf(stderr, "spotic: missing %s id or URI\n", spotic_drill_entity(options->command));
        return -1;
    }
    if (options->command == SPOTIC_CLI_SEARCH && options->arg == NULL) {
        fputs("spotic: missing search query (quote it: spotic search \"daft punk\")\n", stderr);
        return -1;
    }
    if (options->command == SPOTIC_CLI_SHUFFLE && options->arg == NULL) {
        fputs("spotic: missing shuffle value (expected on or off)\n", stderr);
        return -1;
    }
    if (options->command == SPOTIC_CLI_REPEAT && options->arg == NULL) {
        fputs("spotic: missing repeat mode (expected off, context or track)\n", stderr);
        return -1;
    }
    if ((options->addr != NULL || options->port != NULL) && !spotic_is_playback_command(options->command) &&
        options->command != SPOTIC_CLI_NONE) {
        fputs("spotic: --addr and --port are only valid with play, stop, next, prev, shuffle, repeat and the TUI\n",
              stderr);
        return -1;
    }
    return 0;
}

static int spotic_exit_code_for(int soloist_rc)
{
    switch (soloist_rc) {
    case SOLOIST_OK:
        return SPOTIC_EXIT_OK;
    case SOLOIST_ERR_IO:
        return SPOTIC_EXIT_NETWORK;
    case SOLOIST_ERR_SERVER:
    case SOLOIST_ERR_PROTOCOL:
    default:
        return SPOTIC_EXIT_PROTOCOL;
    }
}

/* --------------------------------------------------------------- playback */

/** Validated values of the playback commands that carry an argument. */
typedef struct {
    bool shuffle_enabled;    /**< `shuffle on|off`. */
    soloist_repeat_t repeat; /**< `repeat off|context|track`. */
} spotic_playback_args_t;

/**
 * Validates the `shuffle` / `repeat` argument before any connection is made.
 * @return 0 on success, -1 (message printed) on an unknown value.
 */
static int spotic_resolve_playback_args(const spotic_cli_options_t *options, spotic_playback_args_t *playback)
{
    memset(playback, 0, sizeof(*playback));
    if (options->command == SPOTIC_CLI_SHUFFLE && !soloist_parse_switch(options->arg, &playback->shuffle_enabled)) {
        fprintf(stderr, "spotic: invalid shuffle value '%s' (expected on or off; true, false, 1 and 0 also work)\n",
                options->arg);
        return -1;
    }
    if (options->command == SPOTIC_CLI_REPEAT && !soloist_parse_repeat(options->arg, &playback->repeat)) {
        fprintf(stderr, "spotic: invalid repeat mode '%s' (expected off, context or track)\n", options->arg);
        return -1;
    }
    return 0;
}

/** Sends the Soloist command(s) behind a playback CLI command. */
static int spotic_send_playback_command(spotic_ws_t *ws, const spotic_cli_options_t *options,
                                        const spotic_playback_args_t *playback, char *err, size_t err_cap)
{
    switch (options->command) {
    case SPOTIC_CLI_PLAY:
        return soloist_execute_command(ws, SOLOIST_CMD_PLAY, options->arg, err, err_cap);
    case SPOTIC_CLI_NEXT:
        return soloist_execute_command(ws, SOLOIST_CMD_SKIP_NEXT, NULL, err, err_cap);
    case SPOTIC_CLI_PREV:
        return soloist_execute_command(ws, SOLOIST_CMD_SKIP_PREV, NULL, err, err_cap);
    case SPOTIC_CLI_SHUFFLE:
        return soloist_execute_toggle(ws, SOLOIST_CMD_SET_SHUFFLE, playback->shuffle_enabled, err, err_cap);
    case SPOTIC_CLI_REPEAT:
        return soloist_set_repeat(ws, playback->repeat, err, err_cap);
    case SPOTIC_CLI_STOP:
    default:
        return soloist_execute_command(ws, SOLOIST_CMD_PAUSE, NULL, err, err_cap);
    }
}

/** Connects to Soloist, checks the login state and runs one playback command. */
static int spotic_run_playback(const spotic_cli_options_t *options, const spotic_playback_args_t *playback,
                               const endpoint_t *endpoint)
{
    spotic_ws_t ws;
    soloist_auth_state_t auth;
    char err_message[256];
    int exit_code = SPOTIC_EXIT_OK;
    int rc = 0;

    memset(&ws, 0, sizeof(ws));
    ws.sock = SPOTIC_INVALID_SOCKET;
    if (ws_connect(&ws, endpoint->addr, endpoint->port, options->timeout_ms) != 0) {
        fprintf(stderr, "spotic: cannot connect to Soloist at ws://%s:%u\n", endpoint->addr,
                (unsigned)endpoint->port);
        return SPOTIC_EXIT_NETWORK;
    }

    rc = soloist_wait_auth_state(&ws, &auth);
    if (rc == SOLOIST_OK) {
        /* Right after a daemon start the stored session is still restoring: do not misreport it. */
        rc = soloist_wait_logged_in(&ws, &auth, SOLOIST_LOGIN_GRACE_MS);
    }
    if (rc != SOLOIST_OK) {
        if (rc == SOLOIST_ERR_IO) {
            fputs("spotic: no response from Soloist (timeout or connection closed)\n", stderr);
        } else {
            fputs("spotic: unexpected reply from Soloist while waiting for auth_state\n", stderr);
        }
        exit_code = spotic_exit_code_for(rc);
        goto cleanup_ws;
    }
    if (!auth.logged_in) {
        fputs("spotic: Soloist is not logged in.\n", stderr);
        soloist_print_pairing_help(stderr, auth.device_name);
        exit_code = SPOTIC_EXIT_PROTOCOL;
        goto cleanup_ws;
    }

    rc = spotic_send_playback_command(&ws, options, playback, err_message, sizeof(err_message));
    if (rc == SOLOIST_ERR_SERVER) {
        fprintf(stderr, "spotic: Soloist error: %s\n",
                (err_message[0] != '\0') ? err_message : "unspecified error");
        exit_code = SPOTIC_EXIT_PROTOCOL;
        goto cleanup_ws;
    }
    if (rc != SOLOIST_OK) {
        if (rc == SOLOIST_ERR_IO) {
            fputs("spotic: no response from Soloist (timeout or connection closed)\n", stderr);
        } else {
            fputs("spotic: unexpected reply from Soloist while waiting for command_result\n",
                  stderr);
        }
        exit_code = spotic_exit_code_for(rc);
        goto cleanup_ws;
    }

    switch (options->command) {
    case SPOTIC_CLI_PLAY:
        if (options->arg != NULL) {
            const char *type = spotic_uri_type(options->arg);

            printf("playing %s (%s)\n", options->arg, (type != NULL) ? type : "unknown");
        } else {
            fputs("resumed playback\n", stdout);
        }
        break;
    case SPOTIC_CLI_NEXT:
        fputs("skipped to the next track\n", stdout);
        break;
    case SPOTIC_CLI_PREV:
        fputs("skipped to the previous track\n", stdout);
        break;
    case SPOTIC_CLI_SHUFFLE:
        printf("shuffle %s\n", playback->shuffle_enabled ? "on" : "off");
        break;
    case SPOTIC_CLI_REPEAT:
        printf("repeat %s\n", soloist_repeat_name(playback->repeat));
        break;
    case SPOTIC_CLI_STOP:
    default:
        fputs("paused playback\n", stdout);
        break;
    }

cleanup_ws:
    ws_close(&ws);
    return exit_code;
}

/** Validated Web API arguments, resolved before any side effect. */
typedef struct {
    spotify_browse_args_t browse;
    spotify_search_args_t search;
    spotify_auth_args_t auth;
    char target_id[SPOTIFY_ID_CAP]; /**< The drill-down entity, reduced to its bare Base62 id. */
} spotic_web_args_t;

/** Parses a bounded decimal option; prints "<name> must be between <min> and <max>" on failure. */
static int spotic_parse_bounded(const char *name, const char *text, unsigned long min, unsigned long max,
                                unsigned long *out)
{
    if (!endpoint_parse_uint(text, max, out) || *out < min) {
        fprintf(stderr, "spotic: %s must be between %lu and %lu\n", name, min, max);
        return -1;
    }
    return 0;
}

/**
 * Resolves the Web API options (limit, offset, cursor, entity, client id, redirect port) with the
 * documented defaults, rejecting anything out of range before any network or filesystem access.
 *
 * @return 0 on success, -1 (message printed) on invalid input.
 */
static int spotic_resolve_web_options(const spotic_cli_options_t *options, spotic_web_args_t *web)
{
    const bool is_artist_albums = options->command == SPOTIC_CLI_ARTIST_ALBUMS;
    unsigned long value = 0UL;

    memset(web, 0, sizeof(*web));
    web->browse.json = options->json;
    web->search.json = options->json;
    web->auth.json = options->json;

    if (options->command == SPOTIC_CLI_SEARCH) {
        web->search.query = options->arg;
        web->search.limit = SPOTIFY_SEARCH_DEFAULT_LIMIT;
        web->search.types = SPOTIFY_SEARCH_ALL_TYPES;
        if (options->limit != NULL) {
            if (spotic_parse_bounded("--limit", options->limit, 1UL, SPOTIFY_SEARCH_MAX_LIMIT, &value) != 0) {
                return -1;
            }
            web->search.limit = (uint32_t)value;
        }
        if (options->offset != NULL) {
            if (spotic_parse_bounded("--offset", options->offset, 0UL, SPOTIFY_SEARCH_MAX_OFFSET, &value) != 0) {
                return -1;
            }
            web->search.offset = (uint32_t)value;
        }
        if (options->type != NULL && !spotify_parse_search_types(options->type, &web->search.types)) {
            fputs("spotic: invalid --type (expected a comma-separated list of track, album, artist, playlist, "
                  "show, episode)\n",
                  stderr);
            return -1;
        }
        if (!spotify_search_query_valid(options->arg)) {
            fprintf(stderr, "spotic: invalid search query (1 to %u bytes, no control characters, not only spaces)\n",
                    (unsigned)SPOTIFY_SEARCH_QUERY_MAX);
            return -1;
        }
    }

    if (spotic_is_browse_command(options->command)) {
        const unsigned long max_limit = is_artist_albums ? SPOTIFY_ARTIST_ALBUMS_MAX_LIMIT : SPOTIFY_MAX_LIMIT;

        web->browse.limit = is_artist_albums ? SPOTIFY_ARTIST_ALBUMS_DEFAULT_LIMIT : SPOTIFY_DEFAULT_LIMIT;
        if (options->limit != NULL) {
            if (spotic_parse_bounded("--limit", options->limit, 1UL, max_limit, &value) != 0) {
                return -1;
            }
            web->browse.limit = (uint32_t)value;
        }
        if (options->offset != NULL) {
            if (spotic_parse_bounded("--offset", options->offset, 0UL, SPOTIFY_MAX_OFFSET, &value) != 0) {
                return -1;
            }
            web->browse.offset = (uint32_t)value;
        }
        if (options->after != NULL) {
            /* An artist id, never a URI: it is placed verbatim into the next request. */
            if (strchr(options->after, ':') != NULL ||
                spotic_extract_entity_id(options->after, "artist", web->target_id, sizeof(web->target_id)) != 0) {
                fputs("spotic: invalid --after cursor (expected an artist id of 1-64 letters and digits)\n", stderr);
                return -1;
            }
            web->browse.after = web->target_id;
        }
        if (spotic_is_drill_command(options->command)) {
            const char *entity = spotic_drill_entity(options->command);

            if (spotic_extract_entity_id(options->arg, entity, web->target_id, sizeof(web->target_id)) != 0) {
                fprintf(stderr,
                        "spotic: invalid %s id or URI '%s'\n"
                        "        expected a Base62 id or spotify:%s:<id>\n",
                        entity, options->arg, entity);
                return -1;
            }
            web->browse.target = web->target_id;
        }
    }

    if (options->command == SPOTIC_CLI_AUTH_LOGIN) {
        const char *env_id = getenv("SPOTIC_CLIENT_ID");
        const char *env_port = getenv("SPOTIC_OAUTH_PORT");

        web->auth.use_stdin = options->use_stdin;
        web->auth.redirect_port = (uint16_t)SPOTIFY_DEFAULT_OAUTH_PORT;
        if (options->client_id != NULL) {
            web->auth.client_id = options->client_id;
            if (!spotify_client_id_valid(options->client_id)) {
                fputs("spotic: invalid --client-id (1 to 128 printable characters, no spaces)\n", stderr);
                return -1;
            }
        } else if (env_id != NULL && env_id[0] != '\0') {
            web->auth.client_id = env_id;
            if (!spotify_client_id_valid(env_id)) {
                fputs("spotic: invalid SPOTIC_CLIENT_ID (1 to 128 printable characters, no spaces)\n", stderr);
                return -1;
            }
        }
        if (options->redirect_port != NULL) {
            if (spotic_parse_bounded("--redirect-port", options->redirect_port, 1024UL, 65535UL, &value) != 0) {
                return -1;
            }
            web->auth.redirect_port = (uint16_t)value;
        } else if (env_port != NULL && env_port[0] != '\0') {
            if (spotic_parse_bounded("SPOTIC_OAUTH_PORT", env_port, 1024UL, 65535UL, &value) != 0) {
                return -1;
            }
            web->auth.redirect_port = (uint16_t)value;
        }
    }
    return 0;
}

/* --------------------------------------------------------------------- TUI */

/** Test hook: run the preflight of the TUI, print its outcome and exit without opening the terminal. */
#define SPOTIC_ENV_PREFLIGHT_ONLY "SPOTIC_TUI_PREFLIGHT_ONLY"

static bool spotic_env_flag(const char *name)
{
    const char *value = getenv(name);

    return value != NULL && value[0] != '\0' && strcmp(value, "0") != 0;
}

/** True when the user chose where Soloist is: --addr / --port or SPOTIC_WS_ADDR / SPOTIC_WS_PORT. */
static bool spotic_endpoint_given(const spotic_cli_options_t *options)
{
    const char *addr = getenv("SPOTIC_WS_ADDR");
    const char *port = getenv("SPOTIC_WS_PORT");

    return options->addr != NULL || options->port != NULL || (addr != NULL && addr[0] != '\0') ||
           (port != NULL && port[0] != '\0');
}

/**
 * Reads SPOTIC_WEB_MIN_GAP_MS (0..TUI_WEB_MIN_GAP_MAX_MS): the pause between two requests of the TUI to Spotify. Unset or
 * empty gives TUI_WEB_MIN_GAP_MS. @return 0, or -1 after printing why the value is refused.
 */
static int spotic_web_min_gap(uint32_t *out)
{
    const char *text = getenv("SPOTIC_WEB_MIN_GAP_MS");
    unsigned long value = 0UL;

    *out = (uint32_t)TUI_WEB_MIN_GAP_MS;
    if (text == NULL || text[0] == '\0') {
        return 0;
    }
    if (spotic_parse_bounded("SPOTIC_WEB_MIN_GAP_MS", text, 0UL, (unsigned long)TUI_WEB_MIN_GAP_MAX_MS, &value) != 0) {
        return -1;
    }
    *out = (uint32_t)value;
    return 0;
}

/** `spotic` without a command: checks, then the interactive UI. Returns the process exit code. */
static int spotic_run_tui(const spotic_cli_options_t *options, const spotic_dirs_t *dirs, bool have_root,
                          bool have_data)
{
    const bool preflight_only = spotic_env_flag(SPOTIC_ENV_PREFLIGHT_ONLY);
    const bool explicit_endpoint = spotic_endpoint_given(options);
    tui_preflight_config_t config;
    tui_preflight_result_t result;
    tui_soloist_config_t worker_config;
    tui_soloist_t worker;
    tui_web_t web;
    spotify_config_t web_config;
    char web_err[SPOTIFY_ERR_CAP];
    tui_app_env_t env;
    uint32_t web_gap_ms;
    int exit_code;

    if (spotic_web_min_gap(&web_gap_ms) != 0) {
        return SPOTIC_EXIT_USAGE;
    }
    if (!preflight_only && !platform_tui_is_tty()) {
        fputs("spotic: interactive terminal required for TUI (run 'spotic --help' for CLI commands)\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }
    if (!have_data || !have_root) { /* the library lives in the spotic directory, with or without an endpoint */
        fputs("spotic: cannot determine the spotic directory: set HOME, SPOTIC_HOME or --spotic-dir\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }

    memset(&config, 0, sizeof(config));
    config.spotic_dir = dirs->root;
    config.data_dir = dirs->data;
    config.have_endpoint = explicit_endpoint;
    config.soloist_timeout_ms = options->timeout_given ? options->timeout_ms : (uint32_t)SPOTIC_STARTUP_TIMEOUT_MS;
    config.web_timeout_ms = options->timeout_given ? options->timeout_ms : (uint32_t)SPOTIC_WEB_TIMEOUT_MS;
    if (explicit_endpoint && spotic_resolve_endpoint(options, dirs->data, &config.endpoint) != 0) {
        return SPOTIC_EXIT_USAGE;
    }

    if (platform_net_init() != 0) {
        fputs("spotic: failed to initialize networking\n", stderr);
        return SPOTIC_EXIT_NETWORK;
    }
    if (http_client_global_init() != 0) {
        fputs("spotic: cannot initialize the HTTPS client\n", stderr);
        platform_net_cleanup();
        return SPOTIC_EXIT_NETWORK;
    }

    exit_code = tui_preflight_run(&config, &result);
    if (exit_code == SPOTIC_EXIT_OK && !result.interrupted) {
        if (preflight_only) {
            printf("preflight ok: Soloist at ws://%s:%u (%s)\n", result.endpoint.addr, (unsigned)result.endpoint.port,
                   result.owns_soloist ? "started by spotic" : "already running");
            (void)fflush(stdout);
        } else {
            memset(&worker_config, 0, sizeof(worker_config));
            worker_config.endpoint = result.endpoint;
            worker_config.timeout_ms = config.soloist_timeout_ms;
            if (!explicit_endpoint) {
                (void)snprintf(worker_config.data_dir, sizeof(worker_config.data_dir), "%s", dirs->data);
            }
            web_err[0] = '\0';
            if (spotify_config_init(&web_config, dirs->data, config.web_timeout_ms, web_err, sizeof(web_err)) !=
                SPOTIFY_OK) {
                fprintf(stderr, "spotic: %s\n", web_err);
                exit_code = SPOTIC_EXIT_USAGE;
            } else if (tui_soloist_start(&worker, &worker_config) != 0) {
                fputs("spotic: cannot start the Soloist session thread\n", stderr);
                exit_code = SPOTIC_EXIT_PROTOCOL;
            } else if (tui_web_start(&web, &web_config, web_gap_ms) != 0) {
                fputs("spotic: cannot start the Web API thread\n", stderr);
                tui_soloist_stop(&worker);
                exit_code = SPOTIC_EXIT_PROTOCOL;
            } else {
                env.worker = &worker;
                env.web = &web;
                env.supervisor = result.owns_soloist ? &result.supervisor : NULL;
                env.library = &result.library; /* moved into the UI */
                env.spotic_dir = dirs->root;
                exit_code = tui_app_run(&env);
                tui_soloist_stop(&worker);
                tui_web_stop(&web); /* aborts a request in flight; the credentials are wiped by the thread */
            }
        }
        tui_preflight_release(&result);
    }
    platform_stop_signals_done(); /* Windows waits for this when the console window is closed */
    http_client_global_cleanup();
    platform_net_cleanup();
    return exit_code;
}

/* -------------------------------------------------------------------- main */

int main(int argc, char **argv)
{
    spotic_cli_options_t options;
    spotic_dirs_t dirs;
    spotic_web_args_t web;
    spotic_playback_args_t playback;
    endpoint_t endpoint;
    char query_utf8[SPOTIFY_SEARCH_QUERY_MAX * 4U + 8U];
    const char *download_url = NULL;
    bool have_root = false;
    bool have_data = false;
    bool http_ready = false;
    unsigned console_codepage = 0U;
    uint32_t timeout_ms;
    int exit_code = SPOTIC_EXIT_OK;

    if (spotic_parse_args(argc, argv, &options) != 0) {
        fputs("Run 'spotic --help' for usage.\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }
    if (options.show_help) {
        spotic_print_usage(stdout);
        return SPOTIC_EXIT_OK;
    }
    if (options.show_version) {
        printf("spotic %s\n", SPOTIC_VERSION);
        return SPOTIC_EXIT_OK;
    }
    if (spotic_check_option_scope(&options) != 0) {
        return SPOTIC_EXIT_USAGE;
    }

    /* Validate untrusted URIs before touching the network. */
    if (options.command == SPOTIC_CLI_PLAY && options.arg != NULL && spotic_validate_uri(options.arg) != 0) {
        fprintf(stderr,
                "spotic: invalid Spotify URI '%s'\n"
                "        expected canonical form: spotify:track|album|playlist|episode|artist:<Base62 id>\n"
                "        or radio station form:   spotify:station:artist|track:<Base62 id>\n",
                options.arg);
        return SPOTIC_EXIT_USAGE;
    }
    if (options.command == SPOTIC_CLI_SEARCH) {
        /* The query goes to a Unicode service: take it from the wide command line, not from the ANSI argv. */
        if (platform_arg_utf8(argc, argv, options.arg_index, query_utf8, sizeof(query_utf8)) != 0) {
            fprintf(stderr, "spotic: invalid search query (1 to %u bytes, no control characters, not only spaces)\n",
                    (unsigned)SPOTIFY_SEARCH_QUERY_MAX);
            return SPOTIC_EXIT_USAGE;
        }
        options.arg = query_utf8;
    }
    if (spotic_resolve_playback_args(&options, &playback) != 0) {
        return SPOTIC_EXIT_USAGE;
    }
    if (spotic_resolve_web_options(&options, &web) != 0) {
        return SPOTIC_EXIT_USAGE;
    }
    if (spotic_resolve_dirs(&options, &dirs, &have_root, &have_data) != 0) {
        return SPOTIC_EXIT_USAGE;
    }
    if (options.command == SPOTIC_CLI_NONE) {
        return spotic_run_tui(&options, &dirs, have_root, have_data);
    }

    timeout_ms = options.timeout_ms;
    if (!options.timeout_given) {
        if (options.command == SPOTIC_CLI_SOLOIST_START || options.command == SPOTIC_CLI_RUN) {
            timeout_ms = (uint32_t)SPOTIC_STARTUP_TIMEOUT_MS;
        } else if (options.command == SPOTIC_CLI_AUTH_LOGIN) {
            timeout_ms = (uint32_t)SPOTIC_LOGIN_TIMEOUT_MS;
        } else if (spotic_is_web_command(options.command)) {
            timeout_ms = (uint32_t)SPOTIC_WEB_TIMEOUT_MS;
        }
    }
    web.browse.data_dir = dirs.data;
    web.browse.timeout_ms = timeout_ms;
    web.search.data_dir = dirs.data;
    web.search.timeout_ms = timeout_ms;
    web.auth.data_dir = dirs.data;
    web.auth.timeout_ms = timeout_ms;

    if (spotic_is_playback_command(options.command)) {
        if (spotic_resolve_endpoint(&options, have_data ? dirs.data : NULL, &endpoint) != 0) {
            return SPOTIC_EXIT_USAGE;
        }
        /* Provision Soloist's working directories. Done only once the arguments
         * are known to be valid, so a rejected command leaves no side effects.
         * A failure is just a warning: an explicit endpoint works without them. */
        if (have_root) {
            spotic_ensure_dirs(&dirs);
        } else if (options.data_dir == NULL) {
            fputs("spotic: warning: cannot determine the home directory (expected ~/.spotic)\n",
                  stderr);
        }
    } else if (!have_root || !have_data) {
        fputs("spotic: cannot determine the spotic directory: set HOME, SPOTIC_HOME or "
              "--spotic-dir\n",
              stderr);
        return SPOTIC_EXIT_USAGE;
    }

    if (options.command == SPOTIC_CLI_SOLOIST_DOWNLOAD) {
        download_url = getenv("SPOTIC_SOLOIST_DOWNLOAD_URL");
        if (download_url != NULL && download_url[0] == '\0') {
            download_url = NULL;
        }
    }

    if (platform_net_init() != 0) {
        fputs("spotic: failed to initialize networking\n", stderr);
        return SPOTIC_EXIT_NETWORK;
    }
    /* Only the commands that talk HTTPS pay for libcurl's (and the TLS stack's) start-up. */
    if (options.command == SPOTIC_CLI_AUTH_LOGIN || options.command == SPOTIC_CLI_SEARCH ||
        spotic_is_browse_command(options.command)) {
        if (http_client_global_init() != 0) {
            fputs("spotic: cannot initialize the HTTPS client\n", stderr);
            platform_net_cleanup();
            return SPOTIC_EXIT_NETWORK;
        }
        http_ready = true;
    }
    if (spotic_is_web_command(options.command)) {
        console_codepage = platform_console_set_utf8(); /* names and titles are UTF-8 */
    }

    switch (options.command) {
    case SPOTIC_CLI_PLAY:
    case SPOTIC_CLI_STOP:
    case SPOTIC_CLI_NEXT:
    case SPOTIC_CLI_PREV:
    case SPOTIC_CLI_SHUFFLE:
    case SPOTIC_CLI_REPEAT:
        exit_code = spotic_run_playback(&options, &playback, &endpoint);
        break;
    case SPOTIC_CLI_SOLOIST_DOWNLOAD:
        exit_code = soloist_cmd_download(dirs.root, options.force, download_url);
        break;
    case SPOTIC_CLI_SOLOIST_KEY:
        exit_code = soloist_cmd_setup_key(dirs.root, dirs.data, options.use_stdin);
        break;
    case SPOTIC_CLI_SOLOIST_START:
        exit_code = soloist_cmd_start(dirs.root, dirs.data, timeout_ms);
        break;
    case SPOTIC_CLI_SOLOIST_STOP:
        exit_code = soloist_cmd_stop(dirs.root, dirs.data);
        break;
    case SPOTIC_CLI_SOLOIST_STATUS:
        exit_code = soloist_cmd_status(dirs.root, dirs.data, timeout_ms);
        break;
    case SPOTIC_CLI_RUN:
        exit_code = soloist_cmd_run(dirs.root, dirs.data, timeout_ms);
        break;
    case SPOTIC_CLI_AUTH_LOGIN:
        exit_code = spotify_cmd_auth_login(&web.auth);
        break;
    case SPOTIC_CLI_AUTH_STATUS:
        exit_code = spotify_cmd_auth_status(&web.auth);
        break;
    case SPOTIC_CLI_AUTH_LOGOUT:
        exit_code = spotify_cmd_auth_logout(&web.auth);
        break;
    case SPOTIC_CLI_ALBUMS:
        exit_code = spotify_cmd_albums(&web.browse);
        break;
    case SPOTIC_CLI_PLAYLISTS:
        exit_code = spotify_cmd_playlists(&web.browse);
        break;
    case SPOTIC_CLI_ARTISTS:
        exit_code = spotify_cmd_artists(&web.browse);
        break;
    case SPOTIC_CLI_SHOWS:
        exit_code = spotify_cmd_shows(&web.browse);
        break;
    case SPOTIC_CLI_ALBUM_TRACKS:
        exit_code = spotify_cmd_album_tracks(&web.browse);
        break;
    case SPOTIC_CLI_PLAYLIST_ITEMS:
        exit_code = spotify_cmd_playlist_items(&web.browse);
        break;
    case SPOTIC_CLI_ARTIST_ALBUMS:
        exit_code = spotify_cmd_artist_albums(&web.browse);
        break;
    case SPOTIC_CLI_SHOW_EPISODES:
        exit_code = spotify_cmd_show_episodes(&web.browse);
        break;
    case SPOTIC_CLI_SEARCH:
        exit_code = spotify_cmd_search(&web.search);
        break;
    case SPOTIC_CLI_NONE:
    default:
        exit_code = SPOTIC_EXIT_USAGE;
        break;
    }

    platform_console_restore(console_codepage);
    if (http_ready) {
        http_client_global_cleanup();
    }
    platform_net_cleanup();
    return exit_code;
}
