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

/** Capacity of soloist_event_t::command, including the terminator. */
#define SOLOIST_COMMAND_NAME_CAP 32U

/** Capacity of soloist_event_t::message, including the terminator. */
#define SOLOIST_MESSAGE_CAP 256U

/** Capacity of soloist_event_t::playback_status, including the terminator. */
#define SOLOIST_STATUS_CAP 16U

/** Maximum number of unrelated events tolerated while awaiting a reply. */
#define SOLOIST_MAX_PENDING_EVENTS 64U

/**
 * How long a "not logged in" answer is re-checked before it is believed. Soloist opens its
 * WebSocket *before* the stored session finishes restoring (a network login of a few hundred
 * milliseconds), so the first `auth_state` after a start is often a transient `logged_in=false`.
 */
#define SOLOIST_LOGIN_GRACE_MS 3000U

/** Delay between two `get_auth_state` queries while waiting for the session to restore. */
#define SOLOIST_LOGIN_POLL_MS 200U

/** Commands spotic can send. */
typedef enum {
    SOLOIST_CMD_PLAY = 0,
    SOLOIST_CMD_PAUSE = 1,
    SOLOIST_CMD_GET_STATE = 2, /**< Query: answered by `playback_state`, no `command_result`. */
    SOLOIST_CMD_GET_AUTH_STATE = 3 /**< Query: answered by `auth_state`, allowed before login. */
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

/** Classification of a single server event (see soloist_parse_event()). */
typedef enum {
    SOLOIST_EVENT_INVALID = 0,   /**< Not a JSON object with a string `type`, or a malformed known event. */
    SOLOIST_EVENT_OTHER,         /**< Well-formed event that spotic does not act on (track_changed, ...). */
    SOLOIST_EVENT_AUTH_STATE,    /**< `auth_state`; see soloist_event_t::auth. */
    SOLOIST_EVENT_COMMAND_RESULT,/**< `command_result`; see soloist_event_t::command. */
    SOLOIST_EVENT_ERROR,         /**< `error`; see soloist_event_t::message. */
    SOLOIST_EVENT_PLAYBACK_STATE /**< `playback_state`; see soloist_event_t::playback_status. */
} soloist_event_kind_t;

/** Parsed view of one server event. Only the field matching `kind` is meaningful. */
typedef struct {
    soloist_event_kind_t kind;
    soloist_auth_state_t auth;
    char command[SOLOIST_COMMAND_NAME_CAP];
    char message[SOLOIST_MESSAGE_CAP];
    char playback_status[SOLOIST_STATUS_CAP]; /**< idle/playing/paused/buffering, empty when absent. */
} soloist_event_t;

/**
 * @brief Parses and classifies one JSON text frame received from Soloist.
 *
 * Pure function: no I/O and no global state. The input is untrusted. Strings
 * are copied into the fixed-size fields of `out` and truncated on overflow;
 * control characters in `error` messages are replaced by '?' so a hostile or
 * buggy server cannot inject terminal escape sequences through spotic's output.
 *
 * @param json Frame payload (not required to be null-terminated); may be NULL.
 * @param len Payload length in bytes.
 * @param out Caller-allocated output, zeroed on entry; must not be NULL.
 * @return The event kind (also stored in `out->kind`).
 */
soloist_event_kind_t soloist_parse_event(const char *json, size_t len, soloist_event_t *out);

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
 * Unrelated events received before `auth_state` are ignored, including frames
 * that are not valid JSON. The call is bounded both by the socket timeout and
 * by SOLOIST_MAX_PENDING_EVENTS.
 *
 * @param ws Connected WebSocket session.
 * @param out_auth Caller-allocated output; zeroed before parsing. On success it
 *                 describes Soloist's login/device state.
 * @return SOLOIST_OK on success, SOLOIST_ERR_IO on socket failure/timeout or
 *         server Close, SOLOIST_ERR_PROTOCOL if no valid `auth_state` arrived
 *         within SOLOIST_MAX_PENDING_EVENTS frames.
 */
int soloist_wait_auth_state(spotic_ws_t *ws, soloist_auth_state_t *out_auth);

/**
 * @brief Gives a restoring session time to finish before reporting "not logged in".
 *
 * Does nothing when `auth->logged_in` is already true. Otherwise it sends `get_auth_state`
 * every SOLOIST_LOGIN_POLL_MS until Soloist reports `logged_in=true` or `grace_ms` elapse,
 * updating `*auth` with the latest answer. A Soloist that rejects the query with an `error`
 * event is treated as "cannot tell": the current `*auth` is kept and SOLOIST_OK returned.
 *
 * @param ws Connected WebSocket session.
 * @param auth In/out: the state read by soloist_wait_auth_state().
 * @param grace_ms Maximum wait (use SOLOIST_LOGIN_GRACE_MS).
 * @return SOLOIST_OK (the caller must still inspect `auth->logged_in`), SOLOIST_ERR_IO on a
 *         socket failure/timeout or server Close, SOLOIST_ERR_PROTOCOL when no `auth_state`
 *         answer arrived within SOLOIST_MAX_PENDING_EVENTS frames.
 */
int soloist_wait_logged_in(spotic_ws_t *ws, soloist_auth_state_t *auth, uint32_t grace_ms);

/**
 * @brief Asks Soloist for a playback snapshot and extracts its `status` string.
 *
 * Sends `get_state` and waits for the `playback_state` reply, ignoring unrelated
 * events (up to SOLOIST_MAX_PENDING_EVENTS frames). Requires a logged-in session.
 *
 * @param ws Connected and authenticated WebSocket session.
 * @param out_status Caller buffer receiving the sanitized status ("playing", ...);
 *                   empty when the snapshot carries none.
 * @param status_cap Capacity of `out_status` (use SOLOIST_STATUS_CAP).
 * @return SOLOIST_OK, SOLOIST_ERR_SERVER when Soloist answered with `error`,
 *         SOLOIST_ERR_IO on socket failure/timeout, SOLOIST_ERR_PROTOCOL when no
 *         snapshot arrived within the frame budget.
 */
int soloist_query_playback_status(spotic_ws_t *ws, char *out_status, size_t status_cap);

/**
 * @brief Sends a command and waits for the matching `command_result` or `error`.
 *
 * Asynchronous state broadcasts (`playback_state`, `playback_changed`,
 * `track_changed`, `position_sync`, ...) and malformed frames are read and
 * ignored while waiting, up to SOLOIST_MAX_PENDING_EVENTS frames.
 *
 * @param ws Connected and authenticated WebSocket session.
 * @param cmd Command to execute.
 * @param canonical_uri Optional validated canonical URI for SOLOIST_CMD_PLAY.
 * @param err_buf Optional caller buffer receiving a human-readable error message.
 * @param err_cap Size of `err_buf` in bytes; ignored when `err_buf` is NULL.
 * @return SOLOIST_OK when `command_result` matched, SOLOIST_ERR_SERVER when
 *         Soloist returned an `error` event, SOLOIST_ERR_IO on socket failure,
 *         timeout or server Close, SOLOIST_ERR_PROTOCOL when no matching reply
 *         arrived within SOLOIST_MAX_PENDING_EVENTS frames.
 */
int soloist_execute_command(spotic_ws_t *ws, soloist_cmd_type_t cmd,
                            const char *canonical_uri, char *err_buf, size_t err_cap);

#endif /* SPOTIC_SOLOIST_PROTO_H */
