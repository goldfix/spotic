/** @file tui_quick.c
 *  @brief The state of the local search popup (see tui_quick.h).
 */

#include "tui_quick.h"

#include "tui_modal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tui_quick_init(tui_quick_t *q)
{
    memset(q, 0, sizeof(*q));
}

void tui_quick_free(tui_quick_t *q)
{
    free(q->hits);
    memset(q, 0, sizeof(*q));
}

void tui_quick_geometry(unsigned cols, unsigned rows, unsigned *x, unsigned *y, unsigned *w, unsigned *h,
                        unsigned *list_rows)
{
    unsigned bw = (cols > 4U) ? cols - 4U : cols;
    unsigned bh = (rows > 4U) ? rows - 4U : rows;

    if (bw > 100U) {
        bw = 100U;
    }
    if (bh > 24U) {
        bh = 24U;
    }
    *w = bw;
    *h = bh;
    *x = (cols > bw) ? (cols - bw) / 2U : 0U;
    *y = (rows > bh) ? (rows - bh) / 2U : 0U;
    *list_rows = (bh > 5U) ? bh - 5U : 0U; /* border, the box, the rule, the status line, border */
}

static void tui_quick_fix_scroll(tui_quick_t *q)
{
    if (q->viewport == 0U) {
        q->scroll_top = q->selected;
        return;
    }
    if (q->selected < q->scroll_top) {
        q->scroll_top = q->selected;
    } else if (q->selected >= q->scroll_top + q->viewport) {
        q->scroll_top = q->selected - q->viewport + 1U;
    }
}

void tui_quick_resize(tui_quick_t *q, unsigned cols, unsigned rows)
{
    unsigned x;
    unsigned y;
    unsigned w;
    unsigned h;

    tui_quick_geometry(cols, rows, &x, &y, &w, &h, &q->viewport);
    tui_quick_fix_scroll(q);
}

void tui_quick_open(tui_quick_t *q, unsigned cols, unsigned rows)
{
    if (q->open) {
        return;
    }
    q->open = true;
    q->text[0] = '\0';
    q->cursor = 0U;
    q->count = 0U;
    q->selected = 0U;
    q->scroll_top = 0U;
    q->indexing = false;
    tui_quick_resize(q, cols, rows);
}

void tui_quick_close(tui_quick_t *q)
{
    q->open = false;
    q->indexing = false;
    q->text[0] = '\0';
    q->cursor = 0U;
    q->count = 0U;
    q->selected = 0U;
    q->scroll_top = 0U;
}

bool tui_quick_edit(tui_quick_t *q, const tui_input_event_t *ev)
{
    char before[TUI_QUICK_TEXT_MAX + 1U];

    memcpy(before, q->text, sizeof(before));
    (void)tui_text_edit(q->text, TUI_QUICK_TEXT_MAX, &q->cursor, ev);
    return strcmp(before, q->text) != 0;
}

bool tui_quick_move(tui_quick_t *q, tui_move_t move)
{
    const size_t before = q->selected;
    const size_t page = (q->viewport > 1U) ? q->viewport - 1U : 1U;

    if (q->count == 0U) {
        return false;
    }
    switch (move) {
    case TUI_MOVE_UP:
        q->selected = (q->selected > 0U) ? q->selected - 1U : 0U;
        break;
    case TUI_MOVE_DOWN:
        q->selected = (q->selected + 1U < q->count) ? q->selected + 1U : q->count - 1U;
        break;
    case TUI_MOVE_PAGE_UP:
        q->selected = (q->selected > page) ? q->selected - page : 0U;
        break;
    case TUI_MOVE_PAGE_DOWN:
        q->selected = (q->selected + page < q->count) ? q->selected + page : q->count - 1U;
        break;
    default:
        break;
    }
    tui_quick_fix_scroll(q);
    return q->selected != before;
}

bool tui_quick_search(tui_quick_t *q, const li_index_t *idx)
{
    q->indexing = false;
    q->count = 0U;
    q->selected = 0U;
    q->scroll_top = 0U;
    if (q->hits == NULL) {
        q->hits = (li_hit_t *)malloc(TUI_QUICK_MAX_HITS * sizeof(*q->hits));
        if (q->hits == NULL) {
            return false;
        }
    }
    q->count = li_index_search(idx, q->text, q->hits, TUI_QUICK_MAX_HITS);
    return true;
}

/** Fills `t` to show the hit in its place of the library. */
static void tui_quick_target(const li_hit_t *h, tui_open_target_t *t)
{
    memset(t, 0, sizeof(*t));
    t->local = true;
    switch (h->place) {
    case LI_IN_LIBRARY:
        t->kind = (h->type == LI_ARTIST) ? TUI_OPEN_ARTIST : (h->type == LI_PLAYLIST) ? TUI_OPEN_PLAYLIST : TUI_OPEN_SHOW;
        (void)snprintf(t->id, sizeof(t->id), "%s", h->id);
        (void)snprintf(t->name, sizeof(t->name), "%s", h->name);
        t->restricted = h->restricted;
        break;
    case LI_IN_ARTIST:
        t->kind = TUI_OPEN_ALBUM;
        (void)snprintf(t->id, sizeof(t->id), "%s", h->id);
        (void)snprintf(t->name, sizeof(t->name), "%s", h->name);
        (void)snprintf(t->artist_id, sizeof(t->artist_id), "%s", h->parent_id);
        (void)snprintf(t->artist_name, sizeof(t->artist_name), "%s", h->parent_name);
        break;
    case LI_IN_ALBUM: /* a track: its album, under the artist it is saved under, with the cursor on the track */
        t->kind = TUI_OPEN_ALBUM;
        (void)snprintf(t->id, sizeof(t->id), "%s", h->parent_id);
        (void)snprintf(t->name, sizeof(t->name), "%s", h->parent_name);
        (void)snprintf(t->artist_id, sizeof(t->artist_id), "%s", h->artist_id);
        (void)snprintf(t->artist_name, sizeof(t->artist_name), "%s", h->artist_name);
        (void)snprintf(t->want_id, sizeof(t->want_id), "%s", h->id);
        break;
    case LI_IN_PLAYLIST:
        t->kind = TUI_OPEN_PLAYLIST;
        (void)snprintf(t->id, sizeof(t->id), "%s", h->parent_id);
        (void)snprintf(t->name, sizeof(t->name), "%s", h->parent_name);
        (void)snprintf(t->want_id, sizeof(t->want_id), "%s", h->id);
        break;
    case LI_IN_SHOW:
    default:
        t->kind = TUI_OPEN_SHOW;
        (void)snprintf(t->id, sizeof(t->id), "%s", h->parent_id);
        (void)snprintf(t->name, sizeof(t->name), "%s", h->parent_name);
        (void)snprintf(t->want_id, sizeof(t->want_id), "%s", h->id);
        break;
    }
}

tui_quick_action_t tui_quick_enter(const tui_quick_t *q)
{
    tui_quick_action_t act;
    const li_hit_t *h;

    memset(&act, 0, sizeof(act));
    if (q->selected >= q->count || q->hits == NULL) {
        return act;
    }
    h = &q->hits[q->selected];
    if (h->place == LI_IN_ALBUM && h->artist_id[0] == '\0') {
        /* The album is not listed under any saved artist: there is no screen that shows it, so the track plays. */
        if (h->id[0] != '\0') {
            act.kind = TUI_QA_PLAY;
            (void)snprintf(act.uri, sizeof(act.uri), "spotify:track:%s", h->id);
            (void)snprintf(act.notice, sizeof(act.notice), "%s", "Artist of this album not found: playing the track only.");
        }
        return act;
    }
    act.kind = TUI_QA_OPEN;
    tui_quick_target(h, &act.target);
    return act;
}
