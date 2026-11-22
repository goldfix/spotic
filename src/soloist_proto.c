/** @file soloist_proto.c
 *  @brief Soloist JSON protocol implementation on top of cJSON.
 */

#include "soloist_proto.h"

#include "cJSON.h"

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

/** Copies `src` into `dst`, truncating on overflow (never overruns). */
static void soloist_copy_bounded(char *dst, size_t cap, const char *src)
{
    size_t len;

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
    default:
        return NULL;
    }
}

int soloist_wait_auth_state(spotic_ws_t *ws, soloist_auth_state_t *out_auth)
{
    unsigned int attempt;

    if (ws == NULL || out_auth == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    memset(out_auth, 0, sizeof(*out_auth));

    for (attempt = 0U; attempt < SOLOIST_MAX_PENDING_EVENTS; ++attempt) {
        char *text = NULL;
        size_t text_len = 0U;
        cJSON *root = NULL;
        const char *type = NULL;
        const cJSON *logged_in = NULL;

        if (ws_recv_text(ws, &text, &text_len) != 0) {
            free(text);
            return SOLOIST_ERR_IO;
        }
        if (text == NULL || text_len == 0U) {
            free(text);
            return SOLOIST_ERR_PROTOCOL;
        }

        root = cJSON_Parse(text);
        free(text);
        if (root == NULL) {
            return SOLOIST_ERR_PROTOCOL;
        }

        type = soloist_json_string(root, "type");
        if (type == NULL || strcmp(type, "auth_state") != 0) {
            cJSON_Delete(root); /* Not the event we are waiting for: ignore it. */
            continue;
        }

        logged_in = cJSON_GetObjectItemCaseSensitive(root, "logged_in");
        if (logged_in == NULL || !cJSON_IsBool(logged_in)) {
            cJSON_Delete(root);
            return SOLOIST_ERR_PROTOCOL;
        }
        out_auth->logged_in = cJSON_IsTrue(logged_in);
        out_auth->is_active = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "is_active"));
        soloist_copy_bounded(out_auth->device_name, sizeof(out_auth->device_name),
                             soloist_json_string(root, "device_name"));
        cJSON_Delete(root);
        return SOLOIST_OK;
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
        char *text = NULL;
        size_t text_len = 0U;
        cJSON *root = NULL;
        const char *type = NULL;

        if (ws_recv_text(ws, &text, &text_len) != 0) {
            free(text);
            return SOLOIST_ERR_IO;
        }
        if (text == NULL || text_len == 0U) {
            free(text);
            return SOLOIST_ERR_PROTOCOL;
        }

        root = cJSON_Parse(text);
        free(text);
        if (root == NULL) {
            return SOLOIST_ERR_PROTOCOL;
        }

        type = soloist_json_string(root, "type");
        if (type != NULL && strcmp(type, "error") == 0) {
            soloist_copy_bounded(err_buf, err_cap,
                                 soloist_json_string(root, "message"));
            if (err_buf != NULL && err_cap > 0U && err_buf[0] == '\0') {
                soloist_copy_bounded(err_buf, err_cap,
                                     "soloist reported an unspecified error");
            }
            cJSON_Delete(root);
            return SOLOIST_ERR_SERVER;
        }
        if (type != NULL && strcmp(type, "command_result") == 0) {
            const char *reported = soloist_json_string(root, "command");

            if (reported != NULL && strcmp(reported, name) == 0) {
                cJSON_Delete(root);
                return SOLOIST_OK;
            }
        }

        /* Asynchronous playback events are expected here: release and retry. */
        cJSON_Delete(root);
    }

    return SOLOIST_ERR_PROTOCOL;
}
