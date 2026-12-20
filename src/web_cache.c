#include "web_cache.h"

#include "platform.h"
#include "uri_parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WC_WHY_CAP 160U
#define WC_NAME_CAP 96U
/** Directory entries looked at when trimming: a directory with more than this is not ours to walk. */
#define WC_SCAN_MAX 4096U

/* ------------------------------------------------------------------ kinds */

static const char *wc_tag(tui_web_kind_t kind)
{
    switch (kind) {
    case TUI_WEB_ARTIST_ALBUMS:
        return "albums";
    case TUI_WEB_ALBUM_TRACKS:
        return "tracks";
    case TUI_WEB_PLAYLIST_ITEMS:
        return "items";
    case TUI_WEB_SHOW_EPISODES:
        return "episodes";
    case TUI_WEB_ARTISTS:
    case TUI_WEB_PLAYLISTS:
    case TUI_WEB_SHOWS:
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

bool web_cache_kind_ok(tui_web_kind_t kind)
{
    return wc_tag(kind) != NULL;
}

uint32_t web_cache_ttl_s(tui_web_kind_t kind)
{
    return web_cache_kind_ok(kind) ? WEB_CACHE_TTL_S : 0U;
}

bool web_cache_dir_path(const char *spotic_dir, char *out, size_t cap)
{
    return spotic_dir != NULL && spotic_dir[0] != '\0' && platform_path_join(out, cap, spotic_dir, WEB_CACHE_DIR_NAME) == 0;
}

/** An id that goes into a file name: Base62 only, so no path can be built out of it. */
static bool wc_id_ok(const char *id)
{
    size_t i;
    size_t len;

    if (id == NULL) {
        return false;
    }
    len = strlen(id);
    if (len == 0U || len >= SPOTIFY_ID_CAP) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        const char c = id[i];

        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
            return false;
        }
    }
    return true;
}

void web_cache_list_free(web_cache_list_t *l)
{
    if (l == NULL) {
        return;
    }
    free(l->items);
    memset(l, 0, sizeof(*l));
}

/* ------------------------------------------------------------- serialize */

/* Zero, false and "" are left out (the reader's default for an absent member), so a file stays small. */
static void wc_put_str(cJSON *object, const char *key, const char *value, bool *ok)
{
    if (value[0] != '\0' && cJSON_AddStringToObject(object, key, value) == NULL) {
        *ok = false;
    }
}

static void wc_put_num(cJSON *object, const char *key, double value, bool *ok)
{
    if (value != 0.0 && cJSON_AddNumberToObject(object, key, value) == NULL) {
        *ok = false;
    }
}

static void wc_put_flag(cJSON *object, const char *key, bool value, bool *ok)
{
    if (value && cJSON_AddBoolToObject(object, key, true) == NULL) {
        *ok = false;
    }
}

static void wc_write_item(tui_web_kind_t kind, const void *item, cJSON *o, bool *ok)
{
    switch (kind) {
    case TUI_WEB_ARTIST_ALBUMS: {
        const spotify_album_t *a = (const spotify_album_t *)item;

        wc_put_str(o, "id", a->id, ok);
        wc_put_str(o, "name", a->name, ok);
        wc_put_str(o, "artists", a->artists, ok);
        wc_put_str(o, "release_date", a->release_date, ok);
        wc_put_str(o, "album_type", a->album_type, ok);
        wc_put_num(o, "total_tracks", (double)a->total_tracks, ok);
        wc_put_str(o, "artist_id", a->artist_id, ok);
        wc_put_str(o, "artist_name", a->artist_name, ok);
        wc_put_flag(o, "appears_on", a->appears_on, ok);
        break;
    }
    case TUI_WEB_ALBUM_TRACKS: {
        const spotify_track_t *t = (const spotify_track_t *)item;

        wc_put_str(o, "id", t->id, ok);
        wc_put_str(o, "name", t->name, ok);
        wc_put_str(o, "artists", t->artists, ok);
        wc_put_str(o, "album", t->album, ok);
        wc_put_num(o, "duration_ms", (double)t->duration_ms, ok);
        wc_put_num(o, "track_number", (double)t->track_number, ok);
        wc_put_num(o, "disc_number", (double)t->disc_number, ok);
        wc_put_flag(o, "is_explicit", t->is_explicit, ok);
        wc_put_str(o, "album_id", t->album_id, ok);
        wc_put_str(o, "artist_id", t->artist_id, ok);
        wc_put_str(o, "artist_name", t->artist_name, ok);
        break;
    }
    case TUI_WEB_PLAYLIST_ITEMS: {
        const spotify_playlist_item_t *e = (const spotify_playlist_item_t *)item;

        wc_put_str(o, "item_type", e->item_type, ok);
        wc_put_str(o, "uri", e->uri, ok);
        wc_put_str(o, "name", e->name, ok);
        wc_put_str(o, "subtitle", e->subtitle, ok);
        wc_put_num(o, "duration_ms", (double)e->duration_ms, ok);
        wc_put_flag(o, "is_local", e->is_local, ok);
        break;
    }
    case TUI_WEB_SHOW_EPISODES: {
        const spotify_episode_t *e = (const spotify_episode_t *)item;

        wc_put_str(o, "id", e->id, ok);
        wc_put_str(o, "name", e->name, ok);
        wc_put_str(o, "release_date", e->release_date, ok);
        wc_put_num(o, "duration_ms", (double)e->duration_ms, ok);
        wc_put_flag(o, "fully_played", e->fully_played, ok);
        wc_put_num(o, "resume_position_ms", (double)e->resume_position_ms, ok);
        break;
    }
    case TUI_WEB_ARTISTS:
    case TUI_WEB_PLAYLISTS:
    case TUI_WEB_SHOWS:
    case TUI_WEB_SEARCH:
    case TUI_WEB_EPISODE_SHOW:
    case TUI_WEB_GET_ARTIST:
    case TUI_WEB_GET_PLAYLIST:
    case TUI_WEB_GET_SHOW:
    case TUI_WEB_KIND_COUNT:
    default:
        *ok = false;
        break;
    }
}

char *web_cache_to_json(tui_web_kind_t kind, const char *id, const web_cache_list_t *l, size_t *out_len)
{
    const size_t elem = tui_web_item_size(kind);
    cJSON *root;
    cJSON *array;
    char *printed = NULL;
    char *result = NULL;
    bool ok = true;
    size_t i;
    size_t len;

    if (!web_cache_kind_ok(kind) || !wc_id_ok(id) || l == NULL || l->count > WEB_CACHE_MAX_ITEMS ||
        (l->count > 0U && l->items == NULL) || l->fetched_at < 0 || (l->complete && l->has_next) ||
        (l->has_next && l->total == 0U && l->series != WEB_CACHE_SERIES_APPEARS_ON) ||
        (kind == TUI_WEB_ARTIST_ALBUMS && l->has_next != (l->series != WEB_CACHE_SERIES_NONE)) ||
        (kind != TUI_WEB_ARTIST_ALBUMS && (l->series != WEB_CACHE_SERIES_NONE || l->appears_total != 0U))) {
        return NULL;
    }
    root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }
    if (cJSON_AddNumberToObject(root, "version", (double)WEB_CACHE_SCHEMA_VERSION) == NULL ||
        cJSON_AddStringToObject(root, "kind", wc_tag(kind)) == NULL || cJSON_AddStringToObject(root, "id", id) == NULL ||
        cJSON_AddNumberToObject(root, "fetched_at", (double)l->fetched_at) == NULL ||
        cJSON_AddBoolToObject(root, "has_next", l->has_next) == NULL ||
        cJSON_AddBoolToObject(root, "complete", l->complete) == NULL ||
        cJSON_AddNumberToObject(root, "total", (double)l->total) == NULL ||
        (kind == TUI_WEB_ARTIST_ALBUMS && cJSON_AddNumberToObject(root, "appears_total", (double)l->appears_total) == NULL) ||
        (l->series != WEB_CACHE_SERIES_NONE &&
         cJSON_AddStringToObject(root, "series", (l->series == WEB_CACHE_SERIES_OWN) ? "own" : "appears_on") == NULL) ||
        cJSON_AddNumberToObject(root, "next_offset", (double)l->next_offset) == NULL) {
        ok = false;
    }
    array = ok ? cJSON_AddArrayToObject(root, "items") : NULL;
    ok = ok && array != NULL;
    for (i = 0U; ok && i < l->count; ++i) {
        cJSON *object = cJSON_CreateObject();

        if (object == NULL) {
            ok = false;
            break;
        }
        if (!cJSON_AddItemToArray(array, object)) {
            cJSON_Delete(object);
            ok = false;
            break;
        }
        wc_write_item(kind, (const unsigned char *)l->items + i * elem, object, &ok);
    }
    if (ok) {
        printed = cJSON_PrintUnformatted(root);
    }
    cJSON_Delete(root);
    if (printed == NULL) {
        return NULL;
    }
    len = strlen(printed);
    result = (char *)malloc(len + 1U); /* memory of our own, so the caller can free() it whatever allocator cJSON has */
    if (result != NULL) {
        memcpy(result, printed, len + 1U);
        if (out_len != NULL) {
            *out_len = len;
        }
    }
    cJSON_free(printed);
    return result;
}

/* ----------------------------------------------------------------- parse */

static bool wc_rd_text(const cJSON *el, const char *key, char *out, size_t cap, char *why)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(el, key);

    out[0] = '\0';
    if (item == NULL) {
        return true;
    }
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        (void)snprintf(why, WC_WHY_CAP, "\"%s\" must be a string", key);
        return false;
    }
    spotify_sanitize_copy(out, cap, item->valuestring);
    return true;
}

static bool wc_rd_u32(const cJSON *el, const char *key, uint32_t *out, char *why)
{
    *out = 0U;
    if (cJSON_GetObjectItemCaseSensitive(el, key) == NULL) {
        return true;
    }
    if (!spotify_json_get_u32(el, key, out)) {
        (void)snprintf(why, WC_WHY_CAP, "\"%s\" must be a non-negative number", key);
        return false;
    }
    return true;
}

static bool wc_rd_flag(const cJSON *el, const char *key, bool *out, char *why)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(el, key);

    *out = false;
    if (item == NULL) {
        return true;
    }
    if (!cJSON_IsBool(item)) {
        (void)snprintf(why, WC_WHY_CAP, "\"%s\" must be true or false", key);
        return false;
    }
    *out = cJSON_IsTrue(item);
    return true;
}

/** A bare Base62 id of `type` (never a URI or anything with a ':'). Absent is "" when not `required`. */
static bool wc_rd_id(const cJSON *el, const char *key, const char *type, bool required, char *id, char *why)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(el, key);

    id[0] = '\0';
    if (item == NULL && !required) {
        return true;
    }
    /* spotic_extract_entity_id() also takes URIs and links: what it extracts must be what the file says. */
    if (!cJSON_IsString(item) || item->valuestring == NULL ||
        spotic_extract_entity_id(item->valuestring, type, id, SPOTIFY_ID_CAP) != 0 || strcmp(id, item->valuestring) != 0) {
        id[0] = '\0';
        (void)snprintf(why, WC_WHY_CAP, "\"%s\" is not a Base62 %s id", key, type);
        return false;
    }
    return true;
}

static bool wc_build_uri(char *uri, const char *type, const char *id, char *why)
{
    if (snprintf(uri, SPOTIFY_URI_CAP, "spotify:%s:%s", type, id) >= (int)SPOTIFY_URI_CAP) {
        uri[0] = '\0';
        (void)snprintf(why, WC_WHY_CAP, "an id is too long");
        return false;
    }
    return true;
}

static bool wc_read_album(const cJSON *el, spotify_album_t *a, char *why)
{
    memset(a, 0, sizeof(*a));
    return wc_rd_id(el, "id", "album", true, a->id, why) && wc_build_uri(a->uri, "album", a->id, why) &&
           wc_rd_text(el, "name", a->name, sizeof(a->name), why) &&
           wc_rd_text(el, "artists", a->artists, sizeof(a->artists), why) &&
           wc_rd_text(el, "release_date", a->release_date, sizeof(a->release_date), why) &&
           wc_rd_text(el, "album_type", a->album_type, sizeof(a->album_type), why) &&
           wc_rd_u32(el, "total_tracks", &a->total_tracks, why) &&
           wc_rd_id(el, "artist_id", "artist", false, a->artist_id, why) &&
           wc_rd_text(el, "artist_name", a->artist_name, sizeof(a->artist_name), why) &&
           wc_rd_flag(el, "appears_on", &a->appears_on, why);
}

static bool wc_read_track(const cJSON *el, spotify_track_t *t, char *why)
{
    memset(t, 0, sizeof(*t));
    return wc_rd_id(el, "id", "track", true, t->id, why) && wc_build_uri(t->uri, "track", t->id, why) &&
           wc_rd_text(el, "name", t->name, sizeof(t->name), why) &&
           wc_rd_text(el, "artists", t->artists, sizeof(t->artists), why) &&
           wc_rd_text(el, "album", t->album, sizeof(t->album), why) &&
           wc_rd_u32(el, "duration_ms", &t->duration_ms, why) && wc_rd_u32(el, "track_number", &t->track_number, why) &&
           wc_rd_u32(el, "disc_number", &t->disc_number, why) && wc_rd_flag(el, "is_explicit", &t->is_explicit, why) &&
           wc_rd_id(el, "album_id", "album", false, t->album_id, why) &&
           wc_rd_id(el, "artist_id", "artist", false, t->artist_id, why) &&
           wc_rd_text(el, "artist_name", t->artist_name, sizeof(t->artist_name), why);
}

static bool wc_read_episode(const cJSON *el, spotify_episode_t *e, char *why)
{
    memset(e, 0, sizeof(*e));
    return wc_rd_id(el, "id", "episode", true, e->id, why) && wc_build_uri(e->uri, "episode", e->id, why) &&
           wc_rd_text(el, "name", e->name, sizeof(e->name), why) &&
           wc_rd_text(el, "release_date", e->release_date, sizeof(e->release_date), why) &&
           wc_rd_u32(el, "duration_ms", &e->duration_ms, why) && wc_rd_flag(el, "fully_played", &e->fully_played, why) &&
           wc_rd_u32(el, "resume_position_ms", &e->resume_position_ms, why);
}

/** An item of a playlist: its id is the last part of its playable URI (a local file has neither). */
static bool wc_read_playlist_item(const cJSON *el, spotify_playlist_item_t *e, char *why)
{
    const cJSON *uri = cJSON_GetObjectItemCaseSensitive(el, "uri");
    const char *last;

    memset(e, 0, sizeof(*e));
    if (!wc_rd_text(el, "item_type", e->item_type, sizeof(e->item_type), why)) {
        return false;
    }
    if (strcmp(e->item_type, "track") != 0 && strcmp(e->item_type, "episode") != 0 && strcmp(e->item_type, "unknown") != 0) {
        (void)snprintf(why, WC_WHY_CAP, "\"item_type\" is not track, episode or unknown");
        return false;
    }
    if (uri != NULL) {
        if (!cJSON_IsString(uri) || uri->valuestring == NULL || strlen(uri->valuestring) >= SPOTIFY_URI_CAP ||
            spotic_validate_uri(uri->valuestring) != 0) {
            (void)snprintf(why, WC_WHY_CAP, "\"uri\" is not a playable Spotify URI");
            return false;
        }
        (void)snprintf(e->uri, sizeof(e->uri), "%s", uri->valuestring);
        last = strrchr(e->uri, ':') + 1; /* a valid URI has a colon */
        if (strlen(last) >= sizeof(e->id)) {
            (void)snprintf(why, WC_WHY_CAP, "an id is too long");
            return false;
        }
        (void)snprintf(e->id, sizeof(e->id), "%s", last);
    }
    return wc_rd_text(el, "name", e->name, sizeof(e->name), why) &&
           wc_rd_text(el, "subtitle", e->subtitle, sizeof(e->subtitle), why) &&
           wc_rd_u32(el, "duration_ms", &e->duration_ms, why) && wc_rd_flag(el, "is_local", &e->is_local, why);
}

static bool wc_read_item(tui_web_kind_t kind, const cJSON *el, void *out, char *why)
{
    if (!cJSON_IsObject(el)) {
        (void)snprintf(why, WC_WHY_CAP, "an item is not an object");
        return false;
    }
    switch (kind) {
    case TUI_WEB_ARTIST_ALBUMS:
        return wc_read_album(el, (spotify_album_t *)out, why);
    case TUI_WEB_ALBUM_TRACKS:
        return wc_read_track(el, (spotify_track_t *)out, why);
    case TUI_WEB_PLAYLIST_ITEMS:
        return wc_read_playlist_item(el, (spotify_playlist_item_t *)out, why);
    case TUI_WEB_SHOW_EPISODES:
        return wc_read_episode(el, (spotify_episode_t *)out, why);
    case TUI_WEB_ARTISTS:
    case TUI_WEB_PLAYLISTS:
    case TUI_WEB_SHOWS:
    case TUI_WEB_SEARCH:
    case TUI_WEB_EPISODE_SHOW:
    case TUI_WEB_GET_ARTIST:
    case TUI_WEB_GET_PLAYLIST:
    case TUI_WEB_GET_SHOW:
    case TUI_WEB_KIND_COUNT:
    default:
        (void)snprintf(why, WC_WHY_CAP, "this kind of list is not cached");
        return false;
    }
}

/** Header members (version, kind, id, fetched_at, has_next, next_offset, total, complete); the items are read by the caller. */
static bool wc_read_header(const cJSON *root, tui_web_kind_t kind, const char *id, web_cache_list_t *out, char *why)
{
    const cJSON *version = cJSON_GetObjectItemCaseSensitive(root, "version");
    const cJSON *tag = cJSON_GetObjectItemCaseSensitive(root, "kind");
    const cJSON *file_id = cJSON_GetObjectItemCaseSensitive(root, "id");
    const cJSON *fetched = cJSON_GetObjectItemCaseSensitive(root, "fetched_at");

    if (!cJSON_IsObject(root)) {
        (void)snprintf(why, WC_WHY_CAP, "the top level is not an object");
        return false;
    }
    if (!cJSON_IsNumber(version) || version->valuedouble != (double)WEB_CACHE_SCHEMA_VERSION) {
        (void)snprintf(why, WC_WHY_CAP, "\"version\" is missing or is not %d", WEB_CACHE_SCHEMA_VERSION);
        return false;
    }
    if (!cJSON_IsString(tag) || tag->valuestring == NULL || strcmp(tag->valuestring, wc_tag(kind)) != 0 ||
        !cJSON_IsString(file_id) || file_id->valuestring == NULL || strcmp(file_id->valuestring, id) != 0) {
        (void)snprintf(why, WC_WHY_CAP, "the file is about another list");
        return false;
    }
    if (!cJSON_IsNumber(fetched) || fetched->valuedouble < 0.0 || fetched->valuedouble > 1.0e12) {
        (void)snprintf(why, WC_WHY_CAP, "\"fetched_at\" is missing or is not a time");
        return false;
    }
    out->fetched_at = (int64_t)fetched->valuedouble;
    /* A file without these two (every file before this check existed) cannot be trusted to be whole or resumed. */
    if (cJSON_GetObjectItemCaseSensitive(root, "total") == NULL || cJSON_GetObjectItemCaseSensitive(root, "complete") == NULL) {
        (void)snprintf(why, WC_WHY_CAP, "\"total\" or \"complete\" is missing (an old file): downloaded again");
        return false;
    }
    if (!wc_rd_flag(root, "has_next", &out->has_next, why) || !wc_rd_u32(root, "next_offset", &out->next_offset, why) ||
        !wc_rd_u32(root, "total", &out->total, why) || !wc_rd_flag(root, "complete", &out->complete, why)) {
        return false;
    }
    if (out->complete && out->has_next) {
        (void)snprintf(why, WC_WHY_CAP, "a list cannot be complete and have a next page");
        return false;
    }
    out->series = WEB_CACHE_SERIES_NONE;
    out->appears_total = 0U;
    if (kind == TUI_WEB_ARTIST_ALBUMS) {
        const cJSON *series = cJSON_GetObjectItemCaseSensitive(root, "series");

        if (!wc_rd_u32(root, "appears_total", &out->appears_total, why)) {
            return false;
        }
        if (series != NULL) {
            if (!cJSON_IsString(series) || series->valuestring == NULL ||
                (strcmp(series->valuestring, "own") != 0 && strcmp(series->valuestring, "appears_on") != 0)) {
                (void)snprintf(why, WC_WHY_CAP, "\"series\" must be \"own\" or \"appears_on\"");
                return false;
            }
            out->series = (strcmp(series->valuestring, "own") == 0) ? WEB_CACHE_SERIES_OWN : WEB_CACHE_SERIES_APPEARS_ON;
        }
    }
    return true;
}

/**
 * The place a partial list goes on from must follow its items and lie inside the total of the series it is in:
 * otherwise a resumed download would repeat items, skip some, or never end.
 */
static bool wc_partial_ok(tui_web_kind_t kind, web_cache_list_t *l, const unsigned char *items, size_t count, char *why)
{
    size_t shown = count; /* items of the series the download is in */
    uint32_t total = l->total;
    bool ok;

    if (!l->has_next) {
        l->series = WEB_CACHE_SERIES_NONE; /* a series only means something while the list is partial */
        return true;
    }
    if (count == 0U) {
        (void)snprintf(why, WC_WHY_CAP, "a partial list needs its items");
        return false;
    }
    if (kind == TUI_WEB_ARTIST_ALBUMS) {
        size_t appears = 0U;
        size_t i;

        if (l->series == WEB_CACHE_SERIES_NONE) {
            (void)snprintf(why, WC_WHY_CAP, "a partial list of albums needs \"series\"");
            return false;
        }
        for (i = 0U; i < count; ++i) {
            if (((const spotify_album_t *)(const void *)items)[i].appears_on) {
                ++appears;
            }
        }
        if (l->series == WEB_CACHE_SERIES_OWN && appears != 0U) {
            (void)snprintf(why, WC_WHY_CAP, "an album the artist appears on in the first series");
            return false;
        }
        if (l->series == WEB_CACHE_SERIES_APPEARS_ON) {
            shown = appears;
            total = l->appears_total;
        }
    }
    if (l->series == WEB_CACHE_SERIES_APPEARS_ON && total == 0U) {
        ok = (l->next_offset == 0U); /* that series was not asked yet */
    } else {
        ok = total > 0U && l->next_offset >= shown && l->next_offset < total;
    }
    if (!ok) {
        (void)snprintf(why, WC_WHY_CAP, "the next page does not follow the items");
    }
    return ok;
}

spotify_status_t web_cache_from_json(const char *json, size_t len, tui_web_kind_t kind, const char *id,
                                     web_cache_list_t *out, char *err, size_t err_cap)
{
    const size_t elem = tui_web_item_size(kind);
    char why[WC_WHY_CAP];
    cJSON *root;
    const cJSON *array;
    const cJSON *el;
    unsigned char *items = NULL;
    size_t count = 0U;
    bool ok;

    memset(out, 0, sizeof(*out));
    why[0] = '\0';
    if (err != NULL && err_cap > 0U) {
        err[0] = '\0';
    }
    if (!web_cache_kind_ok(kind) || !wc_id_ok(id)) {
        spotify_set_error(err, err_cap, "not a list that is cached");
        return SPOTIFY_ERR_PROTOCOL;
    }
    root = spotify_json_parse(json, len);
    if (root == NULL) {
        spotify_set_error(err, err_cap, "it is not valid JSON");
        return SPOTIFY_ERR_PROTOCOL;
    }
    ok = wc_read_header(root, kind, id, out, why);
    array = cJSON_GetObjectItemCaseSensitive(root, "items");
    if (ok && (!cJSON_IsArray(array) || (size_t)cJSON_GetArraySize(array) > WEB_CACHE_MAX_ITEMS)) {
        (void)snprintf(why, sizeof(why), "\"items\" is missing, not a list or too long");
        ok = false;
    }
    if (ok && cJSON_GetArraySize(array) > 0) {
        items = (unsigned char *)calloc((size_t)cJSON_GetArraySize(array), elem);
        ok = (items != NULL);
        if (!ok) {
            (void)snprintf(why, sizeof(why), "out of memory");
        }
    }
    if (ok) {
        cJSON_ArrayForEach(el, array)
        {
            if (!wc_read_item(kind, el, items + count * elem, why)) {
                ok = false;
                break;
            }
            ++count;
        }
    }
    cJSON_Delete(root);
    if (ok && count >= WEB_CACHE_MAX_ITEMS) {
        out->has_next = false; /* a list never grows past the cap, whatever the file says */
    }
    if (ok) {
        ok = wc_partial_ok(kind, out, items, count, why);
    }
    if (!ok) {
        free(items);
        memset(out, 0, sizeof(*out));
        spotify_set_error(err, err_cap, why);
        return SPOTIFY_ERR_PROTOCOL;
    }
    out->items = items;
    out->count = count;
    return SPOTIFY_OK;
}

/* ------------------------------------------------------------------- disk */

static bool wc_file_name(tui_web_kind_t kind, const char *id, char *name, size_t cap)
{
    const char *tag = wc_tag(kind);

    return tag != NULL && wc_id_ok(id) && snprintf(name, cap, "%s_%s.json", tag, id) < (int)cap;
}

static bool wc_file_path(const char *dir, tui_web_kind_t kind, const char *id, char *path, size_t cap)
{
    char name[WC_NAME_CAP];

    return dir != NULL && dir[0] != '\0' && wc_file_name(kind, id, name, sizeof(name)) &&
           platform_path_join(path, cap, dir, name) == 0 && strlen(path) + 5U <= cap; /* platform_write_file_atomic() adds ".tmp" */
}

spotify_status_t web_cache_load(const char *dir, tui_web_kind_t kind, const char *id, web_cache_list_t *out,
                                bool *existed, char *err, size_t err_cap)
{
    char path[SPOTIC_PATH_CAP];
    char *buf;
    size_t len = 0U;
    int rc;
    spotify_status_t status;

    memset(out, 0, sizeof(*out));
    if (existed != NULL) {
        *existed = false;
    }
    if (!wc_file_path(dir, kind, id, path, sizeof(path))) {
        spotify_set_error(err, err_cap, "no usable cache path for this list");
        return SPOTIFY_ERR_USAGE;
    }
    buf = (char *)malloc(WEB_CACHE_FILE_MAX_BYTES);
    if (buf == NULL) {
        spotify_set_error(err, err_cap, "out of memory");
        return SPOTIFY_ERR_PROTOCOL;
    }
    rc = platform_read_file(path, buf, WEB_CACHE_FILE_MAX_BYTES, &len);
    if (rc == 1) {
        status = SPOTIFY_OK; /* no file: nothing cached */
    } else if (rc != 0) {
        if (existed != NULL) {
            *existed = true;
        }
        spotify_set_error(err, err_cap, "the file cannot be read or is too large");
        status = SPOTIFY_ERR_PROTOCOL;
    } else {
        if (existed != NULL) {
            *existed = true;
        }
        status = web_cache_from_json(buf, len, kind, id, out, err, err_cap);
    }
    free(buf);
    return status;
}

typedef struct {
    char name[WC_NAME_CAP];
    int64_t fetched;
} wc_entry_t;

typedef struct {
    wc_entry_t *v;
    size_t n;
    size_t cap;
    bool failed;
} wc_scan_t;

/**
 * A name that web_cache_save() could have written (`<tag>_<Base62 id>.json`): only those are ever removed or listed.
 * `kind_out` and `id_out` (SPOTIFY_ID_CAP bytes) are optional.
 */
static bool wc_name_parse(const char *name, size_t len, tui_web_kind_t *kind_out, char *id_out)
{
    static const tui_web_kind_t kinds[] = {TUI_WEB_ARTIST_ALBUMS, TUI_WEB_ALBUM_TRACKS, TUI_WEB_PLAYLIST_ITEMS,
                                           TUI_WEB_SHOW_EPISODES};
    size_t k;

    if (len < 6U || strcmp(name + len - 5U, ".json") != 0) {
        return false;
    }
    for (k = 0U; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
        const char *tag = wc_tag(kinds[k]);
        const size_t tag_len = strlen(tag);
        char id[SPOTIFY_ID_CAP];

        if (len > tag_len + 6U && strncmp(name, tag, tag_len) == 0 && name[tag_len] == '_' &&
            len - tag_len - 6U < sizeof(id)) {
            memcpy(id, name + tag_len + 1U, len - tag_len - 6U);
            id[len - tag_len - 6U] = '\0';
            if (!wc_id_ok(id)) {
                return false;
            }
            if (kind_out != NULL) {
                *kind_out = kinds[k];
            }
            if (id_out != NULL) {
                memcpy(id_out, id, strlen(id) + 1U);
            }
            return true;
        }
    }
    return false;
}

static bool wc_name_ours(const char *name, size_t len)
{
    return wc_name_parse(name, len, NULL, NULL);
}

static int wc_visit(const char *name, platform_entry_kind_t kind, void *ctx)
{
    wc_scan_t *scan = (wc_scan_t *)ctx;
    const size_t len = strlen(name);

    if (kind != PLATFORM_ENTRY_FILE || len >= WC_NAME_CAP || !wc_name_ours(name, len)) {
        return 0; /* not one of our lists: someone else's file is never counted or removed */
    }
    if (scan->n >= WC_SCAN_MAX) {
        scan->failed = true; /* too many entries: leave the directory alone */
        return 1;
    }
    if (scan->n == scan->cap) {
        const size_t new_cap = (scan->cap == 0U) ? 64U : scan->cap * 2U;
        wc_entry_t *grown = (wc_entry_t *)realloc(scan->v, new_cap * sizeof(*grown));

        if (grown == NULL) {
            scan->failed = true;
            return 1;
        }
        scan->v = grown;
        scan->cap = new_cap;
    }
    (void)snprintf(scan->v[scan->n].name, WC_NAME_CAP, "%s", name);
    scan->v[scan->n].fetched = 0;
    ++scan->n;
    return 0;
}

static int wc_entry_cmp(const void *pa, const void *pb)
{
    const wc_entry_t *a = (const wc_entry_t *)pa;
    const wc_entry_t *b = (const wc_entry_t *)pb;

    if (a->fetched != b->fetched) {
        return (a->fetched < b->fetched) ? -1 : 1;
    }
    return strcmp(a->name, b->name);
}

/** When the directory holds more than WEB_CACHE_MAX_FILES lists, removes the oldest (never `keep`) down to WEB_CACHE_KEEP_FILES. */
static void wc_trim(const char *dir, const char *keep)
{
    wc_scan_t scan = {NULL, 0U, 0U, false};
    char *buf = NULL;
    size_t i;

    if (platform_list_dir(dir, wc_visit, &scan) != 0 || scan.failed || scan.n <= WEB_CACHE_MAX_FILES) {
        goto cleanup;
    }
    buf = (char *)malloc(WEB_CACHE_FILE_MAX_BYTES);
    if (buf == NULL) {
        goto cleanup;
    }
    for (i = 0U; i < scan.n; ++i) {
        char path[SPOTIC_PATH_CAP];
        size_t len = 0U;

        if (strcmp(scan.v[i].name, keep) == 0) {
            scan.v[i].fetched = INT64_MAX; /* the list just saved is the newest */
        } else if (platform_path_join(path, sizeof(path), dir, scan.v[i].name) == 0 &&
                   platform_read_file(path, buf, WEB_CACHE_FILE_MAX_BYTES, &len) == 0) {
            cJSON *root = spotify_json_parse(buf, len);
            const cJSON *fetched = (root != NULL) ? cJSON_GetObjectItemCaseSensitive(root, "fetched_at") : NULL;

            if (cJSON_IsNumber(fetched) && fetched->valuedouble >= 0.0 && fetched->valuedouble <= 1.0e12) {
                scan.v[i].fetched = (int64_t)fetched->valuedouble;
            } /* anything else counts as the oldest: a damaged file is the first to go */
            cJSON_Delete(root);
        }
    }
    qsort(scan.v, scan.n, sizeof(*scan.v), wc_entry_cmp);
    for (i = 0U; i + WEB_CACHE_KEEP_FILES < scan.n; ++i) {
        char path[SPOTIC_PATH_CAP];

        if (platform_path_join(path, sizeof(path), dir, scan.v[i].name) == 0) {
            (void)platform_remove_file(path);
        }
    }

cleanup:
    free(buf);
    free(scan.v);
}

typedef struct {
    web_cache_visit_fn fn;
    void *ctx;
} wc_visit_ctx_t;

static int wc_visit_lists(const char *name, platform_entry_kind_t kind, void *ctx)
{
    const wc_visit_ctx_t *v = (const wc_visit_ctx_t *)ctx;
    const size_t len = strlen(name);
    tui_web_kind_t list_kind = TUI_WEB_KIND_COUNT;
    char id[SPOTIFY_ID_CAP];

    if (kind != PLATFORM_ENTRY_FILE || len >= WC_NAME_CAP || !wc_name_parse(name, len, &list_kind, id)) {
        return 0; /* somebody else's file, or a name no list of ours has */
    }
    return v->fn(list_kind, id, v->ctx);
}

spotify_status_t web_cache_visit(const char *dir, web_cache_visit_fn fn, void *ctx)
{
    wc_visit_ctx_t v;
    int rc;

    if (dir == NULL || dir[0] == '\0' || fn == NULL) {
        return SPOTIFY_ERR_USAGE;
    }
    v.fn = fn;
    v.ctx = ctx;
    rc = platform_list_dir(dir, wc_visit_lists, &v);
    return (rc < 0) ? SPOTIFY_ERR_PROTOCOL : SPOTIFY_OK; /* 1 = no directory yet: nothing is cached */
}

spotify_status_t web_cache_save(const char *dir, tui_web_kind_t kind, const char *id, const web_cache_list_t *l,
                                char *err, size_t err_cap)
{
    char path[SPOTIC_PATH_CAP];
    char name[WC_NAME_CAP];
    char *json;
    size_t len = 0U;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    if (!wc_file_path(dir, kind, id, path, sizeof(path)) || !wc_file_name(kind, id, name, sizeof(name))) {
        spotify_set_error(err, err_cap, "no usable cache path for this list");
        return SPOTIFY_ERR_USAGE;
    }
    json = web_cache_to_json(kind, id, l, &len);
    if (json == NULL) {
        spotify_set_error(err, err_cap, "the list cannot be serialized");
        return SPOTIFY_ERR_PROTOCOL;
    }
    if (platform_ensure_dir(dir) != 0) {
        spotify_set_error(err, err_cap, "cannot create the cache directory");
    } else if (platform_write_file_atomic(path, json, len, true) != 0) {
        spotify_set_error(err, err_cap, "cannot write the cache file");
    } else {
        status = SPOTIFY_OK;
        wc_trim(dir, name);
    }
    free(json);
    return status;
}
