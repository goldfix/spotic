/** @file tui_search_panel.c
 *  @brief Drawing of the search box and of the search results (see tui_search_panel.h).
 */

#include "tui_search_panel.h"

#include "spotify_browse.h"
#include "tui_panels.h"

#include <stdio.h>
#include <string.h>

#define TUI_SP_TEXT_CAP 640U
#define TUI_SP_LABEL "Search: "

static const tui_style_t k_plain = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_NONE};
static const tui_style_t k_dim = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_DIM};
static const tui_style_t k_bold = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD};
static const tui_style_t k_focus = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD};
static const tui_style_t k_active = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, TUI_ATTR_REVERSE};
static const tui_style_t k_notice = {TUI_COLOR_YELLOW, TUI_COLOR_DEFAULT, TUI_ATTR_NONE};

static unsigned tui_floor_sub(unsigned a, unsigned b)
{
    return (a > b) ? a - b : 0U;
}

/* ------------------------------------------------------------------ columns */

/** Header of column `col` of `type`: column 0 is the section's own name (NULL when out of range). */
static const char *tui_search_header(tui_sr_type_t type, unsigned col)
{
    static const char *const k_headers[TUI_SEARCH_TYPES][3] = {
        {"Tracks", "Artist", "Duration"},
        {"Artists", "Genre", NULL},
        {"Albums", "Artist", "Year"},
        {"Playlists", "Owner / Notes", NULL},
        {"Podcasts", "Description", NULL},
        {"Episodes", "Released", "Duration"},
    };

    if ((unsigned)type >= TUI_SEARCH_TYPES || col >= 3U) {
        return NULL;
    }
    return k_headers[type][col];
}

/** Column widths of `type` for a results area `content_w` columns wide (2 or 3 columns in `*count`). */
static void tui_search_columns(tui_sr_type_t type, unsigned content_w, unsigned widths[3], unsigned *count)
{
    const unsigned g = TUI_TABLE_GAP;
    unsigned i;

    widths[0] = 0U;
    widths[1] = 0U;
    widths[2] = 0U;
    *count = 2U;
    switch (type) {
    case TUI_SR_TRACKS:
    case TUI_SR_ALBUMS: {
        const unsigned last = (type == TUI_SR_TRACKS) ? 8U : 4U; /* duration, year */
        const unsigned rest = tui_floor_sub(content_w, last + 2U * g);

        *count = 3U;
        widths[2] = last;
        widths[1] = rest * 2U / 5U;
        widths[0] = tui_floor_sub(rest, widths[1]);
        break;
    }
    case TUI_SR_EPISODES:
        *count = 3U;
        widths[1] = 10U;
        widths[2] = 8U;
        widths[0] = tui_floor_sub(content_w, 18U + 2U * g);
        break;
    case TUI_SR_PLAYLISTS:
        widths[0] = content_w * 3U / 5U;
        widths[1] = tui_floor_sub(content_w, widths[0] + g);
        break;
    case TUI_SR_ARTISTS:
    case TUI_SR_SHOWS:
    default:
        widths[0] = content_w * 2U / 5U;
        if (widths[0] < 10U) {
            widths[0] = 10U;
        }
        if (widths[0] + g + 4U > content_w) {
            widths[0] = tui_floor_sub(content_w, g + 4U);
        }
        widths[1] = tui_floor_sub(content_w, widths[0] + g);
        break;
    }
    for (i = 0U; i < *count; ++i) {
        if (widths[i] == 0U) {
            widths[i] = 1U;
        }
    }
}

/** Text of cell `col` of a result, cut to `width` columns; missing values read `n/a`. */
static void tui_search_cell(tui_sr_type_t type, const void *item, unsigned col, unsigned width, char *out, size_t cap)
{
    char scratch[TUI_SP_TEXT_CAP];
    const char *text = "";

    if (cap == 0U) {
        return;
    }
    out[0] = '\0';
    scratch[0] = '\0';
    switch (type) {
    case TUI_SR_TRACKS: {
        const spotify_track_t *t = (const spotify_track_t *)item;

        if (col == 0U) {
            text = t->name;
        } else if (col == 1U) {
            text = (t->artists[0] != '\0') ? t->artists : "n/a";
        } else {
            spotify_format_duration(t->duration_ms, scratch, sizeof(scratch));
            text = scratch;
        }
        break;
    }
    case TUI_SR_ALBUMS: {
        const spotify_album_t *a = (const spotify_album_t *)item;

        if (col == 0U) {
            text = a->name;
        } else if (col == 1U) {
            text = (a->artists[0] != '\0') ? a->artists : "n/a";
        } else if (strlen(a->release_date) >= 4U) {
            (void)snprintf(scratch, sizeof(scratch), "%.4s", a->release_date);
            text = scratch;
        } else {
            text = "n/a";
        }
        break;
    }
    case TUI_SR_ARTISTS:
        tui_panels_cell(TUI_WEB_ARTISTS, item, col, width, out, cap);
        return;
    case TUI_SR_PLAYLISTS:
        tui_panels_cell(TUI_WEB_PLAYLISTS, item, col, width, out, cap);
        return;
    case TUI_SR_SHOWS:
        tui_panels_cell(TUI_WEB_SHOWS, item, col, width, out, cap);
        return;
    case TUI_SR_EPISODES:
    default:
        tui_panels_cell(TUI_WEB_SHOW_EPISODES, item, col, width, out, cap);
        return;
    }
    (void)tui_fit_text(text, width, out, cap);
}

/* ---------------------------------------------------------------------- box */

/** Columns needed by the first `bytes` bytes of `text`. */
static unsigned tui_prefix_width(const char *text, size_t bytes)
{
    char copy[SPOTIFY_SEARCH_QUERY_MAX + 1U];

    if (bytes >= sizeof(copy)) {
        bytes = sizeof(copy) - 1U;
    }
    memcpy(copy, text, bytes);
    copy[bytes] = '\0';
    return tui_display_width(copy);
}

void tui_search_draw_box(const tui_app_t *app, tui_screen_t *scr, unsigned x, unsigned y, unsigned w)
{
    const tui_search_t *s = &app->search;
    const unsigned label_w = (unsigned)(sizeof(TUI_SP_LABEL) - 1U);
    const size_t len = strlen(s->text);
    size_t start = 0U;
    unsigned box_x;
    unsigned box_w;
    unsigned inner_x;
    unsigned inner_w;
    unsigned cursor_col;
    char cell[8];
    size_t n;

    (void)tui_screen_put_text(scr, x, y, w, TUI_SP_LABEL, k_bold, false);
    if (w < label_w + 5U) {
        return; /* no room for a box: the label alone tells the mode */
    }
    box_x = x + label_w;
    box_w = w - label_w;
    inner_x = box_x + 2U;
    inner_w = box_w - 4U;
    (void)tui_screen_put_text(scr, box_x, y, 2U, "[ ", k_dim, false);
    (void)tui_screen_put_text(scr, box_x + box_w - 2U, y, 2U, " ]", k_dim, false);

    /* Scroll so that the cursor cell (one column) stays inside the box. */
    while (start < s->cursor && tui_prefix_width(s->text + start, s->cursor - start) + 1U > inner_w) {
        start += tui_search_char_len(s->text, start);
    }
    (void)tui_screen_put_text(scr, inner_x, y, inner_w, s->text + start, k_plain, false);
    cursor_col = tui_prefix_width(s->text + start, s->cursor - start);
    if (cursor_col < inner_w) {
        if (s->cursor < len) {
            n = tui_search_char_len(s->text, s->cursor); /* 1..4 */
            memcpy(cell, s->text + s->cursor, n);
            cell[n] = '\0';
        } else {
            (void)snprintf(cell, sizeof(cell), "%s", " ");
        }
        (void)tui_screen_put_text(scr, inner_x + cursor_col, y, inner_w - cursor_col, cell, k_active, false);
    }
}

/* ------------------------------------------------------------------ results */

static void tui_sp_fill(tui_screen_t *scr, unsigned x, unsigned y, unsigned w, tui_style_t style)
{
    char blanks[TUI_MAX_COLS + 1U];
    const unsigned n = (w > TUI_MAX_COLS) ? TUI_MAX_COLS : w;

    memset(blanks, ' ', n);
    blanks[n] = '\0';
    (void)tui_screen_put_text(scr, x, y, n, blanks, style, false);
}

static void tui_sp_status(const tui_search_t *s, tui_screen_t *scr, unsigned x, unsigned y, unsigned w, unsigned h)
{
    char lines[4][264];
    char text[TUI_SP_TEXT_CAP];
    unsigned n;
    unsigned i;

    if (h == 0U || w == 0U) {
        return;
    }
    switch (s->state) {
    case TUI_SEARCH_LOADING:
        (void)tui_screen_put_text(scr, x, y, w, "Searching...", k_dim, true);
        break;
    case TUI_SEARCH_ERROR: {
        const unsigned max_lines = (h > 2U) ? ((h - 1U > 4U) ? 4U : h - 1U) : 1U;

        n = tui_word_wrap(s->error, w, max_lines, &lines[0][0], sizeof(lines[0]));
        for (i = 0U; i < n; ++i) {
            (void)tui_screen_put_text(scr, x, y + i, w, lines[i], k_notice, true);
        }
        if (n < h) {
            (void)tui_screen_put_text(scr, x, y + ((n + 1U < h) ? n + 1U : n), w, "Press Enter to retry", k_dim, true);
        }
        break;
    }
    case TUI_SEARCH_READY: {
        char fitted[TUI_SP_TEXT_CAP];
        const unsigned prefix = 18U; /* `No results for "` and `".` */

        (void)tui_fit_text(s->submitted, tui_floor_sub(w, prefix), fitted, sizeof(fitted));
        (void)snprintf(text, sizeof(text), "No results for \"%s\".", fitted);
        (void)tui_screen_put_text(scr, x, y, w, text, k_dim, true);
        break;
    }
    case TUI_SEARCH_IDLE:
    default:
        (void)tui_screen_put_text(scr, x, y, w, "Type a search and press Enter - Esc to close", k_dim, true);
        break;
    }
}

void tui_search_draw_results(const tui_app_t *app, tui_screen_t *scr, const tui_layout_t *lay)
{
    const tui_search_t *s = &app->search;
    const unsigned x = lay->right_x + 1U;
    const unsigned w = (lay->right_w > 2U) ? lay->right_w - 2U : 1U;
    unsigned widths[3];
    unsigned count;
    unsigned row;
    size_t line = s->scroll_top;

    if (tui_search_rows(s) == 0U) {
        tui_sp_status(s, scr, x, lay->body_y, w, lay->body_h);
        return;
    }
    for (row = 0U; row < lay->body_h; ++row, ++line) {
        tui_search_line_t ln;
        const unsigned y = lay->body_y + row;
        unsigned col;
        unsigned cx = x;

        if (!tui_search_line(s, line, &ln)) {
            break;
        }
        switch (ln.kind) {
        case TUI_SL_HEADING:
            tui_search_columns(ln.type, w, widths, &count);
            for (col = 0U; col < count; ++col) {
                (void)tui_screen_put_text(scr, cx, y, widths[col], tui_search_header(ln.type, col), k_bold, true);
                cx += widths[col] + TUI_TABLE_GAP;
            }
            break;
        case TUI_SL_ITEM:
        case TUI_SL_MORE: {
            const bool selected = (ln.row == s->selected);
            const tui_style_t style = !selected ? k_plain : (s->mode == TUI_SEARCH_RESULTS ? k_active : k_focus);

            if (style.attr == TUI_ATTR_REVERSE) {
                tui_sp_fill(scr, x, y, w, style);
            }
            if (ln.kind == TUI_SL_MORE) {
                (void)tui_screen_put_text(scr, x, y, w, s->loading_more ? "Loading..." : "[ Load more results ]", style, true);
                break;
            }
            tui_search_columns(ln.type, w, widths, &count);
            for (col = 0U; col < count; ++col) {
                char text[TUI_SP_TEXT_CAP];

                tui_search_cell(ln.type, tui_search_item(s, ln.type, ln.index), col, widths[col], text, sizeof(text));
                (void)tui_screen_put_text(scr, cx, y, widths[col], text, style, true);
                cx += widths[col] + TUI_TABLE_GAP;
            }
            break;
        }
        case TUI_SL_BLANK:
        default:
            break;
        }
    }
}
