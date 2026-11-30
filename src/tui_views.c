/** @file tui_views.c
 *  @brief Cache of Web API lists and navigation state machine of the TUI sections (see tui_views.h).
 */

#include "tui_views.h"

#include "platform.h"
#include "tui_panels.h"
#include "tui_render.h"
#include "uri_parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TUI_CACHE_SLOTS (TUI_CACHE_DETAIL_CAP + TUI_CACHE_ROOT_CAP)

static bool tui_kind_is_root(tui_web_kind_t kind)
{
    return kind == TUI_WEB_ARTISTS || kind == TUI_WEB_PLAYLISTS || kind == TUI_WEB_SHOWS;
}

/* -------------------------------------------------------------------- cache */

tui_dataset_t *tui_cache_peek(const tui_cache_t *cache, tui_web_kind_t kind, const char *id)
{
    size_t i;

    for (i = 0U; i < TUI_CACHE_SLOTS; ++i) {
        tui_dataset_t *ds = cache->slots[i];

        if (ds != NULL && ds->kind == kind && strcmp(ds->id, id) == 0) {
            return ds;
        }
    }
    return NULL;
}

tui_dataset_t *tui_cache_get(tui_cache_t *cache, tui_web_kind_t kind, const char *id)
{
    tui_dataset_t *ds = tui_cache_peek(cache, kind, id);

    if (ds != NULL) {
        ds->last_used = ++cache->tick;
    }
    return ds;
}

static void tui_dataset_free(tui_dataset_t *ds)
{
    if (ds != NULL) {
        free(ds->items);
        free(ds);
    }
}

static void tui_cache_drop_slot(tui_cache_t *cache, size_t slot)
{
    tui_dataset_free(cache->slots[slot]);
    cache->slots[slot] = NULL;
}

tui_dataset_t *tui_cache_create(tui_cache_t *cache, tui_web_kind_t kind, const char *id, uint64_t now_ms)
{
    tui_dataset_t *ds;
    size_t i;
    size_t free_slot = TUI_CACHE_SLOTS;
    size_t details = 0U;
    size_t lru_slot = TUI_CACHE_SLOTS;

    if (strlen(id) >= SPOTIFY_ID_CAP) {
        return NULL;
    }
    for (i = 0U; i < TUI_CACHE_SLOTS; ++i) { /* the same key is replaced, never duplicated */
        if (cache->slots[i] != NULL && cache->slots[i]->kind == kind && strcmp(cache->slots[i]->id, id) == 0) {
            tui_cache_drop_slot(cache, i);
        }
    }
    if (!tui_kind_is_root(kind)) {
        for (i = 0U; i < TUI_CACHE_SLOTS; ++i) {
            if (cache->slots[i] != NULL && !tui_kind_is_root(cache->slots[i]->kind)) {
                ++details;
                if (lru_slot == TUI_CACHE_SLOTS || cache->slots[i]->last_used < cache->slots[lru_slot]->last_used) {
                    lru_slot = i;
                }
            }
        }
        if (details >= TUI_CACHE_DETAIL_CAP && lru_slot != TUI_CACHE_SLOTS) {
            tui_cache_drop_slot(cache, lru_slot);
        }
    }
    for (i = 0U; i < TUI_CACHE_SLOTS; ++i) {
        if (cache->slots[i] == NULL) {
            free_slot = i;
            break;
        }
    }
    if (free_slot == TUI_CACHE_SLOTS) {
        return NULL; /* cannot happen: details are capped and there are three root keys */
    }
    ds = (tui_dataset_t *)calloc(1U, sizeof(*ds));
    if (ds == NULL) {
        return NULL;
    }
    ds->kind = kind;
    (void)snprintf(ds->id, sizeof(ds->id), "%s", id);
    ds->state = TUI_DS_LOADING;
    ds->loaded_at_ms = now_ms;
    ds->last_used = ++cache->tick;
    cache->slots[free_slot] = ds;
    return ds;
}

bool tui_cache_fresh(const tui_dataset_t *ds, uint64_t now_ms)
{
    if (ds->state == TUI_DS_LOADING) {
        return true;
    }
    if (ds->state == TUI_DS_ERROR) {
        return false;
    }
    return now_ms < ds->loaded_at_ms || now_ms - ds->loaded_at_ms < TUI_CACHE_TTL_MS;
}

int tui_dataset_append(tui_dataset_t *ds, const void *items, size_t n)
{
    const size_t elem = tui_web_item_size(ds->kind);
    unsigned char *grown;
    size_t wanted;

    if (elem == 0U) {
        return -1;
    }
    if (n > TUI_LIST_MAX_ITEMS - ds->count) {
        n = TUI_LIST_MAX_ITEMS - ds->count;
    }
    if (n == 0U) {
        return 0;
    }
    wanted = ds->count + n;
    if (wanted > ds->capacity) {
        size_t cap = (ds->capacity == 0U) ? 16U : ds->capacity * 2U;

        while (cap < wanted) {
            cap *= 2U;
        }
        if (cap > TUI_LIST_MAX_ITEMS) {
            cap = TUI_LIST_MAX_ITEMS;
        }
        grown = (unsigned char *)realloc(ds->items, cap * elem);
        if (grown == NULL) {
            return -1;
        }
        ds->items = grown;
        ds->capacity = cap;
    }
    memcpy(ds->items + ds->count * elem, items, n * elem);
    ds->count += n;
    return 0;
}

void tui_cache_free(tui_cache_t *cache)
{
    size_t i;

    for (i = 0U; i < TUI_CACHE_SLOTS; ++i) {
        tui_cache_drop_slot(cache, i);
    }
}

size_t tui_cache_count(const tui_cache_t *cache)
{
    size_t i;
    size_t n = 0U;

    for (i = 0U; i < TUI_CACHE_SLOTS; ++i) {
        if (cache->slots[i] != NULL) {
            ++n;
        }
    }
    return n;
}

/* ---------------------------------------------------------------- structure */

static tui_nav_t *tui_nav_mut(tui_views_t *v, tui_section_t section)
{
    switch (section) {
    case TUI_SECTION_ARTISTS:
        return &v->nav[0];
    case TUI_SECTION_PLAYLISTS:
        return &v->nav[1];
    case TUI_SECTION_PODCASTS:
        return &v->nav[2];
    case TUI_SECTION_RADIO:
        return &v->nav[3];
    case TUI_SECTION_FIND:
    default:
        return NULL;
    }
}

const tui_nav_t *tui_views_nav(const tui_views_t *v, tui_section_t section)
{
    return tui_nav_mut((tui_views_t *)(uintptr_t)v, section);
}

unsigned tui_views_max_level(tui_section_t section)
{
    switch (section) {
    case TUI_SECTION_ARTISTS:
        return 3U;
    case TUI_SECTION_PLAYLISTS:
    case TUI_SECTION_PODCASTS:
        return 2U;
    case TUI_SECTION_RADIO:
    case TUI_SECTION_FIND:
    default:
        return 1U;
    }
}

static tui_web_kind_t tui_root_kind(tui_section_t section)
{
    switch (section) {
    case TUI_SECTION_PLAYLISTS:
        return TUI_WEB_PLAYLISTS;
    case TUI_SECTION_PODCASTS:
        return TUI_WEB_SHOWS;
    case TUI_SECTION_ARTISTS:
    case TUI_SECTION_RADIO:
    case TUI_SECTION_FIND:
    default:
        return TUI_WEB_ARTISTS;
    }
}

static void tui_panel_set(tui_panel_desc_t *out, tui_web_kind_t kind, const char *id, const char *title)
{
    out->kind = kind;
    (void)snprintf(out->id, sizeof(out->id), "%s", id);
    out->title = title;
}

static void tui_panel_play_all(tui_panel_desc_t *out, const char *type, const char *id)
{
    out->play_all = true;
    out->play_type = type;
    (void)snprintf(out->play_id, sizeof(out->play_id), "%s", id);
}

bool tui_views_panel(const tui_views_t *v, tui_section_t section, tui_focus_t panel, tui_panel_desc_t *out)
{
    const tui_nav_t *nav = tui_views_nav(v, section);
    const bool left = (panel == TUI_FOCUS_LEFT);

    memset(out, 0, sizeof(*out));
    if (nav == NULL) {
        return false;
    }
    out->valid = true;
    switch (section) {
    case TUI_SECTION_ARTISTS:
        if (nav->level == 1U || (nav->level == 2U && left)) {
            tui_panel_set(out, TUI_WEB_ARTISTS, "", "Artists");
        } else if (nav->level == 2U) {
            tui_panel_set(out, TUI_WEB_ARTIST_ALBUMS, nav->open_id[0], "Albums");
            tui_panel_play_all(out, "artist", nav->open_id[0]);
        } else if (left) {
            tui_panel_set(out, TUI_WEB_ARTIST_ALBUMS, nav->open_id[0], "Albums");
        } else {
            tui_panel_set(out, TUI_WEB_ALBUM_TRACKS, nav->open_id[1], "Tracks");
            tui_panel_play_all(out, "album", nav->open_id[1]);
        }
        break;
    case TUI_SECTION_RADIO:
        tui_panel_set(out, TUI_WEB_ARTISTS, "", "Artists");
        break;
    case TUI_SECTION_PLAYLISTS:
        if (nav->level == 1U || left) {
            tui_panel_set(out, TUI_WEB_PLAYLISTS, "", "Playlists");
        } else {
            tui_panel_set(out, TUI_WEB_PLAYLIST_ITEMS, nav->open_id[0], "Tracks");
            tui_panel_play_all(out, "playlist", nav->open_id[0]);
        }
        break;
    case TUI_SECTION_PODCASTS:
        if (nav->level == 1U || left) {
            tui_panel_set(out, TUI_WEB_SHOWS, "", "Podcasts");
        } else {
            tui_panel_set(out, TUI_WEB_SHOW_EPISODES, nav->open_id[0], "Episodes");
        }
        break;
    case TUI_SECTION_FIND:
    default:
        out->valid = false;
        return false;
    }
    return true;
}

size_t tui_views_rows(const tui_views_t *v, tui_section_t section, tui_focus_t panel)
{
    tui_panel_desc_t desc;
    const tui_dataset_t *ds;

    if (!tui_views_panel(v, section, panel, &desc)) {
        return 0U;
    }
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
    return ((ds != NULL) ? ds->count : 0U) + (desc.play_all ? 1U : 0U);
}

void tui_views_title(const tui_views_t *v, tui_section_t section, char *out, size_t cap)
{
    const tui_nav_t *nav = tui_views_nav(v, section);

    if (cap == 0U) {
        return;
    }
    out[0] = '\0';
    if (nav == NULL) {
        (void)snprintf(out, cap, "%s", "Search:");
        return;
    }
    switch (section) {
    case TUI_SECTION_ARTISTS:
        if (nav->level == 1U) {
            (void)snprintf(out, cap, "%s", "Artists");
        } else if (nav->level == 2U) {
            (void)snprintf(out, cap, "%s / Albums", nav->open_name[0]);
        } else {
            (void)snprintf(out, cap, "%s / %s / Tracks", nav->open_name[0], nav->open_name[1]);
        }
        break;
    case TUI_SECTION_PLAYLISTS:
        if (nav->level == 1U) {
            (void)snprintf(out, cap, "%s", "Playlists");
        } else {
            (void)snprintf(out, cap, "%s / Tracks", nav->open_name[0]);
        }
        break;
    case TUI_SECTION_PODCASTS:
        if (nav->level == 1U) {
            (void)snprintf(out, cap, "%s", "Podcasts");
        } else {
            (void)snprintf(out, cap, "%s / Episodes", nav->open_name[0]);
        }
        break;
    case TUI_SECTION_RADIO:
        if (v->radio_name[0] != '\0') {
            (void)snprintf(out, cap, "Radio / %s", v->radio_name);
        } else {
            (void)snprintf(out, cap, "%s", "Radio Artists");
        }
        break;
    case TUI_SECTION_FIND:
    default:
        (void)snprintf(out, cap, "%s", "Search:");
        break;
    }
}

/* ----------------------------------------------------------------- geometry */

typedef struct {
    unsigned lines; /**< Rows available to the items. */
    unsigned width; /**< Content width of the right panel. */
} tui_geom_t;

static bool tui_geometry(const tui_views_t *v, const tui_panel_desc_t *d, tui_focus_t panel, tui_geom_t *g)
{
    tui_layout_t lay;
    unsigned fixed;

    if (!tui_layout_compute(v->cols, v->rows, &lay)) {
        return false;
    }
    g->width = (lay.right_w > 2U) ? lay.right_w - 2U : 1U;
    fixed = (panel == TUI_FOCUS_LEFT) ? 2U : (2U + (d->play_all ? 2U : 0U));
    g->lines = (lay.body_h > fixed) ? lay.body_h - fixed : 0U;
    return true;
}

unsigned tui_views_viewport_lines(const tui_views_t *v, tui_section_t section, tui_focus_t panel)
{
    tui_panel_desc_t desc;
    tui_geom_t g;

    if (!tui_views_panel(v, section, panel, &desc) || !tui_geometry(v, &desc, panel, &g)) {
        return 0U;
    }
    return g.lines;
}

/** Lines of item `index` (separator included for the tall rows of the shows table). */
static unsigned tui_item_lines(const tui_views_t *v, const tui_panel_desc_t *d, tui_focus_t panel,
                               const tui_dataset_t *ds, size_t index, const tui_geom_t *g)
{
    if (panel == TUI_FOCUS_RIGHT && d->kind == TUI_WEB_SHOWS) {
        return tui_panels_row_height(d->kind, ds->items + index * tui_web_item_size(ds->kind), g->width, v->rows);
    }
    return 1U;
}

/** The blank line after a tall row does not have to be visible. */
static unsigned tui_item_trailer(const tui_panel_desc_t *d, tui_focus_t panel)
{
    return (panel == TUI_FOCUS_RIGHT && d->kind == TUI_WEB_SHOWS) ? 1U : 0U;
}

/** Items that fit from the current scroll position (at least 1). */
static size_t tui_page_items(const tui_views_t *v, const tui_panel_desc_t *d, tui_focus_t panel,
                             const tui_dataset_t *ds, const tui_cursor_t *cur, const tui_geom_t *g)
{
    size_t n = 0U;
    size_t j;
    unsigned used = 0U;

    for (j = cur->scroll_top; j < ds->count; ++j) {
        const unsigned h = tui_item_lines(v, d, panel, ds, j, g);

        if (used + h - tui_item_trailer(d, panel) > g->lines) {
            break;
        }
        used += h;
        ++n;
    }
    return (n == 0U) ? 1U : n;
}

/** Keeps the selected row of `panel` inside the viewport (and the selection inside the list). */
static void tui_fix_scroll(tui_views_t *v, tui_section_t section, tui_focus_t panel)
{
    tui_nav_t *nav = tui_nav_mut(v, section);
    tui_panel_desc_t desc;
    const tui_dataset_t *ds;
    tui_geom_t g;
    tui_cursor_t *cur;
    size_t first;
    size_t rows;
    size_t idx;
    size_t j;
    unsigned sum = 0U;

    if (nav == NULL || !tui_views_panel(v, section, panel, &desc)) {
        return;
    }
    cur = &nav->cur[nav->level - 1U][panel];
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
    first = (panel == TUI_FOCUS_RIGHT && desc.play_all) ? 1U : 0U;
    if (ds == NULL || ds->count == 0U) {
        cur->scroll_top = 0U;
        return;
    }
    rows = ds->count + first;
    if (cur->selected >= rows) {
        cur->selected = rows - 1U;
    }
    if (cur->scroll_top >= ds->count) {
        cur->scroll_top = ds->count - 1U;
    }
    if (!tui_geometry(v, &desc, panel, &g) || g.lines == 0U) {
        return;
    }
    if (cur->selected < first) { /* "Play all" is selected: the table keeps its place */
        return;
    }
    idx = cur->selected - first;
    if (cur->scroll_top > idx) {
        cur->scroll_top = idx;
        return;
    }
    for (j = cur->scroll_top; j <= idx; ++j) {
        sum += tui_item_lines(v, &desc, panel, ds, j, &g);
    }
    sum -= tui_item_trailer(&desc, panel);
    while (sum > g.lines && cur->scroll_top < idx) {
        sum -= tui_item_lines(v, &desc, panel, ds, cur->scroll_top, &g);
        ++cur->scroll_top;
    }
}

/* ------------------------------------------------------------------ requests */

static void tui_set_notice(tui_views_t *v, const char *text)
{
    (void)snprintf(v->notice, sizeof(v->notice), "%s", text);
}

/** Queues the next (or first) page of `ds`. Returns false when the outbox is full. */
static bool tui_post_page(tui_views_t *v, tui_dataset_t *ds)
{
    tui_web_request_t *req;

    if (v->outbox_count >= TUI_VIEWS_OUTBOX_CAP) {
        return false;
    }
    req = &v->outbox[v->outbox_count++];
    memset(req, 0, sizeof(*req));
    req->request_id = ++v->next_request_id;
    req->kind = ds->kind;
    (void)snprintf(req->id, sizeof(req->id), "%s", ds->id);
    req->offset = ds->next_offset;
    (void)snprintf(req->after, sizeof(req->after), "%s", ds->next_after);
    ds->inflight_id = req->request_id;
    ds->loading_more = (ds->count > 0U);
    return true;
}

/** The dataset to show: the cached one when it is still good, otherwise a new one with its first page requested. */
static tui_dataset_t *tui_ensure(tui_views_t *v, tui_web_kind_t kind, const char *id, uint64_t now_ms)
{
    tui_dataset_t *ds = tui_cache_get(&v->cache, kind, id);

    if (ds != NULL && tui_cache_fresh(ds, now_ms)) {
        return ds;
    }
    ds = tui_cache_create(&v->cache, kind, id, now_ms);
    if (ds == NULL) {
        return NULL;
    }
    if (!tui_post_page(v, ds)) {
        ds->state = TUI_DS_ERROR;
        (void)snprintf(ds->error, sizeof(ds->error), "%s", "Too many pending requests.");
    }
    return ds;
}

/** Asks for another page when the cursor is near the end of what is loaded, or the viewport is not full. */
static void tui_pump_panel(tui_views_t *v, tui_section_t section, tui_focus_t panel)
{
    tui_nav_t *nav = tui_nav_mut(v, section);
    tui_panel_desc_t desc;
    tui_dataset_t *ds;
    tui_geom_t g;
    const tui_cursor_t *cur;
    size_t first;
    size_t sel_item;
    bool need = false;

    if (nav == NULL || !tui_views_panel(v, section, panel, &desc)) {
        return;
    }
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
    if (ds == NULL || ds->state != TUI_DS_READY || !ds->has_next || ds->inflight_id != 0U ||
        ds->count >= TUI_LIST_MAX_ITEMS || ds->restricted_403) {
        return;
    }
    cur = &nav->cur[nav->level - 1U][panel];
    first = (panel == TUI_FOCUS_RIGHT && desc.play_all) ? 1U : 0U;
    sel_item = (cur->selected > first) ? cur->selected - first : 0U;
    if (sel_item + TUI_PRELOAD_MARGIN >= ds->count) {
        need = true;
    } else if (tui_geometry(v, &desc, panel, &g) && g.lines > 0U) {
        size_t j;
        unsigned used = 0U;

        for (j = cur->scroll_top; j < ds->count && used < g.lines; ++j) {
            used += tui_item_lines(v, &desc, panel, ds, j, &g);
        }
        need = (used < g.lines);
    }
    if (need) {
        (void)tui_post_page(v, ds);
    }
}

static void tui_pump(tui_views_t *v, tui_section_t section)
{
    tui_pump_panel(v, section, TUI_FOCUS_LEFT);
    tui_pump_panel(v, section, TUI_FOCUS_RIGHT);
}

bool tui_views_take_request(tui_views_t *v, tui_web_request_t *out)
{
    if (v->outbox_count == 0U) {
        return false;
    }
    *out = v->outbox[0];
    --v->outbox_count;
    memmove(&v->outbox[0], &v->outbox[1], v->outbox_count * sizeof(v->outbox[0]));
    return true;
}

void tui_views_request_failed(tui_views_t *v, const tui_web_request_t *req)
{
    tui_dataset_t *ds = tui_cache_peek(&v->cache, req->kind, req->id);

    if (ds == NULL || ds->inflight_id != req->request_id) {
        return;
    }
    ds->inflight_id = 0U;
    ds->loading_more = false;
    if (ds->count == 0U) {
        ds->state = TUI_DS_ERROR;
        (void)snprintf(ds->error, sizeof(ds->error), "%s", "The Web API worker is busy.");
    } else {
        tui_set_notice(v, "The Web API worker is busy.");
    }
}

bool tui_views_apply_result(tui_views_t *v, tui_section_t section, const tui_web_result_t *res, uint64_t now_ms)
{
    tui_dataset_t *ds = tui_cache_peek(&v->cache, res->kind, res->id);
    const spotify_page_info_t *info = NULL;
    const void *items = NULL;

    if (ds == NULL || ds->inflight_id == 0U || ds->inflight_id != res->request_id) {
        return false; /* superseded: the dataset was reset, evicted or asked again */
    }
    ds->inflight_id = 0U;
    ds->loading_more = false;
    if (res->status == SPOTIFY_OK && tui_web_result_page(res, &info, &items)) {
        const bool first_page = (ds->state != TUI_DS_READY);

        if (info->count > 0U && items != NULL && tui_dataset_append(ds, items, info->count) != 0) {
            ds->state = (ds->count == 0U) ? TUI_DS_ERROR : TUI_DS_READY;
            (void)snprintf(ds->error, sizeof(ds->error), "%s", "Out of memory.");
            return true;
        }
        if (first_page) {
            ds->loaded_at_ms = now_ms;
        }
        ds->state = TUI_DS_READY;
        ds->error[0] = '\0';
        /* A page without items ends the list whatever it claims: no endless requests. */
        ds->has_next = info->has_next && info->count > 0U && ds->count < TUI_LIST_MAX_ITEMS;
        ds->next_offset = info->next_offset;
        (void)snprintf(ds->next_after, sizeof(ds->next_after), "%s", info->next_after);
    } else if (res->http_status == 403L && res->kind == TUI_WEB_PLAYLIST_ITEMS) {
        ds->state = TUI_DS_READY;
        ds->restricted_403 = true;
        ds->has_next = false;
        return true;
    } else {
        /* Failures never re-request by themselves (it would hammer an API that is failing): the next user
         * action does, through the cursor or Enter. */
        if (ds->count > 0U) {
            tui_set_notice(v, res->error); /* a later page failed: what is loaded stays usable */
        } else {
            ds->state = TUI_DS_ERROR;
            (void)snprintf(ds->error, sizeof(ds->error), "%s", res->error);
            ds->error_http = res->http_status;
            ds->error_retry_after_s = res->retry_after_s;
        }
        return true;
    }
    tui_fix_scroll(v, section, TUI_FOCUS_LEFT);
    tui_fix_scroll(v, section, TUI_FOCUS_RIGHT);
    tui_pump(v, section);
    return true;
}

bool tui_views_take_notice(tui_views_t *v, char *out, size_t cap)
{
    if (v->notice[0] == '\0' || cap == 0U) {
        return false;
    }
    (void)snprintf(out, cap, "%s", v->notice);
    v->notice[0] = '\0';
    return true;
}

/* --------------------------------------------------------------- navigation */

void tui_views_init(tui_views_t *v, unsigned cols, unsigned rows, uint64_t now_ms)
{
    unsigned i;

    memset(v, 0, sizeof(*v));
    v->cols = cols;
    v->rows = rows;
    for (i = 0U; i < 4U; ++i) {
        v->nav[i].level = 1U;
    }
    (void)tui_ensure(v, TUI_WEB_ARTISTS, "", now_ms); /* the default section */
}

void tui_views_free(tui_views_t *v)
{
    tui_cache_free(&v->cache);
    v->outbox_count = 0U;
}

void tui_views_resize(tui_views_t *v, tui_section_t section, unsigned cols, unsigned rows, uint64_t now_ms)
{
    (void)now_ms;
    v->cols = cols;
    v->rows = rows;
    tui_fix_scroll(v, section, TUI_FOCUS_LEFT);
    tui_fix_scroll(v, section, TUI_FOCUS_RIGHT);
    tui_pump(v, section);
}

bool tui_views_select_section(tui_views_t *v, tui_section_t section, uint64_t now_ms)
{
    tui_nav_t *nav = tui_nav_mut(v, section);

    if (nav == NULL) {
        return true;
    }
    nav->level = 1U;
    (void)tui_ensure(v, tui_root_kind(section), "", now_ms);
    tui_fix_scroll(v, section, TUI_FOCUS_LEFT);
    tui_fix_scroll(v, section, TUI_FOCUS_RIGHT);
    tui_pump(v, section);
    return true;
}

bool tui_views_move(tui_views_t *v, tui_section_t section, tui_focus_t focus, tui_move_t move, uint64_t now_ms)
{
    tui_nav_t *nav = tui_nav_mut(v, section);
    tui_panel_desc_t desc;
    const tui_dataset_t *ds;
    tui_geom_t g;
    tui_cursor_t *cur;
    tui_cursor_t before;
    size_t rows;
    size_t sel;
    size_t page = 1U;
    bool changed;

    (void)now_ms;
    if (nav == NULL || !tui_views_panel(v, section, focus, &desc)) {
        return false;
    }
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
    rows = ((ds != NULL) ? ds->count : 0U) + (desc.play_all && focus == TUI_FOCUS_RIGHT ? 1U : 0U);
    if (rows == 0U) {
        return false;
    }
    cur = &nav->cur[nav->level - 1U][focus];
    before = *cur;
    sel = (cur->selected >= rows) ? rows - 1U : cur->selected;
    if ((move == TUI_MOVE_PAGE_UP || move == TUI_MOVE_PAGE_DOWN) && ds != NULL && tui_geometry(v, &desc, focus, &g)) {
        page = tui_page_items(v, &desc, focus, ds, cur, &g);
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
    cur->selected = sel;
    if (nav->level == 1U) { /* both panels show the same list: one selection */
        nav->cur[0][1 - (int)focus].selected = sel;
        tui_fix_scroll(v, section, (tui_focus_t)(1 - (int)focus));
    }
    tui_fix_scroll(v, section, focus);
    tui_pump(v, section);
    changed = (cur->selected != before.selected || cur->scroll_top != before.scroll_top);
    return changed || nav->level == 1U;
}

static void tui_copy_entity(tui_nav_t *nav, unsigned slot, const char *id, const char *name, size_t index)
{
    (void)snprintf(nav->open_id[slot], sizeof(nav->open_id[slot]), "%s", id);
    (void)snprintf(nav->open_name[slot], sizeof(nav->open_name[slot]), "%s", name);
    nav->open_idx[slot] = index;
}

/**
 * Opens the entity `idx` of the root list as level 2. From level 1 the left cursor keeps its place (the list
 * does not jump); from level 2 (another entity chosen on the left) it already is where the user left it.
 */
static void tui_open_level2(tui_nav_t *nav, bool from_level1, size_t idx)
{
    if (from_level1) {
        nav->cur[1][TUI_FOCUS_LEFT] = (tui_cursor_t){idx, nav->cur[0][TUI_FOCUS_LEFT].scroll_top};
    } else {
        nav->cur[1][TUI_FOCUS_LEFT].selected = idx;
    }
    nav->cur[1][TUI_FOCUS_RIGHT] = (tui_cursor_t){0U, 0U};
    nav->level = 2U;
}

static bool tui_build_uri(char *out, size_t cap, const char *type, const char *id)
{
    int n;

    if (type == NULL || id == NULL || id[0] == '\0') {
        return false;
    }
    n = snprintf(out, cap, "spotify:%s:%s", type, id);
    return n > 0 && (size_t)n < cap;
}

bool tui_views_enter(tui_views_t *v, tui_section_t section, tui_focus_t *focus, uint64_t now_ms, char *out_uri,
                     size_t uri_cap)
{
    tui_nav_t *nav = tui_nav_mut(v, section);
    tui_panel_desc_t desc;
    tui_dataset_t *ds;
    tui_cursor_t *cur;
    const unsigned char *item;
    const bool from_level1 = (nav != NULL && nav->level == 1U);
    size_t first;
    size_t idx;
    size_t elem;

    if (nav == NULL || !tui_views_panel(v, section, *focus, &desc)) {
        return false;
    }
    cur = &nav->cur[nav->level - 1U][*focus];
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
    first = (*focus == TUI_FOCUS_RIGHT && desc.play_all) ? 1U : 0U;

    /* "Play all" needs no data at all. */
    if (first == 1U && cur->selected == 0U) {
        if (!tui_build_uri(out_uri, uri_cap, desc.play_type, desc.play_id)) {
            return false;
        }
        return true;
    }
    if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && (nav->open_restricted || (ds != NULL && ds->restricted_403))) {
        return false;
    }
    if (ds == NULL || ds->state == TUI_DS_ERROR) { /* retry */
        (void)tui_ensure(v, desc.kind, desc.id, now_ms);
        return false;
    }
    if (ds->count == 0U) {
        return false;
    }
    idx = (cur->selected >= first) ? cur->selected - first : 0U;
    if (idx >= ds->count) {
        idx = ds->count - 1U;
    }
    elem = tui_web_item_size(ds->kind);
    item = ds->items + idx * elem;

    switch (desc.kind) {
    case TUI_WEB_ARTISTS: {
        const spotify_artist_t *a = (const spotify_artist_t *)(const void *)item;

        if (section == TUI_SECTION_RADIO) {
            if (spotic_build_station_uri("artist", a->id, out_uri, uri_cap) != 0) {
                return false;
            }
            (void)snprintf(v->radio_id, sizeof(v->radio_id), "%s", a->id);
            (void)snprintf(v->radio_name, sizeof(v->radio_name), "%s", a->name);
            return true;
        }
        tui_copy_entity(nav, 0U, a->id, a->name, idx);
        tui_open_level2(nav, from_level1, idx);
        *focus = TUI_FOCUS_RIGHT;
        (void)tui_ensure(v, TUI_WEB_ARTIST_ALBUMS, a->id, now_ms);
        break;
    }
    case TUI_WEB_ARTIST_ALBUMS: {
        const spotify_album_t *a = (const spotify_album_t *)(const void *)item;

        tui_copy_entity(nav, 1U, a->id, a->name, idx);
        if (nav->level == 2U) {
            nav->level = 3U;
            nav->cur[2][TUI_FOCUS_LEFT] = (tui_cursor_t){idx, 0U};
        } else {
            nav->cur[2][TUI_FOCUS_LEFT].selected = idx;
        }
        nav->cur[2][TUI_FOCUS_RIGHT] = (tui_cursor_t){0U, 0U};
        *focus = TUI_FOCUS_RIGHT;
        (void)tui_ensure(v, TUI_WEB_ALBUM_TRACKS, a->id, now_ms);
        break;
    }
    case TUI_WEB_ALBUM_TRACKS: {
        const spotify_track_t *t = (const spotify_track_t *)(const void *)item;

        return tui_build_uri(out_uri, uri_cap, "track", t->id);
    }
    case TUI_WEB_PLAYLISTS: {
        const spotify_playlist_t *p = (const spotify_playlist_t *)(const void *)item;

        tui_copy_entity(nav, 0U, p->id, p->name, idx);
        nav->open_restricted = p->items_restricted;
        tui_open_level2(nav, from_level1, idx);
        *focus = TUI_FOCUS_RIGHT;
        if (!p->items_restricted) {
            (void)tui_ensure(v, TUI_WEB_PLAYLIST_ITEMS, p->id, now_ms);
        }
        break;
    }
    case TUI_WEB_PLAYLIST_ITEMS: {
        const spotify_playlist_item_t *e = (const spotify_playlist_item_t *)(const void *)item;

        if (e->is_local || e->id[0] == '\0') {
            tui_set_notice(v, "Local files cannot be played from here.");
            return false;
        }
        if (strcmp(e->item_type, "track") != 0 && strcmp(e->item_type, "episode") != 0) {
            tui_set_notice(v, "This item cannot be played from here.");
            return false;
        }
        return tui_build_uri(out_uri, uri_cap, e->item_type, e->id);
    }
    case TUI_WEB_SHOWS: {
        const spotify_show_t *s = (const spotify_show_t *)(const void *)item;

        tui_copy_entity(nav, 0U, s->id, s->name, idx);
        tui_open_level2(nav, from_level1, idx);
        *focus = TUI_FOCUS_RIGHT;
        (void)tui_ensure(v, TUI_WEB_SHOW_EPISODES, s->id, now_ms);
        break;
    }
    case TUI_WEB_SHOW_EPISODES: {
        const spotify_episode_t *e = (const spotify_episode_t *)(const void *)item;

        return tui_build_uri(out_uri, uri_cap, "episode", e->id);
    }
    case TUI_WEB_KIND_COUNT:
    default:
        return false;
    }
    tui_fix_scroll(v, section, TUI_FOCUS_LEFT);
    tui_fix_scroll(v, section, TUI_FOCUS_RIGHT);
    tui_pump(v, section);
    return false;
}

bool tui_views_back(tui_views_t *v, tui_section_t section, tui_focus_t *focus)
{
    tui_nav_t *nav = tui_nav_mut(v, section);

    if (nav == NULL || nav->level <= 1U) {
        return false;
    }
    if (nav->level == 3U) { /* the left panel goes back from the albums to the artists */
        nav->level = 2U;
        nav->cur[1][TUI_FOCUS_LEFT].selected = nav->open_idx[0];
        *focus = TUI_FOCUS_RIGHT;
    } else {
        nav->level = 1U;
        nav->cur[0][TUI_FOCUS_LEFT].selected = nav->open_idx[0];
        nav->cur[0][TUI_FOCUS_RIGHT].selected = nav->open_idx[0];
        *focus = TUI_FOCUS_LEFT;
    }
    tui_fix_scroll(v, section, TUI_FOCUS_LEFT);
    tui_fix_scroll(v, section, TUI_FOCUS_RIGHT);
    tui_pump(v, section);
    return true;
}
