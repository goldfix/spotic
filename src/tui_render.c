/** @file tui_render.c
 *  @brief Drawing of the TUI skeleton (see tui_render.h).
 */

#include "tui_render.h"

#include "tui_modal.h"
#include "tui_panels.h"
#include "tui_quick.h"
#include "tui_search_panel.h"

#include "platform_tui.h"
#include "soloist_proto.h"
#include "spotify_browse.h"

#include <stdio.h>
#include <string.h>

#define TUI_LEFT_MIN 23U /* "(A)rtist - (P)laylist" (21) plus a blank column on each side */
#define TUI_LEFT_MAX 30U
#define TUI_HEADER_ROWS 3U
#define TUI_MIN_TITLE_COLS 12U /* below this the separators lose their spaces */
#define TUI_LINE_CAP 1024U

static const tui_style_t k_plain = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_NONE};
static const tui_style_t k_dim = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_DIM};
static const tui_style_t k_bold = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD};
static const tui_style_t k_focus = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD};
static const tui_style_t k_active = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, TUI_ATTR_REVERSE};
static const tui_style_t k_notice = {TUI_COLOR_YELLOW, TUI_COLOR_DEFAULT, TUI_ATTR_NONE};

/* ---------------------------------------------------------------- geometry */

bool tui_layout_compute(unsigned cols, unsigned rows, tui_layout_t *out)
{
    unsigned left;

    if (cols < TUI_MIN_COLS || rows < TUI_MIN_ROWS) {
        return false;
    }
    left = cols / 4U;
    left = (left < TUI_LEFT_MIN) ? TUI_LEFT_MIN : (left > TUI_LEFT_MAX ? TUI_LEFT_MAX : left);
    out->cols = cols;
    out->rows = rows;
    out->left_w = left;
    out->divider_x = left + 1U;
    out->right_x = left + 2U;
    out->right_w = cols - left - 3U;
    out->header_y = 1U;
    out->header_sep_y = 1U + TUI_HEADER_ROWS;
    out->body_y = out->header_sep_y + 1U;
    out->footer_y = rows - 2U;
    out->footer_sep_y = rows - 3U;
    out->body_h = out->footer_sep_y - out->body_y;
    return true;
}

/* -------------------------------------------------------------------- text */

unsigned tui_fit_text(const char *text, unsigned max_cols, char *out, size_t cap)
{
    const size_t len = (text != NULL) ? strlen(text) : 0U;
    size_t pos = 0U;
    size_t used = 0U;
    unsigned width = 0U;
    unsigned total;
    unsigned budget;
    size_t reserve;
    bool fits;

    if (cap == 0U) {
        return 0U;
    }
    out[0] = '\0';
    if (max_cols == 0U || len == 0U) {
        return 0U;
    }
    total = tui_display_width(text);
    fits = (total <= max_cols);
    if (!fits && cap < 4U) {
        return 0U; /* no room even for the ellipsis: an empty text is the only safe cut */
    }
    /* A cut text keeps room for the ellipsis (one column, three bytes); every text keeps the terminator. */
    budget = fits ? max_cols : max_cols - 1U;
    reserve = fits ? 1U : 4U;
    while (pos < len) {
        uint32_t cp = 0U;
        unsigned char_w;
        size_t char_len;
        char bytes[4];
        int used_bytes = platform_utf8_decode((const uint8_t *)text + pos, len - pos, &cp);

        if (used_bytes <= 0 || cp < 0x20U || (cp >= 0x7FU && cp <= 0x9FU)) {
            bytes[0] = '?';
            char_len = 1U;
            char_w = 1U;
            pos += (used_bytes > 0) ? (size_t)used_bytes : 1U;
        } else {
            char_len = (size_t)used_bytes;
            memcpy(bytes, text + pos, char_len);
            char_w = tui_codepoint_width(cp);
            pos += char_len;
        }
        if (width + char_w > budget || used + char_len + reserve > cap) {
            break;
        }
        memcpy(out + used, bytes, char_len);
        used += char_len;
        width += char_w;
    }
    if (fits) {
        out[used] = '\0';
        return width;
    }
    memcpy(out + used, "\xE2\x80\xA6", 3U);
    used += 3U;
    out[used] = '\0';
    return width + 1U;
}

/** Replaces the glyphs that need UTF-8 by ASCII look-alikes. */
static void tui_fold_ascii(const char *in, char *out, size_t cap)
{
    static const struct {
        const char *glyph;
        const char *plain;
    } k_map[] = {{"\xE2\x86\x91", "^"}, {"\xE2\x86\x93", "v"}, {"\xE2\x86\x90", "<"}, {"\xE2\x86\x92", ">"}};
    size_t used = 0U;

    while (*in != '\0' && used + 2U < cap) {
        size_t i;
        bool mapped = false;

        for (i = 0U; i < sizeof(k_map) / sizeof(k_map[0]); ++i) {
            const size_t glyph_len = strlen(k_map[i].glyph);

            if (strncmp(in, k_map[i].glyph, glyph_len) == 0) {
                out[used++] = k_map[i].plain[0];
                in += glyph_len;
                mapped = true;
                break;
            }
        }
        if (!mapped) {
            out[used++] = *in++;
        }
    }
    out[used] = '\0';
}

const char *tui_footer_text(unsigned cols)
{
    if (cols >= 104U) {
        return "Prev.(\xE2\x86\x91/PgUp) | Next(\xE2\x86\x93/PgDn) | Play/Pause(Space) | (\xE2\x86\x90/\xE2\x86\x92)Track | "
               "(S)hf | Rpt(T) | (Y)Sync | (H)elp";
    }
    if (cols >= 80U) {
        return "(Space)Play/Pause | (\xE2\x86\x90/\xE2\x86\x92)Track | (S)hf | Rpt(T) | (Y)Sync | (H)elp | (Q)uit";
    }
    /* No spaces around the bars: the spaced form is one column too wide for a 60-column terminal. */
    return "(Space)Play|(\xE2\x86\x90/\xE2\x86\x92)Trk|(S)hf|(T)Rpt|(Y)Sync|(H)elp|(Q)uit";
}

const char *tui_search_footer_text(unsigned cols)
{
    /* Typing: Q, S, T, H and Space are text, so the usual footer would lie. */
    if (cols >= 70U) {
        return "(Enter)Search | (Esc)Close | (\xE2\x86\x90/\xE2\x86\x92)Edit | (F1)Help | Ctrl+C Quit";
    }
    return "(Enter)Search | (Esc)Close | (\xE2\x86\x90/\xE2\x86\x92)Edit | (F1)Help";
}

unsigned tui_format_now_playing(const tui_app_t *app, uint64_t now_ms, unsigned width, char *out, size_t cap)
{
    const soloist_playback_t *pb = &app->snap.playback;
    const bool playing = strcmp(pb->status, "playing") == 0;
    const char *icon = playing ? (app->ascii ? ">" : "\xE2\x96\xB6") : (app->ascii ? "||" : "\xE2\x8F\xB8");
    const char *shuffle = pb->shuffle ? "SHF:ON" : "SHF:OFF";
    const char *repeat = (pb->repeat == SOLOIST_REPEAT_CONTEXT) ? "RPT:CTX"
                         : (pb->repeat == SOLOIST_REPEAT_TRACK)  ? "RPT:TRK"
                                                                 : "RPT:OFF";
    char title[SOLOIST_TITLE_CAP + SOLOIST_ARTIST_CAP + 4U];
    char elapsed[24];
    char duration[24];
    char fitted[TUI_LINE_CAP];
    char head[64];
    char tail[160];
    const char *sep = " | ";
    unsigned fixed;
    unsigned avail;

    if (cap == 0U) {
        return 0U;
    }
    /* "Title - Artist": the artist is what tells the songs of a radio apart. It is cut first when the room is short. */
    if (!pb->has_track) {
        (void)snprintf(title, sizeof(title), "No Song");
    } else if (pb->artist[0] != '\0') {
        (void)snprintf(title, sizeof(title), "%s - %s", pb->title[0] != '\0' ? pb->title : "Unknown", pb->artist);
    } else {
        (void)snprintf(title, sizeof(title), "%s", pb->title[0] != '\0' ? pb->title : "Unknown");
    }
    spotify_format_duration(pb->has_track ? soloist_playback_position_at(pb, now_ms) : 0U, elapsed, sizeof(elapsed));
    spotify_format_duration(pb->has_track ? pb->duration_ms : 0U, duration, sizeof(duration));

    /* Full separators when the title keeps a sensible room, otherwise the compact form. */
    (void)snprintf(head, sizeof(head), "%s%s", elapsed, sep);
    (void)snprintf(tail, sizeof(tail), "%s%s%s%s%s%s%s%s", sep, duration, sep, icon, sep, shuffle, sep, repeat);
    fixed = tui_display_width(head) + tui_display_width(tail);
    if (width < fixed + TUI_MIN_TITLE_COLS) {
        sep = "|";
        (void)snprintf(head, sizeof(head), "%s%s", elapsed, sep);
        (void)snprintf(tail, sizeof(tail), "%s%s%s%s%s%s%s%s", sep, duration, sep, icon, sep, shuffle, sep, repeat);
        fixed = tui_display_width(head) + tui_display_width(tail);
    }
    avail = (width > fixed) ? width - fixed : 0U;
    if (avail == 0U) {
        /* No room for a title at all: keep every badge, drop the title and one separator. */
        (void)snprintf(out, cap, "%s%s", elapsed, tail);
        return tui_display_width(out);
    }
    (void)tui_fit_text(title, avail, fitted, sizeof(fitted));
    (void)snprintf(out, cap, "%s%s%s", head, fitted, tail);
    return tui_display_width(out);
}

/* ----------------------------------------------------------------- drawing */

/** Writes one border junction (or '+' in ASCII mode). */
static void tui_junction(tui_screen_t *scr, unsigned x, unsigned y, const char *glyph)
{
    (void)tui_screen_put_text(scr, x, y, 1U, scr->ascii_borders ? "+" : glyph, k_plain, false);
}

static void tui_draw_frame(tui_screen_t *scr, const tui_layout_t *lay)
{
    tui_screen_box(scr, 0U, 0U, lay->cols, lay->rows, k_plain, false);
    tui_screen_hline(scr, 1U, lay->header_sep_y, lay->cols - 2U, k_plain);
    tui_screen_hline(scr, 1U, lay->footer_sep_y, lay->cols - 2U, k_plain);
    tui_screen_vline(scr, lay->divider_x, 1U, lay->footer_sep_y - 1U, k_plain);
    tui_junction(scr, 0U, lay->header_sep_y, "\xE2\x94\x9C");
    tui_junction(scr, lay->cols - 1U, lay->header_sep_y, "\xE2\x94\xA4");
    tui_junction(scr, lay->divider_x, lay->header_sep_y, "\xE2\x94\xBC");
    tui_junction(scr, 0U, lay->footer_sep_y, "\xE2\x94\x9C");
    tui_junction(scr, lay->cols - 1U, lay->footer_sep_y, "\xE2\x94\xA4");
    tui_junction(scr, lay->divider_x, lay->footer_sep_y, "\xE2\x94\xB4");
    tui_junction(scr, lay->divider_x, 0U, "\xE2\x94\xAC");
}

/** Draws `text` at (x, y) and repaints the `len`-byte segment starting at `offset` highlighted. */
static void tui_menu_entry(tui_screen_t *scr, unsigned x, unsigned y, unsigned max_cols, const char *text,
                           unsigned offset, unsigned len, bool active)
{
    char segment[48];

    (void)tui_screen_put_text(scr, x, y, max_cols, text, k_plain, false);
    if (active && len < sizeof(segment) && offset + len <= strlen(text) && offset < max_cols) {
        memcpy(segment, text + offset, len);
        segment[len] = '\0';
        (void)tui_screen_put_text(scr, x + offset, y, max_cols - offset, segment, k_active, false);
    }
}

static void tui_draw_header(const tui_app_t *app, tui_screen_t *scr, const tui_layout_t *lay, uint64_t now_ms)
{
    const unsigned lx = 2U;
    const unsigned lw = lay->left_w - 1U; /* the text starts one column in */
    const unsigned rx = lay->right_x + 1U;
    const unsigned rw = (lay->right_w > 1U) ? lay->right_w - 1U : 1U;
    char line[TUI_LINE_CAP];
    char title[SPOTIFY_NAME_CAP * 3U];
    unsigned used;
    const bool searching = tui_search_active(&app->search);
    const bool going = app->quick.open;
    const bool lit = !searching && !going; /* the section underneath is not highlighted while either one is open */

    tui_menu_entry(scr, lx, 1U, lw, "(F)ind / (G)o To:", 0U, 6U, searching);
    if (going) {
        tui_menu_entry(scr, lx, 1U, lw, "(F)ind / (G)o To:", 9U, 8U, true);
    }
    tui_menu_entry(scr, lx, 2U, lw, "(A)rtist - (P)laylist", 0U, 8U, lit && app->section == TUI_SECTION_ARTISTS);
    if (lit && app->section == TUI_SECTION_PLAYLISTS) {
        tui_menu_entry(scr, lx, 2U, lw, "(A)rtist - (P)laylist", 11U, 10U, true);
    }
    tui_menu_entry(scr, lx, 3U, lw, "Pod(C)ast - (R)adio", 0U, 9U, lit && app->section == TUI_SECTION_PODCASTS);
    if (lit && app->section == TUI_SECTION_RADIO) {
        tui_menu_entry(scr, lx, 3U, lw, "Pod(C)ast - (R)adio", 12U, 7U, true);
    }

    if (searching) {
        tui_search_draw_box(app, scr, rx, 1U, (rw > 1U) ? rw - 1U : rw); /* one column of air before the border */
    } else {
        tui_views_title(&app->views, app->section, title, sizeof(title));
        (void)tui_screen_put_text(scr, rx, 1U, rw, title, k_bold, true);
    }

    used = tui_format_now_playing(app, now_ms, rw, line, sizeof(line));
    (void)tui_screen_put_text(scr, rx + ((rw > used) ? (rw - used) / 2U : 0U), 2U, rw, line, k_plain, true);

    if (tui_app_toast_active(app, now_ms)) {
        (void)tui_screen_put_text(scr, rx, 3U, rw, app->toast, k_notice, true);
    } else if (!app->snap.connected) {
        (void)tui_screen_put_text(scr, rx, 3U, rw, "Soloist disconnected - reconnecting...", k_notice, true);
    } else if (!app->snap.logged_in) {
        (void)tui_screen_put_text(scr, rx, 3U, rw, "Soloist is not logged in", k_notice, true);
    }
}

static void tui_draw_footer(const tui_app_t *app, tui_screen_t *scr, const tui_layout_t *lay)
{
    char folded[256];
    const bool typing = (app->search.mode == TUI_SEARCH_INPUT);
    const char *text = typing ? tui_search_footer_text(lay->cols) : tui_footer_text(lay->cols);

    if (app->modal.kind != TUI_MODAL_NONE) {
        text = tui_modal_footer_text(app->modal.kind);
    }
    if (app->quick.open) {
        text = "(Enter)Go to | (\xE2\x86\x91/\xE2\x86\x93/PgUp/PgDn)Select | (Esc)Close";
    }

    if (app->ascii) {
        tui_fold_ascii(text, folded, sizeof(folded));
        text = folded;
    }
    (void)tui_screen_put_text(scr, 2U, lay->footer_y, lay->cols - 4U, text, k_dim, true);
}

static void tui_draw_help(const tui_app_t *app, tui_screen_t *scr)
{
    unsigned x;
    unsigned y;
    unsigned w;
    unsigned h;
    unsigned content;
    unsigned i;
    unsigned scroll = app->help_scroll;
    const unsigned max_scroll = tui_app_help_max_scroll(app);
    char folded[128];
    const char *hint = "\xE2\x86\x91/\xE2\x86\x93 PgUp/PgDn scroll - Esc/H/F1 close";

    if (scroll > max_scroll) {
        scroll = max_scroll;
    }
    tui_help_geometry(scr->cols, scr->rows, &x, &y, &w, &h, &content);
    tui_screen_box(scr, x, y, w, h, k_focus, true);
    (void)tui_screen_put_text(scr, x + 2U, y, w - 4U, " Help ", k_focus, true);
    for (i = 0U; i < content; ++i) {
        const char *line = tui_help_line(scroll + i);

        if (line == NULL) {
            break;
        }
        (void)tui_screen_put_text(scr, x + 2U, y + 1U + i, w - 4U, line, k_plain, true);
    }
    if (app->ascii) {
        tui_fold_ascii(hint, folded, sizeof(folded));
        hint = folded;
    }
    (void)tui_screen_put_text(scr, x + 2U, y + h - 2U, w - 4U, hint, k_dim, true);
}

/** The box shown while the library syncs (see tui_library_sync_text()). */
static void tui_draw_sync(const tui_app_t *app, tui_screen_t *scr)
{
    char progress[96];
    char folded[96];
    const char *hint = "Please wait. Press Q or Ctrl+C to quit";
    unsigned w = (scr->cols > 4U) ? scr->cols - 4U : scr->cols;
    const unsigned h = 7U;
    unsigned x;
    unsigned y;

    if (w > 54U) {
        w = 54U;
    }
    x = (scr->cols > w) ? (scr->cols - w) / 2U : 0U;
    y = (scr->rows > h) ? (scr->rows - h) / 2U : 0U;
    tui_library_sync_text(app, progress, sizeof(progress));
    if (app->ascii) {
        tui_fold_ascii(progress, folded, sizeof(folded));
        (void)snprintf(progress, sizeof(progress), "%s", folded);
    }
    tui_screen_box(scr, x, y, w, h, k_focus, true);
    (void)tui_screen_put_text(scr, x + 2U, y, w - 4U, " Syncing Library ", k_focus, true);
    (void)tui_screen_put_text(scr, x + 2U, y + 2U, w - 4U, progress, k_plain, true);
    (void)tui_screen_put_text(scr, x + 2U, y + 4U, w - 4U, hint, k_dim, true);
}

/** Centre of a box of `w` x `h` cells in the screen. */
static void tui_box_origin(const tui_screen_t *scr, unsigned w, unsigned h, unsigned *x, unsigned *y)
{
    *x = (scr->cols > w) ? (scr->cols - w) / 2U : 0U;
    *y = (scr->rows > h) ? (scr->rows - h) / 2U : 0U;
}

/** One `Label: [ field ]` row of the Add dialog. */
static void tui_draw_add_field(tui_screen_t *scr, unsigned x, unsigned y, unsigned w, const char *label,
                               const char *text, size_t cursor, bool focused, const char *placeholder)
{
    const unsigned label_w = 6U; /* "URL:  " and "Name: " */

    (void)tui_screen_put_text(scr, x, y, label_w, label, focused ? k_focus : k_plain, false);
    tui_text_field_draw(scr, x + label_w, y, (w > label_w) ? w - label_w : 0U, text, cursor, focused, placeholder);
}

/** The Add dialog: a URL and a name, and what the last attempt had to say. */
static void tui_draw_add(const tui_app_t *app, tui_screen_t *scr)
{
    const tui_add_modal_t *a = &app->modal.add;
    char title[40];
    char lines[2][TUI_WEB_ERROR_CAP];
    unsigned w = (scr->cols > 4U) ? scr->cols - 4U : scr->cols;
    const unsigned h = 11U;
    unsigned x;
    unsigned y;
    unsigned n;
    unsigned i;

    if (w > 68U) {
        w = 68U;
    }
    tui_box_origin(scr, w, h, &x, &y);
    tui_screen_box(scr, x, y, w, h, k_focus, true);
    (void)snprintf(title, sizeof(title), " %s ", tui_modal_add_title(a->section));
    (void)tui_screen_put_text(scr, x + 2U, y, w - 4U, title, k_focus, true);
    tui_draw_add_field(scr, x + 2U, y + 2U, w - 4U, "URL:", a->url, a->url_cursor,
                       a->field == TUI_ADD_FIELD_URL && !a->lookup_inflight, NULL);
    tui_draw_add_field(scr, x + 2U, y + 4U, w - 4U, "Name:", a->name, a->name_cursor,
                       a->field == TUI_ADD_FIELD_NAME && !a->lookup_inflight, "(optional - auto-fetched if empty)");
    if (a->lookup_inflight) {
        (void)tui_screen_put_text(scr, x + 2U, y + 6U, w - 4U, "Fetching details from Spotify...", k_dim, true);
    } else if (a->error[0] != '\0') {
        n = tui_word_wrap(a->error, w - 4U, 2U, &lines[0][0], sizeof(lines[0]));
        for (i = 0U; i < n; ++i) {
            (void)tui_screen_put_text(scr, x + 2U, y + 6U + i, w - 4U, lines[i], k_notice, true);
        }
    }
    (void)tui_screen_put_text(scr, x + 2U, y + h - 2U, w - 4U, "Enter: Save   Tab: Switch field   Esc: Cancel",
                              k_dim, true);
}

/** The Delete dialog: the question and the two answers. */
static void tui_draw_delete(const tui_app_t *app, tui_screen_t *scr)
{
    static const char k_question_fixed[] = "Remove \"\" from local library?";
    static const char k_answers[] = "[Y] Yes, remove    [N] Cancel";
    const tui_delete_modal_t *d = &app->modal.del;
    char name[SPOTIFY_NAME_CAP];
    char question[SPOTIFY_NAME_CAP + 48U];
    unsigned w = (scr->cols > 4U) ? scr->cols - 4U : scr->cols;
    const unsigned h = 7U;
    unsigned x;
    unsigned y;
    unsigned room;
    unsigned answers_w;

    if (w > 47U) {
        w = 47U;
    }
    tui_box_origin(scr, w, h, &x, &y);
    tui_screen_box(scr, x, y, w, h, k_focus, true);
    (void)tui_screen_put_text(scr, x + 2U, y, w - 4U, " Remove from Local Library ", k_focus, true);
    room = (w - 4U > sizeof(k_question_fixed) - 1U) ? (w - 4U) - (unsigned)(sizeof(k_question_fixed) - 1U) : 1U;
    (void)tui_fit_text(d->name, room, name, sizeof(name)); /* a long name is cut, the question stays whole */
    (void)snprintf(question, sizeof(question), "Remove \"%s\" from local library?", name);
    (void)tui_screen_put_text(scr, x + 2U, y + 2U, w - 4U, question, k_plain, true);
    (void)tui_screen_put_text(scr, x + 2U, y + 3U, w - 4U, "(If still on Spotify, Y sync re-adds it)", k_dim, true);
    answers_w = (unsigned)(sizeof(k_answers) - 1U);
    (void)tui_screen_put_text(scr, x + ((w > answers_w) ? (w - answers_w) / 2U : 0U), y + h - 2U, w - 2U, k_answers,
                              k_plain, true);
}

/** One row of the local search popup: `[Type] Name - context`, the name first when the row is narrow. */
static void tui_draw_quick_row(const tui_app_t *app, tui_screen_t *scr, unsigned x, unsigned y, unsigned w,
                               const li_hit_t *hit, bool selected)
{
    const unsigned label_w = 11U; /* "[Playlist]" and a blank */
    const char *sep = app->ascii ? " - " : " \xE2\x80\x94 ";
    char label[16];
    char blanks[TUI_MAX_COLS + 1U];
    char context[LI_CONTEXT_CAP + 8U];
    const unsigned fill = (w > TUI_MAX_COLS) ? TUI_MAX_COLS : w;
    unsigned used;

    if (selected) {
        memset(blanks, ' ', fill);
        blanks[fill] = '\0';
        (void)tui_screen_put_text(scr, x, y, fill, blanks, k_active, false);
    }
    (void)snprintf(label, sizeof(label), "[%s]", li_type_label(hit->type));
    (void)tui_screen_put_text(scr, x, y, label_w - 1U, label, selected ? k_active : k_focus, false);
    if (w <= label_w) {
        return;
    }
    used = tui_screen_put_text(scr, x + label_w, y, w - label_w, hit->name, selected ? k_active : k_plain, true);
    if (hit->context[0] != '\0' && used < w - label_w && tui_display_width(hit->name) <= w - label_w) {
        (void)snprintf(context, sizeof(context), "%s%s", sep, hit->context);
        (void)tui_screen_put_text(scr, x + label_w + used, y, w - label_w - used, context, selected ? k_active : k_dim, true);
    }
}

/** The local search popup (G): the box, the results as they are typed and a line that says what is going on. */
static void tui_draw_quick(const tui_app_t *app, tui_screen_t *scr)
{
    const tui_quick_t *q = &app->quick;
    char status[TUI_LINE_CAP];
    char shown[TUI_QUICK_TEXT_MAX + 8U];
    unsigned x;
    unsigned y;
    unsigned w;
    unsigned h;
    unsigned rows;
    unsigned i;
    const unsigned label_w = 6U; /* "Find: " */

    tui_quick_geometry(scr->cols, scr->rows, &x, &y, &w, &h, &rows);
    if (w < 24U || h < 8U) {
        return;
    }
    tui_screen_box(scr, x, y, w, h, k_focus, true);
    (void)tui_screen_put_text(scr, x + 2U, y, w - 4U, " Find in saved lists ", k_focus, true);
    (void)tui_screen_put_text(scr, x + 2U, y + 1U, label_w, "Find: ", k_bold, false);
    tui_text_field_draw(scr, x + 2U + label_w, y + 1U, w - 4U - label_w, q->text, q->cursor, true, NULL);
    tui_screen_hline(scr, x + 1U, y + 2U, w - 2U, k_dim);
    for (i = 0U; i < rows && q->scroll_top + i < q->count; ++i) {
        tui_draw_quick_row(app, scr, x + 2U, y + 3U + i, w - 4U, &q->hits[q->scroll_top + i], q->scroll_top + i == q->selected);
    }
    if (q->indexing) {
        (void)snprintf(status, sizeof(status), "%s", "Indexing the saved lists...");
    } else if (q->text[0] == '\0') {
        (void)snprintf(status, sizeof(status), "%s", "Type to search everything saved (library and lists)");
    } else if (q->count == 0U) {
        (void)tui_fit_text(q->text, (w > 30U) ? w - 30U : 1U, shown, sizeof(shown));
        (void)snprintf(status, sizeof(status), "No results for \"%s\"", shown);
    } else {
        (void)snprintf(status, sizeof(status), "%u result%s%s", (unsigned)q->count, (q->count == 1U) ? "" : "s",
                       (q->count >= TUI_QUICK_MAX_HITS) ? " (the first ones; type more to narrow)" : "");
    }
    (void)tui_screen_put_text(scr, x + 2U, y + h - 2U, w - 4U, status, k_dim, true);
}

void tui_render(const tui_app_t *app, tui_screen_t *scr, uint64_t now_ms)
{
    tui_layout_t lay;

    scr->ascii_borders = app->ascii;
    tui_screen_clear(scr, k_plain);
    if (!tui_layout_compute(scr->cols, scr->rows, &lay)) {
        const char *notice = "Terminal too small (min 60x16)";
        const unsigned width = tui_display_width(notice);

        (void)tui_screen_put_text(scr, (scr->cols > width) ? (scr->cols - width) / 2U : 0U, scr->rows / 2U, scr->cols,
                                  notice, k_plain, true);
        return;
    }
    tui_draw_frame(scr, &lay);
    tui_draw_header(app, scr, &lay, now_ms);
    tui_panels_draw(app, scr, &lay);
    tui_draw_footer(app, scr, &lay);
    if (tui_library_sync_active(app)) {
        tui_draw_sync(app, scr);
    }
    if (app->modal.kind == TUI_MODAL_ADD) {
        tui_draw_add(app, scr);
    } else if (app->modal.kind == TUI_MODAL_DELETE) {
        tui_draw_delete(app, scr);
    }
    if (app->quick.open) {
        tui_draw_quick(app, scr);
    }
    if (app->help_open) {
        tui_draw_help(app, scr);
    }
}
