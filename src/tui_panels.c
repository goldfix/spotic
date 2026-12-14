/** @file tui_panels.c
 *  @brief The content panels of the TUI (see tui_panels.h).
 */

#include "tui_panels.h"

#include "spotify_browse.h"
#include "tui_search_panel.h"

#include <stdio.h>
#include <string.h>

#define TUI_PANELS_TEXT_CAP 640U
#define TUI_PANELS_WRAP_CAP 264U
#define TUI_GLYPH_PLAY "\xE2\x96\xB6"

static const tui_style_t k_plain = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_NONE};
static const tui_style_t k_dim = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_DIM};
static const tui_style_t k_bold = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD};
static const tui_style_t k_focus = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, TUI_ATTR_BOLD};
static const tui_style_t k_active = {TUI_COLOR_GREEN, TUI_COLOR_DEFAULT, TUI_ATTR_REVERSE};
static const tui_style_t k_notice = {TUI_COLOR_YELLOW, TUI_COLOR_DEFAULT, TUI_ATTR_NONE};

/* ------------------------------------------------------------------ columns */

/* Albums of an artist: the widths of the columns that are not the title ("Compil." is the longest Type text). */
#define TUI_ALBUM_TITLE_MIN 10U
#define TUI_ALBUM_TYPE_W 7U
#define TUI_ALBUM_TRACKS_W 6U

static unsigned tui_floor_sub(unsigned a, unsigned b)
{
    return (a > b) ? a - b : 0U;
}

void tui_panels_columns(tui_web_kind_t kind, unsigned content_w, unsigned widths[4], unsigned *count)
{
    const unsigned g = TUI_TABLE_GAP;
    unsigned i;

    widths[0] = 0U;
    widths[1] = 0U;
    widths[2] = 0U;
    widths[3] = 0U;
    *count = 2U;
    switch (kind) {
    case TUI_WEB_ARTISTS:
    case TUI_WEB_SHOWS:
        widths[0] = content_w * 2U / 5U;
        if (widths[0] < 10U) {
            widths[0] = 10U;
        }
        if (widths[0] + g + 4U > content_w) {
            widths[0] = tui_floor_sub(content_w, g + 4U);
        }
        widths[1] = tui_floor_sub(content_w, widths[0] + g);
        break;
    case TUI_WEB_ARTIST_ALBUMS:
        /* Title | Type | Tracks | Year; a narrow panel loses Tracks first, then Type, never the Title (10 columns at least). */
        *count = 4U;
        widths[3] = 4U;
        if (content_w >= TUI_ALBUM_TITLE_MIN + 3U * g + TUI_ALBUM_TYPE_W + TUI_ALBUM_TRACKS_W + 4U) {
            widths[1] = TUI_ALBUM_TYPE_W;
            widths[2] = TUI_ALBUM_TRACKS_W;
            widths[0] = content_w - (3U * g + TUI_ALBUM_TYPE_W + TUI_ALBUM_TRACKS_W + 4U);
        } else if (content_w >= TUI_ALBUM_TITLE_MIN + 2U * g + TUI_ALBUM_TYPE_W + 4U) {
            widths[1] = TUI_ALBUM_TYPE_W;
            widths[0] = content_w - (2U * g + TUI_ALBUM_TYPE_W + 4U);
        } else {
            widths[0] = tui_floor_sub(content_w, g + 4U);
            if (widths[0] == 0U) {
                widths[0] = 1U;
            }
        }
        return; /* a width of 0 is a hidden column here: the loop below must not turn it into 1 */
    case TUI_WEB_ALBUM_TRACKS:
        widths[1] = 8U;
        widths[0] = tui_floor_sub(content_w, widths[1] + g);
        break;
    case TUI_WEB_PLAYLISTS:
        widths[0] = content_w * 3U / 5U;
        widths[1] = tui_floor_sub(content_w, widths[0] + g);
        break;
    case TUI_WEB_PLAYLIST_ITEMS: {
        const unsigned rest = tui_floor_sub(content_w, 8U + 2U * g);

        *count = 3U;
        widths[2] = 8U;
        widths[1] = rest * 2U / 5U;
        widths[0] = tui_floor_sub(rest, widths[1]);
        break;
    }
    case TUI_WEB_SHOW_EPISODES:
        *count = 3U;
        widths[1] = 10U;
        widths[2] = 8U;
        widths[0] = tui_floor_sub(content_w, 18U + 2U * g);
        break;
    case TUI_WEB_KIND_COUNT:
    default:
        break;
    }
    for (i = 0U; i < *count; ++i) {
        if (widths[i] == 0U) {
            widths[i] = 1U;
        }
    }
}

const char *tui_panels_header(tui_web_kind_t kind, unsigned col)
{
    static const char *const k_headers[TUI_WEB_KIND_COUNT][4] = {
        {"Artist", "Genre", NULL, NULL},
        {"Title", "Type", "Tracks", "Year"},
        {"Title", "Duration", NULL, NULL},
        {"Playlist", "Owner / Notes", NULL, NULL},
        {"Title", "Artist", "Duration", NULL},
        {"Title", "Description", NULL, NULL},
        {"Episode", "Released", "Duration", NULL},
    };

    if ((unsigned)kind >= (unsigned)TUI_WEB_KIND_COUNT || col >= 4U) {
        return NULL;
    }
    return k_headers[kind][col];
}

const char *tui_panels_item_name(tui_web_kind_t kind, const void *item)
{
    switch (kind) {
    case TUI_WEB_ARTISTS:
        return ((const spotify_artist_t *)item)->name;
    case TUI_WEB_ARTIST_ALBUMS:
        return ((const spotify_album_t *)item)->name;
    case TUI_WEB_ALBUM_TRACKS:
        return ((const spotify_track_t *)item)->name;
    case TUI_WEB_PLAYLISTS:
        return ((const spotify_playlist_t *)item)->name;
    case TUI_WEB_PLAYLIST_ITEMS:
        return ((const spotify_playlist_item_t *)item)->name;
    case TUI_WEB_SHOWS:
        return ((const spotify_show_t *)item)->name;
    case TUI_WEB_SHOW_EPISODES:
        return ((const spotify_episode_t *)item)->name;
    case TUI_WEB_KIND_COUNT:
    default:
        return NULL;
    }
}

unsigned tui_panels_row_height(tui_web_kind_t kind, const void *item, unsigned content_w, unsigned term_rows)
{
    unsigned widths[4];
    unsigned count;
    unsigned lines;
    char wrapped[3][TUI_PANELS_WRAP_CAP];
    const unsigned max_lines = (term_rows >= 30U) ? 3U : 2U;

    if (kind != TUI_WEB_SHOWS) {
        return 1U;
    }
    tui_panels_columns(kind, content_w, widths, &count);
    lines = tui_word_wrap(((const spotify_show_t *)item)->description, widths[1], max_lines, &wrapped[0][0],
                          TUI_PANELS_WRAP_CAP);
    return ((lines == 0U) ? 1U : lines) + 1U;
}

/* -------------------------------------------------------------------- cells */

/** Genres arrive comma-joined: show them as "A / B". */
static void tui_format_genres(const char *genres, char *out, size_t cap)
{
    size_t used = 0U;

    if (genres[0] == '\0') {
        (void)snprintf(out, cap, "%s", "n/a");
        return;
    }
    while (*genres != '\0' && used + 4U < cap) {
        if (genres[0] == ',' && genres[1] == ' ') {
            memcpy(out + used, " / ", 3U);
            used += 3U;
            genres += 2;
        } else {
            out[used++] = *genres++;
        }
    }
    out[used] = '\0';
}

static void tui_fit_with_suffix(const char *base, const char *suffix, unsigned width, char *out, size_t cap)
{
    const unsigned suffix_w = tui_display_width(suffix);
    size_t len;

    if (suffix[0] == '\0' || width <= suffix_w + 3U) {
        char composed[TUI_PANELS_TEXT_CAP];

        (void)snprintf(composed, sizeof(composed), "%s%s", base, suffix);
        (void)tui_fit_text(composed, width, out, cap);
        return;
    }
    (void)tui_fit_text(base, width - suffix_w, out, cap);
    len = strlen(out);
    if (len < cap) {
        (void)snprintf(out + len, cap - len, "%s", suffix);
    }
}

void tui_panels_cell(tui_web_kind_t kind, const void *item, unsigned col, unsigned width, char *out, size_t cap)
{
    const char *base = "";
    const char *suffix = "";
    char scratch[TUI_PANELS_TEXT_CAP];

    scratch[0] = '\0';
    switch (kind) {
    case TUI_WEB_ARTISTS: {
        const spotify_artist_t *a = (const spotify_artist_t *)item;

        if (col == 0U) {
            base = a->name;
        } else {
            tui_format_genres(a->genres, scratch, sizeof(scratch));
            base = scratch;
        }
        break;
    }
    case TUI_WEB_ARTIST_ALBUMS: {
        const spotify_album_t *a = (const spotify_album_t *)item;

        if (col == 0U) {
            base = a->name;
        } else if (col == 1U) {
            if (strcmp(a->album_type, "album") == 0) {
                base = "Album";
            } else if (strcmp(a->album_type, "single") == 0) {
                base = "Single";
            } else if (strcmp(a->album_type, "compilation") == 0) {
                base = "Compil.";
            } else {
                base = (a->album_type[0] != '\0') ? a->album_type : "n/a"; /* a type Spotify may add later */
            }
        } else if (col == 2U) {
            if (a->total_tracks > 0U) {
                (void)snprintf(scratch, sizeof(scratch), "%u", (unsigned)a->total_tracks);
                base = scratch;
            } else {
                base = "n/a";
            }
        } else if (strlen(a->release_date) >= 4U) {
            (void)snprintf(scratch, sizeof(scratch), "%.4s", a->release_date);
            base = scratch;
        } else {
            base = "n/a";
        }
        break;
    }
    case TUI_WEB_ALBUM_TRACKS: {
        const spotify_track_t *t = (const spotify_track_t *)item;

        if (col == 0U) {
            base = t->name;
        } else {
            spotify_format_duration(t->duration_ms, scratch, sizeof(scratch));
            base = scratch;
        }
        break;
    }
    case TUI_WEB_PLAYLISTS: {
        const spotify_playlist_t *p = (const spotify_playlist_t *)item;

        if (col == 0U) {
            base = p->name;
        } else {
            base = (p->owner[0] != '\0') ? p->owner : "n/a";
            suffix = p->items_restricted ? " [play only]" : "";
        }
        break;
    }
    case TUI_WEB_PLAYLIST_ITEMS: {
        const spotify_playlist_item_t *e = (const spotify_playlist_item_t *)item;

        if (col == 0U) {
            base = e->name;
            suffix = e->is_local ? " (local)" : "";
        } else if (col == 1U) {
            base = (e->subtitle[0] != '\0') ? e->subtitle : "n/a";
        } else {
            spotify_format_duration(e->duration_ms, scratch, sizeof(scratch));
            base = scratch;
        }
        break;
    }
    case TUI_WEB_SHOWS: {
        const spotify_show_t *s = (const spotify_show_t *)item;

        base = (col == 0U) ? s->name : s->description;
        break;
    }
    case TUI_WEB_SHOW_EPISODES: {
        const spotify_episode_t *e = (const spotify_episode_t *)item;

        if (col == 0U) {
            base = e->name;
            suffix = e->fully_played ? " [played]" : "";
        } else if (col == 1U) {
            base = (e->release_date[0] != '\0') ? e->release_date : "n/a";
        } else {
            spotify_format_duration(e->duration_ms, scratch, sizeof(scratch));
            base = scratch;
        }
        break;
    }
    case TUI_WEB_KIND_COUNT:
    default:
        break;
    }
    if (cap == 0U) {
        return;
    }
    tui_fit_with_suffix(base, suffix, width, out, cap);
}

/* ------------------------------------------------------------------ drawing */

typedef struct {
    unsigned x;
    unsigned y;
    unsigned w;
    unsigned h;
} tui_rect_t;

/** Paints `w` blank cells in `style` (a highlighted row must be highlighted all the way). */
static void tui_fill(tui_screen_t *scr, unsigned x, unsigned y, unsigned w, tui_style_t style)
{
    char blanks[TUI_MAX_COLS + 1U];
    unsigned n = (w > TUI_MAX_COLS) ? TUI_MAX_COLS : w;

    memset(blanks, ' ', n);
    blanks[n] = '\0';
    (void)tui_screen_put_text(scr, x, y, n, blanks, style, false);
}

static const unsigned char *tui_item(const tui_dataset_t *ds, size_t index)
{
    return ds->items + index * tui_web_item_size(ds->kind);
}

/**
 * The text of a panel that is still loading. The albums of an artist come in two series (its own, then the ones it
 * appears on) and are counted while they are staged; the text of the second series has to say what is loading, since
 * the list of the artist is already on screen. Every other list has nothing to count.
 */
static void tui_loading_text(const tui_dataset_t *ds, char *out, size_t cap)
{
    if (ds != NULL && ds->kind == TUI_WEB_ARTIST_ALBUMS && ds->reloading) {
        /* The old list is on screen while the new one comes (both series count): one short word for both. */
        if (ds->stage_count > 0U) {
            (void)snprintf(out, cap, "Reloading... %u", (unsigned)ds->stage_count);
        } else {
            (void)snprintf(out, cap, "%s", "Reloading...");
        }
        return;
    }
    if (ds != NULL && ds->kind == TUI_WEB_ARTIST_ALBUMS && ds->stage_count > 0U) {
        const char *what = (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON) ? "Loading appearances" : "Loading albums";

        (void)snprintf(out, cap, "%s... %u", what, (unsigned)ds->stage_count);
        return;
    }
    (void)snprintf(out, cap, "%s", "Loading...");
}

/** "Loading...", an error with its retry hint, or an empty-list text, inside `area`. */
static void tui_draw_status(tui_screen_t *scr, const tui_rect_t *area, const tui_dataset_t *ds)
{
    char lines[4][TUI_PANELS_WRAP_CAP];
    unsigned n;
    unsigned i;

    if (area->h == 0U || area->w == 0U) {
        return;
    }
    if (ds == NULL || ds->state == TUI_DS_LOADING) {
        char text[32];

        tui_loading_text(ds, text, sizeof(text));
        (void)tui_screen_put_text(scr, area->x, area->y, area->w, text, k_dim, true);
    } else if (ds->state == TUI_DS_ERROR) {
        const unsigned max_lines = (area->h > 2U) ? ((area->h - 1U > 4U) ? 4U : area->h - 1U) : 1U;

        n = tui_word_wrap(ds->error, area->w, max_lines, &lines[0][0], TUI_PANELS_WRAP_CAP);
        for (i = 0U; i < n; ++i) {
            (void)tui_screen_put_text(scr, area->x, area->y + i, area->w, lines[i], k_notice, true);
        }
        if (n < area->h) {
            const unsigned row = (n + 1U < area->h) ? n + 1U : n; /* a blank line before the hint when there is room */

            (void)tui_screen_put_text(scr, area->x, area->y + row, area->w, "Press Enter to retry", k_dim, true);
        }
    } else if (ds->kind == TUI_WEB_ARTISTS || ds->kind == TUI_WEB_PLAYLISTS || ds->kind == TUI_WEB_SHOWS) {
        /* A root list is the local library: empty means it was never synced (or the user emptied it). */
        static const char *const k_lines[2] = {"No items in local library.", "Press Y to sync from Spotify."};
        unsigned y = area->y;
        unsigned j;

        for (i = 0U; i < 2U; ++i) { /* each sentence wraps on its own: the left panel can be 23 columns wide */
            n = tui_word_wrap(k_lines[i], area->w, 2U, &lines[0][0], TUI_PANELS_WRAP_CAP);
            for (j = 0U; j < n && y < area->y + area->h; ++j, ++y) {
                (void)tui_screen_put_text(scr, area->x, y, area->w, lines[j], k_dim, true);
            }
        }
    } else {
        (void)tui_screen_put_text(scr, area->x, area->y, area->w, "Nothing here.", k_dim, true);
    }
}

static bool tui_is_radio_active(const tui_app_t *app, const tui_dataset_t *ds, size_t index)
{
    const spotify_artist_t *a;

    if (app->section != TUI_SECTION_RADIO || app->views.radio_id[0] == '\0' || ds->kind != TUI_WEB_ARTISTS) {
        return false;
    }
    a = (const spotify_artist_t *)(const void *)tui_item(ds, index);
    return strcmp(a->id, app->views.radio_id) == 0;
}

/** The two-column gutter of the Radio lists: a play mark on the artist being listened to. */
static void tui_draw_gutter(const tui_app_t *app, tui_screen_t *scr, unsigned x, unsigned y, bool radio_active,
                            tui_style_t style)
{
    const char *mark = "  ";

    if (radio_active) {
        mark = app->ascii ? "> " : TUI_GLYPH_PLAY " ";
    }
    (void)tui_screen_put_text(scr, x, y, 2U, mark, style, false);
}

static void tui_draw_left(const tui_app_t *app, tui_screen_t *scr, const tui_layout_t *lay)
{
    const tui_views_t *v = &app->views;
    const tui_nav_t *nav = tui_views_nav(v, app->section);
    tui_panel_desc_t desc;
    const tui_dataset_t *ds;
    tui_rect_t area;
    const bool focused = (app->focus == TUI_FOCUS_LEFT) && !tui_search_active(&app->search);
    const unsigned gutter = (app->section == TUI_SECTION_RADIO) ? 2U : 0U;
    size_t i;
    size_t opened = TUI_IDX_NONE;
    tui_cursor_t cur;
    bool reserve;
    unsigned rows;

    if (nav == NULL || !tui_views_panel(v, app->section, TUI_FOCUS_LEFT, &desc)) {
        return;
    }
    cur = nav->cur[nav->level - 1U][TUI_FOCUS_LEFT];
    if (nav->level >= 2U) {
        opened = nav->open_idx[nav->level - 2U];
    }
    (void)tui_screen_put_text(scr, 2U, lay->body_y, lay->left_w - 1U, desc.title, focused ? k_focus : k_dim, true);
    area.x = 2U;
    area.y = lay->body_y + 2U;
    area.w = lay->left_w - 1U;
    area.h = (lay->body_h > 2U) ? lay->body_h - 2U : 0U;
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
    if (ds == NULL || ds->count == 0U) {
        tui_draw_status(scr, &area, ds);
        return;
    }
    /* The last row is "Loading..." while pages are still coming (tui_geometry() leaves it out of the viewport). */
    reserve = ds->loading_more && area.h > 1U;
    rows = reserve ? area.h - 1U : area.h;
    for (i = cur.scroll_top; i < ds->count && i - cur.scroll_top < rows; ++i) {
        const unsigned y = area.y + (unsigned)(i - cur.scroll_top);
        tui_style_t style = k_plain;
        const bool radio_active = tui_is_radio_active(app, ds, i);

        if (i == cur.selected && focused) {
            style = k_active;
        } else if ((nav->level == 1U && i == cur.selected) || (nav->level >= 2U && i == opened) || radio_active) {
            style = k_focus;
        }
        if (style.attr == TUI_ATTR_REVERSE) {
            tui_fill(scr, area.x, y, area.w, style);
        }
        if (gutter > 0U) {
            tui_draw_gutter(app, scr, area.x, y, radio_active, style);
        }
        (void)tui_screen_put_text(scr, area.x + gutter, y, area.w - gutter, tui_panels_item_name(ds->kind, tui_item(ds, i)),
                                  style, true);
    }
    if (reserve) {
        char text[32];

        tui_loading_text(ds, text, sizeof(text));
        (void)tui_screen_put_text(scr, area.x, area.y + area.h - 1U, area.w, text, k_dim, true);
    }
}

/** One table row of one line per cell, or the wrapped description of a show (`height` lines, from
 *  tui_panels_row_height()). */
static void tui_draw_row(const tui_app_t *app, tui_screen_t *scr, const tui_rect_t *area, unsigned y,
                         const tui_dataset_t *ds, size_t index, unsigned height, tui_style_t style, unsigned gutter,
                         bool radio_active)
{
    unsigned widths[4];
    unsigned count;
    unsigned col;
    unsigned x = area->x + gutter;
    char text[TUI_PANELS_TEXT_CAP];
    const unsigned body_lines = (height > 1U) ? height - 1U : 1U;
    unsigned line;

    tui_panels_columns(ds->kind, area->w - gutter, widths, &count);
    if (style.attr == TUI_ATTR_REVERSE) {
        for (line = 0U; line < body_lines; ++line) {
            tui_fill(scr, area->x, y + line, area->w, style);
        }
    }
    if (gutter > 0U) {
        tui_draw_gutter(app, scr, area->x, y, radio_active, style);
    }
    if (ds->kind == TUI_WEB_SHOWS) {
        char lines[3][TUI_PANELS_WRAP_CAP];
        const spotify_show_t *s = (const spotify_show_t *)(const void *)tui_item(ds, index);
        const unsigned n = tui_word_wrap(s->description, widths[1], (app->rows >= 30U) ? 3U : 2U, &lines[0][0],
                                         TUI_PANELS_WRAP_CAP);

        tui_panels_cell(ds->kind, s, 0U, widths[0], text, sizeof(text));
        (void)tui_screen_put_text(scr, x, y, widths[0], text, style, true);
        for (line = 0U; line < n; ++line) {
            (void)tui_screen_put_text(scr, x + widths[0] + TUI_TABLE_GAP, y + line, widths[1], lines[line], style, true);
        }
        return;
    }
    for (col = 0U; col < count; ++col) {
        if (widths[col] == 0U) { /* a column the panel is too narrow for */
            continue;
        }
        tui_panels_cell(ds->kind, tui_item(ds, index), col, widths[col], text, sizeof(text));
        (void)tui_screen_put_text(scr, x, y, widths[col], text, style, true);
        x += widths[col] + TUI_TABLE_GAP;
    }
}

static void tui_draw_restricted_notice(tui_screen_t *scr, const tui_rect_t *area)
{
    static const char *const k_lines[2] = {
        "Track list not available for this playlist (Spotify API restriction).",
        "Select \"Play all\" and press Enter to play it anyway.",
    };
    char wrapped[3][TUI_PANELS_WRAP_CAP];
    unsigned y = area->y;
    unsigned i;
    unsigned j;

    for (i = 0U; i < 2U; ++i) {
        const unsigned n = tui_word_wrap(k_lines[i], area->w, 3U, &wrapped[0][0], TUI_PANELS_WRAP_CAP);

        for (j = 0U; j < n && y < area->y + area->h; ++j, ++y) {
            (void)tui_screen_put_text(scr, area->x, y, area->w, wrapped[j], k_notice, true);
        }
    }
}

static void tui_draw_right(const tui_app_t *app, tui_screen_t *scr, const tui_layout_t *lay)
{
    const tui_views_t *v = &app->views;
    const tui_nav_t *nav = tui_views_nav(v, app->section);
    tui_panel_desc_t desc;
    const tui_dataset_t *ds;
    tui_rect_t area;
    tui_cursor_t cur;
    const bool focused = (app->focus == TUI_FOCUS_RIGHT);
    const unsigned gutter = (app->section == TUI_SECTION_RADIO) ? 2U : 0U;
    unsigned widths[4];
    unsigned count;
    unsigned col;
    unsigned x;
    unsigned y = lay->body_y;
    unsigned table_y;
    bool reserve;
    unsigned list_end;
    const unsigned end = lay->body_y + lay->body_h;
    size_t i;

    if (nav == NULL || !tui_views_panel(v, app->section, TUI_FOCUS_RIGHT, &desc)) {
        return;
    }
    cur = nav->cur[nav->level - 1U][TUI_FOCUS_RIGHT];
    area.x = lay->right_x + 1U;
    area.w = (lay->right_w > 2U) ? lay->right_w - 2U : 1U;
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);

    if (desc.play_all) {
        const bool selected = (cur.selected == 0U);
        const tui_style_t style = (selected && focused) ? k_active : (selected ? k_focus : k_bold);
        char label[32];

        (void)snprintf(label, sizeof(label), "Play all %s", app->ascii ? ">" : TUI_GLYPH_PLAY);
        if (style.attr == TUI_ATTR_REVERSE) {
            tui_fill(scr, area.x, y, area.w, style);
        }
        (void)tui_screen_put_text(scr, area.x, y, area.w, label, style, true);
        y += 2U;
    }
    if (y >= end) {
        return;
    }
    area.y = y;
    area.h = end - y;
    if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && (nav->open_restricted || (ds != NULL && ds->play_only))) {
        tui_draw_restricted_notice(scr, &area);
        return;
    }
    if (ds == NULL || ds->count == 0U) {
        tui_draw_status(scr, &area, ds);
        return;
    }

    tui_panels_columns(ds->kind, area.w - gutter, widths, &count);
    x = area.x + gutter;
    for (col = 0U; col < count; ++col) {
        if (widths[col] == 0U) {
            continue;
        }
        (void)tui_screen_put_text(scr, x, y, widths[col], tui_panels_header(ds->kind, col), k_bold, true);
        x += widths[col] + TUI_TABLE_GAP;
    }
    if (area.h < 3U) {
        return;
    }
    tui_screen_hline(scr, area.x, y + 1U, area.w, k_dim);
    y += 2U;
    table_y = y;
    /* The last row is "Loading..." while pages are still coming (tui_geometry() leaves it out of the viewport). */
    reserve = ds->loading_more && area.h > 3U;
    list_end = reserve ? end - 1U : end;
    for (i = cur.scroll_top; i < ds->count; ++i) {
        tui_style_t style = k_plain;
        const bool radio_active = tui_is_radio_active(app, ds, i);
        const size_t row_index = i + (desc.play_all ? 1U : 0U);
        const unsigned height = tui_panels_row_height(ds->kind, tui_item(ds, i), area.w - gutter, app->rows);
        /* The albums: a separator line above the first album of a group (views and panels count it the same way). */
        const unsigned gap = tui_views_starts_group(ds, i) ? 1U : 0U;
        const unsigned needed = ((ds->kind == TUI_WEB_SHOWS) ? height - 1U : height) + gap; /* the blank separator may be cut */

        if (y + needed > list_end) {
            break;
        }
        if (gap > 0U) {
            if (y > table_y) { /* at the top of the table the line would only repeat the rule under the header */
                tui_screen_hline(scr, area.x, y, area.w, k_dim);
            }
            y += gap;
        }
        if (row_index == cur.selected && focused) {
            style = k_active;
        } else if ((nav->level == 1U && row_index == cur.selected) || radio_active) {
            style = k_focus;
        }
        tui_draw_row(app, scr, &area, y, ds, i, height, style, gutter, radio_active);
        y += height;
    }
    if (reserve) {
        char text[32];

        tui_loading_text(ds, text, sizeof(text));
        (void)tui_screen_put_text(scr, area.x, end - 1U, area.w, text, k_dim, true);
    }
}

void tui_panels_draw(const tui_app_t *app, tui_screen_t *scr, const tui_layout_t *lay)
{
    tui_draw_left(app, scr, lay);
    if (tui_search_active(&app->search)) { /* the results take the place of the right panel */
        tui_search_draw_results(app, scr, lay);
        return;
    }
    tui_draw_right(app, scr, lay);
}
