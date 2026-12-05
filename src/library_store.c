#include "library_store.h"

#include "platform.h"
#include "uri_parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The three lists are handled by one set of generic helpers (grow, push, merge, remove) driven by a small
 * table of operations, so a rule is written once. It relies on every spotify_*_t starting with `id`.
 */
_Static_assert(offsetof(spotify_artist_t, id) == 0, "id must be the first member");
_Static_assert(offsetof(spotify_playlist_t, id) == 0, "id must be the first member");
_Static_assert(offsetof(spotify_show_t, id) == 0, "id must be the first member");

/* ------------------------------------------------------------------ lists */

typedef struct {
    void **items;
    size_t *count;
    size_t *cap;
    size_t elem;
} library_list_t;

static library_list_t library_artists(library_store_t *lib)
{
    library_list_t l = {(void **)&lib->artists, &lib->artist_count, &lib->artist_cap, sizeof(spotify_artist_t)};
    return l;
}

static library_list_t library_playlists(library_store_t *lib)
{
    library_list_t l = {(void **)&lib->playlists, &lib->playlist_count, &lib->playlist_cap,
                        sizeof(spotify_playlist_t)};
    return l;
}

static library_list_t library_podcasts(library_store_t *lib)
{
    library_list_t l = {(void **)&lib->podcasts, &lib->podcast_count, &lib->podcast_cap, sizeof(spotify_show_t)};
    return l;
}

static unsigned char *library_at(const library_list_t *l, size_t index)
{
    return (unsigned char *)*l->items + index * l->elem;
}

/** Makes room for one more entry (never beyond LIBRARY_MAX_ITEMS). */
static bool library_list_reserve(const library_list_t *l)
{
    size_t new_cap;
    void *items;

    if (*l->count >= LIBRARY_MAX_ITEMS) {
        return false;
    }
    if (*l->count < *l->cap) {
        return true;
    }
    new_cap = (*l->cap == 0U) ? 16U : *l->cap * 2U;
    if (new_cap > LIBRARY_MAX_ITEMS) {
        new_cap = LIBRARY_MAX_ITEMS;
    }
    /* new_cap <= 2000 and elem is a few hundred bytes: the product cannot wrap. */
    items = realloc(*l->items, new_cap * l->elem);
    if (items == NULL) {
        return false;
    }
    *l->items = items;
    *l->cap = new_cap;
    return true;
}

static bool library_list_push(const library_list_t *l, const void *item)
{
    if (!library_list_reserve(l)) {
        return false;
    }
    memcpy(library_at(l, *l->count), item, l->elem);
    (*l->count)++;
    return true;
}

static void library_list_free(const library_list_t *l)
{
    free(*l->items);
    *l->items = NULL;
    *l->count = 0U;
    *l->cap = 0U;
}

/** Copies `count` entries into the empty list `dst`. */
static bool library_list_clone(const library_list_t *dst, const void *items, size_t count)
{
    if (count == 0U) {
        return true;
    }
    *dst->items = malloc(count * dst->elem);
    if (*dst->items == NULL) {
        return false; /* the caller frees what was allocated */
    }
    memcpy(*dst->items, items, count * dst->elem);
    *dst->count = count;
    *dst->cap = count;
    return true;
}

/** Index of the entry with this id, or `*l->count` when there is none. Ids are unique in a list. */
static size_t library_list_find(const library_list_t *l, const char *id)
{
    size_t i;

    for (i = 0U; i < *l->count; i++) {
        if (strcmp((const char *)library_at(l, i), id) == 0) {
            break;
        }
    }
    return i;
}

static bool library_list_remove(const library_list_t *l, const char *id)
{
    const size_t i = library_list_find(l, id);

    if (id[0] == '\0' || i >= *l->count) {
        return false;
    }
    memmove(library_at(l, i), library_at(l, i + 1U), (*l->count - i - 1U) * l->elem);
    (*l->count)--;
    return true;
}

void library_store_init(library_store_t *lib)
{
    memset(lib, 0, sizeof(*lib));
}

void library_store_free(library_store_t *lib)
{
    library_list_t l;

    if (lib == NULL) {
        return;
    }
    l = library_artists(lib);
    library_list_free(&l);
    l = library_playlists(lib);
    library_list_free(&l);
    l = library_podcasts(lib);
    library_list_free(&l);
}

bool library_store_clone(library_store_t *dst, const library_store_t *src)
{
    library_list_t artists;
    library_list_t playlists;
    library_list_t podcasts;

    library_store_init(dst);
    artists = library_artists(dst);
    playlists = library_playlists(dst);
    podcasts = library_podcasts(dst);
    if (!library_list_clone(&artists, src->artists, src->artist_count) ||
        !library_list_clone(&playlists, src->playlists, src->playlist_count) ||
        !library_list_clone(&podcasts, src->podcasts, src->podcast_count)) {
        library_store_free(dst);
        library_store_init(dst);
        return false;
    }
    return true;
}

/* ----------------------------------------------------------- refresh rules */

/** Replaces `dst` by `src` when `src` is not empty and different. @return true when `dst` changed. */
static bool library_refresh_text(char *dst, size_t cap, const char *src)
{
    if (src[0] == '\0' || strncmp(dst, src, cap) == 0) {
        return false;
    }
    (void)snprintf(dst, cap, "%s", src);
    return true;
}

static bool library_refresh_u32(uint32_t *dst, uint32_t src)
{
    if (*dst == src) {
        return false;
    }
    *dst = src;
    return true;
}

static bool library_refresh_bool(bool *dst, bool src)
{
    if (*dst == src) {
        return false;
    }
    *dst = src;
    return true;
}

static bool library_refresh_artist(void *dst_v, const void *src_v)
{
    spotify_artist_t *dst = (spotify_artist_t *)dst_v;
    const spotify_artist_t *src = (const spotify_artist_t *)src_v;
    bool changed = false;

    changed |= library_refresh_text(dst->name, sizeof(dst->name), src->name);
    changed |= library_refresh_text(dst->genres, sizeof(dst->genres), src->genres);
    return changed;
}

static bool library_refresh_playlist(void *dst_v, const void *src_v)
{
    spotify_playlist_t *dst = (spotify_playlist_t *)dst_v;
    const spotify_playlist_t *src = (const spotify_playlist_t *)src_v;
    bool changed = false;

    changed |= library_refresh_text(dst->name, sizeof(dst->name), src->name);
    changed |= library_refresh_text(dst->owner, sizeof(dst->owner), src->owner);
    changed |= library_refresh_u32(&dst->total_items, src->total_items);
    changed |= library_refresh_bool(&dst->is_public, src->is_public);
    changed |= library_refresh_bool(&dst->collaborative, src->collaborative);
    changed |= library_refresh_bool(&dst->items_restricted, src->items_restricted);
    return changed;
}

static bool library_refresh_podcast(void *dst_v, const void *src_v)
{
    spotify_show_t *dst = (spotify_show_t *)dst_v;
    const spotify_show_t *src = (const spotify_show_t *)src_v;
    bool changed = false;

    changed |= library_refresh_text(dst->name, sizeof(dst->name), src->name);
    changed |= library_refresh_text(dst->description, sizeof(dst->description), src->description);
    changed |= library_refresh_u32(&dst->total_episodes, src->total_episodes);
    return changed;
}

typedef bool (*library_refresh_fn)(void *dst, const void *src);

/* ------------------------------------------------------------------ merge */

static bool library_merge(library_list_t l, library_refresh_fn refresh, const void *items, size_t count,
                          size_t *added, size_t *updated, size_t *skipped)
{
    bool any = false;
    size_t n;

    for (n = 0U; n < count; n++) {
        const unsigned char *remote = (const unsigned char *)items + n * l.elem;
        size_t at;

        if (remote[0] == '\0') {
            continue; /* an item without an id cannot be listed */
        }
        at = library_list_find(&l, (const char *)remote);
        if (at < *l.count) {
            if (refresh(library_at(&l, at), remote)) {
                (*updated)++;
                any = true;
            }
        } else {
            if (library_list_push(&l, remote)) {
                (*added)++;
                any = true;
            } else {
                (*skipped)++;
            }
        }
    }
    return any;
}

bool library_store_merge_artists(library_store_t *lib, const spotify_artist_t *items, size_t count,
                                 library_merge_stats_t *stats)
{
    library_merge_stats_t local;
    library_merge_stats_t *s = (stats != NULL) ? stats : &local;

    memset(&local, 0, sizeof(local));
    return library_merge(library_artists(lib), library_refresh_artist, items, count, &s->artists_added,
                         &s->artists_updated, &s->artists_skipped);
}

bool library_store_merge_playlists(library_store_t *lib, const spotify_playlist_t *items, size_t count,
                                   library_merge_stats_t *stats)
{
    library_merge_stats_t local;
    library_merge_stats_t *s = (stats != NULL) ? stats : &local;

    memset(&local, 0, sizeof(local));
    return library_merge(library_playlists(lib), library_refresh_playlist, items, count, &s->playlists_added,
                         &s->playlists_updated, &s->playlists_skipped);
}

bool library_store_merge_podcasts(library_store_t *lib, const spotify_show_t *items, size_t count,
                                  library_merge_stats_t *stats)
{
    library_merge_stats_t local;
    library_merge_stats_t *s = (stats != NULL) ? stats : &local;

    memset(&local, 0, sizeof(local));
    return library_merge(library_podcasts(lib), library_refresh_podcast, items, count, &s->podcasts_added,
                         &s->podcasts_updated, &s->podcasts_skipped);
}

static library_add_t library_add(library_list_t l, const void *item)
{
    if (((const char *)item)[0] == '\0') {
        return LIBRARY_ADD_FAILED;
    }
    if (library_list_find(&l, (const char *)item) < *l.count) {
        return LIBRARY_ADD_PRESENT; /* nothing is refreshed: a name is changed by removing and adding again */
    }
    return library_list_push(&l, item) ? LIBRARY_ADD_NEW : LIBRARY_ADD_FAILED;
}

library_add_t library_store_add_artist(library_store_t *lib, const spotify_artist_t *item)
{
    return library_add(library_artists(lib), item);
}

library_add_t library_store_add_playlist(library_store_t *lib, const spotify_playlist_t *item)
{
    return library_add(library_playlists(lib), item);
}

library_add_t library_store_add_podcast(library_store_t *lib, const spotify_show_t *item)
{
    return library_add(library_podcasts(lib), item);
}

int library_name_cmp(const char *a, const char *b)
{
    for (;; ++a, ++b) {
        int ca = (unsigned char)*a;
        int cb = (unsigned char)*b;

        if (ca >= 'A' && ca <= 'Z') {
            ca += 'a' - 'A';
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb += 'a' - 'A';
        }
        if (ca != cb) {
            return (ca < cb) ? -1 : 1;
        }
        if (ca == 0) {
            return 0;
        }
    }
}

/** Sorts `count` items of `elem` bytes by the name at `name_off`: stable, through a table of positions. */
static bool library_sort_list(void *items, size_t count, size_t elem, size_t name_off)
{
    unsigned char *base = (unsigned char *)items;
    unsigned char *copy;
    size_t *order;
    size_t i;

    if (count < 2U) {
        return true;
    }
    if (count > SIZE_MAX / elem || count > SIZE_MAX / sizeof(*order)) {
        return false;
    }
    order = (size_t *)malloc(count * sizeof(*order));
    copy = (unsigned char *)malloc(count * elem);
    if (order == NULL || copy == NULL) {
        free(order);
        free(copy);
        return false;
    }
    /* Insertion sort of the positions: at most LIBRARY_MAX_ITEMS of them, and no big struct is moved around. */
    for (i = 0U; i < count; ++i) {
        const char *name = (const char *)(base + i * elem + name_off);
        size_t j = i;

        while (j > 0U && library_name_cmp((const char *)(base + order[j - 1U] * elem + name_off), name) > 0) {
            order[j] = order[j - 1U];
            --j;
        }
        order[j] = i;
    }
    for (i = 0U; i < count; ++i) {
        memcpy(copy + i * elem, base + order[i] * elem, elem);
    }
    memcpy(base, copy, count * elem);
    free(order);
    free(copy);
    return true;
}

bool library_store_sort_names(library_store_t *lib)
{
    const bool playlists = library_sort_list(lib->playlists, lib->playlist_count, sizeof(*lib->playlists),
                                             offsetof(spotify_playlist_t, name));
    const bool podcasts =
        library_sort_list(lib->podcasts, lib->podcast_count, sizeof(*lib->podcasts), offsetof(spotify_show_t, name));

    return playlists && podcasts;
}

bool library_store_remove_artist(library_store_t *lib, const char *id)
{
    library_list_t l = library_artists(lib);
    return library_list_remove(&l, id);
}

bool library_store_remove_playlist(library_store_t *lib, const char *id)
{
    library_list_t l = library_playlists(lib);
    return library_list_remove(&l, id);
}

bool library_store_remove_podcast(library_store_t *lib, const char *id)
{
    library_list_t l = library_podcasts(lib);
    return library_list_remove(&l, id);
}

/* ------------------------------------------------------------------ parse */

/** Reads a required, bare Base62 `id` (a `spotify:` URI or anything with ':' is refused) and its URI. */
static bool library_parse_identity(const cJSON *el, const char *type, char *id, char *uri, char *why, size_t why_cap)
{
    const cJSON *id_item = cJSON_GetObjectItemCaseSensitive(el, "id");

    id[0] = '\0';
    uri[0] = '\0';
    if (!cJSON_IsString(id_item) || id_item->valuestring == NULL || strchr(id_item->valuestring, ':') != NULL ||
        spotic_extract_entity_id(id_item->valuestring, type, id, SPOTIFY_ID_CAP) != 0) {
        id[0] = '\0';
        (void)snprintf(why, why_cap, "\"id\" is missing or is not a Base62 %s id", type);
        return false;
    }
    if (snprintf(uri, SPOTIFY_URI_CAP, "spotify:%s:%s", type, id) >= (int)SPOTIFY_URI_CAP) {
        id[0] = '\0';
        uri[0] = '\0';
        (void)snprintf(why, why_cap, "\"id\" is too long");
        return false;
    }
    return true;
}

static bool library_parse_name(const cJSON *el, char *name, size_t cap, char *why, size_t why_cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(el, "name");

    if (!cJSON_IsString(item) || item->valuestring == NULL || item->valuestring[0] == '\0') {
        (void)snprintf(why, why_cap, "\"name\" is missing or empty");
        return false;
    }
    spotify_sanitize_copy(name, cap, item->valuestring);
    return true;
}

/** An optional text member: absent is "", a member of another type is an error. */
static bool library_parse_text(const cJSON *el, const char *key, char *out, size_t cap, char *why, size_t why_cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(el, key);

    out[0] = '\0';
    if (item == NULL) {
        return true;
    }
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        (void)snprintf(why, why_cap, "\"%s\" must be a string", key);
        return false;
    }
    spotify_sanitize_copy(out, cap, item->valuestring);
    return true;
}

static bool library_parse_number(const cJSON *el, const char *key, uint32_t *out, char *why, size_t why_cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(el, key);

    *out = 0U;
    if (item == NULL) {
        return true;
    }
    if (!spotify_json_get_u32(el, key, out)) {
        (void)snprintf(why, why_cap, "\"%s\" must be a non-negative number", key);
        return false;
    }
    return true;
}

static bool library_parse_flag(const cJSON *el, const char *key, bool *out, char *why, size_t why_cap)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(el, key);

    *out = false;
    if (item == NULL) {
        return true;
    }
    if (!cJSON_IsBool(item)) {
        (void)snprintf(why, why_cap, "\"%s\" must be true or false", key);
        return false;
    }
    *out = cJSON_IsTrue(item);
    return true;
}

static bool library_parse_artist(const cJSON *el, void *out, char *why, size_t why_cap)
{
    spotify_artist_t *a = (spotify_artist_t *)out;

    memset(a, 0, sizeof(*a));
    return library_parse_identity(el, "artist", a->id, a->uri, why, why_cap) &&
           library_parse_name(el, a->name, sizeof(a->name), why, why_cap) &&
           library_parse_text(el, "genres", a->genres, sizeof(a->genres), why, why_cap);
}

static bool library_parse_playlist(const cJSON *el, void *out, char *why, size_t why_cap)
{
    spotify_playlist_t *p = (spotify_playlist_t *)out;

    memset(p, 0, sizeof(*p));
    return library_parse_identity(el, "playlist", p->id, p->uri, why, why_cap) &&
           library_parse_name(el, p->name, sizeof(p->name), why, why_cap) &&
           library_parse_text(el, "owner", p->owner, sizeof(p->owner), why, why_cap) &&
           library_parse_number(el, "total_items", &p->total_items, why, why_cap) &&
           library_parse_flag(el, "play_only", &p->items_restricted, why, why_cap) &&
           library_parse_flag(el, "public", &p->is_public, why, why_cap) &&
           library_parse_flag(el, "collaborative", &p->collaborative, why, why_cap);
}

static bool library_parse_podcast(const cJSON *el, void *out, char *why, size_t why_cap)
{
    spotify_show_t *s = (spotify_show_t *)out;

    memset(s, 0, sizeof(*s));
    return library_parse_identity(el, "show", s->id, s->uri, why, why_cap) &&
           library_parse_name(el, s->name, sizeof(s->name), why, why_cap) &&
           library_parse_number(el, "total_episodes", &s->total_episodes, why, why_cap) &&
           library_parse_text(el, "description", s->description, sizeof(s->description), why, why_cap);
}

typedef bool (*library_parse_fn)(const cJSON *el, void *out, char *why, size_t why_cap);

/** Parses one array of the document into `l`. A failure names the array and the (0-based) element. */
static spotify_status_t library_parse_array(const cJSON *root, const char *key,
                                            library_list_t l, library_parse_fn parse, char *err, size_t err_cap)
{
    const cJSON *array = cJSON_GetObjectItemCaseSensitive(root, key);
    const cJSON *el;
    union {
        spotify_artist_t a;
        spotify_playlist_t p;
        spotify_show_t s;
    } entry;
    char why[128];
    char msg[256];
    size_t index = 0U;

    if (!cJSON_IsArray(array)) {
        (void)snprintf(msg, sizeof(msg), "\"%s\" is missing or is not an array", key);
        spotify_set_error(err, err_cap, msg);
        return SPOTIFY_ERR_PROTOCOL;
    }
    if ((size_t)cJSON_GetArraySize(array) > LIBRARY_MAX_ITEMS) {
        (void)snprintf(msg, sizeof(msg), "\"%s\" has more than %u entries", key, (unsigned)LIBRARY_MAX_ITEMS);
        spotify_set_error(err, err_cap, msg);
        return SPOTIFY_ERR_PROTOCOL;
    }
    cJSON_ArrayForEach(el, array)
    {
        why[0] = '\0';
        if (!cJSON_IsObject(el)) {
            (void)snprintf(why, sizeof(why), "it is not an object");
        } else if (!parse(el, &entry, why, sizeof(why))) {
            if (why[0] == '\0') {
                (void)snprintf(why, sizeof(why), "invalid entry");
            }
        } else if (library_list_find(&l, (const char *)&entry) < *l.count) {
            (void)snprintf(why, sizeof(why), "duplicate id %s (remove one of the two)", (const char *)&entry);
        } else if (!library_list_push(&l, &entry)) {
            (void)snprintf(why, sizeof(why), "out of memory");
        } else {
            index++;
            continue;
        }
        (void)snprintf(msg, sizeof(msg), "%s[%u]: %s", key, (unsigned)index, why);
        spotify_set_error(err, err_cap, msg);
        return SPOTIFY_ERR_PROTOCOL;
    }
    return SPOTIFY_OK;
}

spotify_status_t library_store_from_json(const char *json, size_t len, library_store_t *out, char *err,
                                         size_t err_cap)
{
    cJSON *root;
    const cJSON *version;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    library_store_init(out);
    if (err != NULL && err_cap > 0U) {
        err[0] = '\0';
    }
    root = spotify_json_parse(json, len);
    if (root == NULL) {
        spotify_set_error(err, err_cap, "it is not valid JSON");
        return SPOTIFY_ERR_PROTOCOL;
    }
    version = cJSON_GetObjectItemCaseSensitive(root, "version");
    if (!cJSON_IsObject(root)) {
        spotify_set_error(err, err_cap, "the top level is not an object");
    } else if (!cJSON_IsNumber(version) || version->valuedouble != (double)LIBRARY_SCHEMA_VERSION) {
        spotify_set_error(err, err_cap, "\"version\" is missing or is not 1");
    } else if (library_parse_array(root, "artists", library_artists(out), library_parse_artist, err, err_cap) ==
                   SPOTIFY_OK &&
               library_parse_array(root, "playlists", library_playlists(out), library_parse_playlist, err,
                                   err_cap) == SPOTIFY_OK &&
               library_parse_array(root, "podcasts", library_podcasts(out), library_parse_podcast, err,
                                   err_cap) == SPOTIFY_OK) {
        status = SPOTIFY_OK;
    }
    cJSON_Delete(root);
    if (status != SPOTIFY_OK) {
        library_store_free(out);
        library_store_init(out);
    }
    return status;
}

/* -------------------------------------------------------------- serialize */

/*
 * Every cJSON_Add* can fail on a full heap; a field missing from a file that then replaces the user's
 * library would be data loss, so failures are collected in a sticky flag and the whole document is dropped.
 */
static void library_put_string(cJSON *object, const char *key, const char *value, bool *ok)
{
    if (cJSON_AddStringToObject(object, key, value) == NULL) {
        *ok = false;
    }
}

static void library_put_number(cJSON *object, const char *key, double value, bool *ok)
{
    if (cJSON_AddNumberToObject(object, key, value) == NULL) {
        *ok = false;
    }
}

static void library_put_bool(cJSON *object, const char *key, bool value, bool *ok)
{
    if (cJSON_AddBoolToObject(object, key, value) == NULL) {
        *ok = false;
    }
}

/** Creates the array `key` of `root`, or NULL (and clears `ok`). */
static cJSON *library_put_array(cJSON *root, const char *key, bool *ok)
{
    cJSON *array = cJSON_AddArrayToObject(root, key);

    if (array == NULL) {
        *ok = false;
    }
    return array;
}

/** Adds an empty object to `array` (NULL and `ok` cleared on failure). */
static cJSON *library_put_entry(cJSON *array, const char *id, const char *name, bool *ok)
{
    cJSON *object;

    if (array == NULL) {
        return NULL;
    }
    object = cJSON_CreateObject();
    if (object == NULL) {
        *ok = false;
        return NULL;
    }
    if (!cJSON_AddItemToArray(array, object)) {
        cJSON_Delete(object);
        *ok = false;
        return NULL;
    }
    library_put_string(object, "id", id, ok);
    library_put_string(object, "name", name, ok);
    return object;
}

char *library_store_to_json(const library_store_t *lib, size_t *out_len)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *array;
    cJSON *object;
    char *printed = NULL;
    char *result = NULL;
    bool ok = (root != NULL);
    size_t i;
    size_t len;

    if (root == NULL) {
        return NULL;
    }
    library_put_number(root, "version", (double)LIBRARY_SCHEMA_VERSION, &ok);

    array = library_put_array(root, "artists", &ok);
    for (i = 0U; ok && i < lib->artist_count; i++) {
        object = library_put_entry(array, lib->artists[i].id, lib->artists[i].name, &ok);
        if (object != NULL) {
            library_put_string(object, "genres", lib->artists[i].genres, &ok);
        }
    }
    array = library_put_array(root, "playlists", &ok);
    for (i = 0U; ok && i < lib->playlist_count; i++) {
        const spotify_playlist_t *p = &lib->playlists[i];

        object = library_put_entry(array, p->id, p->name, &ok);
        if (object != NULL) {
            library_put_string(object, "owner", p->owner, &ok);
            library_put_number(object, "total_items", (double)p->total_items, &ok);
            library_put_bool(object, "play_only", p->items_restricted, &ok);
            library_put_bool(object, "public", p->is_public, &ok);
            library_put_bool(object, "collaborative", p->collaborative, &ok);
        }
    }
    array = library_put_array(root, "podcasts", &ok);
    for (i = 0U; ok && i < lib->podcast_count; i++) {
        object = library_put_entry(array, lib->podcasts[i].id, lib->podcasts[i].name, &ok);
        if (object != NULL) {
            library_put_number(object, "total_episodes", (double)lib->podcasts[i].total_episodes, &ok);
            library_put_string(object, "description", lib->podcasts[i].description, &ok);
        }
    }

    if (ok) {
        printed = cJSON_Print(root);
    }
    cJSON_Delete(root);
    if (printed == NULL) {
        return NULL;
    }
    /* Copy into memory owned by us so the caller can use free() whatever allocator cJSON was given. */
    len = strlen(printed);
    result = (char *)malloc(len + 1U);
    if (result != NULL) {
        memcpy(result, printed, len + 1U);
        if (out_len != NULL) {
            *out_len = len;
        }
    }
    cJSON_free(printed);
    return result;
}

/* ------------------------------------------------------------------- disk */

static bool library_paths(const char *spotic_dir, char *lib_path, char *bak_path)
{
    return spotic_dir != NULL && spotic_dir[0] != '\0' &&
           platform_path_join(lib_path, SPOTIC_PATH_CAP, spotic_dir, LIBRARY_FILE_NAME) == 0 &&
           platform_path_join(bak_path, SPOTIC_PATH_CAP, spotic_dir, LIBRARY_BACKUP_NAME) == 0 &&
           strlen(bak_path) + 5U <= SPOTIC_PATH_CAP; /* platform_write_file_atomic() appends ".tmp" */
}

spotify_status_t library_store_load(const char *spotic_dir, library_store_t *out, bool *existed, char *err,
                                    size_t err_cap)
{
    char lib_path[SPOTIC_PATH_CAP];
    char bak_path[SPOTIC_PATH_CAP];
    char *buf = NULL;
    size_t len = 0U;
    int rc;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    library_store_init(out);
    if (existed != NULL) {
        *existed = false;
    }
    if (!library_paths(spotic_dir, lib_path, bak_path)) {
        spotify_set_error(err, err_cap, "the spotic directory path is missing or too long");
        return SPOTIFY_ERR_USAGE;
    }
    buf = (char *)malloc(LIBRARY_FILE_MAX_BYTES);
    if (buf == NULL) {
        spotify_set_error(err, err_cap, "out of memory");
        return SPOTIFY_ERR_PROTOCOL;
    }
    rc = platform_read_file(lib_path, buf, LIBRARY_FILE_MAX_BYTES, &len);
    if (rc == 1) {
        status = SPOTIFY_OK; /* no file: an empty library, and nothing is created */
    } else if (rc != 0) {
        spotify_set_error(err, err_cap, "the file cannot be read or is larger than 4 MiB");
    } else {
        if (existed != NULL) {
            *existed = true;
        }
        status = library_store_from_json(buf, len, out, err, err_cap);
    }
    free(buf);
    return status;
}

spotify_status_t library_store_save(const char *spotic_dir, const library_store_t *lib, char *err, size_t err_cap)
{
    char lib_path[SPOTIC_PATH_CAP];
    char bak_path[SPOTIC_PATH_CAP];
    char *new_json = NULL;
    char *old_buf = NULL;
    size_t new_len = 0U;
    size_t old_len = 0U;
    int rc;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    if (!library_paths(spotic_dir, lib_path, bak_path)) {
        spotify_set_error(err, err_cap, "the spotic directory path is missing or too long");
        return SPOTIFY_ERR_USAGE;
    }
    new_json = library_store_to_json(lib, &new_len);
    if (new_json == NULL) {
        spotify_set_error(err, err_cap, "out of memory while writing library.json");
        goto cleanup;
    }
    if (platform_ensure_dir(spotic_dir) != 0) {
        spotify_set_error(err, err_cap, "cannot create the spotic directory");
        goto cleanup;
    }
    /* The backup comes first: if it cannot be made, the working file is left exactly as it was. */
    if (platform_file_exists(lib_path)) {
        old_buf = (char *)malloc(LIBRARY_FILE_MAX_BYTES);
        if (old_buf == NULL) {
            spotify_set_error(err, err_cap, "out of memory while backing up library.json");
            goto cleanup;
        }
        rc = platform_read_file(lib_path, old_buf, LIBRARY_FILE_MAX_BYTES, &old_len);
        if (rc != 0 || platform_write_file_atomic(bak_path, old_buf, old_len, true) != 0) {
            spotify_set_error(err, err_cap, "cannot write library.json.bak");
            goto cleanup;
        }
    }
    if (platform_write_file_atomic(lib_path, new_json, new_len, true) != 0) {
        spotify_set_error(err, err_cap, "cannot write library.json");
        goto cleanup;
    }
    status = SPOTIFY_OK;

cleanup:
    free(old_buf);
    free(new_json);
    return status;
}
