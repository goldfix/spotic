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
        free(ds->orig);
        free(ds->stage);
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
    if (tui_kind_is_root(ds->kind)) {
        return true; /* the root lists come from library.json: they never expire */
    }
    if (ds->state == TUI_DS_LOADING) {
        return true;
    }
    if (ds->inflight_id != 0U) {
        return true; /* still downloading (more pages, a reload of a stale copy): never replaced half way */
    }
    if (ds->state == TUI_DS_ERROR) {
        return false;
    }
    if (ds->stale) {
        return false; /* an expired copy that was shown for lack of anything better: ask again at the next chance */
    }
    return ds->aged_ms + ((now_ms < ds->loaded_at_ms) ? 0U : now_ms - ds->loaded_at_ms) <
           (uint64_t)web_cache_ttl_s(ds->kind) * 1000U;
}

/**
 * Makes `*buf` (elements of `elem` bytes, `*cap` of them) hold at least `wanted` elements, doubling and never past
 * TUI_LIST_MAX_ITEMS (`wanted` never exceeds it). @return 0, or -1 when out of memory (the buffer is unchanged).
 */
static int tui_grow(unsigned char **buf, size_t *cap, size_t wanted, size_t elem)
{
    unsigned char *grown;
    size_t n;

    if (wanted <= *cap) {
        return 0;
    }
    n = (*cap == 0U) ? 16U : *cap * 2U;
    while (n < wanted) {
        n *= 2U;
    }
    if (n > TUI_LIST_MAX_ITEMS) {
        n = TUI_LIST_MAX_ITEMS;
    }
    grown = (unsigned char *)realloc(*buf, n * elem);
    if (grown == NULL) {
        return -1;
    }
    *buf = grown;
    *cap = n;
    return 0;
}

int tui_dataset_append(tui_dataset_t *ds, const void *items, size_t n)
{
    const size_t elem = tui_web_item_size(ds->kind);

    if (elem == 0U) {
        return -1;
    }
    if (n > TUI_LIST_MAX_ITEMS - ds->count) {
        n = TUI_LIST_MAX_ITEMS - ds->count;
    }
    if (n == 0U) {
        return 0;
    }
    if (tui_grow(&ds->items, &ds->capacity, ds->count + n, elem) != 0) {
        return -1;
    }
    if (ds->kind == TUI_WEB_ARTISTS) { /* the arrival rank lets the A-Z order be undone */
        uint32_t *ranks = (uint32_t *)realloc(ds->orig, ds->capacity * sizeof(*ranks));
        size_t i;

        if (ranks == NULL) {
            return -1;
        }
        ds->orig = ranks;
        for (i = 0U; i < n; ++i) {
            ds->orig[ds->count + i] = (uint32_t)(ds->count + i); /* count never exceeds TUI_LIST_MAX_ITEMS */
        }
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
    default:
        return NULL;
    }
}

const tui_nav_t *tui_views_nav(const tui_views_t *v, tui_section_t section)
{
    return tui_nav_mut((tui_views_t *)(uintptr_t)v, section);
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
    default:
        return TUI_WEB_ARTISTS;
    }
}

/** Title of the artists list: it says when it is not in the order Spotify sent it. */
static const char *tui_artists_title(const tui_views_t *v)
{
    return v->artists_sorted ? "Artists (A-Z)" : "Artists";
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
            tui_panel_set(out, TUI_WEB_ARTISTS, "", tui_artists_title(v));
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
        tui_panel_set(out, TUI_WEB_ARTISTS, "", tui_artists_title(v));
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
        return;
    }
    switch (section) {
    case TUI_SECTION_ARTISTS:
        if (nav->level == 1U) {
            (void)snprintf(out, cap, "%s", tui_artists_title(v));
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
    default:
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
    /* While the list has pages to come, the last row of the panel is kept for "Loading..." (tui_panels.c). */
    if (g->lines > 1U) {
        const tui_dataset_t *ds = tui_cache_peek(&v->cache, d->kind, d->id);

        if (ds != NULL && ds->loading_more) {
            --g->lines;
        }
    }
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
    return (panel == TUI_FOCUS_RIGHT && tui_views_starts_group(ds, index)) ? 2U : 1U; /* a line above a new group */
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
    if (cur->selected < first) { /* "Play all" sits above the table: show the table from its top */
        cur->scroll_top = 0U;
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
    req->groups = ds->series;
    ds->inflight_id = req->request_id;
    ds->loading_more = (ds->count > 0U);
    return true;
}

/** A root list (artists, playlists, shows): it is the local library and is never requested from Spotify. */
static tui_dataset_t *tui_root_ensure(tui_views_t *v, tui_web_kind_t kind, uint64_t now_ms)
{
    tui_dataset_t *ds = tui_cache_get(&v->cache, kind, "");

    if (ds == NULL) {
        ds = tui_cache_create(&v->cache, kind, "", now_ms);
        if (ds != NULL) {
            ds->state = TUI_DS_READY;
        }
    }
    return ds;
}

/* ------------------------------------------------------------- copies on disk */

/** "5 min", "7 h", "9 days": how old a copy is, for a message. */
static void tui_age_text(int64_t age_s, char *out, size_t cap)
{
    if (age_s < 60) {
        (void)snprintf(out, cap, "%s", "less than a minute");
    } else if (age_s < 3600) {
        (void)snprintf(out, cap, "%llu min", (unsigned long long)(age_s / 60));
    } else if (age_s < 2 * 86400) {
        (void)snprintf(out, cap, "%llu h", (unsigned long long)(age_s / 3600));
    } else {
        (void)snprintf(out, cap, "%llu days", (unsigned long long)(age_s / 86400));
    }
}

/** Makes `ds` (a fresh LOADING one, or one whose request failed) hold the list read from disk. `list` is emptied. */
static void tui_disk_fill(tui_dataset_t *ds, web_cache_list_t *list, int64_t now_s, uint64_t now_ms)
{
    const int64_t age_s = now_s - list->fetched_at;

    free(ds->items);
    free(ds->stage);
    ds->stage = NULL;
    ds->stage_count = 0U;
    ds->stage_cap = 0U;
    ds->items = (unsigned char *)list->items;
    ds->count = list->count;
    ds->capacity = list->count;
    list->items = NULL;
    list->count = 0U;
    ds->has_next = list->has_next && ds->kind != TUI_WEB_ARTIST_ALBUMS; /* the albums go on through tui_albums_resume() */
    ds->next_offset = list->next_offset;
    ds->total = list->total;
    ds->has_total = true; /* the codec refuses a file without it */
    ds->truncated = !list->complete && !list->has_next;
    ds->restarts = 0U;
    ds->reloading = false;
    ds->stage_own = 0U;
    ds->own_total = (ds->kind == TUI_WEB_ARTIST_ALBUMS) ? list->total : 0U;
    ds->own_has_total = (ds->kind == TUI_WEB_ARTIST_ALBUMS);
    ds->appears_total = list->appears_total;
    ds->state = TUI_DS_READY;
    ds->error[0] = '\0';
    ds->series = SPOTIFY_ALBUM_GROUPS_ALL;
    ds->inflight_id = 0U;
    ds->loading_more = false;
    ds->fetched_s = list->fetched_at;
    ds->aged_ms = (age_s > 0) ? (uint64_t)age_s * 1000U : 0U;
    ds->loaded_at_ms = now_ms;
}

/**
 * A partial list of albums read from disk (already in `ds`) goes back where the download stopped: the own series in
 * the stage with nothing shown yet, or the own albums shown and the "appears on" ones in the stage.
 * @return false when out of memory (`ds` is then left as tui_disk_fill() made it).
 */
static bool tui_albums_resume(tui_dataset_t *ds, const web_cache_list_t *list)
{
    spotify_album_t *all = (spotify_album_t *)(void *)ds->items;
    const size_t n = ds->count;
    size_t appears = 0U;
    size_t own = 0U;
    size_t i;

    if (list->series == WEB_CACHE_SERIES_OWN) {
        ds->stage = ds->items;
        ds->stage_count = n;
        ds->stage_cap = ds->capacity;
        ds->items = NULL;
        ds->count = 0U;
        ds->capacity = 0U;
        ds->series = SPOTIFY_ALBUM_GROUPS_OWN;
        ds->state = TUI_DS_LOADING;
        return true;
    }
    for (i = 0U; i < n; ++i) {
        appears += all[i].appears_on ? 1U : 0U;
    }
    {
        spotify_album_t *stage = (spotify_album_t *)calloc((appears > 0U) ? appears : 1U, sizeof(*stage));
        size_t k = 0U;

        if (stage == NULL) {
            return false;
        }
        for (i = 0U; i < n; ++i) { /* the own albums keep their (sorted) order and close up in place */
            if (all[i].appears_on) {
                stage[k++] = all[i];
            } else {
                all[own++] = all[i];
            }
        }
        ds->stage = (unsigned char *)stage;
        ds->stage_count = appears;
        ds->stage_cap = (appears > 0U) ? appears : 1U;
        ds->count = own;
    }
    ds->series = SPOTIFY_ALBUM_GROUPS_APPEARS_ON;
    ds->total = list->appears_total; /* the base of the series that goes on (0: it was not asked yet) */
    ds->has_total = list->appears_total > 0U;
    ds->state = (ds->count > 0U) ? TUI_DS_READY : TUI_DS_LOADING;
    return true;
}

/** The list `kind`/`id` from disk when it is there and younger than its TTL; NULL otherwise (nothing is requested). */
static tui_dataset_t *tui_disk_open(tui_views_t *v, tui_web_kind_t kind, const char *id, uint64_t now_ms)
{
    web_cache_list_t list;
    tui_dataset_t *ds;
    bool existed = false;
    int64_t age_s;
    const int64_t now_s = platform_unix_time_s();

    if (v->cache_dir[0] == '\0' || !web_cache_kind_ok(kind)) {
        return NULL;
    }
    if (web_cache_load(v->cache_dir, kind, id, &list, &existed, NULL, 0U) != SPOTIFY_OK || !existed) {
        web_cache_list_free(&list);
        return NULL;
    }
    age_s = now_s - list.fetched_at;
    if (!v->open_any_age && (age_s >= (int64_t)web_cache_ttl_s(kind) || age_s < -WEB_CACHE_FUTURE_SLACK_S)) {
        web_cache_list_free(&list); /* expired, or dated in the future: not believed */
        return NULL;
    }
    ds = tui_cache_create(&v->cache, kind, id, now_ms);
    if (ds == NULL) {
        web_cache_list_free(&list);
        return NULL;
    }
    tui_disk_fill(ds, &list, now_s, now_ms);
    if (kind == TUI_WEB_ARTIST_ALBUMS && list.has_next) { /* a download that stopped half way goes on */
        if (!tui_albums_resume(ds, &list)) {
            ds->state = TUI_DS_ERROR;
            (void)snprintf(ds->error, sizeof(ds->error), "%s", "Out of memory.");
        } else if (!tui_post_page(v, ds)) {
            ds->state = TUI_DS_ERROR;
            (void)snprintf(ds->error, sizeof(ds->error), "%s", "Too many pending requests.");
        }
    }
    return ds;
}

/**
 * The first page of `ds` could not be had (`why` says why): when the disk holds a whole copy, even an expired one, it is
 * shown instead of the error, marked stale, with a notice. A half list is never shown: the error then also says that the
 * saved copy is incomplete (`say_incomplete`; false when the pages in the file are the ones staged in memory).
 * @return true when a copy was shown.
 */
static bool tui_disk_stale(tui_views_t *v, tui_dataset_t *ds, const char *why, bool say_incomplete)
{
    web_cache_list_t list;
    bool existed = false;
    char age[24];
    const int64_t now_s = platform_unix_time_s();

    if (v->cache_dir[0] == '\0' || !web_cache_kind_ok(ds->kind)) {
        return false;
    }
    if (web_cache_load(v->cache_dir, ds->kind, ds->id, &list, &existed, NULL, 0U) != SPOTIFY_OK || !existed) {
        web_cache_list_free(&list);
        return false;
    }
    if (list.has_next) {
        /* Half a list is never shown as if it were the list: the panel says why nothing is there, and the copy stays
         * on disk for the next download to go on from. */
        web_cache_list_free(&list);
        if (say_incomplete) {
            (void)snprintf(ds->error, sizeof(ds->error), "%s The saved copy of this list is incomplete.", why);
        }
        return false;
    }
    tui_disk_fill(ds, &list, now_s, ds->loaded_at_ms);
    ds->has_next = false; /* what the copy has is all there is: more pages would only fail again */
    ds->stale = true;
    tui_age_text(now_s - ds->fetched_s, age, sizeof(age));
    (void)snprintf(v->notice, sizeof(v->notice), "Showing the copy saved %s ago. %s", age, why);
    return true;
}

/**
 * Writes `ds` to disk. Called when a page of a list arrives, so the list has its date and is never a stale copy, a
 * playlist that cannot be listed or a list that has nothing yet. A list that is not whole is written as it stands
 * (`has_next`, and for the albums of an artist the series it is in), and a download that stops is resumed from it.
 * The albums of an artist: the pages of the series being loaded are staged, not shown, and follow the albums
 * already shown in the file.
 */
static void tui_disk_save(tui_views_t *v, tui_dataset_t *ds)
{
    web_cache_list_t list;
    spotify_album_t *joined = NULL;
    const bool albums = (ds->kind == TUI_WEB_ARTIST_ALBUMS);
    const bool partial = albums ? (ds->series != SPOTIFY_ALBUM_GROUPS_ALL) : ds->has_next;

    if (v->cache_dir[0] == '\0' || !web_cache_kind_ok(ds->kind)) {
        return;
    }
    if (ds->defer_save) {
        if (partial) {
            return; /* a forced reload keeps the old copy until it is complete */
        }
        ds->defer_save = false;
    }
    memset(&list, 0, sizeof(list));
    list.fetched_at = ds->fetched_s;
    list.items = ds->items;
    list.count = ds->count;
    if (!albums) {
        if (partial && !ds->has_total) {
            return; /* without Spotify's total a half list could not be checked when it is resumed: only a whole one is kept */
        }
        list.has_next = ds->has_next;
        list.next_offset = ds->next_offset;
        list.total = ds->has_total ? ds->total : (uint32_t)ds->count;
        list.complete = !ds->has_next && !ds->truncated;
    } else if (partial) {
        const bool appears = (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);

        if (appears ? !(ds->own_has_total && (ds->next_offset == 0U || ds->has_total)) : !ds->has_total) {
            return; /* the base of the series is unknown: see above */
        }
        list.has_next = true;
        list.next_offset = ds->next_offset;
        list.series = appears ? WEB_CACHE_SERIES_APPEARS_ON : WEB_CACHE_SERIES_OWN;
        list.total = appears ? ds->own_total : ds->total;
        list.appears_total = (appears && ds->has_total) ? ds->total : 0U;
        if (ds->stage_count > 0U) { /* the shown albums, then the staged ones */
            const size_t all = ds->count + ds->stage_count;

            if (all > WEB_CACHE_MAX_ITEMS) {
                return;
            }
            joined = (spotify_album_t *)malloc(all * sizeof(*joined));
            if (joined == NULL) {
                return;
            }
            if (ds->count > 0U) {
                memcpy(joined, ds->items, ds->count * sizeof(*joined));
            }
            memcpy(joined + ds->count, ds->stage, ds->stage_count * sizeof(*joined));
            list.items = joined;
            list.count = all;
        }
    } else {
        list.total = ds->own_has_total ? ds->own_total : (uint32_t)ds->count;
        list.appears_total = ds->appears_total;
        list.complete = !ds->truncated;
    }
    /* Best effort: not kept is not an error, and then nothing on disk changed. */
    if (web_cache_save(v->cache_dir, ds->kind, ds->id, &list, NULL, 0U) == SPOTIFY_OK) {
        tui_views_index_drop(v); /* a file changed (and the oldest may be gone): the local search index is out of date */
    }
    free(joined);
}

void tui_views_set_cache_dir(tui_views_t *v, const char *dir)
{
    (void)snprintf(v->cache_dir, sizeof(v->cache_dir), "%s", (dir != NULL) ? dir : "");
}

/**
 * The dataset to show: the one in memory when it is still good, else the copy on disk when that is, otherwise a new
 * one with its first page requested. `force` skips both (and defers the writing, see tui_dataset_t::defer_save).
 */
static tui_dataset_t *tui_ensure_ex(tui_views_t *v, tui_web_kind_t kind, const char *id, uint64_t now_ms, bool force)
{
    tui_dataset_t *ds;

    if (tui_kind_is_root(kind)) {
        return tui_root_ensure(v, kind, now_ms);
    }
    ds = tui_cache_get(&v->cache, kind, id);
    if (!force && ds != NULL && (tui_cache_fresh(ds, now_ms) || (v->open_any_age && ds->state != TUI_DS_ERROR))) {
        return ds;
    }
    if (!force && ds != NULL && kind == TUI_WEB_ARTIST_ALBUMS && ds->state == TUI_DS_ERROR && ds->series == SPOTIFY_ALBUM_GROUPS_OWN &&
        ds->inflight_id == 0U) {
        /* A page of the artist's own albums failed: the pages already staged are kept, go on from the one that failed. */
        ds->state = TUI_DS_LOADING;
        ds->error[0] = '\0';
        ds->restarts = 0U; /* a new try: it may start over twice again */
        if (!tui_post_page(v, ds)) {
            ds->state = TUI_DS_ERROR;
            (void)snprintf(ds->error, sizeof(ds->error), "%s", "Too many pending requests.");
        }
        return ds;
    }
    if (!force) {
        ds = tui_disk_open(v, kind, id, now_ms);
        if (ds != NULL) {
            return ds;
        }
    }
    ds = tui_cache_create(&v->cache, kind, id, now_ms);
    if (ds == NULL) {
        return NULL;
    }
    ds->defer_save = force;
    if (kind == TUI_WEB_ARTIST_ALBUMS) {
        ds->series = SPOTIFY_ALBUM_GROUPS_OWN;
    }
    if (!tui_post_page(v, ds)) {
        ds->state = TUI_DS_ERROR;
        (void)snprintf(ds->error, sizeof(ds->error), "%s", "Too many pending requests.");
        (void)tui_disk_stale(v, ds, "Too many pending requests.", true);
    }
    return ds;
}

static tui_dataset_t *tui_ensure(tui_views_t *v, tui_web_kind_t kind, const char *id, uint64_t now_ms)
{
    return tui_ensure_ex(v, kind, id, now_ms, false);
}

/** The albums of an artist, keeping its name for the messages about the download. */
static tui_dataset_t *tui_ensure_artist(tui_views_t *v, const char *id, const char *name, uint64_t now_ms)
{
    tui_dataset_t *ds = tui_ensure(v, TUI_WEB_ARTIST_ALBUMS, id, now_ms);

    if (ds != NULL) {
        (void)snprintf(ds->name, sizeof(ds->name), "%s", name);
    }
    return ds;
}

bool tui_views_albums_busy(tui_views_t *v, const char *artist_id)
{
    size_t i;

    for (i = 0U; i < TUI_CACHE_SLOTS; ++i) { /* another artist whose albums are in flight */
        const tui_dataset_t *ds = v->cache.slots[i];
        int n;

        if (ds == NULL || ds->kind != TUI_WEB_ARTIST_ALBUMS || ds->inflight_id == 0U || strcmp(ds->id, artist_id) == 0) {
            continue;
        }
        n = snprintf(v->notice, sizeof(v->notice), "The albums of %s are still downloading: finish them first.", ds->name);
        if (ds->name[0] == '\0' || n < 0 || (size_t)n >= sizeof(v->notice)) { /* no name, or it does not fit: say it plainly */
            (void)snprintf(v->notice, sizeof(v->notice), "%s", "Another artist's albums are still downloading: finish them first.");
        }
        return true;
    }
    return false;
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
        ds->count >= TUI_LIST_MAX_ITEMS || ds->play_only) {
        return;
    }
    cur = &nav->cur[nav->level - 1U][panel];
    first = (panel == TUI_FOCUS_RIGHT && desc.play_all) ? 1U : 0U;
    sel_item = (cur->selected > first) ? cur->selected - first : 0U;
    if (sel_item + TUI_PRELOAD_MARGIN >= ds->count) {
        need = true;
    } else if (panel == TUI_FOCUS_RIGHT && nav->want_id[0] != '\0' && ds->count < TUI_WANT_MAX_ITEMS) {
        need = true; /* the item the user came for may be on a later page */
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

/**
 * Asks for the next page where the viewport needs it, then puts the scroll of both panels right: a page asked for now
 * takes the last row of its panel for "Loading..." (tui_geometry()), so the viewport shrinks and the cursor may have to
 * move. This is the only place that fixes the scroll after a change of cursors or levels.
 */
static void tui_pump(tui_views_t *v, tui_section_t section)
{
    tui_pump_panel(v, section, TUI_FOCUS_LEFT);
    tui_pump_panel(v, section, TUI_FOCUS_RIGHT);
    tui_fix_scroll(v, section, TUI_FOCUS_LEFT);
    tui_fix_scroll(v, section, TUI_FOCUS_RIGHT);
}

/* ------------------------------------------------------------ albums of an artist */

/** Group of an album in the table: 0 albums, 1 singles, 2 compilations, 3 the albums the artist only appears on. */
static unsigned tui_album_group(const spotify_album_t *a)
{
    if (a->appears_on) {
        return 3U;
    }
    if (strcmp(a->album_type, "single") == 0) {
        return 1U;
    }
    if (strcmp(a->album_type, "compilation") == 0) {
        return 2U;
    }
    return 0U; /* "album", and a type Spotify may add later */
}

bool tui_views_starts_group(const tui_dataset_t *ds, size_t index)
{
    const spotify_album_t *list = (const spotify_album_t *)(const void *)ds->items;

    return ds->kind == TUI_WEB_ARTIST_ALBUMS && index > 0U && index < ds->count &&
           tui_album_group(&list[index - 1U]) != tui_album_group(&list[index]);
}

typedef struct {
    const spotify_album_t *album;
    size_t pos; /**< Where Spotify sent it: qsort() is not stable, so this breaks every tie. */
} tui_album_key_t;

/** Group first, then the release date newest first (Spotify's own text: "2013" or "2013-05-01"). */
static int tui_album_key_cmp(const void *pa, const void *pb)
{
    const tui_album_key_t *a = (const tui_album_key_t *)pa;
    const tui_album_key_t *b = (const tui_album_key_t *)pb;
    const unsigned ga = tui_album_group(a->album);
    const unsigned gb = tui_album_group(b->album);
    int cmp;

    if (ga != gb) {
        return (ga < gb) ? -1 : 1;
    }
    cmp = strcmp(b->album->release_date, a->album->release_date);
    if (cmp != 0) {
        return cmp;
    }
    return (a->pos < b->pos) ? -1 : 1;
}

/** Adds albums to the stage, at most `max` (<= TUI_LIST_MAX_ITEMS) of them in all. @return 0, or -1 when out of memory. */
static int tui_stage_append(tui_dataset_t *ds, const void *items, size_t n, size_t max)
{
    if (n > max - ds->stage_count) {
        n = max - ds->stage_count;
    }
    if (n == 0U) {
        return 0;
    }
    if (tui_grow(&ds->stage, &ds->stage_cap, ds->stage_count + n, sizeof(spotify_album_t)) != 0) {
        return -1;
    }
    {
        spotify_album_t *added = (spotify_album_t *)(void *)(ds->stage + ds->stage_count * sizeof(spotify_album_t));
        size_t k;

        memcpy(added, items, n * sizeof(spotify_album_t));
        for (k = 0U; k < n; ++k) { /* the series a page comes from is told here, so a reload can stage both together */
            added[k].appears_on = (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON);
        }
    }
    ds->stage_count += n;
    return 0;
}

/** A page of a list reports a `total` other than the one the first page of this download reported. */
static bool tui_list_changed(const tui_dataset_t *ds, const spotify_page_info_t *info)
{
    return info->offset > 0U && ds->has_total && info->has_total && info->total != ds->total;
}

static void tui_albums_drop_stage(tui_dataset_t *ds)
{
    free(ds->stage);
    ds->stage = NULL;
    ds->stage_count = 0U;
    ds->stage_cap = 0U;
    ds->stage_own = 0U;
}

/**
 * Moves what is staged into the list shown, in the order of the table, and frees the stage. While the list is being
 * reloaded it replaces the old one (both series are staged together; the flag of each album tells them apart);
 * otherwise the albums of the series just finished follow the ones already shown.
 * @return false when out of memory (the list is then unchanged; the staged albums are gone all the same).
 */
static bool tui_albums_commit(tui_dataset_t *ds)
{
    spotify_album_t *staged = (spotify_album_t *)(void *)ds->stage;
    spotify_album_t *list;
    tui_album_key_t *keys = NULL;
    const size_t n = ds->stage_count;
    const size_t base = ds->reloading ? 0U : ds->count;
    const size_t room = TUI_LIST_MAX_ITEMS - base;
    const size_t take = (n < room) ? n : room;
    bool ok = true;
    size_t i;

    if (take > 0U) {
        keys = (tui_album_key_t *)malloc(n * sizeof(*keys)); /* n <= TUI_LIST_MAX_ITEMS + TUI_ALBUMS_APPEARS_MAX: no overflow */
        ok = keys != NULL && tui_grow(&ds->items, &ds->capacity, base + take, sizeof(spotify_album_t)) == 0;
    }
    if (ok && take > 0U) {
        for (i = 0U; i < n; ++i) {
            keys[i].album = &staged[i];
            keys[i].pos = i;
        }
        qsort(keys, n, sizeof(*keys), tui_album_key_cmp);
        list = (spotify_album_t *)(void *)ds->items;
        for (i = 0U; i < take; ++i) {
            list[base + i] = *keys[i].album;
        }
    }
    if (ok) {
        ds->count = base + take;
        if (take < n) {
            ds->truncated = true; /* the cap left out some "appears on" albums: the list is not complete */
        }
    }
    free(keys);
    tui_albums_drop_stage(ds);
    return ok;
}

/** A reload could not finish: the old list stays as it is, on screen and on disk, and a notice says why. */
static void tui_albums_reload_abort(tui_views_t *v, tui_dataset_t *ds, const char *text)
{
    char message[TUI_VIEWS_NOTICE_CAP];

    tui_albums_drop_stage(ds);
    ds->reloading = false;
    ds->defer_save = false;
    ds->series = SPOTIFY_ALBUM_GROUPS_ALL;
    ds->state = TUI_DS_READY;
    ds->loading_more = false;
    (void)snprintf(message, sizeof(message), "The list was not reloaded: %s", text);
    tui_set_notice(v, message);
}

/**
 * A request of the albums list failed. Before the list is shown the state becomes ERROR and the staged pages are
 * kept: Enter asks for the page that failed and goes on (tui_views_enter()). Once the list is shown only the
 * "appears on" series can fail: what it staged is added and a notice says it is incomplete. A reload that fails
 * changes nothing: the old list stays.
 */
static void tui_albums_fail(tui_views_t *v, tui_dataset_t *ds, const char *text)
{
    if (ds->reloading) {
        tui_albums_reload_abort(v, ds, text);
        return;
    }
    if (ds->series == SPOTIFY_ALBUM_GROUPS_APPEARS_ON) {
        (void)tui_albums_commit(ds);
        ds->series = SPOTIFY_ALBUM_GROUPS_ALL;
        ds->state = TUI_DS_READY; /* the own albums (maybe none) are the list */
        tui_set_notice(v, text);
        return;
    }
    ds->state = TUI_DS_ERROR;
    (void)snprintf(ds->error, sizeof(ds->error), "%s", text);
    /* A saved copy, however old, beats an error panel. With pages staged a partial file is just those pages: the
     * panel offers to go on from them and does not call them "the saved copy". */
    (void)tui_disk_stale(v, ds, text, ds->stage_count == 0U);
}

/**
 * The `total` of the series being loaded is not the one its first page reported: the list changed on Spotify.
 * That series starts again from its first page, at most TUI_LIST_MAX_RESTARTS times in all.
 */
static void tui_albums_restart(tui_views_t *v, tui_dataset_t *ds)
{
    static const char gave_up[] = "The list kept changing on Spotify while it was loading. Try again in a moment.";
    const bool own = (ds->series == SPOTIFY_ALBUM_GROUPS_OWN);

    ds->stage_count = ds->stage_own; /* the own albums of a reload stay while its second series starts again */
    ds->next_offset = 0U;
    ds->has_total = false;
    ds->total = 0U;
    if (own) {
        ds->fetched_s = 0; /* the first page of the new download dates it */
        ds->truncated = false;
    }
    if (ds->restarts >= TUI_LIST_MAX_RESTARTS) {
        if (ds->reloading) {
            tui_albums_reload_abort(v, ds, gave_up);
        } else if (own) {
            tui_albums_drop_stage(ds);
            ds->state = TUI_DS_ERROR;
            (void)snprintf(ds->error, sizeof(ds->error), "%s", gave_up);
        } else {
            tui_albums_drop_stage(ds); /* the own albums shown are the list; what the other series had is not believed */
            ds->series = SPOTIFY_ALBUM_GROUPS_ALL;
            ds->state = TUI_DS_READY;
            tui_set_notice(v, gave_up);
        }
        return;
    }
    ++ds->restarts;
    if (!tui_post_page(v, ds)) {
        tui_albums_fail(v, ds, "Too many pending requests.");
        return;
    }
    tui_set_notice(v, "The list changed on Spotify while it was loading: loading it again from the start.");
}

/**
 * The albums of an artist were replaced by a reload: an index into the old list may name another album now. The
 * table starts again from its top and the album open at level 3 is looked for again by its id (tui_resolve_open(),
 * which the caller runs); an album that is gone stays open with no row of its own, like one opened from the search.
 */
static void tui_albums_replaced(tui_views_t *v, const tui_dataset_t *ds)
{
    tui_nav_t *nav = tui_nav_mut(v, TUI_SECTION_ARTISTS);

    /* Today no other artist can be open meanwhile (one artist's albums at a time): the id is checked all the same. */
    if (nav == NULL || nav->level < 2U || strcmp(nav->open_id[0], ds->id) != 0) {
        return;
    }
    nav->cur[1][TUI_FOCUS_RIGHT] = (tui_cursor_t){0U, 0U};
    if (nav->level == 3U) {
        nav->open_idx[1] = TUI_IDX_NONE;
        nav->cur[2][TUI_FOCUS_LEFT] = (tui_cursor_t){0U, 0U};
    }
}

/** The current series is complete: its albums join the list, and the "appears on" series starts after the own one. */
static void tui_albums_series_done(tui_views_t *v, tui_dataset_t *ds)
{
    const bool own = (ds->series == SPOTIFY_ALBUM_GROUPS_OWN);

    if (own) {
        ds->own_total = ds->has_total ? ds->total : 0U;
        ds->own_has_total = ds->has_total;
    } else {
        ds->appears_total = ds->has_total ? ds->total : 0U;
    }
    if (ds->reloading && own) { /* nothing is shown until both series are in: stage the second one after the first */
        ds->stage_own = ds->stage_count;
        ds->series = SPOTIFY_ALBUM_GROUPS_APPEARS_ON;
        ds->next_offset = 0U;
        ds->has_total = false;
        ds->total = 0U;
        if (!tui_post_page(v, ds)) {
            tui_albums_reload_abort(v, ds, "Too many pending requests.");
        }
        return;
    }
    if (!tui_albums_commit(ds)) {
        ds->next_offset = 0U; /* the staged pages are gone: a retry starts again */
        tui_albums_fail(v, ds, "Out of memory.");
        return;
    }
    if (own && !ds->reloading) {
        ds->series = SPOTIFY_ALBUM_GROUPS_APPEARS_ON;
        ds->next_offset = 0U;
        ds->has_total = false;
        ds->total = 0U;
        tui_disk_save(v, ds); /* the own albums, sorted, and the second series not asked yet */
        if (!tui_post_page(v, ds)) {
            tui_albums_fail(v, ds, "Too many pending requests."); /* the own albums are shown, the rest is missing */
            return;
        }
        if (ds->count > 0U) {
            ds->state = TUI_DS_READY; /* the artist's own albums are shown while the others load */
        }
        return;
    }
    if (ds->reloading) { /* the new list is whole and has replaced the old one */
        ds->reloading = false;
        ds->stale = false;
        ds->aged_ms = 0U;
        tui_albums_replaced(v, ds);
    }
    ds->series = SPOTIFY_ALBUM_GROUPS_ALL;
    ds->state = TUI_DS_READY;
    tui_disk_save(v, ds); /* both series are in: the list is whole */
}

/** A page of the current series arrived. */
static void tui_albums_page(tui_views_t *v, tui_dataset_t *ds, const spotify_page_info_t *info, const void *items)
{
    const size_t max = (ds->series == SPOTIFY_ALBUM_GROUPS_OWN) ? TUI_LIST_MAX_ITEMS : ds->stage_own + TUI_ALBUMS_APPEARS_MAX;

    if (tui_list_changed(ds, info)) {
        tui_albums_restart(v, ds);
        return;
    }
    if (info->offset == 0U) {
        ds->total = info->total; /* the base the later pages of this series are compared with */
        ds->has_total = info->has_total;
    }
    if (info->count > 0U && items != NULL && tui_stage_append(ds, items, info->count, max) != 0) {
        tui_albums_fail(v, ds, "Out of memory.");
        return;
    }
    ds->next_offset = info->next_offset;
    /* A page without items ends the series whatever it claims: no endless requests. */
    if (info->has_next && info->count > 0U && ds->stage_count < max) {
        tui_disk_save(v, ds); /* the pages so far: a download that stops is resumed from them */
        if (!tui_post_page(v, ds)) {
            tui_albums_fail(v, ds, "Too many pending requests.");
        }
        return;
    }
    if (info->has_next) {
        ds->truncated = true; /* Spotify has more than was taken (the cap, an empty page): the list is never "complete" */
    }
    tui_albums_series_done(v, ds);
}

/**
 * `E` on the albums of an artist that are on screen: they take minutes to download, so the list stays as it is
 * (and the file on disk with it) while the new one, both series, is staged; when it is whole it replaces them.
 * @return false when the first page could not be asked for (nothing changed).
 */
static bool tui_albums_reload(tui_views_t *v, tui_dataset_t *ds)
{
    tui_albums_drop_stage(ds);
    ds->reloading = true;
    ds->defer_save = true;
    ds->series = SPOTIFY_ALBUM_GROUPS_OWN;
    ds->next_offset = 0U;
    ds->has_total = false;
    ds->total = 0U;
    ds->restarts = 0U;
    ds->truncated = false;
    ds->fetched_s = 0; /* the first page of the new download dates it */
    if (!tui_post_page(v, ds)) {
        ds->reloading = false;
        ds->defer_save = false;
        ds->series = SPOTIFY_ALBUM_GROUPS_ALL;
        tui_set_notice(v, "Too many pending requests.");
        return false;
    }
    return true;
}

/* ------------------------------------------------------------- artist order */

/** True when artist `i` must come before artist `j` (a tie in the name keeps Spotify's order). */
static bool tui_artist_before(const tui_dataset_t *ds, size_t i, size_t j, bool by_name)
{
    if (by_name) {
        const spotify_artist_t *list = (const spotify_artist_t *)(const void *)ds->items;
        const int cmp = library_name_cmp(list[i].name, list[j].name);

        if (cmp != 0) {
            return cmp < 0;
        }
    }
    return ds->orig[i] < ds->orig[j];
}

static void tui_remap_index(size_t *idx, const size_t *old_to_new, size_t n)
{
    if (*idx != TUI_IDX_NONE && *idx < n) {
        *idx = old_to_new[*idx];
    }
}

/**
 * Puts the artists list in the order `v->artists_sorted` asks for (a stable merge sort of the positions, so the
 * work is the same whatever the input) and moves every cursor that points into the list with its artist.
 * Out of memory leaves the list as it was.
 */
static void tui_artists_reorder(tui_views_t *v)
{
    tui_dataset_t *ds = tui_cache_peek(&v->cache, TUI_WEB_ARTISTS, "");
    const size_t n = (ds != NULL) ? ds->count : 0U;
    const size_t elem = sizeof(spotify_artist_t);
    size_t *perm;
    size_t *tmp;
    size_t *old_to_new;
    unsigned char *items;
    uint32_t *orig;
    size_t width;
    size_t i;

    if (n < 2U || ds->orig == NULL || n > TUI_LIST_MAX_ITEMS) {
        return;
    }
    perm = (size_t *)malloc(3U * n * sizeof(size_t));
    items = (unsigned char *)malloc(n * elem);
    orig = (uint32_t *)malloc(n * sizeof(*orig));
    if (perm == NULL || items == NULL || orig == NULL) {
        free(perm);
        free(items);
        free(orig);
        return;
    }
    tmp = perm + n;
    old_to_new = perm + 2U * n;
    for (i = 0U; i < n; ++i) {
        perm[i] = i;
    }
    for (width = 1U; width < n; width *= 2U) {
        size_t lo;

        for (lo = 0U; lo < n; lo += 2U * width) {
            const size_t mid = (lo + width < n) ? lo + width : n;
            const size_t hi = (lo + 2U * width < n) ? lo + 2U * width : n;
            size_t l = lo;
            size_t r = mid;
            size_t k = lo;

            while (l < mid && r < hi) {
                tmp[k++] = tui_artist_before(ds, perm[r], perm[l], v->artists_sorted) ? perm[r++] : perm[l++];
            }
            while (l < mid) {
                tmp[k++] = perm[l++];
            }
            while (r < hi) {
                tmp[k++] = perm[r++];
            }
        }
        memcpy(perm, tmp, n * sizeof(size_t));
    }
    for (i = 0U; i < n; ++i) {
        memcpy(items + i * elem, ds->items + perm[i] * elem, elem);
        orig[i] = ds->orig[perm[i]];
        old_to_new[perm[i]] = i;
    }
    memcpy(ds->items, items, n * elem);
    memcpy(ds->orig, orig, n * sizeof(*orig));
    /* Level 1 of Artists and of Radio, and the artists on the left of level 2 of Artists. */
    tui_remap_index(&v->nav[0].cur[0][TUI_FOCUS_LEFT].selected, old_to_new, n);
    tui_remap_index(&v->nav[0].cur[0][TUI_FOCUS_RIGHT].selected, old_to_new, n);
    tui_remap_index(&v->nav[0].cur[1][TUI_FOCUS_LEFT].selected, old_to_new, n);
    tui_remap_index(&v->nav[0].open_idx[0], old_to_new, n);
    tui_remap_index(&v->nav[3].cur[0][TUI_FOCUS_LEFT].selected, old_to_new, n);
    tui_remap_index(&v->nav[3].cur[0][TUI_FOCUS_RIGHT].selected, old_to_new, n);
    free(perm);
    free(items);
    free(orig);
}

bool tui_views_toggle_artist_order(tui_views_t *v, tui_section_t section)
{
    tui_nav_t *nav = tui_nav_mut(v, section);
    unsigned panel;

    v->artists_sorted = !v->artists_sorted;
    tui_artists_reorder(v);
    if (nav != NULL) {
        for (panel = 0U; panel < 2U; ++panel) { /* the artist stays on screen, in the middle when it can */
            tui_cursor_t *cur = &nav->cur[nav->level - 1U][panel];
            const size_t half = tui_views_viewport_lines(v, section, (tui_focus_t)panel) / 2U;

            cur->scroll_top = (cur->selected > half) ? cur->selected - half : 0U;
            tui_fix_scroll(v, section, (tui_focus_t)panel);
        }
    }
    tui_pump(v, section);
    return true;
}

uint64_t tui_views_new_request_id(tui_views_t *v)
{
    return ++v->next_request_id;
}

bool tui_views_push_request(tui_views_t *v, const tui_web_request_t *req)
{
    if (v->outbox_count >= TUI_VIEWS_OUTBOX_CAP) {
        return false;
    }
    v->outbox[v->outbox_count++] = *req;
    return true;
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

static void tui_resolve_open(tui_views_t *v);
static void tui_apply_want(tui_views_t *v);

void tui_views_request_failed(tui_views_t *v, const tui_web_request_t *req)
{
    tui_dataset_t *ds = tui_cache_peek(&v->cache, req->kind, req->id);

    if (ds == NULL || ds->inflight_id != req->request_id) {
        return;
    }
    ds->inflight_id = 0U;
    ds->loading_more = false;
    if (ds->kind == TUI_WEB_ARTIST_ALBUMS) {
        tui_albums_fail(v, ds, "The Web API worker is busy.");
    } else if (ds->count == 0U) {
        ds->state = TUI_DS_ERROR;
        (void)snprintf(ds->error, sizeof(ds->error), "%s", "The Web API worker is busy.");
        (void)tui_disk_stale(v, ds, "The Web API worker is busy.", true);
    } else {
        tui_set_notice(v, "The Web API worker is busy.");
    }
    if (ds->stale) { /* a list that was asking has never been a copy: it has just become one */
        tui_resolve_open(v);
        tui_apply_want(v);
    }
}

static const tui_section_t k_library_sections[3] = {TUI_SECTION_ARTISTS, TUI_SECTION_PLAYLISTS, TUI_SECTION_PODCASTS};

/** The id of an element of a list of `kind` (a local file of a playlist has none: ""). NULL for kinds that are no lists. */
static const char *tui_item_id(tui_web_kind_t kind, const void *item)
{
    switch (kind) {
    case TUI_WEB_ARTISTS:
        return ((const spotify_artist_t *)item)->id;
    case TUI_WEB_ARTIST_ALBUMS:
        return ((const spotify_album_t *)item)->id;
    case TUI_WEB_ALBUM_TRACKS:
        return ((const spotify_track_t *)item)->id;
    case TUI_WEB_PLAYLISTS:
        return ((const spotify_playlist_t *)item)->id;
    case TUI_WEB_SHOWS:
        return ((const spotify_show_t *)item)->id;
    case TUI_WEB_SHOW_EPISODES:
        return ((const spotify_episode_t *)item)->id;
    case TUI_WEB_PLAYLIST_ITEMS:
        return ((const spotify_playlist_item_t *)item)->id;
    case TUI_WEB_SEARCH:
    case TUI_WEB_EPISODE_SHOW:
    case TUI_WEB_GET_ARTIST:
    case TUI_WEB_GET_PLAYLIST:
    case TUI_WEB_GET_SHOW:
    case TUI_WEB_KIND_COUNT:
    default:
        return NULL;
    }
}

/** Index of the element of `ds` whose id is `id`, or TUI_IDX_NONE. */
static size_t tui_find_id(const tui_dataset_t *ds, const char *id)
{
    const size_t elem = (ds != NULL) ? tui_web_item_size(ds->kind) : 0U;
    size_t i;

    if (ds == NULL || id[0] == '\0' || elem == 0U) {
        return TUI_IDX_NONE;
    }
    for (i = 0U; i < ds->count; ++i) {
        const char *other = tui_item_id(ds->kind, ds->items + i * elem);

        if (other != NULL && strcmp(other, id) == 0) {
            return i;
        }
    }
    return TUI_IDX_NONE;
}

/** An opened entity that was not in its list when it was opened is highlighted as soon as the list has it. */
static void tui_resolve_open(tui_views_t *v)
{
    size_t k;

    for (k = 0U; k < 3U; ++k) {
        tui_nav_t *nav = tui_nav_mut(v, k_library_sections[k]);

        if (nav->level >= 2U && nav->open_idx[0] == TUI_IDX_NONE) {
            const size_t idx = tui_find_id(tui_cache_peek(&v->cache, tui_root_kind(k_library_sections[k]), ""), nav->open_id[0]);

            if (idx != TUI_IDX_NONE) {
                nav->open_idx[0] = idx;
                nav->cur[1][TUI_FOCUS_LEFT].selected = idx;
            }
        }
        if (k == 0U && nav->level == 3U && nav->open_idx[1] == TUI_IDX_NONE) {
            const size_t idx =
                tui_find_id(tui_cache_peek(&v->cache, TUI_WEB_ARTIST_ALBUMS, nav->open_id[0]), nav->open_id[1]);

            if (idx != TUI_IDX_NONE) {
                nav->open_idx[1] = idx;
                nav->cur[2][TUI_FOCUS_LEFT].selected = idx;
                nav->cur[1][TUI_FOCUS_RIGHT].selected = idx + 1U;
            }
        }
        tui_fix_scroll(v, k_library_sections[k], TUI_FOCUS_LEFT);
    }
}

/** Puts the right cursor on the wanted track or episode as soon as its list holds it; gives up when it cannot. */
static void tui_apply_want(tui_views_t *v)
{
    size_t k;

    for (k = 0U; k < 3U; ++k) {
        const tui_section_t section = k_library_sections[k];
        tui_nav_t *nav = tui_nav_mut(v, section);
        tui_panel_desc_t desc;
        const tui_dataset_t *ds;
        size_t idx;

        if (nav->want_id[0] == '\0') {
            continue;
        }
        if (nav->level < 2U || !tui_views_panel(v, section, TUI_FOCUS_RIGHT, &desc) ||
            (desc.kind != TUI_WEB_ALBUM_TRACKS && desc.kind != TUI_WEB_SHOW_EPISODES && desc.kind != TUI_WEB_PLAYLIST_ITEMS)) {
            nav->want_id[0] = '\0';
            continue;
        }
        ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
        if (ds == NULL) {
            continue;
        }
        idx = tui_find_id(ds, nav->want_id);
        if (idx != TUI_IDX_NONE) {
            nav->cur[nav->level - 1U][TUI_FOCUS_RIGHT].selected = idx + (desc.play_all ? 1U : 0U);
            nav->want_id[0] = '\0';
            tui_fix_scroll(v, section, TUI_FOCUS_RIGHT);
        } else if (ds->state == TUI_DS_ERROR ||
                   (ds->state == TUI_DS_READY && (!ds->has_next || ds->count >= TUI_WANT_MAX_ITEMS))) {
            nav->want_id[0] = '\0';
        }
    }
}

/**
 * The list changed on Spotify while it was being downloaded (or since the copy on disk was made): what is here
 * cannot be trusted to be one list, so it is dropped and downloaded again from the start, at most
 * TUI_LIST_MAX_RESTARTS times; then the panel says so. The copy on disk is not touched: the first page of the new
 * download replaces it (a forced reload keeps it until the new list is whole).
 */
static void tui_list_restart(tui_views_t *v, tui_dataset_t *ds)
{
    ds->count = 0U;
    ds->has_next = false;
    ds->truncated = false;
    ds->has_total = false;
    ds->total = 0U;
    ds->next_offset = 0U;
    ds->fetched_s = 0;
    ds->aged_ms = 0U;
    ds->stale = false;
    ds->loading_more = false;
    if (ds->restarts >= TUI_LIST_MAX_RESTARTS) {
        ds->state = TUI_DS_ERROR;
        (void)snprintf(ds->error, sizeof(ds->error), "%s",
                       "The list kept changing on Spotify while it was loading. Try again in a moment.");
        return;
    }
    ++ds->restarts;
    ds->state = TUI_DS_LOADING;
    ds->error[0] = '\0';
    if (!tui_post_page(v, ds)) {
        ds->state = TUI_DS_ERROR;
        (void)snprintf(ds->error, sizeof(ds->error), "%s", "Too many pending requests.");
        return;
    }
    tui_set_notice(v, "The list changed on Spotify while it was loading: loading it again from the start.");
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
    if (res->kind == TUI_WEB_ARTIST_ALBUMS) {
        if (tui_web_result_page(res, &info, &items)) {
            ds->loaded_at_ms = now_ms;
            if (ds->fetched_s == 0) {
                ds->fetched_s = platform_unix_time_s();
            }
            tui_albums_page(v, ds, info, items);
        } else {
            tui_albums_fail(v, ds, res->error);
        }
        tui_resolve_open(v);
        tui_pump(v, section);
        return true;
    }
    if (tui_web_result_page(res, &info, &items)) { /* false for every failure */
        const bool first_page = (ds->state != TUI_DS_READY);

        if (tui_list_changed(ds, info)) {
            tui_list_restart(v, ds);
            tui_resolve_open(v);
            tui_pump(v, section);
            return true;
        }
        if (info->count > 0U && items != NULL && tui_dataset_append(ds, items, info->count) != 0) {
            ds->state = (ds->count == 0U) ? TUI_DS_ERROR : TUI_DS_READY;
            (void)snprintf(ds->error, sizeof(ds->error), "%s", "Out of memory.");
            return true;
        }
        if (first_page) {
            ds->loaded_at_ms = now_ms;
            ds->fetched_s = platform_unix_time_s();
        }
        if (info->offset == 0U) {
            ds->total = info->total; /* the base every later page of this download is compared with */
            ds->has_total = info->has_total;
        }
        ds->state = TUI_DS_READY;
        ds->error[0] = '\0';
        /* A page without items ends the list whatever it claims: no endless requests. */
        ds->has_next = info->has_next && info->count > 0U && ds->count < TUI_LIST_MAX_ITEMS;
        ds->truncated = info->has_next && !ds->has_next; /* Spotify has more than was taken: never "complete" */
        ds->next_offset = info->next_offset;
        tui_disk_save(v, ds);
    } else if ((res->http_status == 403L || res->http_status == 404L) && res->kind == TUI_WEB_PLAYLIST_ITEMS) {
        /* 403: another user's playlist (Development Mode); 404: usually a playlist made by Spotify. Either
         * way the items cannot be listed, but "Play all" still plays the playlist through Soloist. */
        ds->state = TUI_DS_READY;
        ds->play_only = true;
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
            if (!tui_disk_stale(v, ds, res->error, true)) {
                return true;
            }
            /* the copy is on screen: the opened entity and the wanted item are looked for in it, like in a page */
        }
        if (!ds->stale) {
            return true;
        }
    }
    tui_resolve_open(v);
    tui_apply_want(v);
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
    v->artists_sorted = true; /* A-Z from the start; `A` or `R` again brings back the order of the library */
    for (i = 0U; i < 4U; ++i) {
        v->nav[i].level = 1U;
        v->nav[i].open_idx[0] = TUI_IDX_NONE;
        v->nav[i].open_idx[1] = TUI_IDX_NONE;
    }
    /* The root lists are the local library: empty until tui_views_load_library(), and never fetched. */
    (void)tui_root_ensure(v, TUI_WEB_ARTISTS, now_ms);
    (void)tui_root_ensure(v, TUI_WEB_PLAYLISTS, now_ms);
    (void)tui_root_ensure(v, TUI_WEB_SHOWS, now_ms);
}

/** Brings one root list in line with `count` library entries (see tui_views_load_library()). */
static void tui_load_root(tui_views_t *v, tui_web_kind_t kind, const void *src, size_t count, uint64_t now_ms)
{
    tui_dataset_t *ds = tui_root_ensure(v, kind, now_ms);
    const size_t elem = tui_web_item_size(kind);
    const unsigned char *from_lib = (const unsigned char *)src;
    size_t known;
    size_t i;

    if (ds == NULL || elem == 0U) {
        return;
    }
    /* Entries already shown are refreshed where they stand (the artists may have been sorted: `orig` is the
     * library position of each). Adds append and removals go through tui_views_remove_root_item(), which keeps
     * `orig` in step, so those positions still hold. */
    known = (ds->count < count) ? ds->count : count;
    for (i = 0U; i < known; ++i) {
        const size_t at = (kind == TUI_WEB_ARTISTS && ds->orig != NULL) ? ds->orig[i] : i;

        if (at < count) {
            memcpy(ds->items + i * elem, from_lib + at * elem, elem);
        }
    }
    if (count > ds->count) {
        (void)tui_dataset_append(ds, from_lib + ds->count * elem, count - ds->count);
    }
    ds->state = TUI_DS_READY;
    ds->has_next = false;
    ds->inflight_id = 0U;
    ds->error[0] = '\0';
}

void tui_views_load_library(tui_views_t *v, const library_store_t *lib, uint64_t now_ms)
{
    unsigned s;

    tui_load_root(v, TUI_WEB_ARTISTS, lib->artists, lib->artist_count, now_ms);
    tui_load_root(v, TUI_WEB_PLAYLISTS, lib->playlists, lib->playlist_count, now_ms);
    tui_load_root(v, TUI_WEB_SHOWS, lib->podcasts, lib->podcast_count, now_ms);
    tui_views_index_drop(v);
    if (v->artists_sorted) {
        tui_artists_reorder(v); /* new artists take their place; every cursor follows its artist */
    }
    tui_resolve_open(v); /* an entity opened from the search may be in the library now */
    for (s = 0U; s < 4U; ++s) {
        tui_fix_scroll(v, (tui_section_t)s, TUI_FOCUS_LEFT);
        tui_fix_scroll(v, (tui_section_t)s, TUI_FOCUS_RIGHT);
    }
}

/* ------------------------------------------------- editing the local library */

/** The navigation states that point into the root list of `section` (Artists and Radio share one). */
static unsigned tui_root_navs(tui_section_t section, unsigned out[2])
{
    if (section == TUI_SECTION_ARTISTS) {
        out[0] = 0U;
        out[1] = 3U;
        return 2U;
    }
    out[0] = (unsigned)section;
    return 1U;
}

bool tui_views_root_selection(const tui_views_t *v, tui_section_t section, tui_focus_t focus, size_t *index, char *id,
                              size_t id_cap, char *name, size_t name_cap)
{
    const tui_nav_t *nav;
    const tui_dataset_t *ds;
    const unsigned char *item;
    size_t idx;

    if (section != TUI_SECTION_ARTISTS && section != TUI_SECTION_PLAYLISTS && section != TUI_SECTION_PODCASTS) {
        return false;
    }
    nav = &v->nav[section];
    if (!(nav->level == 1U || (nav->level == 2U && focus == TUI_FOCUS_LEFT))) {
        return false; /* the right panel of level 2 and level 3 show the contents of an entity, not the library */
    }
    ds = tui_cache_peek(&v->cache, tui_root_kind(section), "");
    if (ds == NULL || ds->count == 0U) {
        return false;
    }
    idx = nav->cur[nav->level - 1U][(nav->level == 1U) ? TUI_FOCUS_LEFT : focus].selected;
    if (idx >= ds->count) {
        idx = ds->count - 1U;
    }
    item = ds->items + idx * tui_web_item_size(ds->kind);
    if (index != NULL) {
        *index = idx;
    }
    (void)snprintf(id, id_cap, "%s", tui_item_id(ds->kind, item));
    (void)snprintf(name, name_cap, "%s", tui_panels_item_name(ds->kind, item));
    return true;
}

bool tui_views_find_root(const tui_views_t *v, tui_section_t section, const char *id, size_t *index)
{
    const tui_dataset_t *ds;
    size_t elem;
    size_t i;

    if (section != TUI_SECTION_ARTISTS && section != TUI_SECTION_PLAYLISTS && section != TUI_SECTION_PODCASTS) {
        return false;
    }
    ds = tui_cache_peek(&v->cache, tui_root_kind(section), "");
    if (ds == NULL) {
        return false;
    }
    elem = tui_web_item_size(ds->kind);
    for (i = 0U; i < ds->count; ++i) {
        if (strcmp(tui_item_id(ds->kind, ds->items + i * elem), id) == 0) {
            *index = i;
            return true;
        }
    }
    return false;
}

bool tui_views_select_root_id(tui_views_t *v, tui_section_t section, const char *id)
{
    tui_nav_t *nav;
    size_t i;
    unsigned panel;

    if (!tui_views_find_root(v, section, id, &i)) {
        return false;
    }
    nav = &v->nav[section];
    if (nav->level != 1U) {
        return false;
    }
    for (panel = 0U; panel < 2U; ++panel) { /* both panels show the list: one selection, in the middle when it can */
        const size_t half = tui_views_viewport_lines(v, section, (tui_focus_t)panel) / 2U;

        nav->cur[0][panel].selected = i;
        nav->cur[0][panel].scroll_top = (i > half) ? i - half : 0U;
        tui_fix_scroll(v, section, (tui_focus_t)panel);
    }
    return true;
}

/** A cursor keeps its row (it now shows the next entry) and never leaves the list. */
static void tui_clamp_cursor(size_t *selected, size_t count)
{
    if (count == 0U) {
        *selected = 0U;
    } else if (*selected >= count) {
        *selected = count - 1U;
    }
}

/** An index into the list that lost entry `removed`: later ones shift down, the removed one is gone. */
static void tui_shift_index(size_t *idx, size_t removed)
{
    if (*idx == TUI_IDX_NONE) {
        return;
    }
    if (*idx == removed) {
        *idx = TUI_IDX_NONE;
    } else if (*idx > removed) {
        --*idx;
    }
}

/** A cursor on an entry after the removed one follows its entry; one on the removed row now shows the next one. */
static void tui_shift_cursor(tui_cursor_t *cur, size_t removed)
{
    if (cur->selected > removed) {
        --cur->selected;
    }
    if (cur->scroll_top > removed) {
        --cur->scroll_top;
    }
}

bool tui_views_remove_root_item(tui_views_t *v, tui_section_t section, size_t index, tui_focus_t *focus)
{
    tui_dataset_t *ds;
    unsigned navs[2];
    unsigned count_navs;
    unsigned n;
    size_t elem;
    size_t left;
    char id[SPOTIFY_ID_CAP];

    if (section != TUI_SECTION_ARTISTS && section != TUI_SECTION_PLAYLISTS && section != TUI_SECTION_PODCASTS) {
        return false;
    }
    ds = tui_cache_peek(&v->cache, tui_root_kind(section), "");
    if (ds == NULL || index >= ds->count) {
        return false;
    }
    tui_views_index_drop(v);
    elem = tui_web_item_size(ds->kind);
    (void)snprintf(id, sizeof(id), "%s", tui_item_id(ds->kind, ds->items + index * elem));
    left = ds->count - index - 1U;
    memmove(ds->items + index * elem, ds->items + (index + 1U) * elem, left * elem);
    if (ds->orig != NULL) { /* the library positions of the entries after the removed one move down with them */
        const uint32_t removed = ds->orig[index];
        size_t j;

        memmove(&ds->orig[index], &ds->orig[index + 1U], left * sizeof(ds->orig[0]));
        for (j = 0U; j < ds->count - 1U; ++j) {
            if (ds->orig[j] > removed) {
                --ds->orig[j];
            }
        }
    }
    --ds->count;

    count_navs = tui_root_navs(section, navs);
    for (n = 0U; n < count_navs; ++n) {
        tui_nav_t *nav = &v->nav[navs[n]];

        tui_shift_cursor(&nav->cur[0][TUI_FOCUS_LEFT], index);
        tui_shift_cursor(&nav->cur[0][TUI_FOCUS_RIGHT], index);
        tui_shift_cursor(&nav->cur[1][TUI_FOCUS_LEFT], index);
        tui_clamp_cursor(&nav->cur[0][TUI_FOCUS_LEFT].selected, ds->count);
        tui_clamp_cursor(&nav->cur[0][TUI_FOCUS_RIGHT].selected, ds->count);
        if (nav->level >= 2U && strcmp(nav->open_id[0], id) == 0) {
            /* The entity being looked at is gone: back to the list, on the entry that took its place. */
            nav->cur[0][TUI_FOCUS_LEFT].selected = nav->cur[1][TUI_FOCUS_LEFT].selected;
            nav->cur[0][TUI_FOCUS_RIGHT].selected = nav->cur[1][TUI_FOCUS_LEFT].selected;
            tui_clamp_cursor(&nav->cur[0][TUI_FOCUS_LEFT].selected, ds->count);
            tui_clamp_cursor(&nav->cur[0][TUI_FOCUS_RIGHT].selected, ds->count);
            nav->level = 1U;
            nav->open_idx[0] = TUI_IDX_NONE;
            nav->open_idx[1] = TUI_IDX_NONE;
            nav->open_id[0][0] = '\0';
            nav->open_id[1][0] = '\0';
            nav->open_name[0][0] = '\0';
            nav->open_name[1][0] = '\0';
            nav->open_restricted = false;
            if (focus != NULL && section == (tui_section_t)navs[n]) {
                *focus = TUI_FOCUS_LEFT;
            }
        } else {
            tui_shift_index(&nav->open_idx[0], index);
        }
        nav->want_id[0] = '\0';
        tui_clamp_cursor(&nav->cur[1][TUI_FOCUS_LEFT].selected, ds->count);
    }
    if (section == TUI_SECTION_ARTISTS && strcmp(v->radio_id, id) == 0) {
        v->radio_id[0] = '\0'; /* Soloist goes on playing it; only the mark in the list goes */
        v->radio_name[0] = '\0';
    }
    for (n = 0U; n < count_navs; ++n) {
        tui_fix_scroll(v, (tui_section_t)navs[n], TUI_FOCUS_LEFT);
        tui_fix_scroll(v, (tui_section_t)navs[n], TUI_FOCUS_RIGHT);
    }
    return true;
}

bool tui_views_refresh(tui_views_t *v, tui_section_t section, uint64_t now_ms)
{
    tui_nav_t *nav = tui_nav_mut(v, section);
    tui_panel_desc_t desc;
    const tui_dataset_t *ds;

    if (nav == NULL) {
        return false;
    }
    if (!tui_views_panel(v, section, TUI_FOCUS_RIGHT, &desc) || !web_cache_kind_ok(desc.kind)) {
        tui_set_notice(v, "Nothing to reload here. Press Y to sync the library.");
        return true;
    }
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
    if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && (nav->open_restricted || (ds != NULL && ds->play_only))) {
        tui_set_notice(v, "The items of this playlist cannot be listed.");
        return true;
    }
    if (ds != NULL && ds->inflight_id != 0U) {
        tui_set_notice(v, "This list is still loading.");
        return true;
    }
    if (desc.kind == TUI_WEB_ARTIST_ALBUMS && ds != NULL && ds->state == TUI_DS_READY && ds->count > 0U) {
        /* the albums take minutes: the list on screen stays until the new one is whole */
        (void)tui_albums_reload(v, tui_cache_get(&v->cache, desc.kind, desc.id));
    } else {
        (void)tui_ensure_ex(v, desc.kind, desc.id, now_ms, true);
    }
    nav->cur[nav->level - 1U][TUI_FOCUS_RIGHT] = (tui_cursor_t){0U, 0U};
    tui_pump(v, section);
    return true;
}

void tui_views_free(tui_views_t *v)
{
    tui_cache_free(&v->cache);
    li_index_free(&v->index);
    v->outbox_count = 0U;
}

bool tui_views_index_ready(const tui_views_t *v)
{
    return li_index_ready(&v->index);
}

void tui_views_index_drop(tui_views_t *v)
{
    if (v->index_held) {
        v->index_stale = true; /* the popup searches it: it goes when the popup closes */
        return;
    }
    li_index_free(&v->index);
}

void tui_views_index_hold(tui_views_t *v, bool hold)
{
    v->index_held = hold;
    if (!hold && v->index_stale) {
        v->index_stale = false;
        li_index_free(&v->index);
    }
}

bool tui_views_index_build(tui_views_t *v)
{
    const tui_dataset_t *artists = tui_cache_peek(&v->cache, TUI_WEB_ARTISTS, "");
    const tui_dataset_t *playlists = tui_cache_peek(&v->cache, TUI_WEB_PLAYLISTS, "");
    const tui_dataset_t *shows = tui_cache_peek(&v->cache, TUI_WEB_SHOWS, "");
    library_store_t lib; /* a read-only view of the three root lists: they are the library */

    memset(&lib, 0, sizeof(lib));
    if (artists != NULL) {
        lib.artists = (spotify_artist_t *)(void *)artists->items;
        lib.artist_count = artists->count;
    }
    if (playlists != NULL) {
        lib.playlists = (spotify_playlist_t *)(void *)playlists->items;
        lib.playlist_count = playlists->count;
    }
    if (shows != NULL) {
        lib.podcasts = (spotify_show_t *)(void *)shows->items;
        lib.podcast_count = shows->count;
    }
    v->index_stale = false; /* what is on disk now is what goes in */
    return li_index_build(&v->index, &lib, v->cache_dir);
}

void tui_views_resize(tui_views_t *v, tui_section_t section, unsigned cols, unsigned rows)
{
    v->cols = cols;
    v->rows = rows;
    tui_pump(v, section);
}

bool tui_views_select_section(tui_views_t *v, tui_section_t section, uint64_t now_ms)
{
    tui_nav_t *nav = tui_nav_mut(v, section);

    if (nav == NULL) {
        return true;
    }
    nav->level = 1U;
    nav->want_id[0] = '\0';
    (void)tui_ensure(v, tui_root_kind(section), "", now_ms);
    tui_pump(v, section);
    return true;
}

bool tui_views_move(tui_views_t *v, tui_section_t section, tui_focus_t focus, tui_move_t move)
{
    tui_nav_t *nav = tui_nav_mut(v, section);
    tui_panel_desc_t desc;
    const tui_dataset_t *ds;
    tui_geom_t g;
    tui_cursor_t *cur;
    tui_cursor_t before;
    const size_t rows = tui_views_rows(v, section, focus);
    size_t sel;
    size_t page = 1U;

    if (nav == NULL || rows == 0U || !tui_views_panel(v, section, focus, &desc)) {
        return false;
    }
    ds = tui_cache_peek(&v->cache, desc.kind, desc.id);
    cur = &nav->cur[nav->level - 1U][focus];
    before = *cur;
    if (focus == TUI_FOCUS_RIGHT) {
        nav->want_id[0] = '\0'; /* the user took over the cursor: it must not jump later */
    }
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
    if (nav->level == 1U) { /* both panels show the same list: one selection (so one test below is enough) */
        nav->cur[0][1 - (int)focus].selected = sel;
        tui_fix_scroll(v, section, (tui_focus_t)(1 - (int)focus));
    }
    tui_fix_scroll(v, section, focus);
    tui_pump(v, section);
    return cur->selected != before.selected || cur->scroll_top != before.scroll_top;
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
    nav->want_id[0] = '\0';
    /* get, not peek: the list stays on screen (the left panel of level 3), so the list opened from it
     * must never push it out of the cache as the least recently used one. */
    ds = tui_cache_get(&v->cache, desc.kind, desc.id);
    first = (*focus == TUI_FOCUS_RIGHT && desc.play_all) ? 1U : 0U;

    /* "Play all" needs no data at all. */
    if (first == 1U && cur->selected == 0U) {
        if (!tui_build_uri(out_uri, uri_cap, desc.play_type, desc.play_id)) {
            return false;
        }
        return true;
    }
    if (desc.kind == TUI_WEB_PLAYLIST_ITEMS && (nav->open_restricted || (ds != NULL && ds->play_only))) {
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
        if (tui_views_albums_busy(v, a->id)) { /* one artist at a time: the level does not change */
            return false;
        }
        tui_copy_entity(nav, 0U, a->id, a->name, idx);
        tui_open_level2(nav, from_level1, idx);
        *focus = TUI_FOCUS_RIGHT;
        (void)tui_ensure_artist(v, a->id, a->name, now_ms);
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
    tui_pump(v, section);
    return false;
}

bool tui_views_back(tui_views_t *v, tui_section_t section, tui_focus_t *focus)
{
    tui_nav_t *nav = tui_nav_mut(v, section);

    if (nav == NULL || nav->level <= 1U) {
        return false;
    }
    nav->want_id[0] = '\0';
    /* An entity opened from the search may not be in its list: the cursor then stays where it is. */
    if (nav->level == 3U) { /* the left panel goes back from the albums to the artists */
        nav->level = 2U;
        if (nav->open_idx[0] != TUI_IDX_NONE) {
            nav->cur[1][TUI_FOCUS_LEFT].selected = nav->open_idx[0];
        }
        if (nav->open_idx[1] != TUI_IDX_NONE) {
            nav->cur[1][TUI_FOCUS_RIGHT].selected = nav->open_idx[1] + 1U; /* row 0 is "Play all" */
        }
        *focus = TUI_FOCUS_RIGHT;
    } else {
        nav->level = 1U;
        if (nav->open_idx[0] != TUI_IDX_NONE) {
            nav->cur[0][TUI_FOCUS_LEFT].selected = nav->open_idx[0];
            nav->cur[0][TUI_FOCUS_RIGHT].selected = nav->open_idx[0];
        }
        *focus = TUI_FOCUS_LEFT;
    }
    tui_pump(v, section);
    return true;
}

/* ------------------------------------------------------------- open from elsewhere */

/** Level 2 of a section for an entity that may not be in the list on the left. */
static void tui_open_external_level2(tui_nav_t *nav, size_t idx)
{
    if (idx != TUI_IDX_NONE) {
        nav->cur[1][TUI_FOCUS_LEFT] = (tui_cursor_t){idx, nav->cur[0][TUI_FOCUS_LEFT].scroll_top};
    } else {
        nav->cur[1][TUI_FOCUS_LEFT] = nav->cur[0][TUI_FOCUS_LEFT]; /* nothing to highlight: the list stays as it was */
    }
    nav->cur[1][TUI_FOCUS_RIGHT] = (tui_cursor_t){0U, 0U};
    nav->level = 2U;
}

tui_section_t tui_views_open(tui_views_t *v, const tui_open_target_t *target, tui_focus_t *focus, uint64_t now_ms)
{
    tui_section_t section = TUI_SECTION_ARTISTS;
    tui_nav_t *nav;
    size_t idx;

    switch (target->kind) {
    case TUI_OPEN_PLAYLIST:
        section = TUI_SECTION_PLAYLISTS;
        break;
    case TUI_OPEN_SHOW:
        section = TUI_SECTION_PODCASTS;
        break;
    case TUI_OPEN_ARTIST:
    case TUI_OPEN_ALBUM:
    default:
        break;
    }
    nav = tui_nav_mut(v, section);
    v->open_any_age = target->local;
    (void)tui_ensure(v, tui_root_kind(section), "", now_ms);
    nav->open_restricted = (target->kind == TUI_OPEN_PLAYLIST) && target->restricted;
    (void)snprintf(nav->want_id, sizeof(nav->want_id), "%s", target->want_id);

    if (target->kind == TUI_OPEN_ALBUM) {
        const size_t artist_idx = tui_find_id(tui_cache_peek(&v->cache, TUI_WEB_ARTISTS, ""), target->artist_id);
        const size_t album_idx = tui_find_id(tui_cache_peek(&v->cache, TUI_WEB_ARTIST_ALBUMS, target->artist_id), target->id);

        tui_copy_entity(nav, 0U, target->artist_id, target->artist_name, artist_idx);
        tui_copy_entity(nav, 1U, target->id, target->name, album_idx);
        tui_open_external_level2(nav, artist_idx);
        nav->cur[1][TUI_FOCUS_RIGHT].selected = (album_idx != TUI_IDX_NONE) ? album_idx + 1U : 0U;
        nav->cur[2][TUI_FOCUS_LEFT] = (tui_cursor_t){(album_idx != TUI_IDX_NONE) ? album_idx : 0U, 0U};
        nav->cur[2][TUI_FOCUS_RIGHT] = (tui_cursor_t){0U, 0U};
        nav->level = 3U;
        (void)tui_ensure_artist(v, target->artist_id, target->artist_name, now_ms);
        (void)tui_ensure(v, TUI_WEB_ALBUM_TRACKS, target->id, now_ms);
    } else {
        idx = tui_find_id(tui_cache_peek(&v->cache, tui_root_kind(section), ""), target->id);
        tui_copy_entity(nav, 0U, target->id, target->name, idx);
        tui_open_external_level2(nav, idx);
        if (target->kind == TUI_OPEN_ARTIST) {
            (void)tui_ensure_artist(v, target->id, target->name, now_ms);
        } else if (target->kind == TUI_OPEN_SHOW) {
            (void)tui_ensure(v, TUI_WEB_SHOW_EPISODES, target->id, now_ms);
        } else if (!nav->open_restricted) {
            (void)tui_ensure(v, TUI_WEB_PLAYLIST_ITEMS, target->id, now_ms);
        }
    }
    v->open_any_age = false;
    *focus = TUI_FOCUS_RIGHT;
    tui_resolve_open(v); /* a list read from disk is there at once: the entity may be in it */
    tui_apply_want(v);
    tui_pump(v, section);
    return section;
}
