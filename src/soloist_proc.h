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

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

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
