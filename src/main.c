/** @file main.c
 *  @brief spotic CLI entry point: argument parsing, path/endpoint resolution, dispatch.
 */

#include "endpoint.h"
#include "exit_codes.h"
#include "platform.h"
#include "soloist_install.h"
#include "soloist_proc.h"
#include "soloist_proto.h"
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

typedef enum {
    SPOTIC_CLI_NONE = 0,
    SPOTIC_CLI_PLAY,
    SPOTIC_CLI_STOP,
    SPOTIC_CLI_SOLOIST_DOWNLOAD,
    SPOTIC_CLI_SOLOIST_KEY,
    SPOTIC_CLI_SOLOIST_START,
    SPOTIC_CLI_SOLOIST_STOP,
    SPOTIC_CLI_SOLOIST_STATUS,
    SPOTIC_CLI_RUN
} spotic_cli_command_t;

typedef struct {
    spotic_cli_command_t command;
    const char *uri;        /**< Optional play target (validated later). */
    const char *spotic_dir; /**< --spotic-dir value, NULL when absent. */
    const char *addr;       /**< --addr value, NULL when absent. */
    const char *port;       /**< --port value, NULL when absent. */
    const char *data_dir;   /**< --data-dir value, NULL when absent. */
    uint32_t timeout_ms;
    bool timeout_given;
    bool force;     /**< --force (soloist-download). */
    bool use_stdin; /**< --stdin (soloist-key). */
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
            "Usage: spotic [OPTIONS] <COMMAND> [ARG]\n"
            "\n"
            "Playback commands (need a running Soloist):\n"
            "  play [URI]          Play a canonical Spotify URI (spotify:<type>:<id>),\n"
            "                      or resume playback if no argument is provided.\n"
            "  stop                Pause playback (the Soloist daemon keeps running).\n"
            "\n"
            "Soloist provisioning and lifecycle commands:\n"
            "  soloist-download    Download and install the official Soloist binary.\n"
            "  soloist-key         Configure the Soloist API key (read without echo).\n"
            "  soloist-start       Start Soloist as a background daemon.\n"
            "  soloist-stop        Stop the background Soloist daemon.\n"
            "  soloist-status      Show binary, daemon and session status.\n"
            "  run                 Run Soloist in the foreground; it is stopped when spotic exits.\n"
            "\n"
            "Command options:\n"
            "  --force             (soloist-download) Re-download even if already installed.\n"
            "  --stdin             (soloist-key) Read the key from stdin without a terminal prompt.\n"
            "\n"
            "Global options:\n"
            "  --spotic-dir <DIR>  Base directory for binary, data, cache and log\n"
            "                      (default: $SPOTIC_HOME or ~/.spotic)\n"
            "  --addr <IP>         (play, stop) Soloist WebSocket address (default: 127.0.0.1)\n"
            "  --port <PORT>       (play, stop) Soloist WebSocket port (default: 9090)\n"
            "  --data-dir <DIR>    Soloist data directory (default: <spotic-dir>/data)\n"
            "  --timeout <MS>      Network/startup timeout in milliseconds\n"
            "                      (default: 3000; 5000 for soloist-start and run)\n"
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
    };
    size_t i;

    for (i = 0U; i < sizeof(table) / sizeof(table[0]); ++i) {
        if (strcmp(name, table[i].name) == 0) {
            return table[i].command;
        }
    }
    return SPOTIC_CLI_NONE;
}

static bool spotic_is_playback_command(spotic_cli_command_t command)
{
    return command == SPOTIC_CLI_PLAY || command == SPOTIC_CLI_STOP;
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
        } else if (strcmp(arg, "--addr") == 0 || strcmp(arg, "--port") == 0 ||
                   strcmp(arg, "--data-dir") == 0 || strcmp(arg, "--spotic-dir") == 0 ||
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
        } else if (options->command == SPOTIC_CLI_PLAY && options->uri == NULL) {
            options->uri = arg;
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
    if (options->use_stdin && options->command != SPOTIC_CLI_SOLOIST_KEY) {
        fputs("spotic: --stdin is only valid with soloist-key\n", stderr);
        return -1;
    }
    if ((options->addr != NULL || options->port != NULL) &&
        !spotic_is_playback_command(options->command)) {
        fputs("spotic: --addr and --port are only valid with play and stop\n", stderr);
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

/** Connects to Soloist, checks the login state and runs `play` / `pause`. */
static int spotic_run_playback(const spotic_cli_options_t *options, const endpoint_t *endpoint)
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

    rc = soloist_execute_command(&ws,
                                 (options->command == SPOTIC_CLI_PLAY) ? SOLOIST_CMD_PLAY
                                                                      : SOLOIST_CMD_PAUSE,
                                 options->uri, err_message, sizeof(err_message));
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

    if (options->command == SPOTIC_CLI_PLAY) {
        if (options->uri != NULL) {
            const char *type = spotic_uri_type(options->uri);

            printf("playing %s (%s)\n", options->uri, (type != NULL) ? type : "unknown");
        } else {
            fputs("resumed playback\n", stdout);
        }
    } else {
        fputs("paused playback\n", stdout);
    }

cleanup_ws:
    ws_close(&ws);
    return exit_code;
}

/* -------------------------------------------------------------------- main */

int main(int argc, char **argv)
{
    spotic_cli_options_t options;
    spotic_dirs_t dirs;
    endpoint_t endpoint;
    const char *download_url = NULL;
    bool have_root = false;
    bool have_data = false;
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
    if (options.command == SPOTIC_CLI_NONE) {
        fputs("spotic: missing command\n", stderr);
        spotic_print_usage(stderr);
        return SPOTIC_EXIT_USAGE;
    }
    if (spotic_check_option_scope(&options) != 0) {
        return SPOTIC_EXIT_USAGE;
    }

    /* Validate untrusted URIs before touching the network. */
    if (options.uri != NULL && spotic_validate_uri(options.uri) != 0) {
        fprintf(stderr,
                "spotic: invalid Spotify URI '%s'\n"
                "        expected canonical form: spotify:track|album|playlist|episode:<Base62 id>\n",
                options.uri);
        return SPOTIC_EXIT_USAGE;
    }
    if (spotic_resolve_dirs(&options, &dirs, &have_root, &have_data) != 0) {
        return SPOTIC_EXIT_USAGE;
    }

    timeout_ms = options.timeout_ms;
    if (!options.timeout_given &&
        (options.command == SPOTIC_CLI_SOLOIST_START || options.command == SPOTIC_CLI_RUN)) {
        timeout_ms = (uint32_t)SPOTIC_STARTUP_TIMEOUT_MS;
    }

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

    switch (options.command) {
    case SPOTIC_CLI_PLAY:
    case SPOTIC_CLI_STOP:
        exit_code = spotic_run_playback(&options, &endpoint);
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
    case SPOTIC_CLI_NONE:
    default:
        exit_code = SPOTIC_EXIT_USAGE;
        break;
    }

    platform_net_cleanup();
    return exit_code;
}
