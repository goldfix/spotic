#ifndef SPOTIC_SOLOIST_PROC_H
#define SPOTIC_SOLOIST_PROC_H

/**
 * @file soloist_proc.h
 * @brief Soloist daemon lifecycle: background start/stop/status and supervised run.
 *
 * Every function prints its own user-facing messages and returns a process exit
 * code. The caller must have called platform_net_init() (readiness checks open
 * WebSocket connections). Soloist is always started as
 * `soloist -n spotic -D <data_dir> -C <spotic_dir>/cache -v -w 127.0.0.1:0 -i 100`
 * with its output redirected to `<spotic_dir>/soloist.log`.
 */

#include "endpoint.h"
#include "platform.h"
#include "soloist_proto.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/** All files spotic reads or writes around one Soloist instance. */
typedef struct {
    char binary[SPOTIC_PATH_CAP];
    char data[SPOTIC_PATH_CAP];
    char cache[SPOTIC_PATH_CAP];
    char log[SPOTIC_PATH_CAP];
    char pid_file[SPOTIC_PATH_CAP];
    char addr_file[SPOTIC_PATH_CAP];
    char port_file[SPOTIC_PATH_CAP];
} soloist_paths_t;

/**
 * A Soloist child process that spotic owns and stops with itself (`run` and the TUI).
 * Zero it (or leave it to soloist_supervisor_start()) before use; it must stay at the same address
 * until soloist_supervisor_stop() because an `atexit` safety net points at it.
 */
typedef struct {
    soloist_paths_t paths;
    spotic_child_t child;
    spotic_pid_t pid; /**< Soloist's own pid when soloist.pid could be read, else the child's. */
    bool active;      /**< A child is running (set by a successful start, cleared by stop). */
} soloist_supervisor_t;

/** Exit code of Soloist when its 90-day build has expired. */
#define SOLOIST_EXIT_BUILD_EXPIRED 10

/** soloist_supervisor_start() result: a termination request arrived while waiting (nothing printed). */
#define SOLOIST_SUPERVISOR_INTERRUPTED (-1)

/**
 * @brief Prints step-by-step instructions to log Soloist in (pair it from the Spotify app).
 *
 * Soloist has no login of its own: it shows up as a Spotify Connect device and the
 * session is created when the user selects that device in an official Spotify app.
 *
 * @param stream Destination stream (stdout or stderr).
 * @param device_name Device name to select; NULL or empty falls back to "spotic".
 */
void soloist_print_pairing_help(FILE *stream, const char *device_name);

/**
 * @brief Starts Soloist as a detached background daemon and waits until it is ready.
 *
 * Ready means `ws.addr` / `ws.port` exist in `data_dir` and a WebSocket
 * handshake plus `auth_state` succeeds. On timeout the child is killed.
 *
 * @param spotic_dir Base directory (binary, cache, log).
 * @param data_dir Soloist data directory (`-D`, holds soloist.pid / ws.addr / ws.port).
 * @param timeout_ms Readiness timeout.
 * @return 0 ready (or already running), 2 binary missing, 3 start failure / timeout / invalid
 *         binary, 4 binary expired.
 */
int soloist_cmd_start(const char *spotic_dir, const char *data_dir, uint32_t timeout_ms);

/**
 * @brief Stops the Soloist daemon and removes its runtime files.
 *
 * 1. The process recorded in `<data_dir>/soloist.pid` is stopped, but only when it is
 *    alive and its executable name contains "soloist" (PID-reuse guard).
 * 2. Then the process list is searched for *orphans* (e.g. when the PID file was lost):
 *    every process running exactly `<spotic_dir>/soloist[.exe]` is stopped. Processes
 *    with the same name but another executable path are never touched, only reported.
 *
 * @param spotic_dir Base directory (identifies the managed binary).
 * @param data_dir Soloist data directory.
 * @return 0 stopped or nothing to stop, 1 on a path that is too long,
 *         3 when a process could not be stopped.
 */
int soloist_cmd_stop(const char *spotic_dir, const char *data_dir);

/**
 * @brief Prints binary validity, daemon state, WebSocket endpoint and live session info.
 *
 * Read-only: nothing is started, stopped or deleted.
 *
 * @param spotic_dir Base directory.
 * @param data_dir Soloist data directory.
 * @param timeout_ms Timeout for the live WebSocket query.
 * @return 0 running and reachable, 2 binary missing, 3 stopped/unreachable/invalid binary,
 *         4 binary expired.
 */
int soloist_cmd_status(const char *spotic_dir, const char *data_dir, uint32_t timeout_ms);

/**
 * @brief Looks for a Soloist daemon that is already running in `data_dir`.
 *
 * Reads `soloist.pid` (the process must be alive and named "soloist") and probes the WebSocket
 * endpoint of `ws.addr` / `ws.port`; a "not logged in" answer is re-checked for
 * SOLOIST_LOGIN_GRACE_MS (a session may still be restoring). Prints a message only for the
 * "running but unreachable" case.
 *
 * @param data_dir Soloist data directory.
 * @param timeout_ms Timeout of the probe connection.
 * @param out_endpoint Receives the endpoint when 1 is returned.
 * @param out_auth Receives the (settled) login state when 1 is returned.
 * @return 1 running and reachable, 0 no daemon (stale files are ignored, nothing is deleted),
 *         -1 a daemon runs but its endpoint is missing or unreachable (message printed).
 */
int soloist_find_daemon(const char *data_dir, uint32_t timeout_ms, endpoint_t *out_endpoint,
                        soloist_auth_state_t *out_auth);

/**
 * @brief Starts Soloist as a supervised child and waits until it is ready (`run` and the TUI).
 *
 * Refuses to start when a daemon already runs in `data_dir`. Installs the termination handlers and an
 * `atexit` safety net; the child is also tied to this process by the OS (Job Object / PR_SET_PDEATHSIG).
 * Every failure leaves nothing running and no runtime file behind, and prints its diagnosis on stderr.
 * The binary is NOT checked here (see soloist_require_binary()).
 *
 * @param sup Output, overwritten.
 * @param spotic_dir Base directory (binary, cache, log).
 * @param data_dir Soloist data directory.
 * @param timeout_ms Readiness timeout.
 * @param out_endpoint Receives the endpoint on success.
 * @param out_auth Receives the first `auth_state` on success (after the session-restore grace).
 * @return 0 ready, SOLOIST_SUPERVISOR_INTERRUPTED on a termination request, otherwise an exit code:
 *         1 path too long, 2 directories not creatable, 3 daemon already running / start failure /
 *         timeout, 4 binary expired.
 */
int soloist_supervisor_start(soloist_supervisor_t *sup, const char *spotic_dir, const char *data_dir,
                             uint32_t timeout_ms, endpoint_t *out_endpoint, soloist_auth_state_t *out_auth);

/**
 * @brief Checks whether the supervised child is still alive.
 * @param exit_code Receives the exit code when 1 is returned.
 * @return 0 running, 1 exited, -1 cannot be observed (or not started).
 */
int soloist_supervisor_poll(soloist_supervisor_t *sup, int *exit_code);

/**
 * @brief Stops the supervised child (graceful, then forced), releases its handles and removes
 *        `soloist.pid`, `ws.addr` and `ws.port`. Idempotent; a no-op when nothing was started.
 */
void soloist_supervisor_stop(soloist_supervisor_t *sup);

/**
 * @brief Runs Soloist as a supervised child in the foreground until interrupted.
 *
 * Whatever way spotic ends (normal exit, SIGINT/SIGTERM/SIGHUP/SIGQUIT, Ctrl+C,
 * console close, even a crash on Windows/Linux) Soloist is terminated and the
 * runtime files are removed.
 *
 * @param spotic_dir Base directory.
 * @param data_dir Soloist data directory.
 * @param timeout_ms Readiness timeout.
 * @return 0 after a user interrupt, 2 binary missing, 3 runtime error (also when Soloist
 *         exits on its own or a daemon is already running), 4 binary expired.
 */
int soloist_cmd_run(const char *spotic_dir, const char *data_dir, uint32_t timeout_ms);

#endif /* SPOTIC_SOLOIST_PROC_H */
