/** @file tui_preflight.c
 *  @brief Checks done before the TUI starts (see tui_preflight.h).
 */

#include "tui_preflight.h"

#include "exit_codes.h"
#include "platform.h"
#include "soloist_install.h"
#include "spotify_auth.h"
#include "ws_client.h"

#include <stdio.h>
#include <string.h>

static int tui_preflight_web_status_exit(spotify_status_t status)
{
    switch (status) {
    case SPOTIFY_ERR_USAGE:
        return SPOTIC_EXIT_USAGE;
    case SPOTIFY_ERR_NETWORK:
        return SPOTIC_EXIT_NETWORK;
    case SPOTIFY_ERR_PROTOCOL:
    case SPOTIFY_OK:
    default:
        return SPOTIC_EXIT_PROTOCOL;
    }
}

/** Step 1b: the local library. Absent is fine; damaged is a clear message and exit 3 (the file is not touched). */
static int tui_preflight_library(const tui_preflight_config_t *cfg, library_store_t *library)
{
    char err[SPOTIFY_ERR_CAP];
    char path[SPOTIC_PATH_CAP];
    spotify_status_t status;

    err[0] = '\0';
    status = library_store_load(cfg->spotic_dir, library, NULL, err, sizeof(err));
    if (status == SPOTIFY_OK) {
        /* Alphabetical once, at the start: what is added or removed later stays where it lands until the next start. */
        (void)library_store_sort_names(library);
        return SPOTIC_EXIT_OK;
    }
    if (status == SPOTIFY_ERR_USAGE) {
        fprintf(stderr, "spotic: %s\n", err);
        return SPOTIC_EXIT_USAGE;
    }
    if (platform_path_join(path, sizeof(path), cfg->spotic_dir, LIBRARY_FILE_NAME) != 0) {
        (void)snprintf(path, sizeof(path), "%s", LIBRARY_FILE_NAME);
    }
    fprintf(stderr, "spotic: %s is corrupted (%s). Fix it or restore %s.bak before starting.\n", path, err, path);
    return SPOTIC_EXIT_PROTOCOL;
}

/** Step 2: a usable Web API login. */
static int tui_preflight_web(const tui_preflight_config_t *cfg)
{
    spotify_config_t web;
    spotify_credentials_t creds;
    char err[256];
    spotify_status_t status;

    err[0] = '\0';
    memset(&creds, 0, sizeof(creds));
    status = spotify_config_init(&web, cfg->data_dir, cfg->web_timeout_ms, err, sizeof(err));
    if (status == SPOTIFY_OK) {
        status = spotify_auth_ensure_valid_token(&web, &creds, err, sizeof(err));
    }
    spotify_credentials_wipe(&creds); /* the Web API worker reloads them from web_auth.json when the UI starts */
    if (status != SPOTIFY_OK) {
        fprintf(stderr, "spotic: %s\n", (err[0] != '\0') ? err : "the Web API login is not usable");
        return tui_preflight_web_status_exit(status);
    }
    return SPOTIC_EXIT_OK;
}

/** Step 4: the Soloist session is logged in (pairing help otherwise). */
static int tui_preflight_check_login(const soloist_auth_state_t *auth, tui_preflight_result_t *res)
{
    if (!auth->logged_in) {
        fputs("spotic: Soloist is not logged in.\n", stderr);
        soloist_print_pairing_help(stderr, auth->device_name);
        return SPOTIC_EXIT_PROTOCOL;
    }
    (void)snprintf(res->device_name, sizeof(res->device_name), "%s", auth->device_name);
    return SPOTIC_EXIT_OK;
}

/** Steps 3 and 4 for an explicit endpoint: reachable, then logged in. */
static int tui_preflight_session(const tui_preflight_config_t *cfg, tui_preflight_result_t *res)
{
    spotic_ws_t ws;
    soloist_auth_state_t auth;
    int rc;

    memset(&ws, 0, sizeof(ws));
    ws.sock = SPOTIC_INVALID_SOCKET;
    if (ws_connect(&ws, res->endpoint.addr, res->endpoint.port, cfg->soloist_timeout_ms) != 0) {
        fprintf(stderr, "spotic: cannot connect to Soloist at ws://%s:%u\n", res->endpoint.addr,
                (unsigned)res->endpoint.port);
        return SPOTIC_EXIT_NETWORK;
    }
    rc = soloist_wait_auth_state(&ws, &auth);
    if (rc == SOLOIST_OK) {
        /* A session restoring after a start looks logged out for a moment. */
        rc = soloist_wait_logged_in(&ws, &auth, SOLOIST_LOGIN_GRACE_MS);
    }
    ws_close(&ws);
    if (rc != SOLOIST_OK) {
        fputs((rc == SOLOIST_ERR_IO) ? "spotic: no response from Soloist (timeout or connection closed)\n"
                                     : "spotic: unexpected reply from Soloist while waiting for auth_state\n",
              stderr);
        return (rc == SOLOIST_ERR_IO) ? SPOTIC_EXIT_NETWORK : SPOTIC_EXIT_PROTOCOL;
    }
    return tui_preflight_check_login(&auth, res);
}

static int tui_preflight_steps(const tui_preflight_config_t *cfg, tui_preflight_result_t *res)
{
    soloist_auth_state_t auth;
    int rc;

    memset(&auth, 0, sizeof(auth));
    if (!cfg->have_endpoint) {
        rc = soloist_require_binary(cfg->spotic_dir, NULL, 0U);
        if (rc != 0) {
            return rc;
        }
    }
    rc = tui_preflight_library(cfg, &res->library);
    if (rc != 0) {
        return rc;
    }
    rc = tui_preflight_web(cfg);
    if (rc != 0) {
        return rc;
    }

    if (cfg->have_endpoint) {
        res->endpoint = cfg->endpoint;
        return tui_preflight_session(cfg, res);
    }

    /* The daemon probe and the supervised start both settle the login already: no second connection. */
    {
        const int found = soloist_find_daemon(cfg->data_dir, cfg->soloist_timeout_ms, &res->endpoint, &auth);

        if (found < 0) {
            return SPOTIC_EXIT_PROTOCOL;
        }
        if (found == 0) {
            rc = soloist_supervisor_start(&res->supervisor, cfg->spotic_dir, cfg->data_dir, cfg->soloist_timeout_ms,
                                          &res->endpoint, &auth);
            if (rc == SOLOIST_SUPERVISOR_INTERRUPTED) {
                res->interrupted = true;
                return SPOTIC_EXIT_OK;
            }
            if (rc != 0) {
                return rc;
            }
            res->owns_soloist = true;
        }
    }

    rc = tui_preflight_check_login(&auth, res);
    if (rc != 0) {
        tui_preflight_release(res);
    }
    return rc;
}

int tui_preflight_run(const tui_preflight_config_t *cfg, tui_preflight_result_t *res)
{
    int rc;

    memset(res, 0, sizeof(*res));
    library_store_init(&res->library);
    rc = tui_preflight_steps(cfg, res);
    if (rc != 0 || res->interrupted) {
        library_store_free(&res->library); /* nothing will use it */
        library_store_init(&res->library);
    }
    return rc;
}

void tui_preflight_release(tui_preflight_result_t *res)
{
    library_store_free(&res->library);
    if (res->owns_soloist) {
        soloist_supervisor_stop(&res->supervisor);
        res->owns_soloist = false;
    }
}
