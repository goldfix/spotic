/** @file tui_soloist.c
 *  @brief Worker thread that owns the Soloist WebSocket for the TUI (see tui_soloist.h).
 */

#include "tui_soloist.h"

#include "ws_client.h"

#include <stdio.h>
#include <string.h>

#define TUI_SOLOIST_POLL_MS 50U           /* command latency and stop reaction time */
#define TUI_SOLOIST_CONNECT_MAX_MS 2000U  /* a stop request waits at most this long for a connect */
#define TUI_SOLOIST_BACKOFF_FIRST_MS 500U
#define TUI_SOLOIST_BACKOFF_MAX_MS 2000U
#define TUI_SOLOIST_LOGIN_GRACE_MS 1500U  /* a restoring session after a Soloist restart */
#define TUI_SOLOIST_ACK_TIMEOUT_MS 3000U  /* wait for the first repeat command to be accepted */

/* ---------------------------------------------------------------- pure helpers */

bool tui_repeat_plan(soloist_repeat_t mode, soloist_cmd_type_t *first, bool *first_enabled,
                     soloist_cmd_type_t *second, bool *second_enabled)
{
    switch (mode) {
    case SOLOIST_REPEAT_OFF:
        *first = SOLOIST_CMD_SET_REPEAT_TRACK;
        *first_enabled = false;
        *second = SOLOIST_CMD_SET_REPEAT_CONTEXT;
        *second_enabled = false;
        return true;
    case SOLOIST_REPEAT_CONTEXT:
        *first = SOLOIST_CMD_SET_REPEAT_TRACK;
        *first_enabled = false;
        *second = SOLOIST_CMD_SET_REPEAT_CONTEXT;
        *second_enabled = true;
        return true;
    case SOLOIST_REPEAT_TRACK:
        *first = SOLOIST_CMD_SET_REPEAT_CONTEXT;
        *first_enabled = false;
        *second = SOLOIST_CMD_SET_REPEAT_TRACK;
        *second_enabled = true;
        return true;
    default:
        return false;
    }
}

/* ------------------------------------------------------------- shared state */

static bool tui_soloist_stopping(tui_soloist_t *w)
{
    bool stop;

    platform_mutex_lock(&w->mutex);
    stop = w->stop;
    platform_mutex_unlock(&w->mutex);
    return stop;
}

/** Publishes a connection change; a lost connection also drops the commands that were waiting. */
static void tui_soloist_set_connected(tui_soloist_t *w, bool connected, bool logged_in)
{
    platform_mutex_lock(&w->mutex);
    if (w->shared.connected != connected || w->shared.logged_in != logged_in) {
        w->shared.connected = connected;
        w->shared.logged_in = logged_in;
        ++w->shared.version;
    }
    if (!connected) {
        w->queue_count = 0U;
        w->queue_head = 0U;
    }
    platform_mutex_unlock(&w->mutex);
}

/* Caller holds no lock. */
static void tui_soloist_set_error(tui_soloist_t *w, const char *message)
{
    platform_mutex_lock(&w->mutex);
    (void)snprintf(w->shared.last_error, sizeof(w->shared.last_error), "%s", message);
    ++w->shared.error_seq;
    ++w->shared.version;
    platform_mutex_unlock(&w->mutex);
}

/**
 * Folds one server event into the shared state.
 * @return true when it was an auth_state that turned the session from logged out to logged in.
 */
static bool tui_soloist_handle_event(tui_soloist_t *w, const soloist_event_t *event)
{
    bool became_logged_in = false;

    if (event->kind == SOLOIST_EVENT_ERROR) {
        tui_soloist_set_error(w, event->message[0] != '\0' ? event->message : "Soloist reported an error");
        return false;
    }
    platform_mutex_lock(&w->mutex);
    if (event->kind == SOLOIST_EVENT_AUTH_STATE) {
        if (w->shared.logged_in != event->auth.logged_in) {
            became_logged_in = event->auth.logged_in;
            w->shared.logged_in = event->auth.logged_in;
            ++w->shared.version;
        }
    } else if (soloist_playback_apply_event(&w->shared.playback, event, platform_now_ms(),
                                            platform_unix_time_ms()) ||
               event->kind == SOLOIST_EVENT_PLAYBACK_STATE) {
        ++w->shared.version;
    }
    platform_mutex_unlock(&w->mutex);
    return became_logged_in;
}

/* ------------------------------------------------------------------ worker */

static bool tui_soloist_pop(tui_soloist_t *w, tui_scmd_t *out)
{
    bool have = false;

    platform_mutex_lock(&w->mutex);
    if (w->queue_count > 0U) {
        *out = w->queue[w->queue_head];
        w->queue_head = (w->queue_head + 1U) % TUI_SOLOIST_QUEUE_CAP;
        --w->queue_count;
        have = true;
    }
    platform_mutex_unlock(&w->mutex);
    return have;
}

/**
 * Waits for the `command_result` of `name` (or an `error`) while still folding every other event into
 * the state, so nothing is lost during the two-step repeat sequence.
 * @return 0 accepted, 1 refused by Soloist (error recorded), -1 connection lost or stop requested.
 */
static int tui_soloist_wait_ack(tui_soloist_t *w, spotic_ws_t *ws, const char *name)
{
    const uint64_t deadline = platform_now_ms() + TUI_SOLOIST_ACK_TIMEOUT_MS;
    soloist_event_t event;

    while (!tui_soloist_stopping(w) && platform_now_ms() < deadline) {
        const int rc = soloist_poll_event(ws, TUI_SOLOIST_POLL_MS, &event);

        if (rc == SOLOIST_ERR_IO) {
            return -1;
        }
        if (rc != SOLOIST_OK) {
            continue;
        }
        if (event.kind == SOLOIST_EVENT_COMMAND_RESULT && strcmp(event.command, name) == 0) {
            return 0;
        }
        (void)tui_soloist_handle_event(w, &event);
        if (event.kind == SOLOIST_EVENT_ERROR) {
            return 1;
        }
    }
    if (!tui_soloist_stopping(w)) {
        tui_soloist_set_error(w, "Soloist did not answer the repeat command");
    }
    return -1;
}

static int tui_soloist_send_repeat(tui_soloist_t *w, spotic_ws_t *ws, soloist_repeat_t mode)
{
    soloist_cmd_type_t first;
    soloist_cmd_type_t second;
    bool first_enabled;
    bool second_enabled;
    int rc;

    if (!tui_repeat_plan(mode, &first, &first_enabled, &second, &second_enabled)) {
        return SOLOIST_ERR_PROTOCOL;
    }
    rc = soloist_send_toggle(ws, first, first_enabled);
    if (rc != SOLOIST_OK) {
        return rc;
    }
    /* The second command only makes sense once the first was accepted (as in `spotic repeat`). */
    rc = tui_soloist_wait_ack(w, ws, soloist_command_name(first));
    if (rc != 0) {
        return (rc > 0) ? SOLOIST_OK : SOLOIST_ERR_IO;
    }
    return soloist_send_toggle(ws, second, second_enabled);
}

/** @return SOLOIST_OK, or SOLOIST_ERR_IO when the connection must be dropped. */
static int tui_soloist_send(tui_soloist_t *w, spotic_ws_t *ws, const tui_scmd_t *cmd)
{
    int rc = SOLOIST_OK;

    switch (cmd->kind) {
    case TUI_SCMD_PLAY_URI:
        if (spotic_validate_uri(cmd->uri) != 0) {
            tui_soloist_set_error(w, "Refused an invalid Spotify URI");
            return SOLOIST_OK;
        }
        rc = soloist_send_command(ws, SOLOIST_CMD_PLAY, cmd->uri);
        break;
    case TUI_SCMD_PLAY_RESUME:
        rc = soloist_send_command(ws, SOLOIST_CMD_PLAY, NULL);
        break;
    case TUI_SCMD_PAUSE:
        rc = soloist_send_command(ws, SOLOIST_CMD_PAUSE, NULL);
        break;
    case TUI_SCMD_SKIP_NEXT:
        rc = soloist_send_command(ws, SOLOIST_CMD_SKIP_NEXT, NULL);
        break;
    case TUI_SCMD_SKIP_PREV:
        rc = soloist_send_command(ws, SOLOIST_CMD_SKIP_PREV, NULL);
        break;
    case TUI_SCMD_SET_SHUFFLE:
        rc = soloist_send_toggle(ws, SOLOIST_CMD_SET_SHUFFLE, cmd->enabled);
        break;
    case TUI_SCMD_SET_REPEAT:
        rc = tui_soloist_send_repeat(w, ws, cmd->repeat);
        break;
    case TUI_SCMD_GET_STATE:
        rc = soloist_send_command(ws, SOLOIST_CMD_GET_STATE, NULL);
        break;
    default:
        return SOLOIST_OK;
    }
    return (rc == SOLOIST_ERR_IO) ? SOLOIST_ERR_IO : SOLOIST_OK;
}

/** Opens a session: handshake, auth_state, a short grace for a restoring login, then get_state. */
static int tui_soloist_open(tui_soloist_t *w, spotic_ws_t *ws, bool *out_logged_in)
{
    endpoint_t endpoint = w->config.endpoint;
    soloist_auth_state_t auth;
    uint32_t timeout = w->config.timeout_ms;

    if (timeout == 0U || timeout > TUI_SOLOIST_CONNECT_MAX_MS) {
        timeout = TUI_SOLOIST_CONNECT_MAX_MS;
    }
    if (w->config.data_dir[0] != '\0') {
        endpoint_t found;

        if (endpoint_load(w->config.data_dir, &found) == 0) {
            endpoint = found; /* the daemon may have been restarted on another port */
        }
    }
    if (ws_connect(ws, endpoint.addr, endpoint.port, timeout) != 0) {
        return -1;
    }
    if (soloist_wait_auth_state(ws, &auth) != SOLOIST_OK ||
        soloist_wait_logged_in(ws, &auth, TUI_SOLOIST_LOGIN_GRACE_MS) != SOLOIST_OK) {
        ws_close(ws);
        return -1;
    }
    *out_logged_in = auth.logged_in;
    if (auth.logged_in && soloist_send_command(ws, SOLOIST_CMD_GET_STATE, NULL) != SOLOIST_OK) {
        ws_close(ws);
        return -1;
    }
    return 0;
}

static void tui_soloist_sleep_until_stop(tui_soloist_t *w, uint32_t ms)
{
    uint32_t waited = 0U;

    while (waited < ms && !tui_soloist_stopping(w)) {
        platform_sleep_ms(TUI_SOLOIST_POLL_MS);
        waited += TUI_SOLOIST_POLL_MS;
    }
}

static void tui_soloist_thread(void *arg)
{
    tui_soloist_t *w = (tui_soloist_t *)arg;
    uint32_t backoff = TUI_SOLOIST_BACKOFF_FIRST_MS;

    while (!tui_soloist_stopping(w)) {
        spotic_ws_t ws;
        bool logged_in = false;
        bool alive = true;

        memset(&ws, 0, sizeof(ws));
        ws.sock = SPOTIC_INVALID_SOCKET;
        if (tui_soloist_open(w, &ws, &logged_in) != 0) {
            tui_soloist_set_connected(w, false, false);
            tui_soloist_sleep_until_stop(w, backoff);
            backoff = (backoff * 2U > TUI_SOLOIST_BACKOFF_MAX_MS) ? TUI_SOLOIST_BACKOFF_MAX_MS : backoff * 2U;
            continue;
        }
        backoff = TUI_SOLOIST_BACKOFF_FIRST_MS;
        tui_soloist_set_connected(w, true, logged_in);
        if (!logged_in) {
            tui_soloist_set_error(w, "Soloist is not logged in");
        }

        while (alive && !tui_soloist_stopping(w)) {
            soloist_event_t event;
            tui_scmd_t cmd;
            int rc;

            while (alive && tui_soloist_pop(w, &cmd)) {
                alive = (tui_soloist_send(w, &ws, &cmd) == SOLOIST_OK);
            }
            if (!alive) {
                break;
            }
            rc = soloist_poll_event(&ws, TUI_SOLOIST_POLL_MS, &event);
            if (rc == SOLOIST_ERR_IO) {
                alive = false;
            } else if (rc == SOLOIST_OK && tui_soloist_handle_event(w, &event)) {
                alive = (soloist_send_command(&ws, SOLOIST_CMD_GET_STATE, NULL) == SOLOIST_OK);
            }
        }
        ws_close(&ws);
        tui_soloist_set_connected(w, false, false);
    }
}

/* --------------------------------------------------------------- public API */

int tui_soloist_start(tui_soloist_t *w, const tui_soloist_config_t *config)
{
    memset(w, 0, sizeof(*w));
    w->config = *config;
    if (platform_mutex_init(&w->mutex) != 0) {
        return -1;
    }
    if (platform_thread_create(&w->thread, tui_soloist_thread, w) != 0) {
        platform_mutex_destroy(&w->mutex);
        return -1;
    }
    w->started = true;
    return 0;
}

int tui_soloist_post(tui_soloist_t *w, const tui_scmd_t *cmd)
{
    int rc = -1;

    if (!w->started || cmd->kind < TUI_SCMD_PLAY_URI || cmd->kind > TUI_SCMD_GET_STATE) {
        return -1;
    }
    if (cmd->kind == TUI_SCMD_PLAY_URI && memchr(cmd->uri, '\0', sizeof(cmd->uri)) == NULL) {
        return -1; /* never read past the buffer later */
    }
    platform_mutex_lock(&w->mutex);
    if (w->shared.connected && w->queue_count < TUI_SOLOIST_QUEUE_CAP) {
        w->queue[(w->queue_head + w->queue_count) % TUI_SOLOIST_QUEUE_CAP] = *cmd;
        ++w->queue_count;
        rc = 0;
    }
    platform_mutex_unlock(&w->mutex);
    return rc;
}

void tui_soloist_snapshot(tui_soloist_t *w, tui_soloist_snapshot_t *out)
{
    platform_mutex_lock(&w->mutex);
    *out = w->shared;
    platform_mutex_unlock(&w->mutex);
}

void tui_soloist_stop(tui_soloist_t *w)
{
    if (!w->started) {
        return;
    }
    platform_mutex_lock(&w->mutex);
    w->stop = true;
    platform_mutex_unlock(&w->mutex);
    (void)platform_thread_join(&w->thread);
    platform_mutex_destroy(&w->mutex);
    w->started = false;
}
