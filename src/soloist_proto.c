/** @file soloist_proto.c
 *  @brief Soloist JSON protocol implementation on top of cJSON.
 */

#include "soloist_proto.h"

#include "cJSON.h"
#include "platform.h"

#include <stdlib.h>
#include <string.h>

static const char *soloist_json_string(const cJSON *object, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);

    if (item == NULL || !cJSON_IsString(item) || item->valuestring == NULL) {
        return NULL;
    }
    return item->valuestring;
}

/**
 * Copies `src` into `dst`, truncating on overflow (never overruns). When
 * `sanitize` is set, control characters are replaced by '?'.
 */
static void soloist_copy_bounded(char *dst, size_t cap, const char *src, bool sanitize)
{
    size_t len;
    size_t i;

    if (dst == NULL || cap == 0U) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    len = strlen(src);
    if (len >= cap) {
        len = cap - 1U;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';

    if (sanitize) {
        for (i = 0U; i < len; ++i) {
            const unsigned char c = (unsigned char)dst[i];

            if (c < 0x20U || c == 0x7FU) {
                dst[i] = '?';
            }
        }
    }
}

char *soloist_build_command_json(soloist_cmd_type_t cmd, const char *canonical_uri)
{
    const char *name = soloist_command_name(cmd);
    cJSON *root = NULL;
    char *payload = NULL;

    if (name == NULL) {
        return NULL;
    }

    root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }
    if (cJSON_AddStringToObject(root, "type", "command") == NULL ||
        cJSON_AddStringToObject(root, "command", name) == NULL) {
        cJSON_Delete(root);
        return NULL;
    }
    if (canonical_uri != NULL &&
        cJSON_AddStringToObject(root, "uri", canonical_uri) == NULL) {
        cJSON_Delete(root);
        return NULL;
    }

    payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return payload; /* cJSON uses malloc/free by default: callers use free(). */
}

const char *soloist_command_name(soloist_cmd_type_t cmd)
{
    switch (cmd) {
    case SOLOIST_CMD_PLAY:
        return "play";
    case SOLOIST_CMD_PAUSE:
        return "pause";
    case SOLOIST_CMD_GET_STATE:
        return "get_state";
    case SOLOIST_CMD_GET_AUTH_STATE:
        return "get_auth_state";
    default:
        return NULL;
    }
}

soloist_event_kind_t soloist_parse_event(const char *json, size_t len, soloist_event_t *out)
{
    cJSON *root = NULL;
    const char *type = NULL;

    if (out == NULL) {
        return SOLOIST_EVENT_INVALID;
    }
    memset(out, 0, sizeof(*out));
    if (json == NULL || len == 0U) {
        return SOLOIST_EVENT_INVALID;
    }

    /* Length-bounded parse: a frame with an embedded NUL must not be cut short. */
    root = cJSON_ParseWithLength(json, len);
    if (root == NULL || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return SOLOIST_EVENT_INVALID;
    }

    type = soloist_json_string(root, "type");
    if (type == NULL) {
        cJSON_Delete(root);
        return SOLOIST_EVENT_INVALID;
    }

    out->kind = SOLOIST_EVENT_OTHER;
    if (strcmp(type, "auth_state") == 0) {
        const cJSON *logged_in = cJSON_GetObjectItemCaseSensitive(root, "logged_in");

        if (logged_in == NULL || !cJSON_IsBool(logged_in)) {
            out->kind = SOLOIST_EVENT_INVALID;
        } else {
            out->kind = SOLOIST_EVENT_AUTH_STATE;
            out->auth.logged_in = cJSON_IsTrue(logged_in) != 0;
            out->auth.is_active =
                cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "is_active")) != 0;
            soloist_copy_bounded(out->auth.device_name, sizeof(out->auth.device_name),
                                 soloist_json_string(root, "device_name"), true);
        }
    } else if (strcmp(type, "command_result") == 0) {
        out->kind = SOLOIST_EVENT_COMMAND_RESULT;
        soloist_copy_bounded(out->command, sizeof(out->command),
                             soloist_json_string(root, "command"), true);
    } else if (strcmp(type, "playback_state") == 0) {
        out->kind = SOLOIST_EVENT_PLAYBACK_STATE;
        soloist_copy_bounded(out->playback_status, sizeof(out->playback_status),
                             soloist_json_string(root, "status"), true);
    } else if (strcmp(type, "error") == 0) {
        out->kind = SOLOIST_EVENT_ERROR;
        soloist_copy_bounded(out->message, sizeof(out->message),
                             soloist_json_string(root, "message"), true);
        if (out->message[0] == '\0') {
            soloist_copy_bounded(out->message, sizeof(out->message),
                                 "soloist reported an unspecified error", false);
        }
    }

    cJSON_Delete(root);
    return out->kind;
}

/**
 * Reads the next frame and classifies it.
 * @return SOLOIST_OK when `event` is filled (possibly INVALID/OTHER),
 *         SOLOIST_ERR_IO on socket failure, timeout or server Close.
 */
static int soloist_next_event(spotic_ws_t *ws, soloist_event_t *event)
{
    char *text = NULL;
    size_t text_len = 0U;

    if (ws_recv_text(ws, &text, &text_len) != 0) {
        free(text);
        return SOLOIST_ERR_IO;
    }
    (void)soloist_parse_event(text, text_len, event);
    free(text);
    return SOLOIST_OK;
}

int soloist_wait_auth_state(spotic_ws_t *ws, soloist_auth_state_t *out_auth)
{
    unsigned int attempt;

    if (ws == NULL || out_auth == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    memset(out_auth, 0, sizeof(*out_auth));

    for (attempt = 0U; attempt < SOLOIST_MAX_PENDING_EVENTS; ++attempt) {
        soloist_event_t event;

        if (soloist_next_event(ws, &event) != SOLOIST_OK) {
            return SOLOIST_ERR_IO;
        }
        if (event.kind == SOLOIST_EVENT_AUTH_STATE) {
            *out_auth = event.auth;
            return SOLOIST_OK;
        }
        /* Anything else (including noise) is skipped until the budget runs out. */
    }
    return SOLOIST_ERR_PROTOCOL;
}

int soloist_execute_command(spotic_ws_t *ws, soloist_cmd_type_t cmd,
                            const char *canonical_uri, char *err_buf, size_t err_cap)
{
    const char *name = soloist_command_name(cmd);
    char *payload = NULL;
    unsigned int attempt;

    if (err_buf != NULL && err_cap > 0U) {
        err_buf[0] = '\0';
    }
    if (ws == NULL || name == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }

    payload = soloist_build_command_json(cmd, canonical_uri);
    if (payload == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    if (ws_send_text(ws, payload, strlen(payload)) != 0) {
        free(payload);
        return SOLOIST_ERR_IO;
    }
    free(payload);

    for (attempt = 0U; attempt < SOLOIST_MAX_PENDING_EVENTS; ++attempt) {
        soloist_event_t event;

        if (soloist_next_event(ws, &event) != SOLOIST_OK) {
            return SOLOIST_ERR_IO;
        }
        if (event.kind == SOLOIST_EVENT_ERROR) {
            soloist_copy_bounded(err_buf, err_cap, event.message, false);
            return SOLOIST_ERR_SERVER;
        }
        if (event.kind == SOLOIST_EVENT_COMMAND_RESULT && strcmp(event.command, name) == 0) {
            return SOLOIST_OK;
        }
        /* Asynchronous playback events are expected here: skip and keep waiting. */
    }

    return SOLOIST_ERR_PROTOCOL;
}

int soloist_wait_logged_in(spotic_ws_t *ws, soloist_auth_state_t *auth, uint32_t grace_ms)
{
    uint64_t deadline;

    if (ws == NULL || auth == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    deadline = platform_now_ms() + (uint64_t)grace_ms;
    while (!auth->logged_in && platform_now_ms() < deadline) {
        char *payload;
        unsigned int attempt;
        bool answered = false;

        platform_sleep_ms(SOLOIST_LOGIN_POLL_MS);
        payload = soloist_build_command_json(SOLOIST_CMD_GET_AUTH_STATE, NULL);
        if (payload == NULL) {
            return SOLOIST_ERR_PROTOCOL;
        }
        if (ws_send_text(ws, payload, strlen(payload)) != 0) {
            free(payload);
            return SOLOIST_ERR_IO;
        }
        free(payload);

        /* An auth_state pushed by Soloist on login may arrive before the reply: both are valid. */
        for (attempt = 0U; attempt < SOLOIST_MAX_PENDING_EVENTS && !answered; ++attempt) {
            soloist_event_t event;

            if (soloist_next_event(ws, &event) != SOLOIST_OK) {
                return SOLOIST_ERR_IO;
            }
            if (event.kind == SOLOIST_EVENT_ERROR) {
                return SOLOIST_OK; /* the query is not understood: keep what we know */
            }
            if (event.kind == SOLOIST_EVENT_AUTH_STATE) {
                *auth = event.auth;
                answered = true;
            }
        }
        if (!answered) {
            return SOLOIST_ERR_PROTOCOL;
        }
    }
    return SOLOIST_OK;
}

int soloist_query_playback_status(spotic_ws_t *ws, char *out_status, size_t status_cap)
{
    char *payload = NULL;
    unsigned int attempt;

    if (out_status != NULL && status_cap > 0U) {
        out_status[0] = '\0';
    }
    if (ws == NULL || out_status == NULL || status_cap == 0U) {
        return SOLOIST_ERR_PROTOCOL;
    }
    payload = soloist_build_command_json(SOLOIST_CMD_GET_STATE, NULL);
    if (payload == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    if (ws_send_text(ws, payload, strlen(payload)) != 0) {
        free(payload);
        return SOLOIST_ERR_IO;
    }
    free(payload);

    for (attempt = 0U; attempt < SOLOIST_MAX_PENDING_EVENTS; ++attempt) {
        soloist_event_t event;

        if (soloist_next_event(ws, &event) != SOLOIST_OK) {
            return SOLOIST_ERR_IO;
        }
        if (event.kind == SOLOIST_EVENT_ERROR) {
            return SOLOIST_ERR_SERVER;
        }
        if (event.kind == SOLOIST_EVENT_PLAYBACK_STATE) {
            soloist_copy_bounded(out_status, status_cap, event.playback_status, false);
            return SOLOIST_OK;
        }
    }
    return SOLOIST_ERR_PROTOCOL;
}
