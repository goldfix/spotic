#ifndef SPOTIC_SOLOIST_PROTO_H
#define SPOTIC_SOLOIST_PROTO_H

/**
 * @file soloist_proto.h
 * @brief Spotify Soloist JSON protocol: command builders and event parsers.
 *
 * The network transport (ws_client) is kept completely separate from the JSON
 * layer so payload construction can be unit tested without any socket.
 */

#include "ws_client.h"

#include <stdbool.h>
#include <stddef.h>

/** Capacity of soloist_auth_state_t::device_name, including the terminator. */
#define SOLOIST_DEVICE_NAME_CAP 128U

/** Maximum number of unrelated events tolerated while awaiting a reply. */
#define SOLOIST_MAX_PENDING_EVENTS 64U

/** Commands supported by Iteration 1. */
typedef enum {
    SOLOIST_CMD_PLAY = 0,
    SOLOIST_CMD_PAUSE = 1
} soloist_cmd_type_t;

/** Result codes shared by the protocol helpers (negative values are errors). */
typedef enum {
    SOLOIST_OK = 0,
    SOLOIST_ERR_IO = -1,       /**< Socket error, timeout or premature close. */
    SOLOIST_ERR_PROTOCOL = -2, /**< Malformed JSON or unexpected message flow. */
    SOLOIST_ERR_SERVER = -3    /**< Soloist answered with an `error` event. */
} soloist_status_t;

/** State reported by Soloist's initial `auth_state` event. */
typedef struct {
    bool logged_in;
    bool is_active;
    char device_name[SOLOIST_DEVICE_NAME_CAP];
} soloist_auth_state_t;

/**
 * @brief Serializes a Soloist command into a heap-allocated JSON string.
 *
 * Builds `{"type":"command","command":"play"|"pause"[,"uri":...]}`. The URI is
 * expected to be a canonical Spotify URI already accepted by
 * spotic_validate_uri(); it is JSON-escaped by cJSON.
 *
 * @param cmd Command type (SOLOIST_CMD_PLAY or SOLOIST_CMD_PAUSE).
 * @param canonical_uri Optional validated canonical URI for SOLOIST_CMD_PLAY
 *                      (may be NULL to resume the current context).
 * @return Heap-allocated JSON string owned by the caller (free with free()),
 *         or NULL on allocation failure or an unknown command.
 */
char *soloist_build_command_json(soloist_cmd_type_t cmd, const char *canonical_uri);

/**
 * @brief Returns the wire name of a command ("play" / "pause").
 * @param cmd Command type.
 * @return Static string owned by the library, or NULL for an unknown command.
 */
const char *soloist_command_name(soloist_cmd_type_t cmd);

/**
 * @brief Reads server events until `auth_state` is received and parsed.
 *
 * Unrelated events received before `auth_state` are ignored. The call is bounded
 * both by the socket timeout and by SOLOIST_MAX_PENDING_EVENTS.
 *
 * @param ws Connected WebSocket session.
 * @param out_auth Caller-allocated output; zeroed before parsing. On success it
 *                 describes Soloist's login/device state.
 * @return SOLOIST_OK on success, SOLOIST_ERR_IO on socket failure/timeout,
 *         SOLOIST_ERR_PROTOCOL on malformed or missing `auth_state`.
 */
int soloist_wait_auth_state(spotic_ws_t *ws, soloist_auth_state_t *out_auth);

/**
 * @brief Sends a command and waits for the matching `command_result` or `error`.
 *
 * Asynchronous state broadcasts (`playback_state`, `playback_changed`,
 * `track_changed`, `position_sync`, ...) are read and ignored while waiting.
 *
 * @param ws Connected and authenticated WebSocket session.
 * @param cmd Command to execute.
 * @param canonical_uri Optional validated canonical URI for SOLOIST_CMD_PLAY.
 * @param err_buf Optional caller buffer receiving a human-readable error message.
 * @param err_cap Size of `err_buf` in bytes; ignored when `err_buf` is NULL.
 * @return SOLOIST_OK when `command_result` matched, SOLOIST_ERR_SERVER when
 *         Soloist returned an `error` event, SOLOIST_ERR_IO on socket failure,
 *         SOLOIST_ERR_PROTOCOL on malformed replies or reply timeout.
 */
int soloist_execute_command(spotic_ws_t *ws, soloist_cmd_type_t cmd,
                            const char *canonical_uri, char *err_buf, size_t err_cap);

#endif /* SPOTIC_SOLOIST_PROTO_H */
