/** @file soloist_proto.c
 *  @brief Soloist JSON protocol implementation on top of cJSON.
 */

#include "soloist_proto.h"

#include "cJSON.h"
#include "platform.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/** Creators read from one item (a track has a handful; the bound keeps a hostile frame cheap). */
#define SOLOIST_MAX_CREATORS 16U

static const char *soloist_json_string(const cJSON *object, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);

    if (item == NULL || !cJSON_IsString(item) || item->valuestring == NULL) {
        return NULL;
    }
    return item->valuestring;
}

/**
 * Copies `src` into `dst`, truncating on overflow (never overruns). When `sanitize` is set the
 * text is also made safe to print and the cut never splits a character: control characters,
 * C1 controls (U+0080..U+009F, which some terminals still act on) and bytes that are not valid
 * UTF-8 become '?'. A truncated copy ends on a character boundary.
 */
static size_t soloist_utf8_seq_len(unsigned char lead)
{
    if (lead < 0x80U) {
        return 1U;
    }
    if (lead >= 0xC2U && lead <= 0xDFU) {
        return 2U;
    }
    if (lead >= 0xE0U && lead <= 0xEFU) {
        return 3U;
    }
    if (lead >= 0xF0U && lead <= 0xF4U) {
        return 4U;
    }
    return 0U; /* continuation byte, overlong C0/C1 or beyond U+10FFFF */
}

static void soloist_copy_bounded(char *dst, size_t cap, const char *src, bool sanitize)
{
    size_t written = 0U;
    size_t i = 0U;

    if (dst == NULL || cap == 0U) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    if (!sanitize) {
        size_t len = strlen(src);

        if (len >= cap) {
            len = cap - 1U;
        }
        memcpy(dst, src, len);
        dst[len] = '\0';
        return;
    }

    while (src[i] != '\0' && written + 1U < cap) {
        const unsigned char c = (unsigned char)src[i];
        const size_t seq = soloist_utf8_seq_len(c);

        if (c < 0x20U || c == 0x7FU) {
            dst[written++] = '?';
            ++i;
        } else if (c < 0x80U) {
            dst[written++] = (char)c;
            ++i;
        } else {
            bool valid = (seq != 0U);
            size_t k;

            /* A NUL is not a continuation byte, so the check also stops at the end of the string. */
            for (k = 1U; valid && k < seq; ++k) {
                valid = (((unsigned char)src[i + k] & 0xC0U) == 0x80U);
            }
            if (!valid) {
                dst[written++] = '?';
                ++i;
            } else if (c == 0xC2U && (unsigned char)src[i + 1U] <= 0x9FU) {
                dst[written++] = '?'; /* C1 control */
                i += 2U;
            } else if (written + seq >= cap) {
                break; /* the whole character does not fit: cut before it */
            } else {
                memcpy(dst + written, src + i, seq);
                written += seq;
                i += seq;
            }
        }
    }
    dst[written] = '\0';
}

static const cJSON *soloist_json_object(const cJSON *object, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);

    return cJSON_IsObject(item) ? item : NULL;
}

/** Non-negative finite number, saturated to uint32. */
static bool soloist_json_u32(const cJSON *object, const char *key, uint32_t *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);

    if (!cJSON_IsNumber(item) || !isfinite(item->valuedouble) || item->valuedouble < 0.0) {
        return false;
    }
    *out = (item->valuedouble >= 4294967295.0) ? UINT32_MAX : (uint32_t)item->valuedouble;
    return true;
}

/** decorations.identity.name of an entity envelope, or NULL. */
static const char *soloist_entity_name(const cJSON *entity)
{
    const cJSON *identity = soloist_json_object(soloist_json_object(entity, "decorations"), "identity");

    return soloist_json_string(identity, "name");
}

/** Joins the names of decorations.creators[].entity with ", " (whole names only, bounded). */
static void soloist_join_creators(const cJSON *decorations, char *dst, size_t cap)
{
    const cJSON *creators = cJSON_GetObjectItemCaseSensitive(decorations, "creators");
    const cJSON *creator;
    size_t seen = 0U;
    size_t used = 0U;

    dst[0] = '\0';
    if (!cJSON_IsArray(creators)) {
        return;
    }
    cJSON_ArrayForEach(creator, creators)
    {
        char name[SOLOIST_ARTIST_CAP];
        size_t name_len;

        if (seen++ >= SOLOIST_MAX_CREATORS) {
            break;
        }
        soloist_copy_bounded(name, sizeof(name), soloist_entity_name(soloist_json_object(creator, "entity")), true);
        name_len = strlen(name);
        if (name_len == 0U) {
            continue;
        }
        if (used == 0U) {
            memcpy(dst, name, name_len + 1U);
            used = name_len;
        } else if (used + 2U + name_len < cap) {
            memcpy(dst + used, ", ", 2U);
            memcpy(dst + used + 2U, name, name_len + 1U);
            used += 2U + name_len;
        } else {
            break;
        }
    }
}

/** Reads a playable entity (`item`). An entity without a URI means "nothing loaded". */
static void soloist_parse_item(const cJSON *item, soloist_playback_t *pb)
{
    const char *uri = soloist_json_string(item, "uri");
    const cJSON *decorations = soloist_json_object(item, "decorations");
    const char *type = soloist_json_string(item, "entity_type");
    uint32_t duration = 0U;

    if (uri == NULL || uri[0] == '\0') {
        return;
    }
    pb->has_track = true;
    soloist_copy_bounded(pb->track_uri, sizeof(pb->track_uri), uri, true);
    soloist_copy_bounded(pb->title, sizeof(pb->title), soloist_entity_name(item), true);
    if (soloist_json_u32(soloist_json_object(decorations, "playback"), "duration_ms", &duration)) {
        pb->duration_ms = duration;
    }
    soloist_copy_bounded(pb->album, sizeof(pb->album),
                         soloist_entity_name(soloist_json_object(soloist_json_object(decorations, "parent"), "entity")),
                         true);
    soloist_join_creators(decorations, pb->artist, sizeof(pb->artist));
    if (pb->artist[0] == '\0' && type != NULL && strcmp(type, "episode") == 0) {
        soloist_copy_bounded(pb->artist, sizeof(pb->artist), pb->album, false); /* the show */
    }
}

static void soloist_parse_position(const cJSON *position, soloist_event_t *out)
{
    const cJSON *speed = cJSON_GetObjectItemCaseSensitive(position, "speed");
    const cJSON *stamp = cJSON_GetObjectItemCaseSensitive(position, "timestamp_ms");
    uint32_t position_ms = 0U;

    if (!soloist_json_u32(position, "position_ms", &position_ms)) {
        return;
    }
    out->playback.position_ms = position_ms;
    out->playback.has_position = true;
    out->playback.speed_milli = 1000U; /* the documented "real time" when the field is absent */
    if (cJSON_IsNumber(speed) && isfinite(speed->valuedouble)) {
        if (speed->valuedouble <= 0.0) {
            out->playback.speed_milli = 0U;
        } else if (speed->valuedouble >= 100.0) {
            out->playback.speed_milli = 100000U;
        } else {
            out->playback.speed_milli = (uint32_t)(speed->valuedouble * 1000.0 + 0.5);
        }
    }
    if (cJSON_IsNumber(stamp) && isfinite(stamp->valuedouble) && stamp->valuedouble > 0.0 &&
        stamp->valuedouble < 1.0e15) {
        out->position_timestamp_ms = (uint64_t)stamp->valuedouble;
    }
    out->fields |= SOLOIST_FIELD_POSITION;
}

/** Reads whichever of the playback fields the frame carries; the caller decides what is mandatory. */
static void soloist_parse_playback_fields(const cJSON *root, soloist_event_t *out)
{
    const char *status = soloist_json_string(root, "status");
    const cJSON *item = soloist_json_object(root, "item");
    const cJSON *context = soloist_json_object(root, "context");
    const cJSON *options = soloist_json_object(root, "options");
    const cJSON *volume = cJSON_GetObjectItemCaseSensitive(root, "volume");

    if (status != NULL) {
        soloist_copy_bounded(out->playback.status, sizeof(out->playback.status), status, true);
        soloist_copy_bounded(out->playback_status, sizeof(out->playback_status), status, true);
        out->fields |= SOLOIST_FIELD_STATUS;
    }
    if (item != NULL) {
        soloist_parse_item(item, &out->playback);
        out->fields |= SOLOIST_FIELD_ITEM;
    }
    if (context != NULL) {
        soloist_copy_bounded(out->playback.context_uri, sizeof(out->playback.context_uri),
                             soloist_json_string(context, "uri"), true);
        soloist_copy_bounded(out->playback.context_name, sizeof(out->playback.context_name),
                             soloist_entity_name(context), true);
        out->fields |= SOLOIST_FIELD_CONTEXT;
    }
    soloist_parse_position(soloist_json_object(root, "position"), out);
    if (options != NULL) {
        const cJSON *shuffle = cJSON_GetObjectItemCaseSensitive(options, "shuffle");
        const char *repeat = soloist_json_string(options, "repeat");
        soloist_repeat_t mode = SOLOIST_REPEAT_OFF;

        if (cJSON_IsBool(shuffle)) {
            out->playback.shuffle = cJSON_IsTrue(shuffle) != 0;
            out->fields |= SOLOIST_FIELD_SHUFFLE;
        }
        if (repeat != NULL && soloist_parse_repeat(repeat, &mode)) {
            out->playback.repeat = mode;
            out->fields |= SOLOIST_FIELD_REPEAT;
        }
    }
    if (cJSON_IsNumber(volume) && isfinite(volume->valuedouble) && volume->valuedouble >= 0.0) {
        out->playback.volume = (volume->valuedouble >= 100.0) ? 100U : (uint8_t)volume->valuedouble;
        out->fields |= SOLOIST_FIELD_VOLUME;
    }
}

static bool soloist_command_is_toggle(soloist_cmd_type_t cmd)
{
    return cmd == SOLOIST_CMD_SET_SHUFFLE || cmd == SOLOIST_CMD_SET_REPEAT_CONTEXT ||
           cmd == SOLOIST_CMD_SET_REPEAT_TRACK;
}

char *soloist_build_command_json(soloist_cmd_type_t cmd, const char *canonical_uri)
{
    const char *name = soloist_command_name(cmd);
    cJSON *root = NULL;
    char *payload = NULL;

    /* A SET_* command without its `enabled` flag would be rejected (or misread) by Soloist. */
    if (name == NULL || soloist_command_is_toggle(cmd)) {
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

char *soloist_build_toggle_json(soloist_cmd_type_t cmd, bool enabled)
{
    const char *name = soloist_command_name(cmd);
    cJSON *root = NULL;
    char *payload = NULL;

    if (name == NULL || !soloist_command_is_toggle(cmd)) {
        return NULL;
    }
    root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }
    if (cJSON_AddStringToObject(root, "type", "command") == NULL ||
        cJSON_AddStringToObject(root, "command", name) == NULL ||
        cJSON_AddBoolToObject(root, "enabled", enabled) == NULL) {
        cJSON_Delete(root);
        return NULL;
    }
    payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return payload;
}

bool soloist_parse_switch(const char *text, bool *out)
{
    if (text == NULL || out == NULL) {
        return false;
    }
    if (strcmp(text, "on") == 0 || strcmp(text, "true") == 0 || strcmp(text, "1") == 0) {
        *out = true;
        return true;
    }
    if (strcmp(text, "off") == 0 || strcmp(text, "false") == 0 || strcmp(text, "0") == 0) {
        *out = false;
        return true;
    }
    return false;
}

bool soloist_parse_repeat(const char *text, soloist_repeat_t *out)
{
    if (text == NULL || out == NULL) {
        return false;
    }
    if (strcmp(text, "off") == 0) {
        *out = SOLOIST_REPEAT_OFF;
    } else if (strcmp(text, "context") == 0) {
        *out = SOLOIST_REPEAT_CONTEXT;
    } else if (strcmp(text, "track") == 0) {
        *out = SOLOIST_REPEAT_TRACK;
    } else {
        return false;
    }
    return true;
}

const char *soloist_repeat_name(soloist_repeat_t mode)
{
    switch (mode) {
    case SOLOIST_REPEAT_OFF:
        return "off";
    case SOLOIST_REPEAT_CONTEXT:
        return "context";
    case SOLOIST_REPEAT_TRACK:
        return "track";
    default:
        return NULL;
    }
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
    case SOLOIST_CMD_SKIP_NEXT:
        return "skip_next";
    case SOLOIST_CMD_SKIP_PREV:
        return "skip_prev";
    case SOLOIST_CMD_SET_SHUFFLE:
        return "set_shuffle";
    case SOLOIST_CMD_SET_REPEAT_CONTEXT:
        return "set_repeat_context";
    case SOLOIST_CMD_SET_REPEAT_TRACK:
        return "set_repeat_track";
    default:
        return NULL;
    }
}

/** Maps a granular playback event name to its kind and to the SOLOIST_FIELD_* it must carry. */
static soloist_event_kind_t soloist_playback_event_kind(const char *type, uint32_t *mandatory_any)
{
    static const struct {
        const char *name;
        soloist_event_kind_t kind;
        uint32_t mandatory_any;
    } table[] = {
        {"playback_changed", SOLOIST_EVENT_PLAYBACK_CHANGED, SOLOIST_FIELD_STATUS},
        {"track_changed", SOLOIST_EVENT_TRACK_CHANGED, SOLOIST_FIELD_ITEM},
        {"position_sync", SOLOIST_EVENT_POSITION_SYNC, SOLOIST_FIELD_POSITION},
        {"options_changed", SOLOIST_EVENT_OPTIONS_CHANGED, SOLOIST_FIELD_SHUFFLE | SOLOIST_FIELD_REPEAT},
        {"context_changed", SOLOIST_EVENT_CONTEXT_CHANGED, SOLOIST_FIELD_CONTEXT},
        {"volume_changed", SOLOIST_EVENT_VOLUME_CHANGED, SOLOIST_FIELD_VOLUME},
    };
    size_t i;

    for (i = 0U; i < sizeof(table) / sizeof(table[0]); ++i) {
        if (strcmp(type, table[i].name) == 0) {
            *mandatory_any = table[i].mandatory_any;
            return table[i].kind;
        }
    }
    return SOLOIST_EVENT_OTHER;
}

soloist_event_kind_t soloist_parse_event(const char *json, size_t len, soloist_event_t *out)
{
    cJSON *root = NULL;
    const char *type = NULL;
    uint32_t mandatory = 0U;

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
        soloist_parse_playback_fields(root, out);
    } else if (soloist_playback_event_kind(type, &mandatory) != SOLOIST_EVENT_OTHER) {
        /* Granular update: it is only usable when the part it exists to carry is present. */
        out->kind = soloist_playback_event_kind(type, &mandatory);
        soloist_parse_playback_fields(root, out);
        if ((out->fields & mandatory) == 0U) {
            out->kind = SOLOIST_EVENT_INVALID;
        }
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

int soloist_poll_event(spotic_ws_t *ws, uint32_t timeout_ms, soloist_event_t *event)
{
    char *text = NULL;
    size_t text_len = 0U;
    int rc;

    if (event == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    memset(event, 0, sizeof(*event));
    if (ws == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    rc = ws_recv_text_timeout(ws, timeout_ms, &text, &text_len);
    if (rc == 2) {
        return SOLOIST_IDLE;
    }
    if (rc != 0) {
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

/** Sends `payload` (a heap string from a builder, freed here; NULL means the builder failed). */
static int soloist_send_owned(spotic_ws_t *ws, char *payload)
{
    int rc = SOLOIST_OK;

    if (payload == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    if (ws_send_text(ws, payload, strlen(payload)) != 0) {
        rc = SOLOIST_ERR_IO;
    }
    free(payload);
    return rc;
}

/**
 * Sends `payload` (freed here) and waits for the `command_result` named `name` or an `error`.
 * Asynchronous state events are skipped until the frame budget runs out.
 */
static int soloist_exchange(spotic_ws_t *ws, const char *name, char *payload, char *err_buf, size_t err_cap)
{
    unsigned int attempt;
    const int rc = soloist_send_owned(ws, payload);

    if (rc != SOLOIST_OK) {
        return rc;
    }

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

int soloist_send_command(spotic_ws_t *ws, soloist_cmd_type_t cmd, const char *canonical_uri)
{
    if (ws == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    return soloist_send_owned(ws, soloist_build_command_json(cmd, canonical_uri));
}

int soloist_send_toggle(spotic_ws_t *ws, soloist_cmd_type_t cmd, bool enabled)
{
    if (ws == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    return soloist_send_owned(ws, soloist_build_toggle_json(cmd, enabled));
}

int soloist_execute_command(spotic_ws_t *ws, soloist_cmd_type_t cmd,
                            const char *canonical_uri, char *err_buf, size_t err_cap)
{
    const char *name = soloist_command_name(cmd);

    if (err_buf != NULL && err_cap > 0U) {
        err_buf[0] = '\0';
    }
    if (ws == NULL || name == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    return soloist_exchange(ws, name, soloist_build_command_json(cmd, canonical_uri), err_buf, err_cap);
}

int soloist_execute_toggle(spotic_ws_t *ws, soloist_cmd_type_t cmd, bool enabled, char *err_buf,
                           size_t err_cap)
{
    const char *name = soloist_command_name(cmd);

    if (err_buf != NULL && err_cap > 0U) {
        err_buf[0] = '\0';
    }
    if (ws == NULL || name == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    return soloist_exchange(ws, name, soloist_build_toggle_json(cmd, enabled), err_buf, err_cap);
}

int soloist_set_repeat(spotic_ws_t *ws, soloist_repeat_t mode, char *err_buf, size_t err_cap)
{
    /* Soloist has two independent flags: exactly one of them (or none) may be on, and the one that
     * is being turned off goes first so the two are never both enabled. */
    soloist_cmd_type_t first;
    soloist_cmd_type_t second;
    bool second_enabled = true;
    int rc;

    switch (mode) {
    case SOLOIST_REPEAT_OFF:
        first = SOLOIST_CMD_SET_REPEAT_TRACK;
        second = SOLOIST_CMD_SET_REPEAT_CONTEXT;
        second_enabled = false;
        break;
    case SOLOIST_REPEAT_CONTEXT:
        first = SOLOIST_CMD_SET_REPEAT_TRACK;
        second = SOLOIST_CMD_SET_REPEAT_CONTEXT;
        break;
    case SOLOIST_REPEAT_TRACK:
        first = SOLOIST_CMD_SET_REPEAT_CONTEXT;
        second = SOLOIST_CMD_SET_REPEAT_TRACK;
        break;
    default:
        if (err_buf != NULL && err_cap > 0U) {
            err_buf[0] = '\0';
        }
        return SOLOIST_ERR_PROTOCOL;
    }
    rc = soloist_execute_toggle(ws, first, false, err_buf, err_cap);
    if (rc != SOLOIST_OK) {
        return rc;
    }
    return soloist_execute_toggle(ws, second, second_enabled, err_buf, err_cap);
}

int soloist_wait_logged_in(spotic_ws_t *ws, soloist_auth_state_t *auth, uint32_t grace_ms)
{
    uint64_t deadline;

    if (ws == NULL || auth == NULL) {
        return SOLOIST_ERR_PROTOCOL;
    }
    deadline = platform_now_ms() + (uint64_t)grace_ms;
    while (!auth->logged_in && platform_now_ms() < deadline) {
        unsigned int attempt;
        bool answered = false;
        int rc;

        platform_sleep_ms(SOLOIST_LOGIN_POLL_MS);
        rc = soloist_send_owned(ws, soloist_build_command_json(SOLOIST_CMD_GET_AUTH_STATE, NULL));
        if (rc != SOLOIST_OK) {
            return rc;
        }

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
    unsigned int attempt;
    int rc;

    if (out_status != NULL && status_cap > 0U) {
        out_status[0] = '\0';
    }
    if (ws == NULL || out_status == NULL || status_cap == 0U) {
        return SOLOIST_ERR_PROTOCOL;
    }
    rc = soloist_send_owned(ws, soloist_build_command_json(SOLOIST_CMD_GET_STATE, NULL));
    if (rc != SOLOIST_OK) {
        return rc;
    }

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

/* ---- accumulated playback state ---------------------------------------- */

static bool soloist_status_is_playing(const soloist_playback_t *state)
{
    return strcmp(state->status, "playing") == 0;
}

uint32_t soloist_playback_position_at(const soloist_playback_t *state, uint64_t now_ms)
{
    uint64_t position;

    if (state == NULL || !state->has_position) {
        return 0U;
    }
    position = state->position_ms;
    if (soloist_status_is_playing(state) && state->speed_milli > 0U && now_ms > state->position_updated_ms) {
        uint64_t elapsed = now_ms - state->position_updated_ms;

        if (elapsed > UINT32_MAX) {
            elapsed = UINT32_MAX; /* keeps the product below 2^64 (speed <= 100000) */
        }
        position += elapsed * state->speed_milli / 1000U;
    }
    if (state->duration_ms > 0U && position > state->duration_ms) {
        position = state->duration_ms;
    }
    return (position > UINT32_MAX) ? UINT32_MAX : (uint32_t)position;
}

static void soloist_clear_item(soloist_playback_t *state)
{
    state->has_track = false;
    state->track_uri[0] = '\0';
    state->title[0] = '\0';
    state->artist[0] = '\0';
    state->album[0] = '\0';
    state->duration_ms = 0U;
}

static void soloist_clear_context(soloist_playback_t *state)
{
    state->context_uri[0] = '\0';
    state->context_name[0] = '\0';
}

/** Everything a UI can observe: the anchor time alone is bookkeeping. */
static bool soloist_playback_same(const soloist_playback_t *a, const soloist_playback_t *b)
{
    return strcmp(a->status, b->status) == 0 && a->has_track == b->has_track &&
           strcmp(a->track_uri, b->track_uri) == 0 && strcmp(a->title, b->title) == 0 &&
           strcmp(a->artist, b->artist) == 0 && strcmp(a->album, b->album) == 0 &&
           strcmp(a->context_uri, b->context_uri) == 0 && strcmp(a->context_name, b->context_name) == 0 &&
           a->duration_ms == b->duration_ms && a->has_position == b->has_position &&
           a->position_ms == b->position_ms && a->speed_milli == b->speed_milli &&
           a->has_options == b->has_options && a->shuffle == b->shuffle && a->repeat == b->repeat &&
           a->has_volume == b->has_volume && a->volume == b->volume;
}

bool soloist_playback_apply_event(soloist_playback_t *state, const soloist_event_t *event, uint64_t now_ms,
                                  uint64_t unix_now_ms)
{
    soloist_playback_t before;
    uint32_t fields;

    if (state == NULL || event == NULL) {
        return false;
    }
    switch (event->kind) {
    case SOLOIST_EVENT_PLAYBACK_STATE:
    case SOLOIST_EVENT_PLAYBACK_CHANGED:
    case SOLOIST_EVENT_TRACK_CHANGED:
    case SOLOIST_EVENT_POSITION_SYNC:
    case SOLOIST_EVENT_OPTIONS_CHANGED:
    case SOLOIST_EVENT_CONTEXT_CHANGED:
    case SOLOIST_EVENT_VOLUME_CHANGED:
        break;
    default:
        return false;
    }
    before = *state;
    fields = event->fields;

    if ((fields & SOLOIST_FIELD_STATUS) != 0U) {
        if ((fields & SOLOIST_FIELD_POSITION) == 0U && state->has_position) {
            /* Freeze the position at its current value: the new status changes how it advances. */
            state->position_ms = soloist_playback_position_at(state, now_ms);
            state->position_updated_ms = now_ms;
        }
        soloist_copy_bounded(state->status, sizeof(state->status), event->playback.status, false);
    }

    if ((fields & SOLOIST_FIELD_ITEM) != 0U) {
        soloist_clear_item(state);
        if (event->playback.has_track) {
            state->has_track = true;
            soloist_copy_bounded(state->track_uri, sizeof(state->track_uri), event->playback.track_uri, false);
            soloist_copy_bounded(state->title, sizeof(state->title), event->playback.title, false);
            soloist_copy_bounded(state->artist, sizeof(state->artist), event->playback.artist, false);
            soloist_copy_bounded(state->album, sizeof(state->album), event->playback.album, false);
            state->duration_ms = event->playback.duration_ms;
        }
    } else if (event->kind == SOLOIST_EVENT_PLAYBACK_STATE) {
        soloist_clear_item(state);
    }
    /* A new item starts over (track_changed: even the same URI, e.g. repeat track); a position carried by the
     * same event, applied below, takes precedence. Without this a snapshot that switches track but has no
     * position would keep the previous track's anchor. */
    if (event->kind == SOLOIST_EVENT_TRACK_CHANGED || strcmp(before.track_uri, state->track_uri) != 0) {
        state->position_ms = 0U;
        state->position_updated_ms = now_ms;
    }

    if ((fields & SOLOIST_FIELD_CONTEXT) != 0U) {
        soloist_copy_bounded(state->context_uri, sizeof(state->context_uri), event->playback.context_uri, false);
        soloist_copy_bounded(state->context_name, sizeof(state->context_name), event->playback.context_name, false);
    } else if (event->kind == SOLOIST_EVENT_PLAYBACK_STATE) {
        soloist_clear_context(state);
    }

    if ((fields & SOLOIST_FIELD_POSITION) != 0U) {
        uint64_t position = event->playback.position_ms;
        const uint32_t speed = event->playback.speed_milli;

        /* The anchor is stamped with the server clock: part of its age is transport delay. */
        if (speed > 0U && event->position_timestamp_ms != 0U && unix_now_ms >= event->position_timestamp_ms) {
            const uint64_t lag = unix_now_ms - event->position_timestamp_ms;

            if (lag <= SOLOIST_POSITION_MAX_LAG_MS) {
                position += lag * speed / 1000U;
            }
        }
        state->has_position = true;
        state->position_ms = (position > UINT32_MAX) ? UINT32_MAX : (uint32_t)position;
        state->speed_milli = speed;
        state->position_updated_ms = now_ms;
    }

    if ((fields & SOLOIST_FIELD_SHUFFLE) != 0U) {
        state->has_options = true;
        state->shuffle = event->playback.shuffle;
    }
    if ((fields & SOLOIST_FIELD_REPEAT) != 0U) {
        state->has_options = true;
        state->repeat = event->playback.repeat;
    }
    if ((fields & SOLOIST_FIELD_VOLUME) != 0U) {
        state->has_volume = true;
        state->volume = event->playback.volume;
    }

    return !soloist_playback_same(&before, state);
}
