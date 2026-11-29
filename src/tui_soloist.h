#ifndef SPOTIC_TUI_SOLOIST_H
#define SPOTIC_TUI_SOLOIST_H

/**
 * @file tui_soloist.h
 * @brief Persistent Soloist session of the TUI: one worker thread owns the WebSocket.
 *
 * The socket also answers Pings from the server, so it is not thread-safe: only the worker reads and
 * writes it. The UI thread talks to the worker through two small shared structures protected by one
 * mutex: a bounded command queue (UI -> worker) and a state snapshot (worker -> UI) with a version
 * counter that changes whenever something the UI may show changed.
 *
 * The worker keeps the connection open, applies every playback event to a soloist_playback_t,
 * records `error` events, and reconnects with a backoff (500 ms, 1 s, 2 s, ...) when the socket
 * drops. Commands queued while the session is down are discarded (they would be stale).
 */

#include "endpoint.h"
#include "platform.h"
#include "platform_thread.h"
#include "soloist_proto.h"
#include "uri_parser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Capacity of the command queue (a full queue refuses new commands). */
#define TUI_SOLOIST_QUEUE_CAP 32U

/** Capacity of the last-error text. */
#define TUI_SOLOIST_ERROR_CAP 256U

/** Commands the UI can ask the worker to send. */
typedef enum {
    TUI_SCMD_PLAY_URI = 0, /**< `play` with `uri` (a validated playable URI). */
    TUI_SCMD_PLAY_RESUME,  /**< `play` without URI. */
    TUI_SCMD_PAUSE,
    TUI_SCMD_SKIP_NEXT,
    TUI_SCMD_SKIP_PREV,
    TUI_SCMD_SET_SHUFFLE,  /**< Uses `enabled`. */
    TUI_SCMD_SET_REPEAT,   /**< Uses `repeat`; sent as the two documented `set_repeat_*` commands. */
    TUI_SCMD_GET_STATE
} tui_scmd_kind_t;

/** One queued command. */
typedef struct {
    tui_scmd_kind_t kind;
    bool enabled;
    soloist_repeat_t repeat;
    char uri[SPOTIC_MAX_URI_LEN];
} tui_scmd_t;

/** What the worker publishes (copied atomically by tui_soloist_snapshot()). */
typedef struct {
    uint64_t version;     /**< Bumped on every change of anything below (never decreases). */
    bool connected;       /**< The WebSocket is open. */
    bool logged_in;       /**< Soloist reports a logged-in session. */
    soloist_playback_t playback;
    char last_error[TUI_SOLOIST_ERROR_CAP]; /**< Text of the latest `error` event (or a local failure). */
    uint64_t error_seq;   /**< Bumped for every new error, even when the text repeats. */
} tui_soloist_snapshot_t;

/** Worker settings. */
typedef struct {
    endpoint_t endpoint;                 /**< Where to connect (also the fallback of `data_dir`). */
    char data_dir[SPOTIC_PATH_CAP];      /**< Non-empty: `ws.addr`/`ws.port` there win on every (re)connect. */
    uint32_t timeout_ms;                 /**< Socket timeout of a connection attempt (capped at 2 s). */
} tui_soloist_config_t;

/** The worker. Treat as opaque; start with tui_soloist_start(), end with tui_soloist_stop(). */
typedef struct {
    tui_soloist_config_t config;
    platform_mutex_t mutex;
    platform_thread_t thread;
    bool started;
    bool stop;                           /* under mutex */
    tui_scmd_t queue[TUI_SOLOIST_QUEUE_CAP];
    unsigned queue_head;
    unsigned queue_count;
    tui_soloist_snapshot_t shared;       /* under mutex */
} tui_soloist_t;

/**
 * @brief Describes the two `set_repeat_*` commands that select a repeat mode (documented order:
 *        the flag being switched off always goes first).
 *
 * Pure. off: track false, context false; context: track false, context true; track: context false,
 * track true.
 *
 * @param mode Requested mode.
 * @param first Receives the first command (SOLOIST_CMD_SET_REPEAT_TRACK or _CONTEXT).
 * @param first_enabled Receives its flag.
 * @param second Receives the second command.
 * @param second_enabled Receives its flag.
 * @return true for a valid `mode`.
 */
bool tui_repeat_plan(soloist_repeat_t mode, soloist_cmd_type_t *first, bool *first_enabled,
                     soloist_cmd_type_t *second, bool *second_enabled);

/**
 * @brief Starts the worker thread. The first connection is attempted by the worker itself.
 * @param w Output (overwritten).
 * @param config Settings, copied.
 * @return 0 on success, -1 when the mutex or the thread cannot be created.
 */
int tui_soloist_start(tui_soloist_t *w, const tui_soloist_config_t *config);

/**
 * @brief Queues a command for the worker.
 * @return 0 queued, -1 when the session is down (commands would be stale), the queue is full, the
 *         kind is invalid, a PLAY_URI `uri` is not terminated inside its buffer, or the worker is not
 *         running. (The URI itself is validated by the worker, which turns a bad one into an error.)
 */
int tui_soloist_post(tui_soloist_t *w, const tui_scmd_t *cmd);

/** @brief Copies the published state under the lock. */
void tui_soloist_snapshot(tui_soloist_t *w, tui_soloist_snapshot_t *out);

/**
 * @brief Asks the worker to finish, joins it and releases everything. Idempotent. Connected, the
 *        worker notices within 50 ms; while it is opening a session it may need the connection
 *        timeout plus the login grace (a few seconds at most) before it can notice.
 */
void tui_soloist_stop(tui_soloist_t *w);

#endif /* SPOTIC_TUI_SOLOIST_H */
