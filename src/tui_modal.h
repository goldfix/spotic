#ifndef SPOTIC_TUI_MODAL_H
#define SPOTIC_TUI_MODAL_H

/**
 * @file tui_modal.h
 * @brief The dialogs that edit the local library (Iteration 5.2) and the one-line text input they share with the
 *        search box.
 *
 * Everything here is pure (no terminal, no network, no disk) except tui_text_field_draw(), which only writes into
 * a tui_screen_t. Two dialogs exist, one at a time (tui_modal_t::kind):
 *
 *  - **Add** (`D` in Artists, Playlists, Podcasts): URL and Name fields. While it is open every printable key is
 *    text, so no shortcut can fire; only Esc, Enter, Tab/Up/Down and the editing keys do anything (Ctrl+C quits,
 *    which the app handles before the dialog sees the key). A Web URL of the wrong kind is refused with a message
 *    that names the right section; a name left empty is asked of Spotify, and when Spotify hides the entity
 *    (HTTP 403 or 404) the dialog asks the user for a name instead.
 *  - **Delete** (`X`): a Y/N confirmation; Y or Enter confirms, N or Esc cancels, nothing else does anything.
 *
 * The dialogs decide nothing about the library: they report an action (tui_modal_act_t) and the app applies it.
 */

#include "platform_tui.h"
#include "spotify_api.h"
#include "tui_screen.h"
#include "tui_views.h"
#include "tui_web.h"
#include "uri_parser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------ one-line text */

/**
 * @brief Bytes of the UTF-8 character that starts at `text[pos]` (1..4), never reading past the terminator:
 *        0 at the end of the string, and the bytes left when the character is cut short.
 */
size_t tui_text_char_len(const char *text, size_t pos);

/**
 * @brief Applies one editing key to a UTF-8 text.
 *
 * Handles TUI_KEY_CHAR (printable only), TUI_KEY_SPACE, Backspace, Delete, Left, Right, Home and End; any other
 * key does nothing. The text never grows past `max_len` bytes (an insertion that would not fit is refused whole,
 * a multi-byte character is never split) and `*cursor` always sits on a character boundary.
 *
 * @param buf Text, NUL-terminated, with room for `max_len + 1` bytes.
 * @param max_len Longest text in bytes (without the terminator).
 * @param cursor Byte offset of the cursor (clamped to the text first).
 * @return true when the text or the cursor changed.
 */
bool tui_text_edit(char *buf, size_t max_len, size_t *cursor, const tui_input_event_t *ev);

/**
 * @brief Draws `[ text ]` into `w` columns at (x, y). The text scrolls so that the whole character under the cursor
 *        (one or two columns) stays inside the box; the cursor is a highlighted cell, drawn only when `focused`.
 *        An empty unfocused field shows `placeholder` (may be NULL) dimmed. Does nothing when `w` < 5.
 */
void tui_text_field_draw(tui_screen_t *scr, unsigned x, unsigned y, unsigned w, const char *text, size_t cursor,
                         bool focused, const char *placeholder);

/* ------------------------------------------------------------------ dialogs */

#define TUI_MODAL_NAME_MAX (SPOTIFY_NAME_CAP - 1U)

typedef enum {
    TUI_MODAL_NONE = 0,
    TUI_MODAL_ADD,
    TUI_MODAL_DELETE
} tui_modal_kind_t;

typedef enum {
    TUI_ADD_FIELD_URL = 0,
    TUI_ADD_FIELD_NAME
} tui_add_field_t;

/** State of the Add dialog. */
typedef struct {
    tui_section_t section;            /**< TUI_SECTION_ARTISTS, _PLAYLISTS or _PODCASTS. */
    tui_add_field_t field;            /**< The field that has the focus. */
    char url[SPOTIC_MAX_WEB_URL_LEN + 1U];
    size_t url_cursor;
    char name[SPOTIFY_NAME_CAP];
    size_t name_cursor;
    bool lookup_inflight;             /**< A TUI_WEB_GET_* answer is awaited: only Esc does anything. */
    uint64_t inflight_id;             /**< request_id awaited (0: none). */
    bool name_required;               /**< Spotify hid the entity: the user must give a name. */
    bool force_play_only;             /**< The hidden entity is a playlist: it is saved as play-only. */
    char pending_id[SPOTIFY_ID_CAP];  /**< The id Spotify hid. */
    char error[TUI_WEB_ERROR_CAP];    /**< Message shown inside the dialog (empty: none). */
} tui_add_modal_t;

/** State of the Delete dialog: the entry to remove is told by its id (an id is unique in its list). */
typedef struct {
    tui_section_t section;
    char id[SPOTIFY_ID_CAP];
    char name[SPOTIFY_NAME_CAP];
} tui_delete_modal_t;

/** The open dialog, if any. */
typedef struct {
    tui_modal_kind_t kind;
    tui_add_modal_t add;
    tui_delete_modal_t del;
} tui_modal_t;

/** What a key asks the app to do. */
typedef enum {
    TUI_MODAL_ACT_NONE = 0,  /**< Nothing for the app (the dialog may have changed: redraw). */
    TUI_MODAL_ACT_SUBMIT,    /**< Add: Enter; call tui_modal_add_submit(). */
    TUI_MODAL_ACT_CONFIRM,   /**< Delete: Y or Enter. */
    TUI_MODAL_ACT_CANCEL     /**< Esc (Add or Delete) or N (Delete): close without changes. */
} tui_modal_act_t;

/** What a submitted Add dialog needs next. */
typedef enum {
    TUI_ADD_STEP_INVALID = 0, /**< Refused: `error` says why and the focus is where the user must fix it. */
    TUI_ADD_STEP_SAVE,        /**< Save the entity with the typed name (no request needed). */
    TUI_ADD_STEP_LOOKUP       /**< Ask Spotify for the entity (the name was left empty). */
} tui_add_step_t;

/** @brief Closes the dialog (kind NONE) and clears it. */
void tui_modal_close(tui_modal_t *m);

/** @brief Opens an empty Add dialog for `section` (ARTISTS, PLAYLISTS or PODCASTS; any other leaves `m` closed). */
void tui_modal_open_add(tui_modal_t *m, tui_section_t section);

/** @brief Opens the Delete dialog for the entry `id` / `name` of `section` (texts copied). */
void tui_modal_open_delete(tui_modal_t *m, tui_section_t section, const char *id, const char *name);

/**
 * @brief Applies one key (not Ctrl+C, not a resize: the app takes those first) to the open dialog.
 * @param changed Optional; set to true when anything on screen changed.
 */
tui_modal_act_t tui_modal_key(tui_modal_t *m, const tui_input_event_t *ev, bool *changed);

/**
 * @brief Checks the Add dialog after Enter. Trims the URL and the name, parses the URL, compares its kind with the
 *        section, and tells what to do next.
 * @param out_id Receives the Base62 id (TUI_ADD_STEP_SAVE and _LOOKUP).
 * @param out_name Receives the trimmed name (TUI_ADD_STEP_SAVE; empty for _LOOKUP).
 */
tui_add_step_t tui_modal_add_submit(tui_add_modal_t *a, char *out_id, size_t id_cap, char *out_name, size_t name_cap);

/** @brief Records that the lookup of `id` was sent as request `request_id`. */
void tui_modal_add_lookup_sent(tui_add_modal_t *a, uint64_t request_id);

/**
 * @brief Spotify hid the entity (HTTP 403/404): the user must type a name now.
 * @param http_status 403 or 404, shown in the message.
 */
void tui_modal_add_hidden(tui_add_modal_t *a, const char *id, long http_status);

/** @brief Any other failed lookup: shows `text` inside the dialog and lets the user retry or type a name. */
void tui_modal_add_failed(tui_add_modal_t *a, const char *text);

/** @brief "Add Artist", "Add Playlist" or "Add Podcast" (the dialog's title). */
const char *tui_modal_add_title(tui_section_t section);

/** @brief The footer while a dialog is open (it fits 60 columns). */
const char *tui_modal_footer_text(tui_modal_kind_t kind);

#endif /* SPOTIC_TUI_MODAL_H */
