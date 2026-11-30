#ifndef SPOTIC_TUI_PREFLIGHT_H
#define SPOTIC_TUI_PREFLIGHT_H

/**
 * @file tui_preflight.h
 * @brief Everything `spotic` (no command) checks before it takes over the terminal.
 *
 * Every failure prints a clear message on stderr and returns an exit code while the terminal is still
 * untouched. On success the TUI can start; tui_preflight_release() undoes what the preflight started.
 * The caller must have called platform_net_init() and http_client_global_init().
 *
 * Steps, in order:
 *  1. the Soloist binary is usable (skipped with an explicit endpoint: Soloist may be elsewhere);
 *  2. the Web API login in `<data_dir>/web_auth.json` is valid, refreshing the token when needed
 *     (the credentials are wiped right away: the Web API worker of the TUI loads its own copy later);
 *  3. a Soloist is reachable: the explicit endpoint, a daemon already running in `data_dir`
 *     (neither is ever stopped by spotic), or a new supervised child that spotic owns and stops;
 *  4. that Soloist has a logged-in session (pairing help otherwise).
 */

#include "endpoint.h"
#include "soloist_proc.h"

#include <stdbool.h>
#include <stdint.h>

/** Inputs of the preflight. */
typedef struct {
    const char *spotic_dir;       /**< Base directory (binary, cache, log). */
    const char *data_dir;         /**< Soloist data directory (also holds `web_auth.json`). */
    bool have_endpoint;           /**< `endpoint` was given explicitly (flag or environment). */
    endpoint_t endpoint;
    uint32_t soloist_timeout_ms;  /**< Readiness and connection timeout. */
    uint32_t web_timeout_ms;      /**< Token refresh timeout. */
} tui_preflight_config_t;

/** What the preflight found or started. */
typedef struct {
    endpoint_t endpoint;          /**< Where Soloist listens. */
    bool owns_soloist;            /**< `supervisor` runs a child that spotic must stop. */
    bool interrupted;             /**< A termination request arrived while Soloist was starting. */
    soloist_supervisor_t supervisor;
    char device_name[SOLOIST_DEVICE_NAME_CAP];
} tui_preflight_result_t;

/**
 * @brief Runs the checks.
 * @param cfg Inputs.
 * @param res Output, overwritten. Valid when 0 is returned (also when `interrupted` is set, then
 *            nothing runs and the caller should simply exit 0).
 * @return 0 ok; 1 usage; 2 Soloist binary missing, network failure or Soloist unreachable;
 *         3 Web API not logged in, Soloist not logged in or failed to start; 4 Soloist build expired.
 *         Nothing started by the preflight is left running on a non-zero result.
 */
int tui_preflight_run(const tui_preflight_config_t *cfg, tui_preflight_result_t *res);

/** @brief Stops the Soloist child the preflight started, if any. Idempotent. */
void tui_preflight_release(tui_preflight_result_t *res);

#endif /* SPOTIC_TUI_PREFLIGHT_H */
