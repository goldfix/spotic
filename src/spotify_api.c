/** @file spotify_api.c
 *  @brief Spotify Web API library browsing: pure JSON parsers plus authenticated, bounded fetches.
 */

#include "spotify_api.h"

#include "http_client.h"
#include "crypto_util.h"
#include "uri_parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ----------------------------------------------------------- item helpers */

/**
 * Derives a consistent (id, uri) pair for an entity of `type`. The `uri` member wins when it is a
 * well-formed `spotify:<type>:<id>`; otherwise a Base62 `id` is used. Anything else is rejected,
 * so the URIs shown to the user can always be pasted into `spotic play`.
 */
static bool spotify_item_identity(const cJSON *json, const char *type, char *id, char *uri)
{
    const cJSON *uri_item = cJSON_GetObjectItemCaseSensitive(json, "uri");
    const cJSON *id_item = cJSON_GetObjectItemCaseSensitive(json, "id");
    int written;

    id[0] = '\0';
    uri[0] = '\0';
    if (cJSON_IsString(uri_item) && uri_item->valuestring != NULL &&
        strncmp(uri_item->valuestring, "spotify:", 8U) == 0 &&
        spotic_extract_entity_id(uri_item->valuestring, type, id, SPOTIFY_ID_CAP) == 0) {
        /* ok: id extracted from the URI */
    } else if (cJSON_IsString(id_item) && id_item->valuestring != NULL &&
               spotic_extract_entity_id(id_item->valuestring, type, id, SPOTIFY_ID_CAP) == 0) {
        /* ok: id taken as is */
    } else {
        id[0] = '\0';
        return false;
    }
    written = snprintf(uri, SPOTIFY_URI_CAP, "spotify:%s:%s", type, id);
    if (written < 0 || (size_t)written >= SPOTIFY_URI_CAP) {
        id[0] = '\0';
        uri[0] = '\0';
        return false;
    }
    return true;
}

/** Appends `text` to the ", "-joined list in `out` when it fits (a partial name is never added). */
static void spotify_join_append(char *out, size_t cap, const char *text)
{
    const size_t used = strlen(out);
    const size_t sep = (used > 0U) ? 2U : 0U;
    const size_t add = strlen(text);

    if (add == 0U || used + sep + add >= cap) {
        return;
    }
    if (sep > 0U) {
        memcpy(out + used, ", ", 2U);
    }
    memcpy(out + used + sep, text, add + 1U);
}

/** Joins the sanitized "name" of every element of the array member `key` ("artists", "genres"...). */
static void spotify_join_names(const cJSON *object, const char *key, bool plain_strings, char *out, size_t cap)
{
    const cJSON *array = spotify_json_array(object, key);
    const cJSON *element;
    char name[SPOTIFY_NAME_CAP];

    out[0] = '\0';
    if (array == NULL) {
        return;
    }
    cJSON_ArrayForEach(element, array)
    {
        if (plain_strings) {
            if (cJSON_IsString(element) && element->valuestring != NULL) {
                spotify_sanitize_copy(name, sizeof(name), element->valuestring);
                spotify_join_append(out, cap, name);
            }
        } else if (spotify_json_copy_string(element, "name", name, sizeof(name))) {
            spotify_join_append(out, cap, name);
        }
    }
}

static bool spotify_json_bool(const cJSON *object, const char *key)
{
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(object, key));
}

/* ------------------------------------------------------------ item parsers */

typedef bool (*spotify_item_fn)(const cJSON *element, void *out_item);

/** Id and name of the first element of "artists"; both stay empty when it is absent or has no usable id. */
static void spotify_first_artist(const cJSON *object, char *id, char *name, size_t name_cap)
{
    const cJSON *array = spotify_json_array(object, "artists");
    const cJSON *first = (array != NULL) ? cJSON_GetArrayItem(array, 0) : NULL;
    char uri[SPOTIFY_URI_CAP];

    id[0] = '\0';
    name[0] = '\0';
    if (cJSON_IsObject(first) && spotify_item_identity(first, "artist", id, uri)) {
        (void)spotify_json_copy_string(first, "name", name, name_cap);
    }
}

static bool spotify_fill_album(const cJSON *json, spotify_album_t *album)
{
    if (!cJSON_IsObject(json) || !spotify_item_identity(json, "album", album->id, album->uri)) {
        return false;
    }
    (void)spotify_json_copy_string(json, "name", album->name, sizeof(album->name));
    spotify_join_names(json, "artists", false, album->artists, sizeof(album->artists));
    (void)spotify_json_copy_string(json, "release_date", album->release_date, sizeof(album->release_date));
    (void)spotify_json_copy_string(json, "album_type", album->album_type, sizeof(album->album_type));
    (void)spotify_json_get_u32(json, "total_tracks", &album->total_tracks);
    spotify_first_artist(json, album->artist_id, album->artist_name, sizeof(album->artist_name));
    return true;
}

/** `GET /me/albums` wraps every album in `{"added_at":..., "album":{...}}`. */
static bool spotify_item_saved_album(const cJSON *element, void *out)
{
    return spotify_fill_album(spotify_json_object(element, "album"), (spotify_album_t *)out);
}

static bool spotify_item_album(const cJSON *element, void *out)
{
    return spotify_fill_album(element, (spotify_album_t *)out);
}

static bool spotify_item_playlist(const cJSON *element, void *out)
{
    spotify_playlist_t *playlist = (spotify_playlist_t *)out;
    const cJSON *owner;
    const cJSON *items;

    if (!cJSON_IsObject(element) || !spotify_item_identity(element, "playlist", playlist->id, playlist->uri)) {
        return false;
    }
    (void)spotify_json_copy_string(element, "name", playlist->name, sizeof(playlist->name));
    owner = spotify_json_object(element, "owner");
    if (!spotify_json_copy_string(owner, "display_name", playlist->owner, sizeof(playlist->owner)) ||
        playlist->owner[0] == '\0') {
        (void)spotify_json_copy_string(owner, "id", playlist->owner, sizeof(playlist->owner));
    }
    /* Since February 2026 `items` replaces `tracks`, and it is omitted for playlists the user
     * neither owns nor collaborates on: that is the "restricted" marker, not an error. */
    items = spotify_json_object(element, "items");
    if (items == NULL) {
        playlist->items_restricted = true;
    } else {
        (void)spotify_json_get_u32(items, "total", &playlist->total_items);
    }
    playlist->is_public = spotify_json_bool(element, "public");
    playlist->collaborative = spotify_json_bool(element, "collaborative");
    return true;
}

static bool spotify_item_artist(const cJSON *element, void *out)
{
    spotify_artist_t *artist = (spotify_artist_t *)out;

    if (!cJSON_IsObject(element) || !spotify_item_identity(element, "artist", artist->id, artist->uri)) {
        return false;
    }
    (void)spotify_json_copy_string(element, "name", artist->name, sizeof(artist->name));
    spotify_join_names(element, "genres", true, artist->genres, sizeof(artist->genres));
    return true;
}

static bool spotify_fill_show(const cJSON *json, spotify_show_t *show)
{
    if (!cJSON_IsObject(json) || !spotify_item_identity(json, "show", show->id, show->uri)) {
        return false;
    }
    (void)spotify_json_copy_string(json, "name", show->name, sizeof(show->name));
    (void)spotify_json_copy_string(json, "description", show->description, sizeof(show->description));
    (void)spotify_json_get_u32(json, "total_episodes", &show->total_episodes);
    return true;
}

/** `GET /me/shows` wraps every show in `{"added_at":..., "show":{...}}`; `publisher` is gone since 2026. */
static bool spotify_item_saved_show(const cJSON *element, void *out)
{
    return spotify_fill_show(spotify_json_object(element, "show"), (spotify_show_t *)out);
}

/** Search results hold the plain show objects. */
static bool spotify_item_show(const cJSON *element, void *out)
{
    return spotify_fill_show(element, (spotify_show_t *)out);
}

static bool spotify_item_track(const cJSON *element, void *out)
{
    spotify_track_t *track = (spotify_track_t *)out;
    const cJSON *album;
    char uri[SPOTIFY_URI_CAP];

    if (!cJSON_IsObject(element) || !spotify_item_identity(element, "track", track->id, track->uri)) {
        return false;
    }
    (void)spotify_json_copy_string(element, "name", track->name, sizeof(track->name));
    spotify_join_names(element, "artists", false, track->artists, sizeof(track->artists));
    /* Search results carry the whole album object; the tracks of an album do not. */
    album = spotify_json_object(element, "album");
    (void)spotify_json_copy_string(album, "name", track->album, sizeof(track->album));
    (void)spotify_item_identity(album, "album", track->album_id, uri); /* empty without a usable album */
    /* The artist whose albums list holds this album: the album's first artist, else the track's own. */
    spotify_first_artist(album, track->artist_id, track->artist_name, sizeof(track->artist_name));
    if (track->artist_id[0] == '\0') {
        spotify_first_artist(element, track->artist_id, track->artist_name, sizeof(track->artist_name));
    }
    (void)spotify_json_get_u32(element, "duration_ms", &track->duration_ms);
    (void)spotify_json_get_u32(element, "track_number", &track->track_number);
    (void)spotify_json_get_u32(element, "disc_number", &track->disc_number);
    track->is_explicit = spotify_json_bool(element, "explicit");
    return true;
}

static bool spotify_item_episode(const cJSON *element, void *out)
{
    spotify_episode_t *episode = (spotify_episode_t *)out;
    const cJSON *resume;

    if (!cJSON_IsObject(element) || !spotify_item_identity(element, "episode", episode->id, episode->uri)) {
        return false;
    }
    (void)spotify_json_copy_string(element, "name", episode->name, sizeof(episode->name));
    (void)spotify_json_copy_string(element, "release_date", episode->release_date, sizeof(episode->release_date));
    (void)spotify_json_get_u32(element, "duration_ms", &episode->duration_ms);
    resume = spotify_json_object(element, "resume_point");
    if (resume != NULL) {
        episode->fully_played = spotify_json_bool(resume, "fully_played");
        (void)spotify_json_get_u32(resume, "resume_position_ms", &episode->resume_position_ms);
    }
    return true;
}

/**
 * One element of `GET /playlists/{id}/items`: `{"is_local":bool, "item":{...}|null}`. A null element or
 * null item (removed or unavailable content) is skipped; a local file has no Spotify URI and is kept
 * with empty id/uri so the user can see that it exists.
 */
static bool spotify_item_playlist_entry(const cJSON *element, void *out)
{
    spotify_playlist_item_t *entry = (spotify_playlist_item_t *)out;
    const cJSON *item;
    const cJSON *type_item;
    const cJSON *show;
    bool is_local;

    if (!cJSON_IsObject(element)) {
        return false;
    }
    is_local = spotify_json_bool(element, "is_local");
    item = cJSON_GetObjectItemCaseSensitive(element, "item");
    if (item == NULL) {
        item = cJSON_GetObjectItemCaseSensitive(element, "track"); /* pre-2026 name, only as a fallback */
    }
    if (!cJSON_IsObject(item)) {
        return false;
    }
    type_item = cJSON_GetObjectItemCaseSensitive(item, "type");
    (void)snprintf(entry->item_type, sizeof(entry->item_type), "%s", "unknown");
    if (cJSON_IsString(type_item) && type_item->valuestring != NULL) {
        if (strcmp(type_item->valuestring, "track") == 0) {
            (void)snprintf(entry->item_type, sizeof(entry->item_type), "%s", "track");
        } else if (strcmp(type_item->valuestring, "episode") == 0) {
            (void)snprintf(entry->item_type, sizeof(entry->item_type), "%s", "episode");
        }
    }
    entry->is_local = is_local || spotify_json_bool(item, "is_local");

    if (!entry->is_local) {
        const char *identity_type = (strcmp(entry->item_type, "episode") == 0) ? "episode" : "track";

        if (strcmp(entry->item_type, "unknown") == 0) {
            const cJSON *uri_item = cJSON_GetObjectItemCaseSensitive(item, "uri");

            if (!cJSON_IsString(uri_item) || spotic_validate_uri(uri_item->valuestring) != 0) {
                return false; /* neither a known type nor a playable URI: nothing to offer */
            }
            (void)snprintf(entry->uri, sizeof(entry->uri), "%s", uri_item->valuestring);
            (void)snprintf(entry->id, sizeof(entry->id), "%s", strrchr(entry->uri, ':') + 1);
        } else if (!spotify_item_identity(item, identity_type, entry->id, entry->uri)) {
            return false;
        }
    }
    (void)spotify_json_copy_string(item, "name", entry->name, sizeof(entry->name));
    (void)spotify_json_get_u32(item, "duration_ms", &entry->duration_ms);
    if (strcmp(entry->item_type, "episode") == 0) {
        show = spotify_json_object(item, "show");
        (void)spotify_json_copy_string(show, "name", entry->subtitle, sizeof(entry->subtitle));
    } else {
        spotify_join_names(item, "artists", false, entry->subtitle, sizeof(entry->subtitle));
    }
    return true;
}

/* ------------------------------------------------------------ paging core */

typedef struct {
    const char *root_key; /**< NULL when the paging object is the document itself. */
    bool cursor;
    size_t item_size;
    spotify_item_fn parse_item;
} spotify_page_spec_t;

static bool spotify_cursor_valid(const char *text)
{
    char id[SPOTIFY_ID_CAP];

    return text != NULL && spotic_extract_entity_id(text, "artist", id, sizeof(id)) == 0;
}

/**
 * Shared parser of a Spotify paging object found in the parsed document `root`. On success
 * `*out_items` is a heap array of `info->count` elements (NULL when empty) owned by the caller.
 */
static spotify_status_t spotify_parse_page_root(const cJSON *root, const spotify_page_spec_t *spec,
                                                uint32_t req_offset, uint32_t req_limit, spotify_page_info_t *info,
                                                void **out_items, char *err, size_t err_cap)
{
    const cJSON *paging;
    const cJSON *array;
    const cJSON *element;
    const cJSON *next;
    spotify_page_info_t parsed;
    unsigned char *buffer = NULL;
    size_t fetched = 0U;
    size_t produced = 0U;
    uint32_t total = 0U;
    bool has_total;
    bool has_more_hint = false;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    memset(&parsed, 0, sizeof(parsed));
    *out_items = NULL;
    if (root == NULL || !cJSON_IsObject(root)) {
        spotify_set_error(err, err_cap, "Spotify returned an unreadable response");
        goto cleanup;
    }
    paging = (spec->root_key != NULL) ? spotify_json_object(root, spec->root_key) : root;
    array = spotify_json_array(paging, "items");
    if (paging == NULL || array == NULL) {
        spotify_set_error(err, err_cap, "Spotify returned an unexpected response (no item list)");
        goto cleanup;
    }

    fetched = (size_t)cJSON_GetArraySize(array);
    if (fetched > SPOTIFY_MAX_PAGE_ITEMS) {
        fetched = SPOTIFY_MAX_PAGE_ITEMS; /* never trust the server for the allocation size */
    }
    if (fetched > 0U) {
        size_t index = 0U;

        buffer = (unsigned char *)calloc(fetched, spec->item_size);
        if (buffer == NULL) {
            spotify_set_error(err, err_cap, "out of memory");
            goto cleanup;
        }
        cJSON_ArrayForEach(element, array)
        {
            unsigned char *slot = buffer + produced * spec->item_size;

            if (index++ >= fetched) {
                break;
            }
            if (spec->parse_item(element, slot)) {
                ++produced;
            } else {
                memset(slot, 0, spec->item_size);
            }
        }
    }

    has_total = spotify_json_get_u32(paging, "total", &total);
    parsed.is_cursor = spec->cursor;
    parsed.has_total = has_total;
    parsed.limit = req_limit;
    parsed.count = produced;
    parsed.fetched = (uint32_t)fetched;
    next = cJSON_GetObjectItemCaseSensitive(paging, "next");
    has_more_hint = cJSON_IsString(next) && next->valuestring != NULL && next->valuestring[0] != '\0';

    if (spec->cursor) {
        const cJSON *cursors = spotify_json_object(paging, "cursors");
        const cJSON *after = (cursors != NULL) ? cJSON_GetObjectItemCaseSensitive(cursors, "after") : NULL;

        parsed.total = has_total ? total : (uint32_t)produced;
        if (cJSON_IsString(after) && after->valuestring != NULL && after->valuestring[0] != '\0') {
            if (!spotify_cursor_valid(after->valuestring)) {
                spotify_set_error(err, err_cap, "Spotify returned an invalid paging cursor");
                goto cleanup;
            }
            parsed.has_next = (fetched > 0U);
            (void)snprintf(parsed.next_after, sizeof(parsed.next_after), "%s", after->valuestring);
        }
    } else {
        const uint64_t end = (uint64_t)req_offset + (uint64_t)fetched;

        parsed.offset = req_offset;
        parsed.total = has_total ? total : (uint32_t)((end > UINT32_MAX) ? UINT32_MAX : end);
        /* `next` is only a hint: the next request is always built from offset and limit. */
        parsed.has_next = (fetched > 0U) && (has_more_hint || end < (uint64_t)parsed.total);
        parsed.next_offset = (uint32_t)((end > UINT32_MAX) ? UINT32_MAX : end);
    }

    *info = parsed;
    *out_items = buffer;
    buffer = NULL;
    status = SPOTIFY_OK;

cleanup:
    free(buffer);
    return status;
}

static spotify_status_t spotify_parse_page(const char *json, size_t len, const spotify_page_spec_t *spec,
                                           uint32_t req_offset, uint32_t req_limit, spotify_page_info_t *info,
                                           void **out_items, char *err, size_t err_cap)
{
    cJSON *root = spotify_json_parse(json, len);
    const spotify_status_t status =
        spotify_parse_page_root(root, spec, req_offset, req_limit, info, out_items, err, err_cap);

    cJSON_Delete(root);
    return status;
}

#define SPOTIFY_DEFINE_PAGE_FREE(function, page_type)                  \
    void function(page_type *page)                                     \
    {                                                                  \
        if (page != NULL) {                                            \
            free(page->items);                                         \
            memset(page, 0, sizeof(*page));                            \
        }                                                              \
    }

SPOTIFY_DEFINE_PAGE_FREE(spotify_album_page_free, spotify_album_page_t)
SPOTIFY_DEFINE_PAGE_FREE(spotify_playlist_page_free, spotify_playlist_page_t)
SPOTIFY_DEFINE_PAGE_FREE(spotify_artist_page_free, spotify_artist_page_t)
SPOTIFY_DEFINE_PAGE_FREE(spotify_show_page_free, spotify_show_page_t)
SPOTIFY_DEFINE_PAGE_FREE(spotify_track_page_free, spotify_track_page_t)
SPOTIFY_DEFINE_PAGE_FREE(spotify_episode_page_free, spotify_episode_page_t)
SPOTIFY_DEFINE_PAGE_FREE(spotify_playlist_item_page_free, spotify_playlist_item_page_t)

void spotify_search_result_free(spotify_search_result_t *result)
{
    if (result != NULL) {
        spotify_track_page_free(&result->tracks);
        spotify_album_page_free(&result->albums);
        spotify_artist_page_free(&result->artists);
        spotify_playlist_page_free(&result->playlists);
        spotify_show_page_free(&result->shows);
        spotify_episode_page_free(&result->episodes);
        memset(result, 0, sizeof(*result));
    }
}

/* Fills `*out` (which must be empty) from a spec; frees nothing on failure. */
#define SPOTIFY_PARSE_WITH(out_page, spec_value, offset, limit)                                          \
    do {                                                                                                  \
        spotify_page_info_t info_;                                                                        \
        void *items_ = NULL;                                                                              \
        spotify_status_t status_;                                                                         \
                                                                                                          \
        if ((out_page) == NULL) {                                                                         \
            return SPOTIFY_ERR_USAGE;                                                                     \
        }                                                                                                 \
        memset((out_page), 0, sizeof(*(out_page)));                                                       \
        status_ = spotify_parse_page(json, len, &(spec_value), (offset), (limit), &info_, &items_, err,  \
                                     err_cap);                                                            \
        if (status_ == SPOTIFY_OK) {                                                                      \
            (out_page)->info = info_;                                                                     \
            (out_page)->items = items_;                                                                   \
        }                                                                                                 \
        return status_;                                                                                   \
    } while (0)

spotify_status_t spotify_parse_albums_json(const char *json, size_t len, uint32_t req_offset, uint32_t req_limit,
                                           spotify_album_page_t *out, char *err, size_t err_cap)
{
    static const spotify_page_spec_t spec = {NULL, false, sizeof(spotify_album_t), spotify_item_saved_album};

    SPOTIFY_PARSE_WITH(out, spec, req_offset, req_limit);
}

spotify_status_t spotify_parse_playlists_json(const char *json, size_t len, uint32_t req_offset, uint32_t req_limit,
                                              spotify_playlist_page_t *out, char *err, size_t err_cap)
{
    static const spotify_page_spec_t spec = {NULL, false, sizeof(spotify_playlist_t), spotify_item_playlist};

    SPOTIFY_PARSE_WITH(out, spec, req_offset, req_limit);
}

spotify_status_t spotify_parse_artists_json(const char *json, size_t len, uint32_t req_limit,
                                            spotify_artist_page_t *out, char *err, size_t err_cap)
{
    static const spotify_page_spec_t spec = {"artists", true, sizeof(spotify_artist_t), spotify_item_artist};

    SPOTIFY_PARSE_WITH(out, spec, 0U, req_limit);
}

spotify_status_t spotify_parse_shows_json(const char *json, size_t len, uint32_t req_offset, uint32_t req_limit,
                                          spotify_show_page_t *out, char *err, size_t err_cap)
{
    static const spotify_page_spec_t spec = {NULL, false, sizeof(spotify_show_t), spotify_item_saved_show};

    SPOTIFY_PARSE_WITH(out, spec, req_offset, req_limit);
}

spotify_status_t spotify_parse_album_tracks_json(const char *json, size_t len, uint32_t req_offset,
                                                 uint32_t req_limit, spotify_track_page_t *out, char *err,
                                                 size_t err_cap)
{
    static const spotify_page_spec_t spec = {NULL, false, sizeof(spotify_track_t), spotify_item_track};

    SPOTIFY_PARSE_WITH(out, spec, req_offset, req_limit);
}

spotify_status_t spotify_parse_playlist_items_json(const char *json, size_t len, uint32_t req_offset,
                                                   uint32_t req_limit, spotify_playlist_item_page_t *out,
                                                   char *err, size_t err_cap)
{
    static const spotify_page_spec_t spec = {NULL, false, sizeof(spotify_playlist_item_t),
                                             spotify_item_playlist_entry};

    SPOTIFY_PARSE_WITH(out, spec, req_offset, req_limit);
}

spotify_status_t spotify_parse_artist_albums_json(const char *json, size_t len, uint32_t req_offset,
                                                  uint32_t req_limit, spotify_album_page_t *out, char *err,
                                                  size_t err_cap)
{
    static const spotify_page_spec_t spec = {NULL, false, sizeof(spotify_album_t), spotify_item_album};

    SPOTIFY_PARSE_WITH(out, spec, req_offset, req_limit);
}

spotify_status_t spotify_parse_show_episodes_json(const char *json, size_t len, uint32_t req_offset,
                                                  uint32_t req_limit, spotify_episode_page_t *out, char *err,
                                                  size_t err_cap)
{
    static const spotify_page_spec_t spec = {NULL, false, sizeof(spotify_episode_t), spotify_item_episode};

    SPOTIFY_PARSE_WITH(out, spec, req_offset, req_limit);
}

/* ------------------------------------------------------------------ search */

/** The six search types in display order, spelled as in Spotify's `type=` parameter. */
static const struct {
    const char *name;
    uint32_t bit;
} spotify_search_types[] = {
    {"track", SPOTIFY_SEARCH_TRACK},   {"album", SPOTIFY_SEARCH_ALBUM}, {"artist", SPOTIFY_SEARCH_ARTIST},
    {"playlist", SPOTIFY_SEARCH_PLAYLIST}, {"show", SPOTIFY_SEARCH_SHOW},   {"episode", SPOTIFY_SEARCH_EPISODE},
};

#define SPOTIFY_SEARCH_TYPE_COUNT (sizeof(spotify_search_types) / sizeof(spotify_search_types[0]))

const char *spotify_search_type_name(uint32_t bit)
{
    size_t i;

    for (i = 0U; i < SPOTIFY_SEARCH_TYPE_COUNT; ++i) {
        if (spotify_search_types[i].bit == bit) {
            return spotify_search_types[i].name;
        }
    }
    return NULL;
}

bool spotify_parse_search_types(const char *text, uint32_t *mask)
{
    uint32_t found = 0U;
    const char *cursor = text;

    if (text == NULL || mask == NULL || text[0] == '\0') {
        return false;
    }
    for (;;) {
        const char *end = strchr(cursor, ',');
        const size_t len = (end != NULL) ? (size_t)(end - cursor) : strlen(cursor);
        uint32_t bit = 0U;
        size_t i;

        for (i = 0U; i < SPOTIFY_SEARCH_TYPE_COUNT; ++i) {
            if (strlen(spotify_search_types[i].name) == len && strncmp(cursor, spotify_search_types[i].name, len) == 0) {
                bit = spotify_search_types[i].bit;
                break;
            }
        }
        if (bit == 0U) {
            return false; /* unknown, empty ("a,,b", trailing comma) or misspelled */
        }
        found |= bit;
        if (end == NULL) {
            break;
        }
        cursor = end + 1;
    }
    *mask = found;
    return true;
}

bool spotify_search_query_valid(const char *query)
{
    bool has_visible = false;
    size_t len = 0U;

    if (query == NULL) {
        return false;
    }
    for (; query[len] != '\0'; ++len) {
        const unsigned char c = (unsigned char)query[len];

        if (len >= SPOTIFY_SEARCH_QUERY_MAX || c < 0x20U || c == 0x7FU) {
            return false;
        }
        if (c != ' ') {
            has_visible = true;
        }
    }
    return has_visible;
}

/**
 * Parses one type of a search answer. A missing paging object is an empty page (`*found` stays
 * false); Spotify never lets a search reach past offset 1000, so a hint beyond it is dropped.
 */
static spotify_status_t spotify_search_section(const cJSON *root, const char *key, size_t item_size,
                                               spotify_item_fn parse_item, uint32_t offset, uint32_t limit,
                                               spotify_page_info_t *info, void **items, bool *found, char *err,
                                               size_t err_cap)
{
    spotify_page_spec_t spec;
    spotify_status_t status;

    memset(info, 0, sizeof(*info));
    *items = NULL;
    info->limit = limit;
    info->offset = offset;
    if (spotify_json_object(root, key) == NULL) {
        return SPOTIFY_OK;
    }
    *found = true;
    spec.root_key = key;
    spec.cursor = false;
    spec.item_size = item_size;
    spec.parse_item = parse_item;
    status = spotify_parse_page_root(root, &spec, offset, limit, info, items, err, err_cap);
    if (status == SPOTIFY_OK && info->has_next && info->next_offset > SPOTIFY_SEARCH_MAX_OFFSET) {
        info->has_next = false;
    }
    return status;
}

#define SPOTIFY_SEARCH_SECTION(bit, key, item_type, item_fn, page)                                           \
    if ((types & (bit)) != 0U) {                                                                             \
        void *section_items = NULL;                                                                          \
                                                                                                             \
        status = spotify_search_section(root, (key), sizeof(item_type), (item_fn), req_offset, req_limit,    \
                                        &(page).info, &section_items, &found, err, err_cap);                 \
        if (status != SPOTIFY_OK) {                                                                          \
            goto cleanup;                                                                                    \
        }                                                                                                    \
        (page).items = (item_type *)section_items;                                                           \
        out->fetched += (page).info.fetched;                                                                 \
        out->has_next = out->has_next || (page).info.has_next;                                               \
    }

spotify_status_t spotify_parse_search_json(const char *json, size_t len, uint32_t types, uint32_t req_offset,
                                           uint32_t req_limit, spotify_search_result_t *out, char *err,
                                           size_t err_cap)
{
    cJSON *root;
    bool found = false;
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    if (out == NULL) {
        return SPOTIFY_ERR_USAGE;
    }
    memset(out, 0, sizeof(*out));
    out->types = types;
    out->limit = req_limit;
    out->offset = req_offset;
    root = spotify_json_parse(json, len);
    if (root == NULL || !cJSON_IsObject(root)) {
        spotify_set_error(err, err_cap, "Spotify returned an unreadable response");
        goto cleanup;
    }
    SPOTIFY_SEARCH_SECTION(SPOTIFY_SEARCH_TRACK, "tracks", spotify_track_t, spotify_item_track, out->tracks)
    SPOTIFY_SEARCH_SECTION(SPOTIFY_SEARCH_ALBUM, "albums", spotify_album_t, spotify_item_album, out->albums)
    SPOTIFY_SEARCH_SECTION(SPOTIFY_SEARCH_ARTIST, "artists", spotify_artist_t, spotify_item_artist, out->artists)
    SPOTIFY_SEARCH_SECTION(SPOTIFY_SEARCH_PLAYLIST, "playlists", spotify_playlist_t, spotify_item_playlist,
                           out->playlists)
    SPOTIFY_SEARCH_SECTION(SPOTIFY_SEARCH_SHOW, "shows", spotify_show_t, spotify_item_show, out->shows)
    SPOTIFY_SEARCH_SECTION(SPOTIFY_SEARCH_EPISODE, "episodes", spotify_episode_t, spotify_item_episode,
                           out->episodes)
    if (!found) {
        spotify_set_error(err, err_cap, "Spotify returned an unexpected response (no search results section)");
        status = SPOTIFY_ERR_PROTOCOL;
        goto cleanup;
    }
    /* One --offset pages every type, so the next page starts at offset + limit even for a type that returned
     * fewer entries; past SPOTIFY_SEARCH_MAX_OFFSET it could not be requested, hence no hint. */
    out->next_offset = req_offset + req_limit;
    if ((uint64_t)req_offset + (uint64_t)req_limit > (uint64_t)SPOTIFY_SEARCH_MAX_OFFSET) {
        out->has_next = false;
    }
    if (!out->has_next) {
        out->next_offset = 0U;
    }
    status = SPOTIFY_OK;

cleanup:
    cJSON_Delete(root);
    if (status != SPOTIFY_OK) {
        spotify_search_result_free(out);
    }
    return status;
}

spotify_status_t spotify_parse_episode_show_json(const char *json, size_t len, spotify_episode_show_t *out, char *err,
                                                 size_t err_cap)
{
    cJSON *root;
    const cJSON *show;
    char episode_id[SPOTIFY_ID_CAP];
    char uri[SPOTIFY_URI_CAP];
    spotify_status_t status = SPOTIFY_ERR_PROTOCOL;

    if (out == NULL) {
        return SPOTIFY_ERR_USAGE;
    }
    memset(out, 0, sizeof(*out));
    root = spotify_json_parse(json, len);
    show = spotify_json_object(root, "show");
    if (!cJSON_IsObject(root) || !spotify_item_identity(root, "episode", episode_id, uri) ||
        !cJSON_IsObject(show) || !spotify_item_identity(show, "show", out->show_id, uri)) {
        spotify_set_error(err, err_cap, "Spotify returned an episode without a usable show");
        memset(out, 0, sizeof(*out));
        goto cleanup;
    }
    (void)spotify_json_copy_string(show, "name", out->show_name, sizeof(out->show_name));
    status = SPOTIFY_OK;

cleanup:
    cJSON_Delete(root);
    return status;
}

/** One entity object read with the item reader of its list. `*out` is zeroed first and again on failure. */
static spotify_status_t spotify_parse_entity_json(const char *json, size_t len, void *out, size_t elem,
                                                  bool (*reader)(const cJSON *, void *), const char *what, char *err,
                                                  size_t err_cap)
{
    cJSON *root;
    char msg[96];
    spotify_status_t status = SPOTIFY_OK;

    if (out == NULL) {
        return SPOTIFY_ERR_USAGE;
    }
    memset(out, 0, elem);
    root = spotify_json_parse(json, len);
    if (root == NULL || !reader(root, out)) {
        (void)snprintf(msg, sizeof(msg), "Spotify returned a %s without a usable id", what);
        spotify_set_error(err, err_cap, msg);
        memset(out, 0, elem);
        status = SPOTIFY_ERR_PROTOCOL;
    }
    cJSON_Delete(root);
    return status;
}

spotify_status_t spotify_parse_artist_json(const char *json, size_t len, spotify_artist_t *out, char *err,
                                           size_t err_cap)
{
    return spotify_parse_entity_json(json, len, out, sizeof(*out), spotify_item_artist, "artist", err, err_cap);
}

spotify_status_t spotify_parse_playlist_json(const char *json, size_t len, spotify_playlist_t *out, char *err,
                                             size_t err_cap)
{
    return spotify_parse_entity_json(json, len, out, sizeof(*out), spotify_item_playlist, "playlist", err, err_cap);
}

spotify_status_t spotify_parse_show_json(const char *json, size_t len, spotify_show_t *out, char *err,
                                         size_t err_cap)
{
    return spotify_parse_entity_json(json, len, out, sizeof(*out), spotify_item_show, "show", err, err_cap);
}

bool spotify_parse_api_error(const char *json, size_t len, char *err_buf, size_t err_cap)
{
    cJSON *root;
    const cJSON *error;
    bool found = false;

    if (err_buf == NULL || err_cap == 0U) {
        return false;
    }
    err_buf[0] = '\0';
    root = spotify_json_parse(json, len);
    if (root == NULL) {
        return false;
    }
    error = cJSON_GetObjectItemCaseSensitive(root, "error");
    if (cJSON_IsObject(error)) {
        found = spotify_json_copy_string(error, "message", err_buf, err_cap) && err_buf[0] != '\0';
    } else if (cJSON_IsString(error) && error->valuestring != NULL) {
        char description[SPOTIFY_ERR_CAP];
        char code[SPOTIFY_NAME_CAP];

        spotify_sanitize_copy(code, sizeof(code), error->valuestring);
        if (spotify_json_copy_string(root, "error_description", description, sizeof(description)) &&
            description[0] != '\0') {
            (void)snprintf(err_buf, err_cap, "%s: %s", code, description);
        } else {
            (void)snprintf(err_buf, err_cap, "%s", code);
        }
        found = err_buf[0] != '\0';
    }
    cJSON_Delete(root);
    return found;
}

/* ------------------------------------------------------------ HTTP access */

/** Maps a non-200 answer onto a status and a message; `*http_status` receives the HTTP code. */
static spotify_status_t spotify_api_http_error(const http_response_t *resp, long *http_status, char *err,
                                               size_t err_cap)
{
    char detail[SPOTIFY_ERR_CAP / 2U];
    char message[SPOTIFY_ERR_CAP];
    const bool has_detail = spotify_parse_api_error(resp->body, resp->body_len, detail, sizeof(detail));
    const long code = resp->status_code;

    if (http_status != NULL) {
        *http_status = code;
    }
    if (code >= 300 && code < 400) {
        (void)snprintf(message, sizeof(message), "Spotify answered with a redirect (HTTP %ld), which spotic never follows", code);
    } else if (code == 401) {
        (void)snprintf(message, sizeof(message),
                       "Spotify rejected the Web API session (HTTP 401). Run: spotic auth-login");
    } else if (code == 429) {
        char wait[32];

        spotify_format_wait(wait, sizeof(wait), resp->retry_after_s);
        if (resp->retry_after_s >= 60U) {
            (void)snprintf(message, sizeof(message),
                           "Spotify Web API rate limit exceeded (HTTP 429). Retry after %us (about %s).",
                           (unsigned)resp->retry_after_s, wait);
        } else {
            (void)snprintf(message, sizeof(message), "Spotify Web API rate limit exceeded (HTTP 429). Retry after %us.",
                           (unsigned)resp->retry_after_s);
        }
    } else if (code >= 500) {
        (void)snprintf(message, sizeof(message), "the Spotify Web API is unavailable (HTTP %ld)", code);
        spotify_set_error(err, err_cap, message);
        return SPOTIFY_ERR_NETWORK;
    } else if (code == 403) {
        (void)snprintf(message, sizeof(message), "Spotify Web API denied the request (HTTP 403)%s%s",
                       has_detail ? ": " : "", has_detail ? detail : "");
    } else if (code == 404) {
        (void)snprintf(message, sizeof(message), "Spotify Web API: not found (HTTP 404)%s%s",
                       has_detail ? ": " : "", has_detail ? detail : "");
    } else {
        (void)snprintf(message, sizeof(message), "Spotify Web API error (HTTP %ld)%s%s", code,
                       has_detail ? ": " : "", has_detail ? detail : "");
    }
    spotify_set_error(err, err_cap, message);
    return SPOTIFY_ERR_PROTOCOL;
}

/**
 * GETs `path_query` (already built from validated parts) on the API origin. A 401 triggers one token
 * refresh and one retry; every other non-200 becomes an error. On success `resp` owns the body.
 */
static spotify_status_t spotify_api_get(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                        const char *path_query, http_response_t *resp, long *http_status,
                                        char *err, size_t err_cap)
{
    bool refreshed = false;

    if (http_status != NULL) {
        *http_status = 0L;
    }
    if (cfg->error_info != NULL) {
        memset(cfg->error_info, 0, sizeof(*cfg->error_info));
    }
    for (;;) {
        http_request_t req;
        char url[SPOTIFY_URL_CAP + 1024U]; /* origin + the longest path (a percent-encoded search query) */
        char http_err[160];
        char message[SPOTIFY_ERR_CAP];
        spotify_status_t status;

        if (snprintf(url, sizeof(url), "%s%s", cfg->api_url, path_query) >= (int)sizeof(url)) {
            spotify_set_error(err, err_cap, "the request URL is too long");
            return SPOTIFY_ERR_USAGE;
        }
        memset(&req, 0, sizeof(req));
        req.method = HTTP_METHOD_GET;
        req.url = url;
        req.allow_loopback_http = cfg->allow_loopback_http;
        req.bearer_token = creds->access_token;
        req.timeout_ms = cfg->timeout_ms;
        if (http_client_perform(&req, resp, http_err, sizeof(http_err)) != 0) {
            (void)snprintf(message, sizeof(message), "cannot reach the Spotify Web API: %s", http_err);
            spotify_set_error(err, err_cap, message);
            return SPOTIFY_ERR_NETWORK;
        }
        if (resp->status_code == 200) {
            return SPOTIFY_OK;
        }
        if (resp->status_code == 401 && !refreshed) {
            http_response_free(resp);
            refreshed = true;
            status = spotify_auth_refresh(cfg, creds, err, err_cap);
            if (status != SPOTIFY_OK) {
                return status;
            }
            continue;
        }
        status = spotify_api_http_error(resp, http_status, err, err_cap);
        if (cfg->error_info != NULL) {
            cfg->error_info->http_status = resp->status_code;
            cfg->error_info->retry_after_s = resp->retry_after_s;
        }
        http_response_free(resp);
        return status;
    }
}

static spotify_status_t spotify_api_check_paging_to(uint32_t limit, uint32_t max_limit, uint32_t offset,
                                                    uint32_t max_offset, char *err, size_t err_cap)
{
    char message[96];

    if (limit < 1U || limit > max_limit) {
        (void)snprintf(message, sizeof(message), "--limit must be between 1 and %u", (unsigned)max_limit);
        spotify_set_error(err, err_cap, message);
        return SPOTIFY_ERR_USAGE;
    }
    if (offset > max_offset) {
        (void)snprintf(message, sizeof(message), "--offset must be between 0 and %u", (unsigned)max_offset);
        spotify_set_error(err, err_cap, message);
        return SPOTIFY_ERR_USAGE;
    }
    return SPOTIFY_OK;
}

static spotify_status_t spotify_api_check_paging(uint32_t limit, uint32_t max_limit, uint32_t offset, char *err,
                                                 size_t err_cap)
{
    return spotify_api_check_paging_to(limit, max_limit, offset, SPOTIFY_MAX_OFFSET, err, err_cap);
}

/** Validates `input` as an entity id/URI of `type` before it can reach a request path. */
static spotify_status_t spotify_api_entity(const char *input, const char *type, char *id, char *err,
                                           size_t err_cap)
{
    char message[96];

    if (spotic_extract_entity_id(input, type, id, SPOTIFY_ID_CAP) != 0) {
        (void)snprintf(message, sizeof(message), "invalid %s id or URI", type);
        spotify_set_error(err, err_cap, message);
        return SPOTIFY_ERR_USAGE;
    }
    return SPOTIFY_OK;
}

/* Common prologue of the fetch functions: argument checks and a cleared output page. */
#define SPOTIFY_FETCH_PROLOGUE(page)                                  \
    if (cfg == NULL || creds == NULL || (page) == NULL) {            \
        spotify_set_error(err, err_cap, "invalid arguments");        \
        return SPOTIFY_ERR_USAGE;                                     \
    }                                                                 \
    memset((page), 0, sizeof(*(page)))

spotify_status_t spotify_api_get_albums(const spotify_config_t *cfg, spotify_credentials_t *creds, uint32_t limit,
                                        uint32_t offset, spotify_album_page_t *out, char *err, size_t err_cap)
{
    http_response_t resp;
    char path[96];
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_check_paging(limit, SPOTIFY_MAX_LIMIT, offset, err, err_cap);
    if (status != SPOTIFY_OK) {
        return status;
    }
    (void)snprintf(path, sizeof(path), "/v1/me/albums?limit=%u&offset=%u", (unsigned)limit, (unsigned)offset);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_albums_json(resp.body, resp.body_len, offset, limit, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_get_playlists(const spotify_config_t *cfg, spotify_credentials_t *creds, uint32_t limit,
                                           uint32_t offset, spotify_playlist_page_t *out, char *err, size_t err_cap)
{
    http_response_t resp;
    char path[96];
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_check_paging(limit, SPOTIFY_MAX_LIMIT, offset, err, err_cap);
    if (status != SPOTIFY_OK) {
        return status;
    }
    (void)snprintf(path, sizeof(path), "/v1/me/playlists?limit=%u&offset=%u", (unsigned)limit, (unsigned)offset);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_playlists_json(resp.body, resp.body_len, offset, limit, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_get_artists(const spotify_config_t *cfg, spotify_credentials_t *creds, uint32_t limit,
                                         const char *after, spotify_artist_page_t *out, char *err, size_t err_cap)
{
    http_response_t resp;
    char path[160];
    char cursor[SPOTIFY_ID_CAP];
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_check_paging(limit, SPOTIFY_MAX_LIMIT, 0U, err, err_cap);
    if (status != SPOTIFY_OK) {
        return status;
    }
    if (after != NULL) {
        /* The cursor is an artist id: same Base62 rule, and no URI form is accepted here. */
        if (strchr(after, ':') != NULL || spotic_extract_entity_id(after, "artist", cursor, sizeof(cursor)) != 0) {
            spotify_set_error(err, err_cap, "invalid --after cursor");
            return SPOTIFY_ERR_USAGE;
        }
        (void)snprintf(path, sizeof(path), "/v1/me/following?type=artist&limit=%u&after=%s", (unsigned)limit, cursor);
    } else {
        (void)snprintf(path, sizeof(path), "/v1/me/following?type=artist&limit=%u", (unsigned)limit);
    }
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_artists_json(resp.body, resp.body_len, limit, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_get_shows(const spotify_config_t *cfg, spotify_credentials_t *creds, uint32_t limit,
                                       uint32_t offset, spotify_show_page_t *out, char *err, size_t err_cap)
{
    http_response_t resp;
    char path[96];
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_check_paging(limit, SPOTIFY_MAX_LIMIT, offset, err, err_cap);
    if (status != SPOTIFY_OK) {
        return status;
    }
    (void)snprintf(path, sizeof(path), "/v1/me/shows?limit=%u&offset=%u", (unsigned)limit, (unsigned)offset);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_shows_json(resp.body, resp.body_len, offset, limit, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_get_album_tracks(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                              const char *album, uint32_t limit, uint32_t offset,
                                              spotify_track_page_t *out, char *err, size_t err_cap)
{
    http_response_t resp;
    char path[160];
    char id[SPOTIFY_ID_CAP];
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_entity(album, "album", id, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_api_check_paging(limit, SPOTIFY_MAX_LIMIT, offset, err, err_cap);
    }
    if (status != SPOTIFY_OK) {
        return status;
    }
    (void)snprintf(path, sizeof(path), "/v1/albums/%s/tracks?limit=%u&offset=%u", id, (unsigned)limit,
                   (unsigned)offset);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_album_tracks_json(resp.body, resp.body_len, offset, limit, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_get_playlist_items(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                                const char *playlist, uint32_t limit, uint32_t offset,
                                                spotify_playlist_item_page_t *out, char *err, size_t err_cap)
{
    http_response_t resp;
    char path[192];
    char id[SPOTIFY_ID_CAP];
    long http_status = 0L;
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_entity(playlist, "playlist", id, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_api_check_paging(limit, SPOTIFY_MAX_LIMIT, offset, err, err_cap);
    }
    if (status != SPOTIFY_OK) {
        return status;
    }
    /* `additional_types` makes podcast episodes show up instead of being returned as null. */
    (void)snprintf(path, sizeof(path), "/v1/playlists/%s/items?limit=%u&offset=%u&additional_types=track,episode",
                   id, (unsigned)limit, (unsigned)offset);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, &http_status, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_playlist_items_json(resp.body, resp.body_len, offset, limit, out, err, err_cap);
        http_response_free(&resp);
    } else if (status == SPOTIFY_ERR_PROTOCOL && http_status == 403) {
        char message[SPOTIFY_ERR_CAP];

        (void)snprintf(message, sizeof(message),
                       "Spotify Web API denied access to this playlist's items (HTTP 403).\n"
                       "        In Development Mode, Spotify only allows listing items of playlists you own or "
                       "collaborate on.\n"
                       "        You can still play it directly with: spotic play spotify:playlist:%s",
                       id);
        spotify_set_error(err, err_cap, message);
    }
    return status;
}

spotify_status_t spotify_api_get_artist_albums(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                               const char *artist, uint32_t limit, uint32_t offset,
                                               spotify_album_groups_t groups, spotify_album_page_t *out, char *err,
                                               size_t err_cap)
{
    static const char *const k_groups[] = {"", "&include_groups=album,single,compilation", "&include_groups=appears_on"};
    http_response_t resp;
    char path[220];
    char id[SPOTIFY_ID_CAP];
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_entity(artist, "artist", id, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_api_check_paging(limit, SPOTIFY_ARTIST_ALBUMS_MAX_LIMIT, offset, err, err_cap);
    }
    if (status != SPOTIFY_OK) {
        return status;
    }
    if ((unsigned)groups > (unsigned)SPOTIFY_ALBUM_GROUPS_APPEARS_ON) {
        groups = SPOTIFY_ALBUM_GROUPS_ALL;
    }
    (void)snprintf(path, sizeof(path), "/v1/artists/%s/albums?limit=%u&offset=%u%s", id, (unsigned)limit,
                   (unsigned)offset, k_groups[groups]);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_artist_albums_json(resp.body, resp.body_len, offset, limit, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_get_show_episodes(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                               const char *show, uint32_t limit, uint32_t offset,
                                               spotify_episode_page_t *out, char *err, size_t err_cap)
{
    http_response_t resp;
    char path[160];
    char id[SPOTIFY_ID_CAP];
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_entity(show, "show", id, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_api_check_paging(limit, SPOTIFY_MAX_LIMIT, offset, err, err_cap);
    }
    if (status != SPOTIFY_OK) {
        return status;
    }
    (void)snprintf(path, sizeof(path), "/v1/shows/%s/episodes?limit=%u&offset=%u", id, (unsigned)limit,
                   (unsigned)offset);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_show_episodes_json(resp.body, resp.body_len, offset, limit, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_search(const spotify_config_t *cfg, spotify_credentials_t *creds, const char *query,
                                    uint32_t types, uint32_t limit, uint32_t offset, spotify_search_result_t *out,
                                    char *err, size_t err_cap)
{
    http_response_t resp;
    char encoded[SPOTIFY_SEARCH_QUERY_MAX * 3U + 1U]; /* worst case: every byte becomes %XX */
    char type_list[64];
    char path[sizeof(encoded) + 128U];
    size_t i;
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    if (!spotify_search_query_valid(query) || crypto_url_encode(query, encoded, sizeof(encoded)) < 0) {
        spotify_set_error(err, err_cap, "invalid search query");
        return SPOTIFY_ERR_USAGE;
    }
    if (types == 0U || (types & ~SPOTIFY_SEARCH_ALL_TYPES) != 0U) {
        spotify_set_error(err, err_cap, "invalid search types");
        return SPOTIFY_ERR_USAGE;
    }
    status = spotify_api_check_paging_to(limit, SPOTIFY_SEARCH_MAX_LIMIT, offset, SPOTIFY_SEARCH_MAX_OFFSET, err,
                                         err_cap);
    if (status != SPOTIFY_OK) {
        return status;
    }
    type_list[0] = '\0';
    for (i = 0U; i < SPOTIFY_SEARCH_TYPE_COUNT; ++i) {
        if ((types & spotify_search_types[i].bit) != 0U) {
            const size_t used = strlen(type_list);

            (void)snprintf(type_list + used, sizeof(type_list) - used, "%s%s", used > 0U ? "," : "",
                           spotify_search_types[i].name);
        }
    }
    (void)snprintf(path, sizeof(path), "/v1/search?q=%s&type=%s&limit=%u&offset=%u", encoded, type_list,
                   (unsigned)limit, (unsigned)offset);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_search_json(resp.body, resp.body_len, types, offset, limit, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_get_episode_show(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                              const char *episode, spotify_episode_show_t *out, char *err,
                                              size_t err_cap)
{
    http_response_t resp;
    char path[96];
    char id[SPOTIFY_ID_CAP];
    spotify_status_t status;

    SPOTIFY_FETCH_PROLOGUE(out);
    status = spotify_api_entity(episode, "episode", id, err, err_cap);
    if (status != SPOTIFY_OK) {
        return status;
    }
    (void)snprintf(path, sizeof(path), "/v1/episodes/%s", id);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_episode_show_json(resp.body, resp.body_len, out, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

/** One `GET /v1/<collection>/{id}`: the id is validated as Base62 of `type` before it reaches the path. */
static spotify_status_t spotify_api_get_entity(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                               const char *input, const char *type, const char *collection,
                                               void *out, size_t elem, bool (*reader)(const cJSON *, void *),
                                               char *err, size_t err_cap)
{
    http_response_t resp;
    char path[96];
    char id[SPOTIFY_ID_CAP];
    spotify_status_t status;

    if (cfg == NULL || creds == NULL || out == NULL) {
        spotify_set_error(err, err_cap, "invalid arguments");
        return SPOTIFY_ERR_USAGE;
    }
    memset(out, 0, elem);
    status = spotify_api_entity(input, type, id, err, err_cap);
    if (status != SPOTIFY_OK) {
        return status;
    }
    (void)snprintf(path, sizeof(path), "/v1/%s/%s", collection, id);
    memset(&resp, 0, sizeof(resp));
    status = spotify_api_get(cfg, creds, path, &resp, NULL, err, err_cap);
    if (status == SPOTIFY_OK) {
        status = spotify_parse_entity_json(resp.body, resp.body_len, out, elem, reader, type, err, err_cap);
        http_response_free(&resp);
    }
    return status;
}

spotify_status_t spotify_api_get_artist(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                        const char *artist, spotify_artist_t *out, char *err, size_t err_cap)
{
    return spotify_api_get_entity(cfg, creds, artist, "artist", "artists", out, sizeof(*out), spotify_item_artist,
                                  err, err_cap);
}

spotify_status_t spotify_api_get_playlist(const spotify_config_t *cfg, spotify_credentials_t *creds,
                                          const char *playlist, spotify_playlist_t *out, char *err, size_t err_cap)
{
    return spotify_api_get_entity(cfg, creds, playlist, "playlist", "playlists", out, sizeof(*out),
                                  spotify_item_playlist, err, err_cap);
}

spotify_status_t spotify_api_get_show(const spotify_config_t *cfg, spotify_credentials_t *creds, const char *show,
                                      spotify_show_t *out, char *err, size_t err_cap)
{
    return spotify_api_get_entity(cfg, creds, show, "show", "shows", out, sizeof(*out), spotify_item_show, err,
                                  err_cap);
}
