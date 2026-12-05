/** @file tui_modal.c
 *  @brief One-line UTF-8 text input and the Add / Delete dialogs of the local library (see tui_modal.h).
 */

#include "tui_modal.h"

#include <stdio.h>
#include <string.h>

static const tui_style_t k_plain = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_NONE};
static const tui_style_t k_dim = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_DIM};
static const tui_style_t k_active = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, TUI_ATTR_REVERSE};

/* ---------------------------------------------------------------- text edit */

size_t tui_text_char_len(const char *text, size_t pos)
{
    const unsigned char lead = (unsigned char)text[pos];
    size_t n = 1U;
    size_t i;

    if (lead >= 0xF0U) {
        n = 4U;
    } else if (lead >= 0xE0U) {
        n = 3U;
    } else if (lead >= 0xC0U) {
        n = 2U;
    }
    for (i = 0U; i < n; ++i) { /* the lead byte decides, the terminator stops: never past the end */
        if (text[pos + i] == '\0') {
            return i;
        }
    }
    return n;
}

/** Start of the character that ends at `pos` (0 when there is none). */
static size_t tui_text_prev_boundary(const char *text, size_t pos)
{
    if (pos == 0U) {
        return 0U;
    }
    do {
        --pos;
    } while (pos > 0U && ((unsigned char)text[pos] & 0xC0U) == 0x80U);
    return pos;
}

static bool tui_text_insert(char *buf, size_t max_len, size_t *cursor, const char *bytes, size_t n)
{
    const size_t len = strlen(buf);

    if (n == 0U || n > 4U || len + n > max_len) {
        return false; /* never a half character, never past the limit */
    }
    memmove(buf + *cursor + n, buf + *cursor, len - *cursor + 1U);
    memcpy(buf + *cursor, bytes, n);
    *cursor += n;
    return true;
}

bool tui_text_edit(char *buf, size_t max_len, size_t *cursor, const tui_input_event_t *ev)
{
    const size_t len = strlen(buf);
    size_t n;

    if (*cursor > len) {
        *cursor = len;
    }
    switch (ev->kind) {
    case TUI_KEY_CHAR:
        if (ev->utf8_len == 0U || (unsigned char)ev->utf8[0] < 0x20U) {
            return false;
        }
        return tui_text_insert(buf, max_len, cursor, ev->utf8, ev->utf8_len);
    case TUI_KEY_SPACE:
        return tui_text_insert(buf, max_len, cursor, " ", 1U);
    case TUI_KEY_BACKSPACE: {
        const size_t prev = tui_text_prev_boundary(buf, *cursor);

        if (*cursor == 0U) {
            return false;
        }
        memmove(buf + prev, buf + *cursor, len - *cursor + 1U);
        *cursor = prev;
        return true;
    }
    case TUI_KEY_DELETE:
        if (*cursor >= len) {
            return false;
        }
        n = tui_text_char_len(buf, *cursor);
        memmove(buf + *cursor, buf + *cursor + n, len - *cursor - n + 1U);
        return true;
    case TUI_KEY_LEFT:
        if (*cursor == 0U) {
            return false;
        }
        *cursor = tui_text_prev_boundary(buf, *cursor);
        return true;
    case TUI_KEY_RIGHT:
        if (*cursor >= len) {
            return false;
        }
        *cursor += tui_text_char_len(buf, *cursor);
        return true;
    case TUI_KEY_HOME:
        n = *cursor;
        *cursor = 0U;
        return n != 0U;
    case TUI_KEY_END:
        n = *cursor;
        *cursor = len;
        return n != len;
    default:
        return false;
    }
}

/* --------------------------------------------------------------- field draw */

/** Columns of the character at `text[pos]` (0 at the end of the string). */
static unsigned tui_text_width_at(const char *text, size_t pos)
{
    char one[8];
    const size_t n = tui_text_char_len(text, pos);

    memcpy(one, text + pos, n);
    one[n] = '\0';
    return tui_display_width(one);
}

void tui_text_field_draw(tui_screen_t *scr, unsigned x, unsigned y, unsigned w, const char *text, size_t cursor,
                         bool focused, const char *placeholder)
{
    const size_t len = strlen(text);
    const unsigned inner_x = x + 2U;
    const unsigned inner_w = (w >= 5U) ? w - 4U : 0U;
    size_t start = 0U;
    unsigned shown = 0U;
    unsigned cursor_w = 1U;
    char cell[8];

    if (inner_w == 0U) {
        return;
    }
    if (cursor > len) {
        cursor = len;
    }
    (void)tui_screen_put_text(scr, x, y, 2U, "[ ", k_dim, false);
    (void)tui_screen_put_text(scr, x + w - 2U, y, 2U, " ]", k_dim, false);
    if (!focused) {
        if (len == 0U && placeholder != NULL) {
            (void)tui_screen_put_text(scr, inner_x, y, inner_w, placeholder, k_dim, true);
        } else {
            (void)tui_screen_put_text(scr, inner_x, y, inner_w, text, k_plain, true);
        }
        return;
    }

    if (cursor < len) {
        const size_t n = tui_text_char_len(text, cursor);

        memcpy(cell, text + cursor, n);
        cell[n] = '\0';
        cursor_w = tui_display_width(cell);
        if (cursor_w == 0U) { /* a combining mark: nothing to show of it, so the cursor is a blank cell */
            (void)snprintf(cell, sizeof(cell), "%s", " ");
            cursor_w = 1U;
        }
    } else {
        (void)snprintf(cell, sizeof(cell), "%s", " ");
    }
    /* The whole cursor cell (two columns for a wide character) must fit: scroll until it does. */
    {
        size_t pos;

        for (pos = 0U; pos < cursor; pos += tui_text_char_len(text, pos)) {
            shown += tui_text_width_at(text, pos);
        }
    }
    while (start < cursor && shown + cursor_w > inner_w) {
        shown -= tui_text_width_at(text, start);
        start += tui_text_char_len(text, start);
    }
    (void)tui_screen_put_text(scr, inner_x, y, inner_w, text + start, k_plain, false);
    if (shown + cursor_w <= inner_w) {
        (void)tui_screen_put_text(scr, inner_x + shown, y, cursor_w, cell, k_active, false);
    }
}

/* ------------------------------------------------------------------ dialogs */

static const char *tui_modal_section_name(tui_section_t section)
{
    return (section == TUI_SECTION_ARTISTS) ? "Artists" : (section == TUI_SECTION_PLAYLISTS) ? "Playlists" : "Podcasts";
}

static const char *tui_modal_section_type(tui_section_t section)
{
    return (section == TUI_SECTION_ARTISTS) ? "artist" : (section == TUI_SECTION_PLAYLISTS) ? "playlist" : "show";
}

const char *tui_modal_add_title(tui_section_t section)
{
    return (section == TUI_SECTION_ARTISTS) ? "Add Artist" : (section == TUI_SECTION_PLAYLISTS) ? "Add Playlist" : "Add Podcast";
}

const char *tui_modal_footer_text(tui_modal_kind_t kind)
{
    if (kind == TUI_MODAL_ADD) {
        return "(Enter)Save | (Tab)Field | (Esc)Cancel | Ctrl+C Quit";
    }
    return "(Y/Enter)Confirm remove | (N/Esc)Cancel";
}

void tui_modal_close(tui_modal_t *m)
{
    memset(m, 0, sizeof(*m));
}

void tui_modal_open_add(tui_modal_t *m, tui_section_t section)
{
    tui_modal_close(m);
    if (section != TUI_SECTION_ARTISTS && section != TUI_SECTION_PLAYLISTS && section != TUI_SECTION_PODCASTS) {
        return;
    }
    m->kind = TUI_MODAL_ADD;
    m->add.section = section;
    m->add.field = TUI_ADD_FIELD_URL;
}

void tui_modal_open_delete(tui_modal_t *m, tui_section_t section, const char *id, const char *name)
{
    tui_modal_close(m);
    m->kind = TUI_MODAL_DELETE;
    m->del.section = section;
    (void)snprintf(m->del.id, sizeof(m->del.id), "%s", id);
    (void)snprintf(m->del.name, sizeof(m->del.name), "%s", name);
}

/** An editing key for the focused field of the Add dialog; a change of the URL forgets what was learned of it. */
static bool tui_modal_add_edit(tui_add_modal_t *a, const tui_input_event_t *ev)
{
    bool changed;

    if (a->field == TUI_ADD_FIELD_URL) {
        changed = tui_text_edit(a->url, SPOTIC_MAX_WEB_URL_LEN, &a->url_cursor, ev);
        if (changed && (ev->kind != TUI_KEY_LEFT && ev->kind != TUI_KEY_RIGHT && ev->kind != TUI_KEY_HOME &&
                        ev->kind != TUI_KEY_END)) {
            a->name_required = false;
            a->force_play_only = false;
            a->pending_id[0] = '\0';
            a->error[0] = '\0';
        }
        return changed;
    }
    return tui_text_edit(a->name, TUI_MODAL_NAME_MAX, &a->name_cursor, ev);
}

static bool tui_key_is_letter(const tui_input_event_t *ev, char lower)
{
    if (ev->kind != TUI_KEY_CHAR || ev->utf8_len != 1U) {
        return false;
    }
    return (char)((ev->utf8[0] >= 'A' && ev->utf8[0] <= 'Z') ? ev->utf8[0] + ('a' - 'A') : ev->utf8[0]) == lower;
}

tui_modal_act_t tui_modal_key(tui_modal_t *m, const tui_input_event_t *ev, bool *changed)
{
    bool dummy = false;
    bool *dirty = (changed != NULL) ? changed : &dummy;

    *dirty = false;
    if (m->kind == TUI_MODAL_DELETE) {
        if (ev->kind == TUI_KEY_ENTER || tui_key_is_letter(ev, 'y')) {
            return TUI_MODAL_ACT_CONFIRM;
        }
        if (ev->kind == TUI_KEY_ESC || tui_key_is_letter(ev, 'n')) {
            return TUI_MODAL_ACT_CANCEL;
        }
        return TUI_MODAL_ACT_NONE; /* Q, Space, the arrows: nothing under the dialog may react */
    }
    if (m->kind != TUI_MODAL_ADD) {
        return TUI_MODAL_ACT_NONE;
    }
    if (ev->kind == TUI_KEY_ESC) {
        return TUI_MODAL_ACT_CANCEL;
    }
    if (m->add.lookup_inflight) {
        return TUI_MODAL_ACT_NONE; /* waiting for Spotify: no edit could be matched with the answer */
    }
    switch (ev->kind) {
    case TUI_KEY_ENTER:
        return TUI_MODAL_ACT_SUBMIT;
    case TUI_KEY_TAB:
    case TUI_KEY_UP:
    case TUI_KEY_DOWN:
        m->add.field = (m->add.field == TUI_ADD_FIELD_URL) ? TUI_ADD_FIELD_NAME : TUI_ADD_FIELD_URL;
        *dirty = true;
        return TUI_MODAL_ACT_NONE;
    default:
        *dirty = tui_modal_add_edit(&m->add, ev);
        return TUI_MODAL_ACT_NONE;
    }
}

/** Copies `src` into `out` without its leading and trailing spaces and tabs. */
static void tui_modal_trim(const char *src, char *out, size_t cap)
{
    size_t end = strlen(src);
    size_t start = 0U;
    size_t n;

    while (start < end && (src[start] == ' ' || src[start] == '\t')) {
        ++start;
    }
    while (end > start && (src[end - 1U] == ' ' || src[end - 1U] == '\t')) {
        --end;
    }
    n = end - start;
    if (n >= cap) {
        n = (cap > 0U) ? cap - 1U : 0U;
    }
    if (cap > 0U) {
        memcpy(out, src + start, n);
        out[n] = '\0';
    }
}

static tui_add_step_t tui_modal_add_refuse(tui_add_modal_t *a, tui_add_field_t field, const char *text)
{
    (void)snprintf(a->error, sizeof(a->error), "%s", text);
    a->field = field;
    return TUI_ADD_STEP_INVALID;
}

tui_add_step_t tui_modal_add_submit(tui_add_modal_t *a, char *out_id, size_t id_cap, char *out_name, size_t name_cap)
{
    char url[SPOTIC_MAX_WEB_URL_LEN + 1U];
    char id[SPOTIC_MAX_URI_ID_LEN + 1U];
    char name[SPOTIFY_NAME_CAP];
    char text[TUI_WEB_ERROR_CAP];
    const char *type = NULL;

    a->error[0] = '\0';
    tui_modal_trim(a->url, url, sizeof(url));
    tui_modal_trim(a->name, name, sizeof(name));
    if (spotic_parse_web_url(url, &type, id, sizeof(id)) != 0) {
        return tui_modal_add_refuse(a, TUI_ADD_FIELD_URL, "Invalid URL. Expected https://open.spotify.com/<type>/<id>");
    }
    if (strcmp(type, tui_modal_section_type(a->section)) != 0) {
        const tui_section_t right = (strcmp(type, "artist") == 0)     ? TUI_SECTION_ARTISTS
                                    : (strcmp(type, "playlist") == 0) ? TUI_SECTION_PLAYLISTS
                                                                      : TUI_SECTION_PODCASTS;

        (void)snprintf(text, sizeof(text), "That is %s URL. Switch to %s to add it.",
                       (right == TUI_SECTION_ARTISTS)     ? "an artist"
                       : (right == TUI_SECTION_PLAYLISTS) ? "a playlist"
                                                          : "a podcast",
                       tui_modal_section_name(right));
        return tui_modal_add_refuse(a, TUI_ADD_FIELD_URL, text);
    }
    if (strlen(id) >= id_cap || strlen(name) >= name_cap) {
        return tui_modal_add_refuse(a, TUI_ADD_FIELD_URL, "Invalid URL. Expected https://open.spotify.com/<type>/<id>");
    }
    (void)snprintf(out_id, id_cap, "%s", id);
    (void)snprintf(out_name, name_cap, "%s", name);
    if (name[0] != '\0') {
        return TUI_ADD_STEP_SAVE;
    }
    if (a->name_required && strcmp(a->pending_id, id) == 0) {
        return tui_modal_add_refuse(a, TUI_ADD_FIELD_NAME, "Spotify hides this item. Enter a name to save it.");
    }
    return TUI_ADD_STEP_LOOKUP;
}

void tui_modal_add_lookup_sent(tui_add_modal_t *a, uint64_t request_id)
{
    a->lookup_inflight = true;
    a->inflight_id = request_id;
    a->error[0] = '\0';
}

void tui_modal_add_hidden(tui_add_modal_t *a, const char *id, long http_status)
{
    a->lookup_inflight = false;
    a->inflight_id = 0U;
    a->name_required = true;
    a->force_play_only = (a->section == TUI_SECTION_PLAYLISTS);
    (void)snprintf(a->pending_id, sizeof(a->pending_id), "%s", id);
    a->field = TUI_ADD_FIELD_NAME;
    (void)snprintf(a->error, sizeof(a->error), "Spotify does not expose metadata (HTTP %ld). Enter a name and press Enter.",
                   http_status);
}

void tui_modal_add_failed(tui_add_modal_t *a, const char *text)
{
    a->lookup_inflight = false;
    a->inflight_id = 0U;
    (void)snprintf(a->error, sizeof(a->error), "%s", text);
}
