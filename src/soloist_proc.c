/** @file soloist_proc.c
 *  @brief Soloist daemon lifecycle (see soloist_proc.h).
 */

#include "soloist_proc.h"

#include "endpoint.h"
#include "exit_codes.h"
#include "platform.h"
#include "soloist_install.h"
#include "soloist_proto.h"
#include "ws_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SOLOIST_POLL_INTERVAL_MS 50U
#define SOLOIST_RUN_POLL_INTERVAL_MS 100U
#define SOLOIST_STOP_GRACE_MS 2000U
#define SOLOIST_START_KILL_GRACE_MS 500U
#define SOLOIST_PROBE_MAX_TIMEOUT_MS 1000U
#define SOLOIST_PROCESS_NAME "soloist"

/** Why soloist_wait_ready() returned. */
typedef enum {
    SOLOIST_WAIT_READY = 0,
    SOLOIST_WAIT_EXITED,      /**< The child exited by itself; see the exit code. */
    SOLOIST_WAIT_TIMEOUT,
    SOLOIST_WAIT_INTERRUPTED  /**< A termination request arrived (run mode). */
} soloist_wait_result_t;

/* ------------------------------------------------------------------ helpers */

/** Fills the runtime-file paths that live in the Soloist data directory. */
static int soloist_data_paths_init(soloist_paths_t *paths, const char *data_dir)
{
    if (data_dir == NULL || data_dir[0] == '\0' || strlen(data_dir) >= sizeof(paths->data)) {
        return -1;
    }
    memset(paths, 0, sizeof(*paths));
    memcpy(paths->data, data_dir, strlen(data_dir) + 1U);
    if (platform_path_join(paths->pid_file, sizeof(paths->pid_file), data_dir, "soloist.pid") != 0 ||
        platform_path_join(paths->addr_file, sizeof(paths->addr_file), data_dir, "ws.addr") != 0 ||
        platform_path_join(paths->port_file, sizeof(paths->port_file), data_dir, "ws.port") != 0) {
        return -1;
    }
    return 0;
}

static int soloist_paths_init(soloist_paths_t *paths, const char *spotic_dir,
                              const char *data_dir)
{
    if (spotic_dir == NULL || soloist_data_paths_init(paths, data_dir) != 0) {
        return -1;
    }
    if (soloist_get_binary_path(spotic_dir, paths->binary, sizeof(paths->binary)) != 0 ||
        platform_path_join(paths->cache, sizeof(paths->cache), spotic_dir, "cache") != 0 ||
        platform_path_join(paths->log, sizeof(paths->log), spotic_dir, "soloist.log") != 0) {
        return -1;
    }
    return 0;
}

static void soloist_remove_runtime_files(const soloist_paths_t *paths)
{
    (void)platform_remove_file(paths->pid_file);
    (void)platform_remove_file(paths->addr_file);
    (void)platform_remove_file(paths->port_file);
}

/**
 * Reads soloist.pid.
 * @return 0 with *out_pid set, 1 when absent, -1 when unreadable or not a valid pid.
 */
static int soloist_read_pid(const soloist_paths_t *paths, spotic_pid_t *out_pid)
{
    char text[32];
    unsigned long value = 0UL;
    const int rc = endpoint_read_value(paths->pid_file, text, sizeof(text));

    if (rc != 0) {
        return rc;
    }
    /* 2^31-1 is the largest pid_t / safe DWORD range; 0 and 1 are never Soloist. */
    if (!endpoint_parse_uint(text, 2147483647UL, &value) || value <= 1UL) {
        return -1;
    }
    *out_pid = (spotic_pid_t)value;
    return 0;
}

/** True when soloist.pid names a live process whose image name contains "soloist". */
static bool soloist_daemon_running(const soloist_paths_t *paths, spotic_pid_t *out_pid)
{
    spotic_pid_t pid = SPOTIC_INVALID_PID;

    if (soloist_read_pid(paths, &pid) != 0 || !platform_pid_is_soloist(pid, SOLOIST_PROCESS_NAME)) {
        return false;
    }
    if (out_pid != NULL) {
        *out_pid = pid;
    }
    return true;
}

/**
 * Connects to the endpoint and reads the initial auth_state (and, when
 * `playback_status` is given and a user is logged in, the playback status).
 * With `settle_login` a "not logged in" answer is re-checked for SOLOIST_LOGIN_GRACE_MS, because
 * the stored session is still restoring right after the daemon starts.
 * @return 0 on success, -1 when the endpoint is unreachable or does not speak the protocol.
 */
static int soloist_probe(const endpoint_t *endpoint, uint32_t timeout_ms, bool settle_login,
                         soloist_auth_state_t *auth, char *playback_status,
                         size_t status_cap)
{
    spotic_ws_t ws;
    int rc;

    memset(&ws, 0, sizeof(ws));
    ws.sock = SPOTIC_INVALID_SOCKET;
    if (playback_status != NULL && status_cap > 0U) {
        playback_status[0] = '\0';
    }
    if (ws_connect(&ws, endpoint->addr, endpoint->port, timeout_ms) != 0) {
        return -1;
    }
    rc = soloist_wait_auth_state(&ws, auth);
    /* Reachability is decided by the first auth_state. The re-check is best effort: a
     * failure there only leaves the last known state, it must not turn a daemon that
     * already answered into a startup timeout (which would kill it). */
    if (rc == SOLOIST_OK && settle_login &&
        soloist_wait_logged_in(&ws, auth, SOLOIST_LOGIN_GRACE_MS) != SOLOIST_OK) {
        playback_status = NULL; /* the connection is no longer usable */
    }
    if (rc == SOLOIST_OK && auth->logged_in && playback_status != NULL) {
        /* Best effort: a missing snapshot only leaves the status unknown. */
        (void)soloist_query_playback_status(&ws, playback_status, status_cap);
    }
    ws_close(&ws);
    return (rc == SOLOIST_OK) ? 0 : -1;
}

static uint32_t soloist_probe_timeout(uint64_t deadline)
{
    const uint64_t now = platform_now_ms();
    uint64_t left = (deadline > now) ? (deadline - now) : 0U;

    if (left < 100U) {
        left = 100U;
    }
    return (left > SOLOIST_PROBE_MAX_TIMEOUT_MS) ? SOLOIST_PROBE_MAX_TIMEOUT_MS : (uint32_t)left;
}

static int soloist_prepare_dirs(const soloist_paths_t *paths, const char *spotic_dir)
{
    if (platform_ensure_dir(spotic_dir) != 0 || platform_ensure_dir(paths->data) != 0 ||
        platform_ensure_dir(paths->cache) != 0) {
        fprintf(stderr, "spotic: cannot create the Soloist directories under %s\n", spotic_dir);
        return -1;
    }
    return 0;
}

/** Fixed argument vector shared by the daemon and the supervised run. */
static void soloist_build_argv(const soloist_paths_t *paths, const char *argv[12])
{
    argv[0] = paths->binary;
    argv[1] = "-n";
    argv[2] = "spotic";
    argv[3] = "-D";
    argv[4] = paths->data;
    argv[5] = "-C";
    argv[6] = paths->cache;
    argv[7] = "-v";
    argv[8] = "-w";
    argv[9] = "127.0.0.1:0";
    argv[10] = "-i";
    argv[11] = "100";
}

/**
 * Polls until Soloist is reachable. Order matters: a child that already exited
 * is reported before anything else, so a crash never looks like a timeout.
 */
static soloist_wait_result_t soloist_wait_ready(const soloist_paths_t *paths,
                                                spotic_child_t *child, uint32_t timeout_ms,
                                                uint32_t interval_ms, endpoint_t *out_endpoint,
                                                soloist_auth_state_t *out_auth, int *out_exit_code)
{
    const uint64_t deadline = platform_now_ms() + (uint64_t)timeout_ms;

    for (;;) {
        const int poll_rc = platform_child_poll(child, out_exit_code);

        if (poll_rc == 1) {
            return SOLOIST_WAIT_EXITED;
        }
        if (platform_stop_requested()) {
            return SOLOIST_WAIT_INTERRUPTED;
        }
        if (endpoint_load(paths->data, out_endpoint) == 0 &&
            soloist_probe(out_endpoint, soloist_probe_timeout(deadline), true, out_auth, NULL, 0U) == 0) {
            return SOLOIST_WAIT_READY;
        }
        if (platform_now_ms() >= deadline) {
            return SOLOIST_WAIT_TIMEOUT;
        }
        platform_sleep_ms(interval_ms);
    }
}

/** Prints the diagnosis for a Soloist that exited during startup and returns the exit code. */
static int soloist_report_early_exit(const soloist_paths_t *paths, int exit_code)
{
    if (exit_code == SOLOIST_EXIT_BUILD_EXPIRED) {
        fputs("spotic: Soloist build has expired (90-day limit). "
              "Run 'spotic soloist-download' to update.\n",
              stderr);
        return SPOTIC_EXIT_EXPIRED;
    }
    fprintf(stderr,
            "spotic: Soloist exited during startup (exit code %d). See %s.\n"
            "        If the API key is not configured yet, run 'spotic soloist-key'.\n"
            "        If another Soloist is still running (it locks the data directory), run\n"
            "        'spotic soloist-stop' first.\n",
            exit_code, paths->log);
    return SPOTIC_EXIT_PROTOCOL;
}

void soloist_print_pairing_help(FILE *stream, const char *device_name)
{
    const char *name = (device_name != NULL && device_name[0] != '\0') ? device_name : "spotic";

    fprintf(stream,
            "\n"
            "Soloist is running but not logged in yet. One-time pairing (Spotify Premium required):\n"
            "  1. Open the Spotify app (phone, tablet or desktop) signed in with your Premium\n"
            "     account, on the SAME network (Wi-Fi/LAN) as this computer.\n"
            "  2. Start playing any song in the app.\n"
            "  3. Tap the \"Connect to a device\" icon (speaker or screen icon near the playback\n"
            "     controls) and choose \"%s\" in the list.\n"
            "  4. Check with 'spotic soloist-status': it must show logged_in=true. The login is\n"
            "     remembered, so you only do this once (until you change the API key or data directory).\n"
            "If \"%s\" is not listed: wait a few seconds, make sure both devices are on the same\n"
            "network (no guest Wi-Fi / VPN) and that a firewall does not block local discovery.\n"
            "\n",
            name, name);
}

static void soloist_print_ready(const char *prefix, spotic_pid_t pid, const endpoint_t *endpoint,
                                const soloist_auth_state_t *auth)
{
    printf("%s (PID %lu, ws://%s:%u, logged_in=%s).\n", prefix, (unsigned long)pid,
           endpoint->addr, (unsigned)endpoint->port, auth->logged_in ? "true" : "false");
    if (!auth->logged_in) {
        soloist_print_pairing_help(stdout, auth->device_name);
    }
}

/* -------------------------------------------------------------------- start */

int soloist_cmd_start(const char *spotic_dir, const char *data_dir, uint32_t timeout_ms)
{
    soloist_paths_t paths;
    spotic_child_t child;
    endpoint_t endpoint;
    soloist_auth_state_t auth;
    const char *argv[12 + 1];
    spotic_pid_t pid = SPOTIC_INVALID_PID;
    int exit_code = 0;
    int rc;

    rc = soloist_require_binary(spotic_dir, NULL, 0U);
    if (rc != 0) {
        return rc;
    }
    if (soloist_paths_init(&paths, spotic_dir, data_dir) != 0) {
        fputs("spotic: the spotic directory path is too long\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }

    if (soloist_daemon_running(&paths, &pid)) {
        if (endpoint_load(paths.data, &endpoint) == 0 &&
            soloist_probe(&endpoint, timeout_ms, false, &auth, NULL, 0U) == 0) {
            printf("Soloist daemon is already running (PID %lu, ws://%s:%u).\n",
                   (unsigned long)pid, endpoint.addr, (unsigned)endpoint.port);
            return SPOTIC_EXIT_OK;
        }
        fprintf(stderr,
                "spotic: Soloist is running (PID %lu) but its WebSocket endpoint is not "
                "reachable.\n        Run 'spotic soloist-stop' and start it again.\n",
                (unsigned long)pid);
        return SPOTIC_EXIT_PROTOCOL;
    }
    /* Files of a dead daemon would make the readiness check succeed too early. */
    soloist_remove_runtime_files(&paths);

    if (soloist_prepare_dirs(&paths, spotic_dir) != 0) {
        return SPOTIC_EXIT_NETWORK;
    }
    soloist_build_argv(&paths, argv);
    argv[12] = NULL;
    if (platform_spawn_child(argv, paths.log, false, &child) != 0) {
        fprintf(stderr, "spotic: cannot start %s (log: %s)\n", paths.binary, paths.log);
        return SPOTIC_EXIT_PROTOCOL;
    }

    switch (soloist_wait_ready(&paths, &child, timeout_ms, SOLOIST_POLL_INTERVAL_MS, &endpoint,
                               &auth, &exit_code)) {
    case SOLOIST_WAIT_READY:
        if (soloist_read_pid(&paths, &pid) != 0) {
            pid = child.pid;
        }
        soloist_print_ready("Soloist daemon started", pid, &endpoint, &auth);
        platform_child_detach(&child); /* the daemon must outlive us */
        return SPOTIC_EXIT_OK;
    case SOLOIST_WAIT_EXITED:
        soloist_remove_runtime_files(&paths);
        return soloist_report_early_exit(&paths, exit_code);
    case SOLOIST_WAIT_TIMEOUT:
    case SOLOIST_WAIT_INTERRUPTED:
    default:
        platform_child_terminate_and_close(&child, SOLOIST_START_KILL_GRACE_MS);
        soloist_remove_runtime_files(&paths);
        fprintf(stderr,
                "spotic: Soloist did not become ready within %u ms. See %s.\n"
                "        If the API key is not configured yet, run 'spotic soloist-key'.\n",
                (unsigned)timeout_ms, paths.log);
        return SPOTIC_EXIT_PROTOCOL;
    }
}

/* --------------------------------------------------------------------- stop */

/** State shared with soloist_sweep_visit() while hunting for orphaned Soloist processes. */
typedef struct {
    const char *binary;
    spotic_pid_t stopped[16];
    unsigned stopped_count;
    unsigned failed_count;
} soloist_sweep_t;

/* Kills processes running *our* installed binary; other "soloist" processes (a system-wide
 * install, a manual run) belong to the user and are only reported. */
static int soloist_sweep_visit(spotic_pid_t pid, const char *image_path, void *ctx)
{
    soloist_sweep_t *sweep = (soloist_sweep_t *)ctx;

    if (image_path[0] == '\0' || !platform_same_file_path(image_path, sweep->binary)) {
        printf("Note: another process named soloist (PID %lu, %s) was left untouched.\n",
               (unsigned long)pid, (image_path[0] != '\0') ? image_path : "path unknown");
        return 0;
    }
    if (platform_pid_stop(pid, SOLOIST_STOP_GRACE_MS) != 0) {
        fprintf(stderr, "spotic: cannot stop the Soloist process (PID %lu)\n", (unsigned long)pid);
        ++sweep->failed_count;
    } else if (sweep->stopped_count < sizeof(sweep->stopped) / sizeof(sweep->stopped[0])) {
        sweep->stopped[sweep->stopped_count++] = pid;
    }
    return 0;
}

int soloist_cmd_stop(const char *spotic_dir, const char *data_dir)
{
    soloist_paths_t paths;
    soloist_sweep_t sweep;
    spotic_pid_t pid = SPOTIC_INVALID_PID;
    bool stopped_main = false;
    unsigned i;

    if (soloist_paths_init(&paths, spotic_dir, data_dir) != 0) {
        fputs("spotic: the spotic directory path is too long\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }
    if (soloist_daemon_running(&paths, &pid)) {
        if (platform_pid_stop(pid, SOLOIST_STOP_GRACE_MS) != 0) {
            fprintf(stderr, "spotic: cannot stop the Soloist process (PID %lu)\n",
                    (unsigned long)pid);
            return SPOTIC_EXIT_PROTOCOL;
        }
        stopped_main = true;
    }
    /* Missing, unreadable or stale pid file: only tidy up. */
    soloist_remove_runtime_files(&paths);

    /* The recorded PID can be lost (file deleted, overwritten, daemon started elsewhere):
     * look for leftovers by process list so no instance stays "hanging". */
    memset(&sweep, 0, sizeof(sweep));
    sweep.binary = paths.binary;
    (void)platform_list_processes(SOLOIST_PROCESS_NAME, soloist_sweep_visit, &sweep);
    soloist_remove_runtime_files(&paths);

    if (stopped_main) {
        fputs("Soloist daemon stopped.\n", stdout);
    } else if (sweep.stopped_count == 0U) {
        fputs("Soloist daemon is not running.\n", stdout);
    }
    if (sweep.stopped_count > 0U) {
        printf("Stopped %u orphan Soloist process(es) not tracked by soloist.pid: PID",
               sweep.stopped_count);
        for (i = 0U; i < sweep.stopped_count; ++i) {
            printf("%s%lu", (i == 0U) ? " " : ", ", (unsigned long)sweep.stopped[i]);
        }
        fputs(".\n", stdout);
    }
    return (sweep.failed_count == 0U) ? SPOTIC_EXIT_OK : SPOTIC_EXIT_PROTOCOL;
}

/* ------------------------------------------------------------------- status */

int soloist_cmd_status(const char *spotic_dir, const char *data_dir, uint32_t timeout_ms)
{
    soloist_paths_t paths;
    char version[SOLOIST_VERSION_CAP];
    char playback[SOLOIST_STATUS_CAP];
    endpoint_t endpoint;
    soloist_auth_state_t auth;
    spotic_pid_t pid = SPOTIC_INVALID_PID;
    soloist_bin_status_t bin_status;
    bool running;
    bool have_endpoint;
    bool reachable = false;

    memset(&auth, 0, sizeof(auth));
    playback[0] = '\0';

    if (soloist_paths_init(&paths, spotic_dir, data_dir) != 0) {
        fputs("spotic: the spotic directory path is too long\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }

    bin_status = soloist_check_binary(spotic_dir, version, sizeof(version));
    switch (bin_status) {
    case SOLOIST_BIN_OK:
        printf("Binary:    %s (%s) [OK]\n", paths.binary, version);
        break;
    case SOLOIST_BIN_MISSING:
        printf("Binary:    %s [MISSING] - run 'spotic soloist-download'\n", paths.binary);
        break;
    case SOLOIST_BIN_EXPIRED:
        printf("Binary:    %s [EXPIRED] - run 'spotic soloist-download'\n", paths.binary);
        break;
    case SOLOIST_BIN_INVALID:
    default:
        printf("Binary:    %s [INVALID] - run 'spotic soloist-download --force'\n", paths.binary);
        break;
    }

    running = soloist_daemon_running(&paths, &pid);
    if (running) {
        printf("Daemon:    RUNNING (PID %lu)\n", (unsigned long)pid);
    } else {
        fputs("Daemon:    STOPPED\n", stdout);
    }

    have_endpoint = (endpoint_load(paths.data, &endpoint) == 0);
    if (have_endpoint) {
        printf("WebSocket: ws://%s:%u\n", endpoint.addr, (unsigned)endpoint.port);
    } else {
        fputs("WebSocket: not bound\n", stdout);
    }

    if (running && have_endpoint) {
        reachable = (soloist_probe(&endpoint, timeout_ms, true, &auth, playback, sizeof(playback)) == 0);
    }
    if (reachable) {
        printf("Session:   logged_in=%s, is_active=%s, device_name=%s\n",
               auth.logged_in ? "true" : "false", auth.is_active ? "true" : "false",
               auth.device_name);
        if (!auth.logged_in) {
            soloist_print_pairing_help(stdout, auth.device_name);
        }
        printf("Playback:  %s\n", auth.logged_in ? ((playback[0] != '\0') ? playback : "unknown")
                                                 : "unavailable (not logged in)");
    } else {
        fputs("Session:   unreachable\n", stdout);
    }

    if (bin_status == SOLOIST_BIN_MISSING) {
        return SPOTIC_EXIT_NETWORK;
    }
    if (bin_status == SOLOIST_BIN_EXPIRED) {
        return SPOTIC_EXIT_EXPIRED;
    }
    return (bin_status == SOLOIST_BIN_OK && reachable) ? SPOTIC_EXIT_OK : SPOTIC_EXIT_PROTOCOL;
}

/* ---------------------------------------------------------------------- run */

/* Last line of defence on POSIX/Windows alike: any exit() path still stops Soloist.
 * Crashes are covered by the kernel (Job Object / PR_SET_PDEATHSIG). */
static spotic_child_t *g_supervised_child = NULL;
static bool g_atexit_registered = false;

static void soloist_run_atexit(void)
{
    if (g_supervised_child != NULL) {
        platform_child_terminate_and_close(g_supervised_child, 1000U);
        g_supervised_child = NULL;
    }
}

int soloist_find_daemon(const char *data_dir, uint32_t timeout_ms, endpoint_t *out_endpoint,
                        soloist_auth_state_t *out_auth)
{
    soloist_paths_t paths;
    spotic_pid_t pid = SPOTIC_INVALID_PID;

    if (soloist_data_paths_init(&paths, data_dir) != 0 || !soloist_daemon_running(&paths, &pid)) {
        return 0;
    }
    if (endpoint_load(paths.data, out_endpoint) == 0 &&
        soloist_probe(out_endpoint, timeout_ms, true, out_auth, NULL, 0U) == 0) {
        return 1;
    }
    fprintf(stderr,
            "spotic: Soloist is running (PID %lu) but its WebSocket endpoint is not reachable.\n"
            "        Run 'spotic soloist-stop' and try again.\n",
            (unsigned long)pid);
    return -1;
}

int soloist_supervisor_start(soloist_supervisor_t *sup, const char *spotic_dir, const char *data_dir,
                             uint32_t timeout_ms, endpoint_t *out_endpoint, soloist_auth_state_t *out_auth)
{
    const char *argv[12 + 1];
    spotic_pid_t pid = SPOTIC_INVALID_PID;
    int exit_code = 0;
    int result;

    memset(sup, 0, sizeof(*sup));
    if (soloist_paths_init(&sup->paths, spotic_dir, data_dir) != 0) {
        fputs("spotic: the spotic directory path is too long\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }
    if (soloist_daemon_running(&sup->paths, &pid)) {
        fprintf(stderr,
                "spotic: a Soloist daemon is already running (PID %lu).\n"
                "        Run 'spotic soloist-stop' first.\n",
                (unsigned long)pid);
        return SPOTIC_EXIT_PROTOCOL;
    }
    soloist_remove_runtime_files(&sup->paths);
    if (soloist_prepare_dirs(&sup->paths, spotic_dir) != 0) {
        return SPOTIC_EXIT_NETWORK;
    }

    if (platform_stop_signals_install() != 0 || (!g_atexit_registered && atexit(soloist_run_atexit) != 0)) {
        fputs("spotic: cannot install the termination handlers\n", stderr);
        return SPOTIC_EXIT_PROTOCOL;
    }
    g_atexit_registered = true;
    soloist_build_argv(&sup->paths, argv);
    argv[12] = NULL;
    if (platform_spawn_child(argv, sup->paths.log, true, &sup->child) != 0) {
        fprintf(stderr, "spotic: cannot start %s (log: %s)\n", sup->paths.binary, sup->paths.log);
        return SPOTIC_EXIT_PROTOCOL;
    }
    g_supervised_child = &sup->child;
    sup->active = true;

    switch (soloist_wait_ready(&sup->paths, &sup->child, timeout_ms, SOLOIST_POLL_INTERVAL_MS, out_endpoint,
                               out_auth, &exit_code)) {
    case SOLOIST_WAIT_READY:
        sup->pid = (soloist_read_pid(&sup->paths, &pid) == 0) ? pid : sup->child.pid;
        return SPOTIC_EXIT_OK;
    case SOLOIST_WAIT_EXITED:
        result = soloist_report_early_exit(&sup->paths, exit_code);
        break;
    case SOLOIST_WAIT_INTERRUPTED:
        result = SOLOIST_SUPERVISOR_INTERRUPTED; /* Ctrl+C during startup is a clean user stop */
        break;
    case SOLOIST_WAIT_TIMEOUT:
    default:
        fprintf(stderr, "spotic: Soloist did not become ready within %u ms. See %s.\n", (unsigned)timeout_ms,
                sup->paths.log);
        result = SPOTIC_EXIT_PROTOCOL;
        break;
    }
    soloist_supervisor_stop(sup);
    return result;
}

int soloist_supervisor_poll(soloist_supervisor_t *sup, int *exit_code)
{
    return sup->active ? platform_child_poll(&sup->child, exit_code) : -1;
}

void soloist_supervisor_stop(soloist_supervisor_t *sup)
{
    if (!sup->active) {
        return;
    }
    /* No-op for a child that already exited; always releases the Windows job handle. */
    platform_child_terminate_and_close(&sup->child, SOLOIST_STOP_GRACE_MS);
    g_supervised_child = NULL;
    soloist_remove_runtime_files(&sup->paths);
    sup->active = false;
}

int soloist_cmd_run(const char *spotic_dir, const char *data_dir, uint32_t timeout_ms)
{
    soloist_supervisor_t sup;
    endpoint_t endpoint;
    soloist_auth_state_t auth;
    int exit_code = 0;
    int result = SPOTIC_EXIT_OK;
    int rc;

    rc = soloist_require_binary(spotic_dir, NULL, 0U);
    if (rc != 0) {
        return rc;
    }
    rc = soloist_supervisor_start(&sup, spotic_dir, data_dir, timeout_ms, &endpoint, &auth);
    if (rc == SOLOIST_SUPERVISOR_INTERRUPTED) {
        platform_stop_signals_done();
        return SPOTIC_EXIT_OK;
    }
    if (rc != 0) {
        platform_stop_signals_done();
        return rc;
    }

    soloist_print_ready("Soloist is running", sup.pid, &endpoint, &auth);
    if (auth.device_name[0] != '\0') {
        printf("Device name: %s\n", auth.device_name);
    }
    fputs("Press Ctrl+C to stop Soloist and exit.\n", stdout);
    (void)fflush(stdout);

    for (;;) {
        const int poll_rc = soloist_supervisor_poll(&sup, &exit_code);

        if (platform_stop_requested()) {
            break;
        }
        if (poll_rc < 0) {
            /* Never spin forever "supervising" a process we can no longer observe. */
            fprintf(stderr, "spotic: lost track of the Soloist process. See %s.\n", sup.paths.log);
            result = SPOTIC_EXIT_PROTOCOL;
            break;
        }
        if (poll_rc == 1) {
            fprintf(stderr, "spotic: Soloist exited unexpectedly (exit code %d). See %s.\n",
                    exit_code, sup.paths.log);
            result = (exit_code == SOLOIST_EXIT_BUILD_EXPIRED) ? SPOTIC_EXIT_EXPIRED
                                                               : SPOTIC_EXIT_PROTOCOL;
            break;
        }
        platform_sleep_ms(SOLOIST_RUN_POLL_INTERVAL_MS);
    }

    soloist_supervisor_stop(&sup);
    platform_stop_signals_done();
    if (result == SPOTIC_EXIT_OK) {
        fputs("Soloist stopped.\n", stdout);
    }
    return result;
}
