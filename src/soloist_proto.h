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
#include <stdint.h>

/** Capacity of soloist_auth_state_t::device_name, including the terminator. */
#define SOLOIST_DEVICE_NAME_CAP 128U

/** Capacity of soloist_event_t::command, including the terminator. */
#define SOLOIST_COMMAND_NAME_CAP 32U

/** Capacity of soloist_event_t::message, including the terminator. */
#define SOLOIST_MESSAGE_CAP 256U

/** Capacity of soloist_event_t::playback_status, including the terminator. */
#define SOLOIST_STATUS_CAP 16U

/** Capacities of the text fields of soloist_playback_t (UTF-8, including the terminator). */
#define SOLOIST_URI_CAP 128U
#define SOLOIST_TITLE_CAP 256U
#define SOLOIST_ARTIST_CAP 256U
#define SOLOIST_ALBUM_CAP 256U
#define SOLOIST_CONTEXT_NAME_CAP 256U

/** Position anchors older than this (server clock vs. local clock) are not corrected for latency. */
#define SOLOIST_POSITION_MAX_LAG_MS 10000U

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
    SOLOIST_CMD_GET_AUTH_STATE = 3, /**< Query: answered by `auth_state`, allowed before login. */
    SOLOIST_CMD_SKIP_NEXT = 4,
    SOLOIST_CMD_SKIP_PREV = 5,
    /** @name Commands that carry an `enabled` flag: build them with soloist_build_toggle_json(). */
    /**@{*/
    SOLOIST_CMD_SET_SHUFFLE = 6,
    SOLOIST_CMD_SET_REPEAT_CONTEXT = 7,
    SOLOIST_CMD_SET_REPEAT_TRACK = 8
    /**@}*/
} soloist_cmd_type_t;

/** Repeat modes as exposed by `playback_state.options.repeat`. */
typedef enum {
    SOLOIST_REPEAT_OFF = 0,
    SOLOIST_REPEAT_CONTEXT = 1,
    SOLOIST_REPEAT_TRACK = 2
} soloist_repeat_t;

/** Result codes shared by the protocol helpers (negative values are errors). */
typedef enum {
    SOLOIST_OK = 0,
    SOLOIST_ERR_IO = -1,       /**< Socket error, timeout or premature close. */
    SOLOIST_ERR_PROTOCOL = -2, /**< Malformed JSON or unexpected message flow. */
    SOLOIST_ERR_SERVER = -3,   /**< Soloist answered with an `error` event. */
    SOLOIST_IDLE = 1           /**< soloist_poll_event(): nothing arrived within the timeout. */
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
    SOLOIST_EVENT_OTHER,         /**< Well-formed event that spotic does not act on (queue_changed, ...). */
    SOLOIST_EVENT_AUTH_STATE,    /**< `auth_state`; see soloist_event_t::auth. */
    SOLOIST_EVENT_COMMAND_RESULT,/**< `command_result`; see soloist_event_t::command. */
    SOLOIST_EVENT_ERROR,         /**< `error`; see soloist_event_t::message. */
    SOLOIST_EVENT_PLAYBACK_STATE,   /**< `playback_state` (full snapshot); see soloist_event_t::playback. */
    SOLOIST_EVENT_PLAYBACK_CHANGED, /**< `playback_changed`: `status` only. */
    SOLOIST_EVENT_TRACK_CHANGED,    /**< `track_changed`: the new `item` (metadata, duration). */
    SOLOIST_EVENT_POSITION_SYNC,    /**< `position_sync`: a new position anchor and speed. */
    SOLOIST_EVENT_OPTIONS_CHANGED,  /**< `options_changed`: shuffle and repeat. */
    SOLOIST_EVENT_CONTEXT_CHANGED,  /**< `context_changed`: album/playlist/artist/station playing. */
    SOLOIST_EVENT_VOLUME_CHANGED    /**< `volume_changed`: volume 0..100. */
} soloist_event_kind_t;

/** Complete playback state accumulated from Soloist events (see soloist_playback_apply_event()). */
typedef struct {
    char status[SOLOIST_STATUS_CAP];     /**< "idle", "playing", "paused", "buffering", empty if unknown. */
    bool has_track;                      /**< true when a track/episode is loaded. */
    char track_uri[SOLOIST_URI_CAP];
    char title[SOLOIST_TITLE_CAP];
    char artist[SOLOIST_ARTIST_CAP];     /**< Creators joined with ", " (the show for an episode without any). */
    char album[SOLOIST_ALBUM_CAP];       /**< Parent entity: the album, or the show of an episode. */
    char context_uri[SOLOIST_URI_CAP];   /**< Album/playlist/artist/station being played, empty if unknown. */
    char context_name[SOLOIST_CONTEXT_NAME_CAP];
    uint32_t duration_ms;                /**< Length of the item, 0 when unknown. */
    bool has_position;                   /**< A position anchor was received. */
    uint32_t position_ms;                /**< Position at `position_updated_ms`. */
    uint32_t speed_milli;                /**< Position speed x1000 (1000 = real time, 0 = not advancing). */
    uint64_t position_updated_ms;        /**< Local monotonic clock (platform_now_ms()) of the anchor. */
    bool has_options;                    /**< shuffle and/or repeat were received. */
    bool shuffle;
    soloist_repeat_t repeat;
    bool has_volume;
    uint8_t volume;                      /**< 0..100. */
} soloist_playback_t;

/** Bits of soloist_event_t::fields: which parts of `playback` the event actually carried. */
#define SOLOIST_FIELD_STATUS 0x01U   /**< `playback.status`. */
#define SOLOIST_FIELD_ITEM 0x02U     /**< The `item` entity (empty entity: no track loaded). */
#define SOLOIST_FIELD_CONTEXT 0x04U  /**< `playback.context_uri` / `context_name`. */
#define SOLOIST_FIELD_POSITION 0x08U /**< position_ms, speed_milli and position_timestamp_ms. */
#define SOLOIST_FIELD_SHUFFLE 0x10U
#define SOLOIST_FIELD_REPEAT 0x20U
#define SOLOIST_FIELD_VOLUME 0x40U

/** Parsed view of one server event. Only the field matching `kind` is meaningful. */
typedef struct {
    soloist_event_kind_t kind;
    soloist_auth_state_t auth;
    char command[SOLOIST_COMMAND_NAME_CAP];
    char message[SOLOIST_MESSAGE_CAP];
    char playback_status[SOLOIST_STATUS_CAP]; /**< idle/playing/paused/buffering, empty when absent. */
    uint32_t fields;                          /**< SOLOIST_FIELD_* present in `playback` (playback events). */
    soloist_playback_t playback;              /**< Only the parts flagged in `fields` are meaningful. */
    uint64_t position_timestamp_ms;           /**< Server Unix time (ms) of the position anchor, 0 if absent. */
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
 * @brief Merges a parsed event into the accumulated playback state.
 *
 * Pure: no I/O, no clock reads. Only the parts the event carried (soloist_event_t::fields) change:
 * `position_sync` never touches title, artist or options; `playback_changed` only sets the status
 * (the position is first frozen at its current interpolated value so it does not jump);
 * `track_changed` replaces the item and restarts the position at 0 (an empty item clears it);
 * `options_changed`, `context_changed` and `volume_changed` set their own fields. A full
 * `playback_state` also clears the item and the context when it does not carry them.
 * A position anchor is corrected for transport latency when the server timestamp is sane
 * (not in the future, at most SOLOIST_POSITION_MAX_LAG_MS old).
 * Events that do not describe playback (auth_state, command_result, ...) change nothing.
 *
 * @param state Accumulated state, updated in place.
 * @param event Event produced by soloist_parse_event().
 * @param now_ms Local monotonic time (platform_now_ms()), stored as the position anchor time.
 * @param unix_now_ms Local wall-clock time in ms since the Unix epoch (platform_unix_time_ms()),
 *                    used only to correct the latency of a position anchor; 0 disables the correction.
 * @return true when at least one observable field changed (the anchor time alone does not count).
 */
bool soloist_playback_apply_event(soloist_playback_t *state, const soloist_event_t *event, uint64_t now_ms,
                                  uint64_t unix_now_ms);

/**
 * @brief Estimates the current position in ms.
 *
 * Advances from the last anchor only while the status is "playing" and the speed is above 0
 * (buffering and pause freeze it), and never exceeds `duration_ms` when that is known.
 * Returns 0 when no position anchor was ever received.
 *
 * @param state Accumulated state.
 * @param now_ms Local monotonic time (platform_now_ms()).
 */
uint32_t soloist_playback_position_at(const soloist_playback_t *state, uint64_t now_ms);

/**
 * @brief Serializes a Soloist command into a heap-allocated JSON string.
 *
 * Builds `{"type":"command","command":"<name>"[,"uri":...]}`. The URI is
 * expected to be a canonical Spotify URI already accepted by
 * spotic_validate_uri(); it is JSON-escaped by cJSON.
 *
 * @param cmd Command without parameters (play, pause, skip_next, skip_prev, get_state,
 *            get_auth_state). The SOLOIST_CMD_SET_* commands need an `enabled` flag and are
 *            refused here: use soloist_build_toggle_json().
 * @param canonical_uri Optional validated canonical URI for SOLOIST_CMD_PLAY
 *                      (may be NULL to resume the current context).
 * @return Heap-allocated JSON string owned by the caller (free with free()),
 *         or NULL on allocation failure, an unknown command or a SET_* command.
 */
char *soloist_build_command_json(soloist_cmd_type_t cmd, const char *canonical_uri);

/**
 * @brief Serializes a command that carries an `enabled` flag.
 *
 * Builds `{"type":"command","command":"set_shuffle"|"set_repeat_context"|"set_repeat_track",
 * "enabled":true|false}`.
 *
 * @param cmd One of the SOLOIST_CMD_SET_* commands.
 * @param enabled The flag to send.
 * @return Heap-allocated JSON string owned by the caller (free with free()), or NULL on
 *         allocation failure or when `cmd` is not a SET_* command.
 */
char *soloist_build_toggle_json(soloist_cmd_type_t cmd, bool enabled);

/**
 * @brief Parses the argument of `shuffle`: `on`/`true`/`1` or `off`/`false`/`0` (lower case).
 * @param text Untrusted argument (may be NULL).
 * @param out Receives the flag on success.
 * @return true when `text` is one of the accepted spellings.
 */
bool soloist_parse_switch(const char *text, bool *out);

/**
 * @brief Parses the argument of `repeat`: `off`, `context` or `track` (lower case).
 * @param text Untrusted argument (may be NULL).
 * @param out Receives the mode on success.
 * @return true when `text` names a repeat mode.
 */
bool soloist_parse_repeat(const char *text, soloist_repeat_t *out);

/** @brief Returns "off", "context" or "track" for a repeat mode (static string; NULL if invalid). */
const char *soloist_repeat_name(soloist_repeat_t mode);

/**
 * @brief Returns the wire name of a command ("play", "pause", "skip_next", "set_shuffle", ...).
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

/**
 * @brief Sends one SOLOIST_CMD_SET_* command and waits for its `command_result` or `error`.
 *
 * Same waiting rules and return values as soloist_execute_command().
 *
 * @param ws Connected and authenticated WebSocket session.
 * @param cmd SOLOIST_CMD_SET_SHUFFLE, SOLOIST_CMD_SET_REPEAT_CONTEXT or SOLOIST_CMD_SET_REPEAT_TRACK.
 * @param enabled The flag to send.
 * @param err_buf Optional caller buffer receiving a human-readable error message.
 * @param err_cap Size of `err_buf` in bytes; ignored when `err_buf` is NULL.
 */
int soloist_execute_toggle(spotic_ws_t *ws, soloist_cmd_type_t cmd, bool enabled, char *err_buf,
                           size_t err_cap);

/**
 * @brief Selects a repeat mode by sending the two repeat commands in the documented order.
 *
 * off: `set_repeat_track false`, then `set_repeat_context false`; context: track false, then
 * context true; track: context false, then track true. The second command is not sent when the
 * first one fails, and the first failure is returned as is.
 *
 * @param ws Connected and authenticated WebSocket session.
 * @param mode The requested repeat mode.
 * @param err_buf Optional caller buffer receiving a human-readable error message.
 * @param err_cap Size of `err_buf` in bytes; ignored when `err_buf` is NULL.
 * @return As soloist_execute_command(); SOLOIST_ERR_PROTOCOL for an invalid `mode`.
 */
int soloist_set_repeat(spotic_ws_t *ws, soloist_repeat_t mode, char *err_buf, size_t err_cap);

/**
 * @brief Sends a command without waiting for its `command_result` (persistent sessions).
 *
 * The acknowledgement, or an `error`, will arrive later through soloist_poll_event().
 * Same builder rules as soloist_build_command_json().
 *
 * @param ws Connected and authenticated WebSocket session.
 * @param cmd Command without parameters (not a SOLOIST_CMD_SET_*).
 * @param canonical_uri Optional validated canonical URI for SOLOIST_CMD_PLAY.
 * @return SOLOIST_OK, SOLOIST_ERR_IO on a send failure, SOLOIST_ERR_PROTOCOL for an invalid command.
 */
int soloist_send_command(spotic_ws_t *ws, soloist_cmd_type_t cmd, const char *canonical_uri);

/**
 * @brief Sends a SOLOIST_CMD_SET_* command without waiting for its `command_result`.
 * @return As soloist_send_command().
 */
int soloist_send_toggle(spotic_ws_t *ws, soloist_cmd_type_t cmd, bool enabled);

/**
 * @brief Waits up to `timeout_ms` for the next event of a persistent session.
 *
 * Wraps ws_recv_text_timeout(): keep-alives and timeouts return SOLOIST_IDLE. A malformed frame is
 * reported as an event of kind SOLOIST_EVENT_INVALID (not an error).
 *
 * @param ws Connected WebSocket session.
 * @param timeout_ms Maximum wait for a frame to start.
 * @param event Output, zeroed on every outcome other than SOLOIST_OK.
 * @return SOLOIST_OK (`event` filled), SOLOIST_IDLE (nothing yet), SOLOIST_ERR_IO on a socket
 *         failure or a server Close (the session must be closed and reopened).
 */
int soloist_poll_event(spotic_ws_t *ws, uint32_t timeout_ms, soloist_event_t *event);

#endif /* SPOTIC_SOLOIST_PROTO_H */
