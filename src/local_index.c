/** @file local_index.c
 *  @brief The index of the local search (see local_index.h).
 */

#include "local_index.h"

#include "platform_tui.h"
#include "web_cache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LI_FLAG_APPEARS_ON 1U
#define LI_FLAG_RESTRICTED 2U
/** Ranks of the results: [starts with the first word | contains it] x [type]. */
#define LI_RANKS (2U * (unsigned)LI_TYPE_COUNT)
#define LI_MAX_HITS_CAP 4096U
#define LI_SEP " / "

/* --------------------------------------------------------------------- fold */

/* Latin-1 Supplement and Latin Extended-A letters with their plain look-alike. Every replacement is at most as long
 * as the UTF-8 letter it replaces (two bytes for all of them), so folding never grows a text. */
static const struct {
    uint32_t lo;
    uint32_t hi;
    const char *plain;
} k_fold[] = {
    {0xC0U, 0xC5U, "a"},  {0xC6U, 0xC6U, "ae"}, {0xC7U, 0xC7U, "c"},  {0xC8U, 0xCBU, "e"},  {0xCCU, 0xCFU, "i"},
    {0xD0U, 0xD0U, "d"},  {0xD1U, 0xD1U, "n"},  {0xD2U, 0xD6U, "o"},  {0xD8U, 0xD8U, "o"},  {0xD9U, 0xDCU, "u"},
    {0xDDU, 0xDDU, "y"},  {0xDEU, 0xDEU, "th"}, {0xDFU, 0xDFU, "ss"}, {0xE0U, 0xE5U, "a"},  {0xE6U, 0xE6U, "ae"},
    {0xE7U, 0xE7U, "c"},  {0xE8U, 0xEBU, "e"},  {0xECU, 0xEFU, "i"},  {0xF0U, 0xF0U, "d"},  {0xF1U, 0xF1U, "n"},
    {0xF2U, 0xF6U, "o"},  {0xF8U, 0xF8U, "o"},  {0xF9U, 0xFCU, "u"},  {0xFDU, 0xFDU, "y"},  {0xFEU, 0xFEU, "th"},
    {0xFFU, 0xFFU, "y"},  {0x100U, 0x105U, "a"}, {0x106U, 0x10DU, "c"}, {0x10EU, 0x111U, "d"}, {0x112U, 0x11BU, "e"},
    {0x11CU, 0x123U, "g"}, {0x124U, 0x127U, "h"}, {0x128U, 0x131U, "i"}, {0x132U, 0x133U, "ij"}, {0x134U, 0x135U, "j"},
    {0x136U, 0x138U, "k"}, {0x139U, 0x142U, "l"}, {0x143U, 0x14BU, "n"}, {0x14CU, 0x151U, "o"}, {0x152U, 0x153U, "oe"},
    {0x154U, 0x159U, "r"}, {0x15AU, 0x161U, "s"}, {0x162U, 0x167U, "t"}, {0x168U, 0x173U, "u"}, {0x174U, 0x175U, "w"},
    {0x176U, 0x178U, "y"}, {0x179U, 0x17EU, "z"}, {0x17FU, 0x17FU, "s"},
};

/** Appends `n` bytes when they fit with the terminator; `*used` grows. False when they do not (the text ends there). */
static bool li_emit(char *out, size_t cap, size_t *used, const char *bytes, size_t n)
{
    if (*used + n >= cap) {
        return false;
    }
    memcpy(out + *used, bytes, n);
    *used += n;
    return true;
}

size_t li_fold(const char *in, char *out, size_t cap)
{
    size_t used = 0U;
    size_t left;

    if (out == NULL || cap == 0U) {
        return 0U;
    }
    out[0] = '\0';
    if (in == NULL) {
        return 0U;
    }
    left = strlen(in);
    while (left > 0U) {
        const unsigned char c = (unsigned char)*in;
        uint32_t cp = 0U;
        int n;
        char bytes[4];
        size_t k;
        size_t enc;

        if (c < 0x80U) {
            const char lower = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : (char)c;

            if (!li_emit(out, cap, &used, &lower, 1U)) {
                break;
            }
            ++in;
            --left;
            continue;
        }
        n = platform_utf8_decode((const uint8_t *)in, left, &cp);
        if (n <= 0) { /* a stray byte: dropped (the texts are sanitised already, this is only a guard) */
            ++in;
            --left;
            continue;
        }
        in += n;
        left -= (size_t)n;
        if (cp >= 0x300U && cp <= 0x36FU) {
            continue; /* a combining mark: the letter before it is the letter */
        }
        if (cp >= 0xC0U && cp <= 0x17FU) {
            for (k = 0U; k < sizeof(k_fold) / sizeof(k_fold[0]); ++k) {
                if (cp >= k_fold[k].lo && cp <= k_fold[k].hi) {
                    break;
                }
            }
            if (k < sizeof(k_fold) / sizeof(k_fold[0])) {
                if (!li_emit(out, cap, &used, k_fold[k].plain, strlen(k_fold[k].plain))) {
                    break;
                }
                continue;
            }
        } else if (cp >= 0x391U && cp <= 0x3A9U) {
            cp += 0x20U; /* Greek capitals */
        } else if (cp >= 0x410U && cp <= 0x42FU) {
            cp += 0x20U; /* Cyrillic capitals */
        } else if (cp >= 0x400U && cp <= 0x40FU) {
            cp += 0x50U;
        }
        enc = platform_utf8_encode(cp, bytes);
        if (enc > 0U && !li_emit(out, cap, &used, bytes, enc)) {
            break;
        }
    }
    out[used] = '\0';
    return used;
}

const char *li_type_label(li_type_t type)
{
    static const char *const k_labels[LI_TYPE_COUNT] = {"Artist", "Album", "Playlist", "Podcast", "Track", "Episode"};

    return ((unsigned)type < (unsigned)LI_TYPE_COUNT) ? k_labels[type] : "";
}

/* -------------------------------------------------------------------- index */

void li_index_free(li_index_t *idx)
{
    if (idx == NULL) {
        return;
    }
    free(idx->entries);
    free(idx->pool);
    memset(idx, 0, sizeof(*idx));
}

bool li_index_ready(const li_index_t *idx)
{
    return idx != NULL && idx->built;
}

/** Makes room for `extra` more bytes of text. Offsets are 32 bits: more than that is "not everything fitted". */
static bool li_pool_reserve(li_index_t *idx, size_t extra)
{
    size_t need;
    size_t cap;
    char *grown;

    if (idx->pool == NULL) {
        idx->pool = (char *)calloc(1U, 4096U); /* byte 0 is the empty string every unset offset points at */
        if (idx->pool == NULL) {
            return false;
        }
        idx->pool_cap = 4096U;
        idx->pool_len = 1U;
    }
    if (extra > (size_t)UINT32_MAX || idx->pool_len > (size_t)UINT32_MAX - extra) {
        return false;
    }
    need = idx->pool_len + extra;
    if (need <= idx->pool_cap) {
        return true;
    }
    cap = idx->pool_cap;
    while (cap < need) {
        cap = (cap > (size_t)UINT32_MAX / 2U) ? (size_t)UINT32_MAX : cap * 2U;
    }
    grown = (char *)realloc(idx->pool, cap);
    if (grown == NULL) {
        return false;
    }
    idx->pool = grown;
    idx->pool_cap = cap;
    return true;
}

/** Copies `s` into the pool. An empty text is offset 0. */
static bool li_pool_add(li_index_t *idx, const char *s, uint32_t *off)
{
    const size_t len = (s != NULL) ? strlen(s) : 0U;

    if (len == 0U) {
        *off = 0U;
        return true;
    }
    if (!li_pool_reserve(idx, len + 1U)) {
        return false;
    }
    memcpy(idx->pool + idx->pool_len, s, len + 1U);
    *off = (uint32_t)idx->pool_len;
    idx->pool_len += len + 1U;
    return true;
}

/** One entry. On failure nothing is kept and the index is marked partial. */
static bool li_add(li_index_t *idx, li_type_t type, li_place_t place, unsigned flags, const char *name,
                   const char *context, const char *id, const char *parent_id, const char *parent_name,
                   const char *artist_id, const char *artist_name)
{
    char text[SPOTIFY_NAME_CAP + 1U + LI_CONTEXT_CAP];
    li_entry_t e;
    const size_t keep_pool = (idx->pool != NULL) ? idx->pool_len : 0U;
    size_t used;

    memset(&e, 0, sizeof(e));
    e.type = (uint8_t)type;
    e.place = (uint8_t)place;
    e.flags = (uint8_t)flags;
    used = li_fold(name, text, SPOTIFY_NAME_CAP);
    text[used++] = ' ';
    (void)li_fold(context, text + used, sizeof(text) - used);
    if (!li_pool_add(idx, name, &e.name) || !li_pool_add(idx, context, &e.context) || !li_pool_add(idx, text, &e.fold) ||
        !li_pool_add(idx, id, &e.id) || !li_pool_add(idx, parent_id, &e.parent_id) ||
        !li_pool_add(idx, parent_name, &e.parent_name) || !li_pool_add(idx, artist_id, &e.artist_id) ||
        !li_pool_add(idx, artist_name, &e.artist_name)) {
        goto fail;
    }
    if (idx->count == idx->capacity) {
        const size_t new_cap = (idx->capacity == 0U) ? 1024U : idx->capacity * 2U;
        li_entry_t *grown;

        if (new_cap > SIZE_MAX / sizeof(*grown)) {
            goto fail;
        }
        grown = (li_entry_t *)realloc(idx->entries, new_cap * sizeof(*grown));
        if (grown == NULL) {
            goto fail;
        }
        idx->entries = grown;
        idx->capacity = new_cap;
    }
    idx->entries[idx->count++] = e;
    return true;

fail:
    if (idx->pool != NULL) {
        idx->pool_len = keep_pool; /* the texts of the entry that did not make it */
    }
    idx->truncated = true;
    return false;
}

/** `a / b`, either of them may be empty. */
static void li_join(char *out, size_t cap, const char *a, const char *b)
{
    const bool has_a = (a != NULL && a[0] != '\0');
    const bool has_b = (b != NULL && b[0] != '\0');

    (void)snprintf(out, cap, "%s%s%s", has_a ? a : "", (has_a && has_b) ? LI_SEP : "", has_b ? b : "");
}

/* ----------------------------------------------------------------- the library */

static const char *li_artist_name(const library_store_t *lib, const char *id)
{
    size_t i;

    for (i = 0U; lib != NULL && i < lib->artist_count; ++i) {
        if (strcmp(lib->artists[i].id, id) == 0) {
            return lib->artists[i].name;
        }
    }
    return "";
}

static const char *li_playlist_name(const library_store_t *lib, const char *id)
{
    size_t i;

    for (i = 0U; lib != NULL && i < lib->playlist_count; ++i) {
        if (strcmp(lib->playlists[i].id, id) == 0) {
            return lib->playlists[i].name;
        }
    }
    return "";
}

static const char *li_show_name(const library_store_t *lib, const char *id)
{
    size_t i;

    for (i = 0U; lib != NULL && i < lib->podcast_count; ++i) {
        if (strcmp(lib->podcasts[i].id, id) == 0) {
            return lib->podcasts[i].name;
        }
    }
    return "";
}

static bool li_add_library(li_index_t *idx, const library_store_t *lib)
{
    size_t i;

    for (i = 0U; lib != NULL && i < lib->artist_count; ++i) {
        const spotify_artist_t *a = &lib->artists[i];

        if (!li_add(idx, LI_ARTIST, LI_IN_LIBRARY, 0U, a->name, a->genres, a->id, "", "", "", "")) {
            return false;
        }
    }
    for (i = 0U; lib != NULL && i < lib->playlist_count; ++i) {
        const spotify_playlist_t *p = &lib->playlists[i];

        if (!li_add(idx, LI_PLAYLIST, LI_IN_LIBRARY, p->items_restricted ? LI_FLAG_RESTRICTED : 0U, p->name, p->owner,
                    p->id, "", "", "", "")) {
            return false;
        }
    }
    for (i = 0U; lib != NULL && i < lib->podcast_count; ++i) {
        const spotify_show_t *s = &lib->podcasts[i];

        if (!li_add(idx, LI_PODCAST, LI_IN_LIBRARY, 0U, s->name, "", s->id, "", "", "", "")) {
            return false;
        }
    }
    return true;
}

/* -------------------------------------------------------------- the saved lists */

typedef struct {
    tui_web_kind_t kind;
    char id[SPOTIFY_ID_CAP];
} li_file_t;

typedef struct {
    li_file_t *v;
    size_t n;
    size_t cap;
    bool failed;
} li_files_t;

static int li_collect(tui_web_kind_t kind, const char *id, void *ctx)
{
    li_files_t *files = (li_files_t *)ctx;

    if (files->n == files->cap) {
        const size_t new_cap = (files->cap == 0U) ? 64U : files->cap * 2U;
        li_file_t *grown = NULL;

        if (new_cap <= SIZE_MAX / sizeof(*grown)) {
            grown = (li_file_t *)realloc(files->v, new_cap * sizeof(*grown));
        }
        if (grown == NULL) {
            files->failed = true;
            return 1;
        }
        files->v = grown;
        files->cap = new_cap;
    }
    files->v[files->n].kind = kind;
    (void)snprintf(files->v[files->n].id, sizeof(files->v[files->n].id), "%s", id);
    ++files->n;
    return 0;
}

/** An album entry with the ids a track needs to find the artist it is saved under. */
typedef struct {
    char id[SPOTIFY_ID_CAP];
    uint8_t appears_on; /* the albums of the artist itself sort before the ones it only appears on */
    size_t entry;
} li_album_ref_t;

static int li_ref_cmp(const void *pa, const void *pb)
{
    const li_album_ref_t *a = (const li_album_ref_t *)pa;
    const li_album_ref_t *b = (const li_album_ref_t *)pb;
    const int c = strcmp(a->id, b->id);

    if (c != 0) {
        return c;
    }
    if (a->appears_on != b->appears_on) {
        return (a->appears_on < b->appears_on) ? -1 : 1;
    }
    return (a->entry < b->entry) ? -1 : (a->entry > b->entry) ? 1 : 0;
}

/** First reference with this id (own albums first), or NULL. */
static const li_album_ref_t *li_ref_find(const li_album_ref_t *refs, size_t n, const char *id)
{
    size_t lo = 0U;
    size_t hi = n;

    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2U;

        if (strcmp(refs[mid].id, id) < 0) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    return (lo < n && strcmp(refs[lo].id, id) == 0) ? &refs[lo] : NULL;
}

static bool li_load(const char *dir, tui_web_kind_t kind, const char *id, web_cache_list_t *l)
{
    bool existed = false;

    if (web_cache_load(dir, kind, id, l, &existed, NULL, 0U) != SPOTIFY_OK || !existed) {
        web_cache_list_free(l);
        return false;
    }
    return true;
}

static bool li_add_albums(li_index_t *idx, const library_store_t *lib, const char *file_artist, const web_cache_list_t *l)
{
    const spotify_album_t *albums = (const spotify_album_t *)l->items;
    const char *artist_name = li_artist_name(lib, file_artist);
    size_t i;

    /* An artist that is not in the library (opened from the search, or removed since) is named by its own albums. */
    for (i = 0U; artist_name[0] == '\0' && i < l->count; ++i) {
        if (strcmp(albums[i].artist_id, file_artist) == 0) {
            artist_name = albums[i].artist_name;
        }
    }
    for (i = 0U; i < l->count; ++i) {
        const spotify_album_t *a = &albums[i];
        char year[8];
        char first[LI_CONTEXT_CAP];
        char context[LI_CONTEXT_CAP];

        (void)snprintf(year, sizeof(year), "%.4s", a->release_date);
        li_join(first, sizeof(first), a->artists, year);
        if (a->appears_on && artist_name[0] != '\0') {
            (void)snprintf(context, sizeof(context), "%s (appears on %s)", first, artist_name);
        } else {
            (void)snprintf(context, sizeof(context), "%s", first);
        }
        if (!li_add(idx, LI_ALBUM, LI_IN_ARTIST, a->appears_on ? LI_FLAG_APPEARS_ON : 0U, a->name, context, a->id,
                    file_artist, artist_name, "", "")) {
            return false;
        }
    }
    return true;
}

static bool li_add_tracks(li_index_t *idx, const li_album_ref_t *ref, const char *album_id, const web_cache_list_t *l)
{
    const spotify_track_t *tracks = (const spotify_track_t *)l->items;
    const char *album_name = "";
    const char *artist_id = "";
    const char *artist_name = "";
    char name_copy[SPOTIFY_NAME_CAP];
    char artist_copy[SPOTIFY_ID_CAP];
    char artist_name_copy[SPOTIFY_NAME_CAP];
    size_t i;

    if (ref != NULL) { /* copies: adding to the pool may move it */
        const li_entry_t *e = &idx->entries[ref->entry];

        (void)snprintf(name_copy, sizeof(name_copy), "%s", idx->pool + e->name);
        (void)snprintf(artist_copy, sizeof(artist_copy), "%s", idx->pool + e->parent_id);
        (void)snprintf(artist_name_copy, sizeof(artist_name_copy), "%s", idx->pool + e->parent_name);
        album_name = name_copy;
        artist_id = artist_copy;
        artist_name = artist_name_copy;
    }
    for (i = 0U; i < l->count; ++i) {
        const spotify_track_t *t = &tracks[i];
        char context[LI_CONTEXT_CAP];

        li_join(context, sizeof(context), t->artists, album_name);
        if (!li_add(idx, LI_TRACK, LI_IN_ALBUM, 0U, t->name, context, t->id, album_id, album_name, artist_id,
                    artist_name)) {
            return false;
        }
    }
    return true;
}

static bool li_add_items(li_index_t *idx, const library_store_t *lib, const char *playlist_id, const web_cache_list_t *l)
{
    const spotify_playlist_item_t *items = (const spotify_playlist_item_t *)l->items;
    const char *playlist_name = li_playlist_name(lib, playlist_id);
    size_t i;

    for (i = 0U; i < l->count; ++i) {
        const spotify_playlist_item_t *it = &items[i];
        char context[LI_CONTEXT_CAP];
        li_type_t type;

        if (strcmp(it->item_type, "track") == 0) {
            type = LI_TRACK;
        } else if (strcmp(it->item_type, "episode") == 0) {
            type = LI_EPISODE;
        } else {
            continue; /* not something the TUI can play or show */
        }
        li_join(context, sizeof(context), it->subtitle, playlist_name);
        if (!li_add(idx, type, LI_IN_PLAYLIST, 0U, it->name, context, it->id, playlist_id, playlist_name, "", "")) {
            return false;
        }
    }
    return true;
}

static bool li_add_episodes(li_index_t *idx, const library_store_t *lib, const char *show_id, const web_cache_list_t *l)
{
    const spotify_episode_t *eps = (const spotify_episode_t *)l->items;
    const char *show_name = li_show_name(lib, show_id);
    size_t i;

    for (i = 0U; i < l->count; ++i) {
        char context[LI_CONTEXT_CAP];

        li_join(context, sizeof(context), show_name, eps[i].release_date);
        if (!li_add(idx, LI_EPISODE, LI_IN_SHOW, 0U, eps[i].name, context, eps[i].id, show_id, show_name, "", "")) {
            return false;
        }
    }
    return true;
}

bool li_index_build(li_index_t *idx, const library_store_t *lib, const char *cache_dir)
{
    static const tui_web_kind_t k_order[] = {TUI_WEB_ARTIST_ALBUMS, TUI_WEB_ALBUM_TRACKS, TUI_WEB_PLAYLIST_ITEMS,
                                             TUI_WEB_SHOW_EPISODES};
    li_files_t files = {NULL, 0U, 0U, false};
    li_album_ref_t *refs = NULL;
    size_t ref_count = 0U;
    size_t pass;
    size_t i;
    bool ok = true;

    if (idx == NULL) {
        return false;
    }
    li_index_free(idx);
    if (!li_pool_reserve(idx, 1U)) {
        ok = false;
        goto done;
    }
    (void)li_add_library(idx, lib); /* a failure marks the index partial, and the passes below stop */
    if (cache_dir != NULL && cache_dir[0] != '\0') {
        (void)web_cache_visit(cache_dir, li_collect, &files);
        if (files.failed) {
            idx->truncated = true;
        }
    }
    for (pass = 0U; pass < sizeof(k_order) / sizeof(k_order[0]) && !idx->truncated; ++pass) {
        if (pass == 1U) { /* the albums are all in: a track finds the artist its album is saved under */
            size_t n = 0U;

            for (i = 0U; i < idx->count; ++i) {
                n += (idx->entries[i].type == LI_ALBUM) ? 1U : 0U;
            }
            if (n > 0U) {
                refs = (li_album_ref_t *)malloc(n * sizeof(*refs));
                if (refs == NULL) {
                    idx->truncated = true;
                    break;
                }
                for (i = 0U; i < idx->count; ++i) {
                    if (idx->entries[i].type == LI_ALBUM) {
                        (void)snprintf(refs[ref_count].id, sizeof(refs[ref_count].id), "%s", idx->pool + idx->entries[i].id);
                        refs[ref_count].appears_on = (uint8_t)((idx->entries[i].flags & LI_FLAG_APPEARS_ON) != 0U);
                        refs[ref_count].entry = i;
                        ++ref_count;
                    }
                }
                qsort(refs, ref_count, sizeof(*refs), li_ref_cmp);
            }
        }
        for (i = 0U; i < files.n && !idx->truncated; ++i) {
            web_cache_list_t l;

            if (files.v[i].kind != k_order[pass] || !li_load(cache_dir, files.v[i].kind, files.v[i].id, &l)) {
                continue;
            }
            switch (files.v[i].kind) {
            case TUI_WEB_ARTIST_ALBUMS:
                (void)li_add_albums(idx, lib, files.v[i].id, &l);
                break;
            case TUI_WEB_ALBUM_TRACKS:
                (void)li_add_tracks(idx, li_ref_find(refs, ref_count, files.v[i].id), files.v[i].id, &l);
                break;
            case TUI_WEB_PLAYLIST_ITEMS:
                (void)li_add_items(idx, lib, files.v[i].id, &l);
                break;
            case TUI_WEB_SHOW_EPISODES:
                (void)li_add_episodes(idx, lib, files.v[i].id, &l);
                break;
            default:
                break;
            }
            web_cache_list_free(&l);
        }
    }

done:
    free(refs);
    free(files.v);
    if (ok) {
        idx->built = true;
    } else {
        li_index_free(idx);
    }
    return ok;
}

/* ------------------------------------------------------------------- search */

static void li_fill_hit(const li_index_t *idx, const li_entry_t *e, li_hit_t *h)
{
    memset(h, 0, sizeof(*h));
    h->type = (li_type_t)e->type;
    h->place = (li_place_t)e->place;
    h->appears_on = (e->flags & LI_FLAG_APPEARS_ON) != 0U;
    h->restricted = (e->flags & LI_FLAG_RESTRICTED) != 0U;
    (void)snprintf(h->name, sizeof(h->name), "%s", idx->pool + e->name);
    (void)snprintf(h->context, sizeof(h->context), "%s", idx->pool + e->context);
    (void)snprintf(h->id, sizeof(h->id), "%s", idx->pool + e->id);
    (void)snprintf(h->parent_id, sizeof(h->parent_id), "%s", idx->pool + e->parent_id);
    (void)snprintf(h->parent_name, sizeof(h->parent_name), "%s", idx->pool + e->parent_name);
    (void)snprintf(h->artist_id, sizeof(h->artist_id), "%s", idx->pool + e->artist_id);
    (void)snprintf(h->artist_name, sizeof(h->artist_name), "%s", idx->pool + e->artist_name);
}

size_t li_index_search(const li_index_t *idx, const char *query, li_hit_t *out, size_t max)
{
    char folded[SPOTIFY_SEARCH_QUERY_MAX + 1U];
    const char *words[LI_MAX_WORDS];
    size_t word_len[LI_MAX_WORDS];
    size_t nwords = 0U;
    size_t counts[LI_RANKS];
    size_t *buckets;
    size_t written = 0U;
    size_t i;
    unsigned rank;
    char *p;

    if (idx == NULL || !idx->built || query == NULL || out == NULL || max == 0U || max > LI_MAX_HITS_CAP) {
        return 0U;
    }
    (void)li_fold(query, folded, sizeof(folded));
    p = folded;
    while (*p != '\0' && nwords < LI_MAX_WORDS) {
        while (*p == ' ') {
            *p++ = '\0';
        }
        if (*p == '\0') {
            break;
        }
        words[nwords] = p;
        while (*p != '\0' && *p != ' ') {
            ++p;
        }
        word_len[nwords] = (size_t)(p - words[nwords]);
        ++nwords;
    }
    if (nwords == 0U) {
        return 0U;
    }
    buckets = (size_t *)malloc(LI_RANKS * max * sizeof(*buckets));
    if (buckets == NULL) {
        return 0U;
    }
    memset(counts, 0, sizeof(counts));
    /* Once the best rank holds `max` results nothing after it can be shown: the scan stops there. */
    for (i = 0U; i < idx->count && counts[0] < max; ++i) {
        const li_entry_t *e = &idx->entries[i];
        const char *text = idx->pool + e->fold;
        size_t w;

        for (w = 0U; w < nwords; ++w) {
            if (strstr(text, words[w]) == NULL) {
                break;
            }
        }
        if (w < nwords) {
            continue;
        }
        rank = (strncmp(text, words[0], word_len[0]) == 0 ? 0U : (unsigned)LI_TYPE_COUNT) + e->type;
        if (counts[rank] < max) {
            buckets[(size_t)rank * max + counts[rank]++] = i;
        }
    }
    for (rank = 0U; rank < LI_RANKS && written < max; ++rank) {
        size_t k;

        for (k = 0U; k < counts[rank] && written < max; ++k) {
            li_fill_hit(idx, &idx->entries[buckets[(size_t)rank * max + k]], &out[written++]);
        }
    }
    free(buckets);
    return written;
}
