/** @file main.c
 *  @brief spotic CLI entry point: argument parsing, endpoint discovery, dispatch.
 */

#include "platform.h"
#include "soloist_proto.h"
#include "uri_parser.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPOTIC_VERSION "0.1.0"

#define SPOTIC_DEFAULT_ADDR "127.0.0.1"
#define SPOTIC_DEFAULT_PORT 9090U
#define SPOTIC_DEFAULT_TIMEOUT_MS 3000U
#define SPOTIC_MAX_TIMEOUT_MS 600000U
#define SPOTIC_MAX_ADDR_LEN 253U
#define SPOTIC_ENDPOINT_FILE_CAP 256U
#define SPOTIC_PATH_CAP 512U

/** Process exit codes (documented in README / spec section 4.3). */
#define SPOTIC_EXIT_OK 0
#define SPOTIC_EXIT_USAGE 1
#define SPOTIC_EXIT_NETWORK 2
#define SPOTIC_EXIT_PROTOCOL 3

typedef enum {
    SPOTIC_CLI_NONE = 0,
    SPOTIC_CLI_PLAY,
    SPOTIC_CLI_STOP
} spotic_cli_command_t;

typedef struct {
    spotic_cli_command_t command;
    const char *uri;      /**< Optional play target (validated later). */
    const char *addr;     /**< --addr value, NULL when absent. */
    const char *port;     /**< --port value, NULL when absent. */
    const char *data_dir; /**< --data-dir value, NULL when absent. */
    uint32_t timeout_ms;
    bool show_help;
    bool show_version;
} spotic_cli_options_t;

typedef struct {
    char addr[SPOTIC_MAX_ADDR_LEN + 1U];
    uint16_t port;
} spotic_endpoint_t;

/** Soloist working directories provisioned under the user's home directory. */
typedef struct {
    char data[SPOTIC_PATH_CAP];
    char cache[SPOTIC_PATH_CAP];
} spotic_home_dirs_t;

/* ----------------------------------------------------------------- helpers */

static void spotic_print_usage(FILE *stream)
{
    fprintf(stream,
            "Usage: spotic [OPTIONS] <COMMAND> [ARG]\n"
            "\n"
            "Commands:\n"
            "  play [URI]        Start playing a canonical Spotify URI (spotify:<type>:<id>),\n"
            "                    or resume playback if no argument is provided.\n"
            "  stop              Pause/stop current playback.\n"
            "\n"
            "Options:\n"
            "  --addr <IP>       Soloist WebSocket bind address (default: 127.0.0.1)\n"
            "  --port <PORT>     Soloist WebSocket port (default: 9090)\n"
            "  --data-dir <DIR>  Soloist data directory for ws.addr / ws.port discovery\n"
            "  --timeout <MS>    Socket I/O timeout in milliseconds (default: 3000)\n"
            "  -h, --help        Show this help message and exit\n"
            "  -v, --version     Show version information and exit\n");
}

static bool spotic_is_digit(char c)
{
    return c >= '0' && c <= '9';
}

/** Strict unsigned parser: digits only, no sign, no whitespace, bounded. */
static bool spotic_parse_uint(const char *text, unsigned long max_value,
                              unsigned long *out_value)
{
    unsigned long value = 0UL;
    size_t i;

    if (text == NULL || text[0] == '\0' || out_value == NULL) {
        return false;
    }
    for (i = 0U; text[i] != '\0'; ++i) {
        if (!spotic_is_digit(text[i])) {
            return false;
        }
        value = (value * 10UL) + (unsigned long)(text[i] - '0');
        if (value > max_value) {
            return false;
        }
    }
    *out_value = value;
    return true;
}

/**
 * Accepts a hostname / IPv4 / IPv6 literal: letters, digits, '.', ':', '-'.
 * This blocks whitespace, quotes, newlines and other injection vectors before
 * the value reaches getaddrinfo() or the HTTP Host header.
 */
static bool spotic_validate_addr(const char *addr)
{
    size_t i;
    size_t len;

    if (addr == NULL) {
        return false;
    }
    len = strlen(addr);
    if (len == 0U || len > (size_t)SPOTIC_MAX_ADDR_LEN) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        const char c = addr[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || spotic_is_digit(c) ||
              c == '.' || c == ':' || c == '-')) {
            return false;
        }
    }
    return true;
}

/**
 * ws.addr holds Soloist's *bind* address. A wildcard bind (0.0.0.0 / ::) is not
 * a valid destination on every OS (connect() to 0.0.0.0 fails on Windows), so
 * map it to the matching loopback address.
 */
static void spotic_map_wildcard_addr(char *addr, size_t cap)
{
    const char *loopback = NULL;

    if (strcmp(addr, "0.0.0.0") == 0) {
        loopback = "127.0.0.1";
    } else if (strcmp(addr, "::") == 0) {
        loopback = "::1";
    }
    if (loopback != NULL && strlen(loopback) < cap) {
        memcpy(addr, loopback, strlen(loopback) + 1U);
    }
}

static bool spotic_validate_port(const char *text, uint16_t *out_port)
{
    unsigned long value = 0UL;

    if (!spotic_parse_uint(text, 65535UL, &value) || value == 0UL) {
        return false;
    }
    *out_port = (uint16_t)value;
    return true;
}

static bool spotic_join_path(char *out, size_t cap, const char *base, const char *suffix)
{
    size_t base_len;
    int written;

    if (out == NULL || base == NULL || suffix == NULL) {
        return false;
    }
    base_len = strlen(base);
    if (base_len == 0U) {
        return false;
    }
    /* Avoid a doubled separator when the caller already ended with one. */
    if (base[base_len - 1U] == '/' || base[base_len - 1U] == '\\') {
        written = snprintf(out, cap, "%s%s", base, suffix);
    } else {
        written = snprintf(out, cap, "%s/%s", base, suffix);
    }
    return written > 0 && (size_t)written < cap;
}

/**
 * Resolves the user's home directory and derives the Soloist working folders
 * `~/.spotic/data` and `~/.spotic/cache`.
 *
 * @return true when both paths fit in `dirs`, false when no home is available.
 */
static bool spotic_resolve_home_dirs(spotic_home_dirs_t *dirs)
{
#if defined(_WIN32)
    /* USERPROFILE is authoritative for native Windows programs. HOME is only a
     * fallback: under MSYS/Git Bash it can hold a POSIX-style path ("/c/Users/x")
     * that Win32 file APIs would resolve relative to the current drive. */
    const char *home = getenv("USERPROFILE");

    if (home == NULL || home[0] == '\0') {
        home = getenv("HOME");
    }
#else
    const char *home = getenv("HOME");
#endif

    if (home == NULL || home[0] == '\0') {
        return false;
    }
    if (!spotic_join_path(dirs->data, sizeof(dirs->data), home, ".spotic/data")) {
        return false;
    }
    return spotic_join_path(dirs->cache, sizeof(dirs->cache), home, ".spotic/cache");
}

/**
 * Creates the Soloist working directories when missing. Failures are reported as
 * warnings: an explicitly configured endpoint can still work without them.
 */
static void spotic_ensure_home_dirs(const spotic_home_dirs_t *dirs)
{
    if (platform_ensure_dir(dirs->data) != 0) {
        fprintf(stderr, "spotic: warning: cannot create %s\n", dirs->data);
    }
    if (platform_ensure_dir(dirs->cache) != 0) {
        fprintf(stderr, "spotic: warning: cannot create %s\n", dirs->cache);
    }
}

/** Trims leading/trailing ASCII whitespace in place and returns the new start. */
static char *spotic_trim(char *text)
{
    size_t len;

    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
        ++text;
    }
    len = strlen(text);
    while (len > 0U) {
        const char last = text[len - 1U];

        if (last == ' ' || last == '\t' || last == '\r' || last == '\n') {
            text[len - 1U] = '\0';
            --len;
        } else {
            break;
        }
    }
    return text;
}

/**
 * Reads a single-line discovery file.
 * @return 0 when the value was read, 1 when the file is absent, -1 on I/O error.
 */
static int spotic_read_endpoint_file(const char *path, char *out, size_t cap)
{
    char buffer[SPOTIC_ENDPOINT_FILE_CAP];
    size_t len = 0U;
    const int rc = platform_read_file(path, buffer, sizeof(buffer) - 1U, &len);
    char *trimmed = NULL;

    if (rc != 0) {
        return (rc == 1) ? 1 : -1;
    }
    buffer[len] = '\0';
    trimmed = spotic_trim(buffer);
    if (trimmed[0] == '\0' || strlen(trimmed) >= cap) {
        return -1;
    }
    memcpy(out, trimmed, strlen(trimmed) + 1U);
    return 0;
}

static bool spotic_resolve_data_dir(const spotic_cli_options_t *options,
                                    const spotic_home_dirs_t *home_dirs, bool have_home,
                                    char *out, size_t cap)
{
    const char *env_dir = NULL;

    if (options->data_dir != NULL) {
        if (strlen(options->data_dir) >= cap) {
            return false;
        }
        (void)snprintf(out, cap, "%s", options->data_dir);
        return true;
    }
    env_dir = getenv("SPOTIC_SOLOIST_DATA_DIR");
    if (env_dir != NULL && env_dir[0] != '\0') {
        if (strlen(env_dir) >= cap) {
            return false;
        }
        (void)snprintf(out, cap, "%s", env_dir);
        return true;
    }
    if (!have_home) {
        return false;
    }
    if (strlen(home_dirs->data) >= cap) {
        return false;
    }
    (void)snprintf(out, cap, "%s", home_dirs->data);
    return true;
}

/**
 * Resolves (addr, port) with the precedence: CLI flag > environment > discovery
 * files > built-in default. Each field is resolved independently.
 *
 * @return 0 on success, -1 on invalid input/endpoint.
 */
static int spotic_resolve_endpoint(const spotic_cli_options_t *options,
                                   const spotic_home_dirs_t *home_dirs, bool have_home,
                                   spotic_endpoint_t *endpoint)
{
    char data_dir[SPOTIC_PATH_CAP];
    bool have_data_dir;
    const char *env_addr = NULL;
    const char *env_port = NULL;

    memset(endpoint, 0, sizeof(*endpoint));
    have_data_dir = spotic_resolve_data_dir(options, home_dirs, have_home, data_dir,
                                            sizeof(data_dir));

    if (options->addr != NULL) {
        if (strlen(options->addr) > (size_t)SPOTIC_MAX_ADDR_LEN) {
            fprintf(stderr, "spotic: --addr is too long\n");
            return -1;
        }
        if (options->addr[0] == '\0') {
            /* An explicit empty value must not silently fall back to the default. */
            fprintf(stderr, "spotic: invalid endpoint address: (empty)\n");
            return -1;
        }
        (void)snprintf(endpoint->addr, sizeof(endpoint->addr), "%s", options->addr);
    } else if ((env_addr = getenv("SPOTIC_WS_ADDR")) != NULL && env_addr[0] != '\0') {
        if (strlen(env_addr) > (size_t)SPOTIC_MAX_ADDR_LEN) {
            fprintf(stderr, "spotic: SPOTIC_WS_ADDR is too long\n");
            return -1;
        }
        (void)snprintf(endpoint->addr, sizeof(endpoint->addr), "%s", env_addr);
    } else if (have_data_dir) {
        char path[SPOTIC_PATH_CAP];
        char value[SPOTIC_MAX_ADDR_LEN + 1U];
        int rc;

        if (!spotic_join_path(path, sizeof(path), data_dir, "ws.addr")) {
            fprintf(stderr, "spotic: data directory path is too long\n");
            return -1;
        }
        rc = spotic_read_endpoint_file(path, value, sizeof(value));
        if (rc < 0) {
            fprintf(stderr, "spotic: cannot read %s\n", path);
            return -1;
        }
        if (rc == 0) {
            if (!spotic_validate_addr(value)) {
                fprintf(stderr, "spotic: invalid address in %s\n", path);
                return -1;
            }
            (void)snprintf(endpoint->addr, sizeof(endpoint->addr), "%s", value);
        }
    }

    if (endpoint->addr[0] == '\0') {
        (void)snprintf(endpoint->addr, sizeof(endpoint->addr), "%s", SPOTIC_DEFAULT_ADDR);
    }
    if (!spotic_validate_addr(endpoint->addr)) {
        fprintf(stderr, "spotic: invalid endpoint address: %s\n", endpoint->addr);
        return -1;
    }
    spotic_map_wildcard_addr(endpoint->addr, sizeof(endpoint->addr));

    if (options->port != NULL) {
        if (!spotic_validate_port(options->port, &endpoint->port)) {
            fprintf(stderr, "spotic: invalid --port value (expected 1-65535)\n");
            return -1;
        }
    } else if ((env_port = getenv("SPOTIC_WS_PORT")) != NULL && env_port[0] != '\0') {
        if (!spotic_validate_port(env_port, &endpoint->port)) {
            fprintf(stderr, "spotic: invalid SPOTIC_WS_PORT value (expected 1-65535)\n");
            return -1;
        }
    } else if (have_data_dir) {
        char path[SPOTIC_PATH_CAP];
        char value[SPOTIC_ENDPOINT_FILE_CAP];
        int rc;

        if (!spotic_join_path(path, sizeof(path), data_dir, "ws.port")) {
            fprintf(stderr, "spotic: data directory path is too long\n");
            return -1;
        }
        rc = spotic_read_endpoint_file(path, value, sizeof(value));
        if (rc < 0) {
            fprintf(stderr, "spotic: cannot read %s\n", path);
            return -1;
        }
        if (rc == 0 && !spotic_validate_port(value, &endpoint->port)) {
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

    if (text == NULL || !spotic_parse_uint(text, (unsigned long)SPOTIC_MAX_TIMEOUT_MS, &value) ||
        value == 0UL) {
        return -1;
    }
    *out_timeout = (uint32_t)value;
    return 0;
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
        } else if (strcmp(arg, "--addr") == 0 || strcmp(arg, "--port") == 0 ||
                   strcmp(arg, "--data-dir") == 0 || strcmp(arg, "--timeout") == 0) {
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
            } else if (spotic_parse_timeout(argv[++i], &options->timeout_ms) != 0) {
                fprintf(stderr, "spotic: invalid --timeout value (expected 1-%u ms)\n",
                        (unsigned)SPOTIC_MAX_TIMEOUT_MS);
                return -1;
            }
        } else if (arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "spotic: unknown option: %s\n", arg);
            return -1;
        } else if (options->command == SPOTIC_CLI_NONE) {
            if (strcmp(arg, "play") == 0) {
                options->command = SPOTIC_CLI_PLAY;
            } else if (strcmp(arg, "stop") == 0) {
                options->command = SPOTIC_CLI_STOP;
            } else {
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

/* -------------------------------------------------------------------- main */

int main(int argc, char **argv)
{
    spotic_cli_options_t options;
    spotic_endpoint_t endpoint;
    spotic_home_dirs_t home_dirs;
    spotic_ws_t ws;
    soloist_auth_state_t auth;
    char err_message[256];
    bool have_home = false;
    int exit_code = SPOTIC_EXIT_OK;
    int rc = 0;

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

    /* Validate untrusted URIs before touching the network. */
    if (options.uri != NULL && spotic_validate_uri(options.uri) != 0) {
        fprintf(stderr,
                "spotic: invalid Spotify URI '%s'\n"
                "        expected canonical form: spotify:track|album|playlist|episode:<Base62 id>\n",
                options.uri);
        return SPOTIC_EXIT_USAGE;
    }

    have_home = spotic_resolve_home_dirs(&home_dirs);
    if (spotic_resolve_endpoint(&options, &home_dirs, have_home, &endpoint) != 0) {
        return SPOTIC_EXIT_USAGE;
    }

    /* Provision Soloist's working directories under ~/.spotic. Done only once
     * the arguments are known to be valid, so a rejected command leaves no
     * side effects. A failure is just a warning: an explicit endpoint still
     * works without these folders. */
    if (have_home) {
        spotic_ensure_home_dirs(&home_dirs);
    } else if (options.data_dir == NULL) {
        fputs("spotic: warning: cannot determine the home directory (expected ~/.spotic)\n",
              stderr);
    }

    if (platform_net_init() != 0) {
        fputs("spotic: failed to initialize networking\n", stderr);
        return SPOTIC_EXIT_NETWORK;
    }

    memset(&ws, 0, sizeof(ws));
    ws.sock = SPOTIC_INVALID_SOCKET;
    if (ws_connect(&ws, endpoint.addr, endpoint.port, options.timeout_ms) != 0) {
        fprintf(stderr, "spotic: cannot connect to Soloist at ws://%s:%u\n",
                endpoint.addr, (unsigned)endpoint.port);
        exit_code = SPOTIC_EXIT_NETWORK;
        goto cleanup_net;
    }

    rc = soloist_wait_auth_state(&ws, &auth);
    if (rc != SOLOIST_OK) {
        if (rc == SOLOIST_ERR_IO) {
            fputs("spotic: no response from Soloist (timeout or connection closed)\n", stderr);
        } else {
            fputs("spotic: unexpected reply from Soloist while waiting for auth_state\n",
                  stderr);
        }
        exit_code = spotic_exit_code_for(rc);
        goto cleanup_ws;
    }
    if (!auth.logged_in) {
        fputs("spotic: Soloist is not logged in.\n"
              "        Pair Soloist with the Spotify app first, then retry.\n",
              stderr);
        exit_code = SPOTIC_EXIT_PROTOCOL;
        goto cleanup_ws;
    }

    rc = soloist_execute_command(&ws,
                                 (options.command == SPOTIC_CLI_PLAY) ? SOLOIST_CMD_PLAY
                                                                     : SOLOIST_CMD_PAUSE,
                                 options.uri, err_message, sizeof(err_message));
    if (rc == SOLOIST_ERR_SERVER) {
        fprintf(stderr, "spotic: Soloist error: %s\n",
                (err_message[0] != '\0') ? err_message : "unspecified error");
        exit_code = SPOTIC_EXIT_PROTOCOL;
        goto cleanup_ws;
    }
    if (rc != SOLOIST_OK) {
        if (rc == SOLOIST_ERR_IO) {
            fputs("spotic: no response from Soloist (timeout or connection closed)\n",
                  stderr);
        } else {
            fputs("spotic: unexpected reply from Soloist while waiting for command_result\n",
                  stderr);
        }
        exit_code = spotic_exit_code_for(rc);
        goto cleanup_ws;
    }

    if (options.command == SPOTIC_CLI_PLAY) {
        if (options.uri != NULL) {
            const char *type = spotic_uri_type(options.uri);

            printf("playing %s (%s)\n", options.uri, (type != NULL) ? type : "unknown");
        } else {
            fputs("resumed playback\n", stdout);
        }
    } else {
        fputs("paused playback\n", stdout);
    }
    exit_code = SPOTIC_EXIT_OK;

cleanup_ws:
    ws_close(&ws);
cleanup_net:
    platform_net_cleanup();
    return exit_code;
}
