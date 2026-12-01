/** @file tui_search.c
 *  @brief The integrated search of the TUI: text editing and the flat list of results (see tui_search.h).
 */

#include "tui_search.h"

#include "tui_render.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const size_t k_elem_size[TUI_SEARCH_TYPES] = {
    sizeof(spotify_track_t), sizeof(spotify_artist_t),  sizeof(spotify_album_t),
    sizeof(spotify_playlist_t), sizeof(spotify_show_t), sizeof(spotify_episode_t),
};

static void tui_search_clear_results(tui_search_t *s)
{
    unsigned t;

    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {
        free(s->items[t]);
        s->items[t] = NULL;
        s->count[t] = 0U;
        s->capacity[t] = 0U;
    }
    s->has_next = false;
    s->next_offset = 0U;
    s->selected = 0U;
    s->scroll_top = 0U;
}

void tui_search_init(tui_search_t *s)
{
    memset(s, 0, sizeof(*s));
}

void tui_search_free(tui_search_t *s)
{
    const unsigned viewport = s->viewport;

    tui_search_clear_results(s);
    memset(s, 0, sizeof(*s));
    s->viewport = viewport;
}

bool tui_search_active(const tui_search_t *s)
{
    return s->mode != TUI_SEARCH_OFF;
}

void tui_search_open(tui_search_t *s)
{
    if (s->mode != TUI_SEARCH_INPUT) { /* OFF is always empty (init, close): the cursor lands on 0 */
        s->cursor = strlen(s->text);
    }
    s->mode = TUI_SEARCH_INPUT;
}

void tui_search_close(tui_search_t *s)
{
    tui_search_free(s); /* also drops the awaited answers: their ids are gone */
}

/* ------------------------------------------------------------------ editing */

size_t tui_search_char_len(const char *text, size_t pos)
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
static size_t tui_prev_boundary(const char *text, size_t pos)
{
    if (pos == 0U) {
        return 0U;
    }
    do {
        --pos;
    } while (pos > 0U && ((unsigned char)text[pos] & 0xC0U) == 0x80U);
    return pos;
}

static bool tui_search_insert(tui_search_t *s, const char *bytes, size_t n)
{
    const size_t len = strlen(s->text);

    if (n == 0U || n > 4U || len + n > SPOTIFY_SEARCH_QUERY_MAX) {
        return false; /* never a half character, never past the limit */
    }
    memmove(s->text + s->cursor + n, s->text + s->cursor, len - s->cursor + 1U);
    memcpy(s->text + s->cursor, bytes, n);
    s->cursor += n;
    return true;
}

bool tui_search_edit(tui_search_t *s, const tui_input_event_t *ev)
{
    const size_t len = strlen(s->text);
    size_t n;

    if (s->cursor > len) {
        s->cursor = len;
    }
    switch (ev->kind) {
    case TUI_KEY_CHAR:
        if (ev->utf8_len == 0U || (unsigned char)ev->utf8[0] < 0x20U) {
            return false;
        }
        return tui_search_insert(s, ev->utf8, ev->utf8_len);
    case TUI_KEY_SPACE:
        return tui_search_insert(s, " ", 1U);
    case TUI_KEY_BACKSPACE: {
        const size_t prev = tui_prev_boundary(s->text, s->cursor);

        if (s->cursor == 0U) {
            return false;
        }
        memmove(s->text + prev, s->text + s->cursor, len - s->cursor + 1U);
        s->cursor = prev;
        return true;
    }
    case TUI_KEY_DELETE:
        if (s->cursor >= len) {
            return false;
        }
        n = tui_search_char_len(s->text, s->cursor);
        memmove(s->text + s->cursor, s->text + s->cursor + n, len - s->cursor - n + 1U);
        return true;
    case TUI_KEY_LEFT:
        if (s->cursor == 0U) {
            return false;
        }
        s->cursor = tui_prev_boundary(s->text, s->cursor);
        return true;
    case TUI_KEY_RIGHT:
        if (s->cursor >= len) {
            return false;
        }
        s->cursor += tui_search_char_len(s->text, s->cursor);
        return true;
    case TUI_KEY_HOME:
        n = s->cursor;
        s->cursor = 0U;
        return n != 0U;
    case TUI_KEY_END:
        n = s->cursor;
        s->cursor = len;
        return n != len;
    default:
        return false;
    }
}

/* ------------------------------------------------------------------ results */

size_t tui_search_rows(const tui_search_t *s)
{
    size_t rows = s->has_next ? 1U : 0U;
    unsigned t;

    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {
        rows += s->count[t];
    }
    return rows;
}

size_t tui_search_line_count(const tui_search_t *s)
{
    size_t lines = s->has_next ? 1U : 0U;
    unsigned t;

    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {
        if (s->count[t] > 0U) {
            lines += s->count[t] + 2U; /* heading, items, blank */
        }
    }
    return lines;
}

bool tui_search_line(const tui_search_t *s, size_t line, tui_search_line_t *out)
{
    size_t base = 0U;
    size_t rows_before = 0U;
    unsigned t;

    memset(out, 0, sizeof(*out));
    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {
        const size_t n = s->count[t];

        if (n == 0U) {
            continue;
        }
        if (line < base + n + 2U) {
            const size_t off = line - base;

            out->type = (tui_sr_type_t)t;
            if (off == 0U) {
                out->kind = TUI_SL_HEADING;
            } else if (off <= n) {
                out->kind = TUI_SL_ITEM;
                out->index = off - 1U;
                out->row = rows_before + off - 1U;
            } else {
                out->kind = TUI_SL_BLANK;
            }
            return true;
        }
        base += n + 2U;
        rows_before += n;
    }
    if (s->has_next && line == base) {
        out->kind = TUI_SL_MORE;
        out->row = rows_before;
        return true;
    }
    return false;
}

const void *tui_search_item(const tui_search_t *s, tui_sr_type_t type, size_t index)
{
    if ((unsigned)type >= TUI_SEARCH_TYPES || index >= s->count[type]) {
        return NULL;
    }
    return s->items[type] + index * k_elem_size[type];
}

/** The line that holds selectable row `row`; `*first_of_section` tells whether a heading sits right above it. */
static size_t tui_search_line_of_row(const tui_search_t *s, size_t row, bool *first_of_section)
{
    size_t base = 0U;
    size_t rows_before = 0U;
    unsigned t;

    *first_of_section = false;
    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {
        const size_t n = s->count[t];

        if (n == 0U) {
            continue;
        }
        if (row < rows_before + n) {
            *first_of_section = (row == rows_before);
            return base + 1U + (row - rows_before);
        }
        base += n + 2U;
        rows_before += n;
    }
    return base; /* the "Load more" row */
}

static void tui_search_fix_scroll(tui_search_t *s)
{
    const size_t rows = tui_search_rows(s);
    const size_t total = tui_search_line_count(s);
    bool first;
    size_t line;
    size_t want_top;

    if (rows == 0U) {
        s->selected = 0U;
        s->scroll_top = 0U;
        return;
    }
    if (s->selected >= rows) {
        s->selected = rows - 1U;
    }
    if (s->viewport == 0U) {
        return;
    }
    line = tui_search_line_of_row(s, s->selected, &first);
    want_top = first ? line - 1U : line; /* the heading of the section stays readable */
    if (s->scroll_top > want_top) {
        s->scroll_top = want_top;
    }
    if (line >= s->scroll_top + s->viewport) {
        s->scroll_top = line + 1U - s->viewport;
    }
    if (total <= s->viewport) {
        s->scroll_top = 0U;
    } else if (s->scroll_top + s->viewport > total) {
        s->scroll_top = total - s->viewport; /* no blank space below the last line */
    }
}

void tui_search_resize(tui_search_t *s, unsigned cols, unsigned rows)
{
    tui_layout_t lay;

    s->viewport = tui_layout_compute(cols, rows, &lay) ? lay.body_h : 0U;
    tui_search_fix_scroll(s);
}

bool tui_search_move(tui_search_t *s, tui_move_t move)
{
    const size_t rows = tui_search_rows(s);
    const size_t before_sel = s->selected;
    const size_t before_top = s->scroll_top;
    const size_t page = (s->viewport > 1U) ? s->viewport - 1U : 1U;
    size_t sel = s->selected;

    if (rows == 0U) {
        return false;
    }
    if (sel >= rows) {
        sel = rows - 1U;
    }
    switch (move) {
    case TUI_MOVE_UP:
        sel = (sel > 0U) ? sel - 1U : 0U;
        break;
    case TUI_MOVE_DOWN:
        sel = (sel + 1U < rows) ? sel + 1U : rows - 1U;
        break;
    case TUI_MOVE_PAGE_UP:
        sel = (sel > page) ? sel - page : 0U;
        break;
    case TUI_MOVE_PAGE_DOWN:
    default:
        sel = (rows - sel > page) ? sel + page : rows - 1U;
        break;
    }
    s->selected = sel;
    tui_search_fix_scroll(s);
    return s->selected != before_sel || s->scroll_top != before_top;
}

/* ----------------------------------------------------------------- requests */

static void tui_search_build_request(const tui_search_t *s, uint64_t request_id, uint32_t offset,
                                     tui_web_request_t *req)
{
    memset(req, 0, sizeof(*req));
    req->request_id = request_id;
    req->kind = TUI_WEB_SEARCH;
    req->offset = offset;
    (void)snprintf(req->query, sizeof(req->query), "%s", s->submitted);
}

bool tui_search_submit(tui_search_t *s, uint64_t request_id, tui_web_request_t *req)
{
    if (!spotify_search_query_valid(s->text)) {
        return false;
    }
    tui_search_clear_results(s);
    (void)snprintf(s->submitted, sizeof(s->submitted), "%s", s->text);
    s->mode = TUI_SEARCH_RESULTS;
    s->state = TUI_SEARCH_LOADING;
    s->error[0] = '\0';
    s->inflight_id = request_id;
    s->loading_more = false;
    s->lookup_id = 0U;
    tui_search_build_request(s, request_id, 0U, req);
    return true;
}

bool tui_search_more(tui_search_t *s, uint64_t request_id, tui_web_request_t *req)
{
    if (s->state != TUI_SEARCH_READY || !s->has_next || s->inflight_id != 0U) {
        return false; /* the parser never reports a next page past SPOTIFY_SEARCH_MAX_OFFSET */
    }
    s->inflight_id = request_id;
    s->loading_more = true;
    tui_search_build_request(s, request_id, s->next_offset, req);
    return true;
}

bool tui_search_retry(tui_search_t *s, uint64_t request_id, tui_web_request_t *req)
{
    if (s->state != TUI_SEARCH_ERROR) {
        return false;
    }
    s->state = TUI_SEARCH_LOADING;
    s->error[0] = '\0';
    s->inflight_id = request_id;
    s->loading_more = false;
    tui_search_build_request(s, request_id, 0U, req);
    return true;
}

static void tui_search_set_notice(tui_search_t *s, const char *text)
{
    (void)snprintf(s->notice, sizeof(s->notice), "%s", text);
}

/** Appends `n` elements to the list of `type`, never past TUI_LIST_MAX_ITEMS. False when out of memory. */
static bool tui_search_append(tui_search_t *s, unsigned type, const void *items, size_t n)
{
    const size_t elem = k_elem_size[type];
    unsigned char *grown;
    size_t wanted;

    if (n > TUI_LIST_MAX_ITEMS - s->count[type]) {
        n = TUI_LIST_MAX_ITEMS - s->count[type];
    }
    if (n == 0U || items == NULL) {
        return true;
    }
    wanted = s->count[type] + n;
    if (wanted > s->capacity[type]) {
        size_t cap = (s->capacity[type] == 0U) ? 16U : s->capacity[type] * 2U;

        while (cap < wanted) {
            cap *= 2U;
        }
        if (cap > TUI_LIST_MAX_ITEMS) {
            cap = TUI_LIST_MAX_ITEMS;
        }
        grown = (unsigned char *)realloc(s->items[type], cap * elem);
        if (grown == NULL) {
            return false;
        }
        s->items[type] = grown;
        s->capacity[type] = cap;
    }
    memcpy(s->items[type] + s->count[type] * elem, items, n * elem);
    s->count[type] += n;
    return true;
}

bool tui_search_apply_result(tui_search_t *s, const tui_web_result_t *res)
{
    const spotify_search_result_t *r;
    const void *page_items[TUI_SEARCH_TYPES];
    size_t page_count[TUI_SEARCH_TYPES];
    size_t added = 0U;
    bool more;
    bool ok = true;
    unsigned t;

    if (res->kind != TUI_WEB_SEARCH || s->inflight_id == 0U || res->request_id != s->inflight_id) {
        return false; /* superseded: the search was closed (that clears the id) or another query was sent */
    }
    more = s->loading_more;
    s->inflight_id = 0U;
    s->loading_more = false;
    if (res->status != SPOTIFY_OK) {
        if (more) {
            tui_search_set_notice(s, res->error); /* what is loaded stays usable; Enter on "Load more" tries again */
        } else {
            s->state = TUI_SEARCH_ERROR;
            (void)snprintf(s->error, sizeof(s->error), "%s", res->error);
        }
        return true;
    }
    r = &res->page.search;
    page_items[TUI_SR_TRACKS] = r->tracks.items;
    page_count[TUI_SR_TRACKS] = r->tracks.info.count;
    page_items[TUI_SR_ARTISTS] = r->artists.items;
    page_count[TUI_SR_ARTISTS] = r->artists.info.count;
    page_items[TUI_SR_ALBUMS] = r->albums.items;
    page_count[TUI_SR_ALBUMS] = r->albums.info.count;
    page_items[TUI_SR_PLAYLISTS] = r->playlists.items;
    page_count[TUI_SR_PLAYLISTS] = r->playlists.info.count;
    page_items[TUI_SR_SHOWS] = r->shows.items;
    page_count[TUI_SR_SHOWS] = r->shows.info.count;
    page_items[TUI_SR_EPISODES] = r->episodes.items;
    page_count[TUI_SR_EPISODES] = r->episodes.info.count;
    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {
        if (!tui_search_append(s, t, page_items[t], page_count[t])) {
            ok = false;
            break;
        }
        added += page_count[t];
    }
    s->state = TUI_SEARCH_READY;
    /* A page without any item ends the results whatever it claims: no endless "Load more". */
    s->has_next = r->has_next && added > 0U && ok;
    s->next_offset = s->has_next ? r->next_offset : 0U;
    if (!ok) {
        tui_search_set_notice(s, "Out of memory: some results are missing.");
    }
    tui_search_fix_scroll(s);
    return true;
}

void tui_search_request_failed(tui_search_t *s, const tui_web_request_t *req)
{
    static const char busy[] = "The Web API worker is busy.";

    if (req->kind == TUI_WEB_SEARCH && s->inflight_id == req->request_id) {
        s->inflight_id = 0U;
        if (s->loading_more) {
            s->loading_more = false;
            tui_search_set_notice(s, busy);
        } else {
            s->state = TUI_SEARCH_ERROR;
            (void)snprintf(s->error, sizeof(s->error), "%s", busy);
        }
    } else if (req->kind == TUI_WEB_EPISODE_SHOW && s->lookup_id == req->request_id) {
        s->lookup_id = 0U;
        tui_search_set_notice(s, busy);
    }
}

bool tui_search_start_lookup(tui_search_t *s, const char *episode_id, uint64_t request_id, tui_web_request_t *req)
{
    if (strlen(episode_id) >= sizeof(s->lookup_episode)) {
        return false;
    }
    (void)snprintf(s->lookup_episode, sizeof(s->lookup_episode), "%s", episode_id);
    s->lookup_id = request_id;
    memset(req, 0, sizeof(*req));
    req->request_id = request_id;
    req->kind = TUI_WEB_EPISODE_SHOW;
    (void)snprintf(req->id, sizeof(req->id), "%s", episode_id);
    return true;
}

bool tui_search_take_lookup(tui_search_t *s, const tui_web_result_t *res, tui_open_target_t *target)
{
    if (res->kind != TUI_WEB_EPISODE_SHOW || s->lookup_id == 0U || res->request_id != s->lookup_id) {
        return false;
    }
    s->lookup_id = 0U;
    if (res->status != SPOTIFY_OK) {
        tui_search_set_notice(s, res->error[0] != '\0' ? res->error : "Could not find the podcast of this episode.");
        return false;
    }
    memset(target, 0, sizeof(*target));
    target->kind = TUI_OPEN_SHOW;
    (void)snprintf(target->id, sizeof(target->id), "%s", res->page.episode_show.show_id);
    (void)snprintf(target->name, sizeof(target->name), "%s",
                   res->page.episode_show.show_name[0] != '\0' ? res->page.episode_show.show_name : "Podcast");
    (void)snprintf(target->want_id, sizeof(target->want_id), "%s", s->lookup_episode);
    return true;
}

bool tui_search_take_notice(tui_search_t *s, char *out, size_t cap)
{
    if (s->notice[0] == '\0' || cap == 0U) {
        return false;
    }
    (void)snprintf(out, cap, "%s", s->notice);
    s->notice[0] = '\0';
    return true;
}

/* -------------------------------------------------------------------- Enter */

static void tui_copy_text(char *dst, size_t cap, const char *src, const char *fallback)
{
    (void)snprintf(dst, cap, "%s", (src[0] != '\0') ? src : fallback);
}

static void tui_search_play(tui_search_action_t *act, const char *type, const char *id)
{
    act->kind = TUI_SA_PLAY;
    (void)snprintf(act->uri, sizeof(act->uri), "spotify:%s:%s", type, id);
}

tui_search_action_t tui_search_enter(const tui_search_t *s)
{
    tui_search_action_t act;
    size_t rows;
    size_t sel;
    size_t before = 0U;
    unsigned t;

    memset(&act, 0, sizeof(act));
    if (s->mode != TUI_SEARCH_RESULTS) {
        return act;
    }
    if (s->state == TUI_SEARCH_ERROR) {
        act.kind = TUI_SA_RETRY;
        return act;
    }
    rows = tui_search_rows(s);
    if (s->state != TUI_SEARCH_READY || rows == 0U) {
        return act;
    }
    sel = (s->selected < rows) ? s->selected : rows - 1U;
    for (t = 0U; t < TUI_SEARCH_TYPES; ++t) {
        if (sel < before + s->count[t]) {
            break;
        }
        before += s->count[t];
    }
    if (t == TUI_SEARCH_TYPES) {
        act.kind = TUI_SA_MORE; /* past the last item: the "Load more" row */
        return act;
    }
    {
        const void *item = tui_search_item(s, (tui_sr_type_t)t, sel - before);
        tui_open_target_t *tg = &act.target;

        switch ((tui_sr_type_t)t) {
        case TUI_SR_TRACKS: {
            const spotify_track_t *track = (const spotify_track_t *)item;

            if (track->album_id[0] == '\0' || track->artist_id[0] == '\0') {
                tui_search_play(&act, "track", track->id); /* cannot say where it lives: just play it */
                break;
            }
            act.kind = TUI_SA_OPEN;
            tg->kind = TUI_OPEN_ALBUM;
            (void)snprintf(tg->id, sizeof(tg->id), "%s", track->album_id);
            tui_copy_text(tg->name, sizeof(tg->name), track->album, "Album");
            (void)snprintf(tg->artist_id, sizeof(tg->artist_id), "%s", track->artist_id);
            tui_copy_text(tg->artist_name, sizeof(tg->artist_name), track->artist_name, "Artist");
            (void)snprintf(tg->want_id, sizeof(tg->want_id), "%s", track->id);
            break;
        }
        case TUI_SR_ARTISTS: {
            const spotify_artist_t *artist = (const spotify_artist_t *)item;

            act.kind = TUI_SA_OPEN;
            tg->kind = TUI_OPEN_ARTIST;
            (void)snprintf(tg->id, sizeof(tg->id), "%s", artist->id);
            tui_copy_text(tg->name, sizeof(tg->name), artist->name, "Artist");
            break;
        }
        case TUI_SR_ALBUMS: {
            const spotify_album_t *album = (const spotify_album_t *)item;

            if (album->artist_id[0] == '\0') {
                tui_search_play(&act, "album", album->id);
                break;
            }
            act.kind = TUI_SA_OPEN;
            tg->kind = TUI_OPEN_ALBUM;
            (void)snprintf(tg->id, sizeof(tg->id), "%s", album->id);
            tui_copy_text(tg->name, sizeof(tg->name), album->name, "Album");
            (void)snprintf(tg->artist_id, sizeof(tg->artist_id), "%s", album->artist_id);
            tui_copy_text(tg->artist_name, sizeof(tg->artist_name), album->artist_name, "Artist");
            break;
        }
        case TUI_SR_PLAYLISTS: {
            const spotify_playlist_t *playlist = (const spotify_playlist_t *)item;

            act.kind = TUI_SA_OPEN;
            tg->kind = TUI_OPEN_PLAYLIST;
            (void)snprintf(tg->id, sizeof(tg->id), "%s", playlist->id);
            tui_copy_text(tg->name, sizeof(tg->name), playlist->name, "Playlist");
            tg->restricted = playlist->items_restricted;
            break;
        }
        case TUI_SR_SHOWS: {
            const spotify_show_t *show = (const spotify_show_t *)item;

            act.kind = TUI_SA_OPEN;
            tg->kind = TUI_OPEN_SHOW;
            (void)snprintf(tg->id, sizeof(tg->id), "%s", show->id);
            tui_copy_text(tg->name, sizeof(tg->name), show->name, "Podcast");
            break;
        }
        case TUI_SR_EPISODES:
        default: {
            const spotify_episode_t *episode = (const spotify_episode_t *)item;

            act.kind = TUI_SA_LOOKUP;
            (void)snprintf(act.id, sizeof(act.id), "%s", episode->id);
            break;
        }
        }
    }
    return act;
}
