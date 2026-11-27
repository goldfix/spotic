/** @file spotify_browse.c
 *  @brief CLI handlers for the Spotify Web API plane: auth commands, text tables and --json output.
 */

#include "spotify_browse.h"

#include "exit_codes.h"
#include "http_client.h"
#include "platform.h"
#include "spotify_api.h"
#include "spotify_auth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPOTIFY_ROW_LEFT_CAP 1024U
#define SPOTIFY_LOGIN_LINE_CAP 256U

typedef struct {
    char left[SPOTIFY_ROW_LEFT_CAP];
    char uri[SPOTIFY_URI_CAP];
} spotify_row_t;

/* ----------------------------------------------------------------- helpers */

static int spotify_exit_for(spotify_status_t status)
{
    switch (status) {
    case SPOTIFY_OK:
        return SPOTIC_EXIT_OK;
    case SPOTIFY_ERR_USAGE:
        return SPOTIC_EXIT_USAGE;
    case SPOTIFY_ERR_NETWORK:
        return SPOTIC_EXIT_NETWORK;
    case SPOTIFY_ERR_PROTOCOL:
    default:
        return SPOTIC_EXIT_PROTOCOL;
    }
}

/** Prints "spotic: <message>" to stderr and returns the exit code for `status`. */
static int spotify_fail(spotify_status_t status, const char *message)
{
    fprintf(stderr, "spotic: %s\n", (message != NULL && message[0] != '\0') ? message : "operation failed");
    return spotify_exit_for(status);
}

void spotify_format_duration(uint32_t duration_ms, char *out, unsigned out_cap)
{
    const uint32_t total = duration_ms / 1000U;
    const uint32_t hours = total / 3600U;
    const uint32_t minutes = (total % 3600U) / 60U;
    const uint32_t seconds = total % 60U;

    if (out == NULL || out_cap == 0U) {
        return;
    }
    if (hours > 0U) {
        (void)snprintf(out, out_cap, "%u:%02u:%02u", (unsigned)hours, (unsigned)minutes, (unsigned)seconds);
    } else {
        (void)snprintf(out, out_cap, "%02u:%02u", (unsigned)minutes, (unsigned)seconds);
    }
}

/** Display width approximated by the number of UTF-8 code points. */
static size_t spotify_text_width(const char *text)
{
    size_t width = 0U;

    for (; *text != '\0'; ++text) {
        if (((unsigned char)*text & 0xC0U) != 0x80U) {
            ++width;
        }
    }
    return width;
}

/** Prints the rows with the URIs aligned in one column. */
static void spotify_print_rows(const spotify_row_t *rows, size_t count)
{
    size_t widest = 0U;
    size_t i;

    for (i = 0U; i < count; ++i) {
        const size_t width = spotify_text_width(rows[i].left);

        if (rows[i].uri[0] != '\0' && width > widest) {
            widest = width;
        }
    }
    for (i = 0U; i < count; ++i) {
        if (rows[i].uri[0] == '\0') {
            printf("%s\n", rows[i].left);
        } else {
            printf("%s%*s  %s\n", rows[i].left, (int)(widest - spotify_text_width(rows[i].left)), "", rows[i].uri);
        }
    }
}

/** "2013-05-17" -> "2013"; anything that does not start with four digits is shown as is. */
static void spotify_year(const char *release_date, char *out, size_t cap)
{
    size_t i;

    for (i = 0U; i < 4U; ++i) {
        if (release_date[i] < '0' || release_date[i] > '9') {
            (void)snprintf(out, cap, "%s", release_date);
            return;
        }
    }
    (void)snprintf(out, cap, "%.4s", release_date);
}

static void spotify_print_offset_footer(const spotify_page_info_t *info)
{
    if (info->fetched == 0U) {
        return;
    }
    printf("Showing %u-%u of %u", (unsigned)(info->offset + 1U), (unsigned)(info->offset + info->fetched),
           (unsigned)info->total);
    if (info->has_next) {
        printf(" (next: --offset %u)\n", (unsigned)info->next_offset);
    } else {
        fputs(" (end of list)\n", stdout);
    }
}

static void spotify_print_cursor_footer(const spotify_page_info_t *info, const char *kind_plural)
{
    printf("Showing %u %s", (unsigned)info->count, kind_plural);
    if (info->has_next) {
        printf(" (next: --after %s)\n", info->next_after);
    } else {
        fputs(" (end of list)\n", stdout);
    }
}

/** Prints the "empty" notice; returns true when the page has nothing to list. */
static bool spotify_print_if_empty(const spotify_page_info_t *info, const char *empty_message)
{
    if (info->count > 0U) {
        return false;
    }
    if (info->fetched > 0U) {
        puts("No usable items on this page.");
        spotify_print_offset_footer(info);
    } else if (!info->is_cursor && info->offset > 0U && info->total > 0U) {
        printf("No items at offset %u (total %u).\n", (unsigned)info->offset, (unsigned)info->total);
    } else {
        puts(empty_message);
    }
    return true;
}

/* ------------------------------------------------------------------ JSON */

static cJSON *spotify_json_pagination(const spotify_page_info_t *info)
{
    cJSON *pagination = cJSON_CreateObject();

    if (pagination == NULL) {
        return NULL;
    }
    (void)cJSON_AddStringToObject(pagination, "mode", info->is_cursor ? "cursor" : "offset");
    (void)cJSON_AddNumberToObject(pagination, "limit", (double)info->limit);
    if (!info->is_cursor) {
        (void)cJSON_AddNumberToObject(pagination, "offset", (double)info->offset);
    }
    (void)cJSON_AddNumberToObject(pagination, "count", (double)info->count);
    (void)cJSON_AddNumberToObject(pagination, "total", (double)info->total);
    (void)cJSON_AddBoolToObject(pagination, "has_next", info->has_next);
    /* The "next" position is always present and null at the end of the list (documented in README). */
    if (info->is_cursor) {
        if (info->has_next) {
            (void)cJSON_AddStringToObject(pagination, "next_after", info->next_after);
        } else {
            (void)cJSON_AddNullToObject(pagination, "next_after");
        }
    } else if (info->has_next) {
        (void)cJSON_AddNumberToObject(pagination, "next_offset", (double)info->next_offset);
    } else {
        (void)cJSON_AddNullToObject(pagination, "next_offset");
    }
    return pagination;
}

/** Prints {"kind", "pagination", "items"}; takes ownership of `items`. */
static int spotify_emit_json(const char *kind, const spotify_page_info_t *info, cJSON *items)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *pagination = spotify_json_pagination(info);
    char *text = NULL;
    int rc = SPOTIC_EXIT_PROTOCOL;

    if (root == NULL || pagination == NULL || items == NULL || cJSON_AddStringToObject(root, "kind", kind) == NULL) {
        cJSON_Delete(pagination);
        cJSON_Delete(items);
        cJSON_Delete(root);
        fputs("spotic: out of memory\n", stderr);
        return SPOTIC_EXIT_PROTOCOL;
    }
    cJSON_AddItemToObject(root, "pagination", pagination);
    cJSON_AddItemToObject(root, "items", items);
    text = cJSON_PrintUnformatted(root);
    if (text != NULL) {
        printf("%s\n", text);
        rc = SPOTIC_EXIT_OK;
    } else {
        fputs("spotic: out of memory\n", stderr);
    }
    free(text);
    cJSON_Delete(root);
    return rc;
}

static void spotify_json_add_identity(cJSON *object, const char *id, const char *uri, const char *name)
{
    (void)cJSON_AddStringToObject(object, "id", id);
    (void)cJSON_AddStringToObject(object, "uri", uri);
    (void)cJSON_AddStringToObject(object, "name", name);
}

static cJSON *spotify_json_albums(const spotify_album_t *albums, size_t count)
{
    cJSON *array = cJSON_CreateArray();
    size_t i;

    for (i = 0U; array != NULL && i < count; ++i) {
        cJSON *item = cJSON_CreateObject();

        if (item == NULL) {
            break;
        }
        spotify_json_add_identity(item, albums[i].id, albums[i].uri, albums[i].name);
        (void)cJSON_AddStringToObject(item, "artists", albums[i].artists);
        (void)cJSON_AddStringToObject(item, "release_date", albums[i].release_date);
        (void)cJSON_AddStringToObject(item, "album_type", albums[i].album_type);
        (void)cJSON_AddNumberToObject(item, "total_tracks", (double)albums[i].total_tracks);
        cJSON_AddItemToArray(array, item);
    }
    return array;
}

static cJSON *spotify_json_tracks(const spotify_track_t *tracks, size_t count)
{
    cJSON *array = cJSON_CreateArray();
    size_t i;

    for (i = 0U; array != NULL && i < count; ++i) {
        cJSON *item = cJSON_CreateObject();

        if (item == NULL) {
            break;
        }
        spotify_json_add_identity(item, tracks[i].id, tracks[i].uri, tracks[i].name);
        (void)cJSON_AddStringToObject(item, "artists", tracks[i].artists);
        (void)cJSON_AddStringToObject(item, "album", tracks[i].album);
        (void)cJSON_AddNumberToObject(item, "duration_ms", (double)tracks[i].duration_ms);
        (void)cJSON_AddNumberToObject(item, "track_number", (double)tracks[i].track_number);
        (void)cJSON_AddNumberToObject(item, "disc_number", (double)tracks[i].disc_number);
        (void)cJSON_AddBoolToObject(item, "explicit", tracks[i].is_explicit);
        cJSON_AddItemToArray(array, item);
    }
    return array;
}

static cJSON *spotify_json_artists(const spotify_artist_t *artists, size_t count)
{
    cJSON *array = cJSON_CreateArray();
    size_t i;

    for (i = 0U; array != NULL && i < count; ++i) {
        cJSON *item = cJSON_CreateObject();

        if (item == NULL) {
            break;
        }
        spotify_json_add_identity(item, artists[i].id, artists[i].uri, artists[i].name);
        (void)cJSON_AddStringToObject(item, "genres", artists[i].genres);
        cJSON_AddItemToArray(array, item);
    }
    return array;
}

static cJSON *spotify_json_playlists(const spotify_playlist_t *playlists, size_t count)
{
    cJSON *array = cJSON_CreateArray();
    size_t i;

    for (i = 0U; array != NULL && i < count; ++i) {
        cJSON *item = cJSON_CreateObject();

        if (item == NULL) {
            break;
        }
        spotify_json_add_identity(item, playlists[i].id, playlists[i].uri, playlists[i].name);
        (void)cJSON_AddStringToObject(item, "owner", playlists[i].owner);
        (void)cJSON_AddNumberToObject(item, "total_items", (double)playlists[i].total_items);
        (void)cJSON_AddBoolToObject(item, "items_restricted", playlists[i].items_restricted);
        (void)cJSON_AddBoolToObject(item, "public", playlists[i].is_public);
        (void)cJSON_AddBoolToObject(item, "collaborative", playlists[i].collaborative);
        cJSON_AddItemToArray(array, item);
    }
    return array;
}

static cJSON *spotify_json_shows(const spotify_show_t *shows, size_t count)
{
    cJSON *array = cJSON_CreateArray();
    size_t i;

    for (i = 0U; array != NULL && i < count; ++i) {
        cJSON *item = cJSON_CreateObject();

        if (item == NULL) {
            break;
        }
        spotify_json_add_identity(item, shows[i].id, shows[i].uri, shows[i].name);
        (void)cJSON_AddStringToObject(item, "description", shows[i].description);
        (void)cJSON_AddNumberToObject(item, "total_episodes", (double)shows[i].total_episodes);
        cJSON_AddItemToArray(array, item);
    }
    return array;
}

static cJSON *spotify_json_episodes(const spotify_episode_t *episodes, size_t count)
{
    cJSON *array = cJSON_CreateArray();
    size_t i;

    for (i = 0U; array != NULL && i < count; ++i) {
        cJSON *item = cJSON_CreateObject();

        if (item == NULL) {
            break;
        }
        spotify_json_add_identity(item, episodes[i].id, episodes[i].uri, episodes[i].name);
        (void)cJSON_AddStringToObject(item, "release_date", episodes[i].release_date);
        (void)cJSON_AddNumberToObject(item, "duration_ms", (double)episodes[i].duration_ms);
        (void)cJSON_AddBoolToObject(item, "fully_played", episodes[i].fully_played);
        (void)cJSON_AddNumberToObject(item, "resume_position_ms", (double)episodes[i].resume_position_ms);
        cJSON_AddItemToArray(array, item);
    }
    return array;
}

/* -------------------------------------------------------------- row builders */

/*
 * One text row per entity. `number` is the position shown in front of the row; `item` is a pointer to
 * the matching spotify_*_t (the void * signature lets the search view drive every type through one
 * table). The row's URI column is the canonical URI, ready for `spotic play`.
 */

static void spotify_row_album_with(spotify_row_t *row, size_t number, const spotify_album_t *album, bool with_type)
{
    char year[SPOTIFY_DATE_CAP];
    char detail[96];
    char left[SPOTIFY_ROW_LEFT_CAP];

    spotify_year(album->release_date, year, sizeof(year));
    if (with_type) {
        (void)snprintf(detail, sizeof(detail), "%s%s%s%s%u tracks", year, year[0] != '\0' ? ", " : "",
                       album->album_type, album->album_type[0] != '\0' ? ", " : "", (unsigned)album->total_tracks);
    } else {
        (void)snprintf(detail, sizeof(detail), "%s%s%u tracks", year, year[0] != '\0' ? ", " : "",
                       (unsigned)album->total_tracks);
    }
    (void)snprintf(left, sizeof(left), "%s%s%s", album->name, album->artists[0] != '\0' ? " \xE2\x80\x94 " : "",
                   album->artists);
    (void)snprintf(row->left, sizeof(row->left), "%u. %s (%s)", (unsigned)number, left, detail);
    (void)snprintf(row->uri, sizeof(row->uri), "%s", album->uri);
}

static void spotify_row_album_typed(spotify_row_t *row, size_t number, const void *item)
{
    spotify_row_album_with(row, number, (const spotify_album_t *)item, true);
}

static void spotify_row_track(spotify_row_t *row, size_t number, const void *item)
{
    const spotify_track_t *track = (const spotify_track_t *)item;
    char duration[16];
    char album[SPOTIFY_NAME_CAP + 4U];

    spotify_format_duration(track->duration_ms, duration, sizeof(duration));
    (void)snprintf(album, sizeof(album), "%s%s%s", track->album[0] != '\0' ? " (" : "", track->album,
                   track->album[0] != '\0' ? ")" : "");
    (void)snprintf(row->left, sizeof(row->left), "%u. %s%s%s%s [%s]%s", (unsigned)number, track->name,
                   track->artists[0] != '\0' ? " \xE2\x80\x94 " : "", track->artists, album, duration,
                   track->is_explicit ? " (explicit)" : "");
    (void)snprintf(row->uri, sizeof(row->uri), "%s", track->uri);
}

static void spotify_row_artist(spotify_row_t *row, size_t number, const void *item)
{
    const spotify_artist_t *artist = (const spotify_artist_t *)item;

    (void)snprintf(row->left, sizeof(row->left), "%u. %s%s%s%s", (unsigned)number, artist->name,
                   artist->genres[0] != '\0' ? " [" : "", artist->genres, artist->genres[0] != '\0' ? "]" : "");
    (void)snprintf(row->uri, sizeof(row->uri), "%s", artist->uri);
}

/**
 * `in_search` hides the "restricted" marker: the search results do not tell whether the items of a
 * playlist can be listed, so a missing item count there means nothing.
 */
static void spotify_row_playlist_with(spotify_row_t *row, size_t number, const spotify_playlist_t *playlist,
                                      bool in_search)
{
    char detail[64];

    if (playlist->items_restricted) {
        (void)snprintf(detail, sizeof(detail), "%s", in_search ? "" : "[restricted: items not listable]");
    } else {
        (void)snprintf(detail, sizeof(detail), "(%u items)", (unsigned)playlist->total_items);
    }
    (void)snprintf(row->left, sizeof(row->left), "%u. %s%s%s%s%s", (unsigned)number, playlist->name,
                   playlist->owner[0] != '\0' ? " \xE2\x80\x94 " : "", playlist->owner, detail[0] != '\0' ? " " : "",
                   detail);
    (void)snprintf(row->uri, sizeof(row->uri), "%s", playlist->uri);
}

static void spotify_row_playlist(spotify_row_t *row, size_t number, const void *item)
{
    spotify_row_playlist_with(row, number, (const spotify_playlist_t *)item, false);
}

static void spotify_row_playlist_search(spotify_row_t *row, size_t number, const void *item)
{
    spotify_row_playlist_with(row, number, (const spotify_playlist_t *)item, true);
}

static void spotify_row_show(spotify_row_t *row, size_t number, const void *item)
{
    const spotify_show_t *show = (const spotify_show_t *)item;

    (void)snprintf(row->left, sizeof(row->left), "%u. %s (%u episodes)", (unsigned)number, show->name,
                   (unsigned)show->total_episodes);
    (void)snprintf(row->uri, sizeof(row->uri), "%s", show->uri);
}

static void spotify_row_episode(spotify_row_t *row, size_t number, const void *item)
{
    const spotify_episode_t *episode = (const spotify_episode_t *)item;
    char duration[16];

    spotify_format_duration(episode->duration_ms, duration, sizeof(duration));
    (void)snprintf(row->left, sizeof(row->left), "%u. %s (%s) [%s]%s", (unsigned)number, episode->name,
                   episode->release_date, duration, episode->fully_played ? " (played)" : "");
    (void)snprintf(row->uri, sizeof(row->uri), "%s", episode->uri);
}

/* -------------------------------------------------------------- shared run */

/** Loads (and refreshes when needed) the credentials and builds the configuration. */
static int spotify_open_session(const spotify_browse_args_t *args, spotify_config_t *cfg,
                                spotify_credentials_t *creds)
{
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;

    err[0] = '\0';
    status = spotify_config_init(cfg, args->data_dir, args->timeout_ms, err, sizeof(err));
    if (status == SPOTIFY_OK) {
        status = spotify_auth_ensure_valid_token(cfg, creds, err, sizeof(err));
    }
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }
    return SPOTIC_EXIT_OK;
}

/* ----------------------------------------------------------- album listing */

static int spotify_show_albums(const spotify_album_page_t *page, const char *kind, const char *empty_message,
                               bool with_type, bool json)
{
    spotify_row_t *rows;
    size_t i;

    if (json) {
        return spotify_emit_json(kind, &page->info, spotify_json_albums(page->items, page->info.count));
    }
    if (spotify_print_if_empty(&page->info, empty_message)) {
        return SPOTIC_EXIT_OK;
    }
    rows = (spotify_row_t *)calloc(page->info.count, sizeof(*rows));
    if (rows == NULL) {
        fputs("spotic: out of memory\n", stderr);
        return SPOTIC_EXIT_PROTOCOL;
    }
    for (i = 0U; i < page->info.count; ++i) {
        spotify_row_album_with(&rows[i], page->info.offset + i + 1U, &page->items[i], with_type);
    }
    spotify_print_rows(rows, page->info.count);
    spotify_print_offset_footer(&page->info);
    free(rows);
    return SPOTIC_EXIT_OK;
}

int spotify_cmd_albums(const spotify_browse_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_album_page_t page;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    int rc;

    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(args, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_get_albums(&cfg, &creds, args->limit, args->offset, &page, err, sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }
    rc = spotify_show_albums(&page, "albums", "No saved albums found.", false, args->json);
    spotify_album_page_free(&page);
    return rc;
}

int spotify_cmd_artist_albums(const spotify_browse_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_album_page_t page;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    int rc;

    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(args, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_get_artist_albums(&cfg, &creds, args->target, args->limit, args->offset, &page, err,
                                           sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }
    rc = spotify_show_albums(&page, "artist-albums", "No albums found for this artist.", true, args->json);
    spotify_album_page_free(&page);
    return rc;
}

/* --------------------------------------------------------------- playlists */

int spotify_cmd_playlists(const spotify_browse_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_playlist_page_t page;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    spotify_row_t *rows = NULL;
    int rc;
    size_t i;

    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(args, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_get_playlists(&cfg, &creds, args->limit, args->offset, &page, err, sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }

    if (args->json) {
        rc = spotify_emit_json("playlists", &page.info, spotify_json_playlists(page.items, page.info.count));
    } else if (spotify_print_if_empty(&page.info, "No playlists found.")) {
        rc = SPOTIC_EXIT_OK;
    } else {
        rows = (spotify_row_t *)calloc(page.info.count, sizeof(*rows));
        if (rows == NULL) {
            fputs("spotic: out of memory\n", stderr);
            rc = SPOTIC_EXIT_PROTOCOL;
        } else {
            for (i = 0U; i < page.info.count; ++i) {
                spotify_row_playlist(&rows[i], page.info.offset + i + 1U, &page.items[i]);
            }
            spotify_print_rows(rows, page.info.count);
            spotify_print_offset_footer(&page.info);
            rc = SPOTIC_EXIT_OK;
        }
    }
    free(rows);
    spotify_playlist_page_free(&page);
    return rc;
}

/* ------------------------------------------------------------------ artists */

int spotify_cmd_artists(const spotify_browse_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_artist_page_t page;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    spotify_row_t *rows = NULL;
    int rc;
    size_t i;

    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(args, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_get_artists(&cfg, &creds, args->limit, args->after, &page, err, sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }

    if (args->json) {
        rc = spotify_emit_json("artists", &page.info, spotify_json_artists(page.items, page.info.count));
    } else if (page.info.count == 0U) {
        puts("No followed artists found.");
        rc = SPOTIC_EXIT_OK;
    } else {
        rows = (spotify_row_t *)calloc(page.info.count, sizeof(*rows));
        if (rows == NULL) {
            fputs("spotic: out of memory\n", stderr);
            rc = SPOTIC_EXIT_PROTOCOL;
        } else {
            for (i = 0U; i < page.info.count; ++i) {
                spotify_row_artist(&rows[i], i + 1U, &page.items[i]);
            }
            spotify_print_rows(rows, page.info.count);
            spotify_print_cursor_footer(&page.info, "artists");
            rc = SPOTIC_EXIT_OK;
        }
    }
    free(rows);
    spotify_artist_page_free(&page);
    return rc;
}

/* -------------------------------------------------------------------- shows */

int spotify_cmd_shows(const spotify_browse_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_show_page_t page;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    spotify_row_t *rows = NULL;
    int rc;
    size_t i;

    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(args, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_get_shows(&cfg, &creds, args->limit, args->offset, &page, err, sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }

    if (args->json) {
        rc = spotify_emit_json("shows", &page.info, spotify_json_shows(page.items, page.info.count));
    } else if (spotify_print_if_empty(&page.info, "No saved shows found.")) {
        rc = SPOTIC_EXIT_OK;
    } else {
        rows = (spotify_row_t *)calloc(page.info.count, sizeof(*rows));
        if (rows == NULL) {
            fputs("spotic: out of memory\n", stderr);
            rc = SPOTIC_EXIT_PROTOCOL;
        } else {
            for (i = 0U; i < page.info.count; ++i) {
                spotify_row_show(&rows[i], page.info.offset + i + 1U, &page.items[i]);
            }
            spotify_print_rows(rows, page.info.count);
            spotify_print_offset_footer(&page.info);
            rc = SPOTIC_EXIT_OK;
        }
    }
    free(rows);
    spotify_show_page_free(&page);
    return rc;
}

/* ------------------------------------------------------------- album tracks */

int spotify_cmd_album_tracks(const spotify_browse_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_track_page_t page;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    spotify_row_t *rows = NULL;
    int rc;
    size_t i;

    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(args, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_get_album_tracks(&cfg, &creds, args->target, args->limit, args->offset, &page, err,
                                          sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }

    if (args->json) {
        rc = spotify_emit_json("album-tracks", &page.info, spotify_json_tracks(page.items, page.info.count));
    } else if (spotify_print_if_empty(&page.info, "No tracks found for this album.")) {
        rc = SPOTIC_EXIT_OK;
    } else {
        rows = (spotify_row_t *)calloc(page.info.count, sizeof(*rows));
        if (rows == NULL) {
            fputs("spotic: out of memory\n", stderr);
            rc = SPOTIC_EXIT_PROTOCOL;
        } else {
            for (i = 0U; i < page.info.count; ++i) {
                spotify_row_track(&rows[i], page.info.offset + i + 1U, &page.items[i]);
            }
            spotify_print_rows(rows, page.info.count);
            spotify_print_offset_footer(&page.info);
            rc = SPOTIC_EXIT_OK;
        }
    }
    free(rows);
    spotify_track_page_free(&page);
    return rc;
}

/* ----------------------------------------------------------- playlist items */

int spotify_cmd_playlist_items(const spotify_browse_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_playlist_item_page_t page;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    spotify_row_t *rows = NULL;
    int rc;
    size_t i;

    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(args, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_get_playlist_items(&cfg, &creds, args->target, args->limit, args->offset, &page, err,
                                            sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }

    if (args->json) {
        cJSON *array = cJSON_CreateArray();

        for (i = 0U; array != NULL && i < page.info.count; ++i) {
            const spotify_playlist_item_t *entry = &page.items[i];
            cJSON *item = cJSON_CreateObject();

            if (item == NULL) {
                break;
            }
            (void)cJSON_AddStringToObject(item, "item_type", entry->item_type);
            spotify_json_add_identity(item, entry->id, entry->uri, entry->name);
            (void)cJSON_AddStringToObject(item, "subtitle", entry->subtitle);
            (void)cJSON_AddNumberToObject(item, "duration_ms", (double)entry->duration_ms);
            (void)cJSON_AddBoolToObject(item, "is_local", entry->is_local);
            cJSON_AddItemToArray(array, item);
        }
        rc = spotify_emit_json("playlist-items", &page.info, array);
    } else if (spotify_print_if_empty(&page.info, "No items found in this playlist.")) {
        rc = SPOTIC_EXIT_OK;
    } else {
        rows = (spotify_row_t *)calloc(page.info.count, sizeof(*rows));
        if (rows == NULL) {
            fputs("spotic: out of memory\n", stderr);
            rc = SPOTIC_EXIT_PROTOCOL;
        } else {
            for (i = 0U; i < page.info.count; ++i) {
                const spotify_playlist_item_t *entry = &page.items[i];
                char duration[16];
                const char *marker = "";

                spotify_format_duration(entry->duration_ms, duration, sizeof(duration));
                if (entry->is_local) {
                    marker = " (local file)";
                } else if (strcmp(entry->item_type, "episode") == 0) {
                    marker = " (episode)";
                }
                (void)snprintf(rows[i].left, sizeof(rows[i].left), "%u. %s%s%s [%s]%s",
                               (unsigned)(page.info.offset + i + 1U), entry->name,
                               entry->subtitle[0] != '\0' ? " \xE2\x80\x94 " : "", entry->subtitle, duration, marker);
                (void)snprintf(rows[i].uri, sizeof(rows[i].uri), "%s", entry->uri);
            }
            spotify_print_rows(rows, page.info.count);
            spotify_print_offset_footer(&page.info);
            rc = SPOTIC_EXIT_OK;
        }
    }
    free(rows);
    spotify_playlist_item_page_free(&page);
    return rc;
}

/* ------------------------------------------------------------ show episodes */

int spotify_cmd_show_episodes(const spotify_browse_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_episode_page_t page;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    spotify_row_t *rows = NULL;
    int rc;
    size_t i;

    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(args, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_get_show_episodes(&cfg, &creds, args->target, args->limit, args->offset, &page, err,
                                           sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }

    if (args->json) {
        rc = spotify_emit_json("show-episodes", &page.info, spotify_json_episodes(page.items, page.info.count));
    } else if (spotify_print_if_empty(&page.info, "No episodes found for this show.")) {
        rc = SPOTIC_EXIT_OK;
    } else {
        rows = (spotify_row_t *)calloc(page.info.count, sizeof(*rows));
        if (rows == NULL) {
            fputs("spotic: out of memory\n", stderr);
            rc = SPOTIC_EXIT_PROTOCOL;
        } else {
            for (i = 0U; i < page.info.count; ++i) {
                spotify_row_episode(&rows[i], page.info.offset + i + 1U, &page.items[i]);
            }
            spotify_print_rows(rows, page.info.count);
            spotify_print_offset_footer(&page.info);
            rc = SPOTIC_EXIT_OK;
        }
    }
    free(rows);
    spotify_episode_page_free(&page);
    return rc;
}

/* ------------------------------------------------------------------ search */

typedef void (*spotify_row_fn)(spotify_row_t *row, size_t number, const void *item);

/** Prints one titled block of search results (rows aligned per block). Returns false when out of memory. */
static bool spotify_search_print_section(const char *title, const spotify_page_info_t *info, const void *items,
                                         size_t item_size, spotify_row_fn make_row, bool *first)
{
    spotify_row_t *rows;
    size_t i;

    if (!*first) {
        putchar('\n');
    }
    *first = false;
    if (info->count == 0U) {
        printf("%s: %s\n", title, info->fetched > 0U ? "no usable results" : "no results");
        return true;
    }
    rows = (spotify_row_t *)calloc(info->count, sizeof(*rows));
    if (rows == NULL) {
        return false;
    }
    for (i = 0U; i < info->count; ++i) {
        make_row(&rows[i], info->offset + i + 1U, (const unsigned char *)items + i * item_size);
    }
    printf("%s\n", title);
    spotify_print_rows(rows, info->count);
    free(rows);
    return true;
}

/** Number of results Spotify returned for the requested types (skipped entries included). */
static size_t spotify_search_fetched(const spotify_search_result_t *r)
{
    size_t total = 0U;

    total += ((r->types & SPOTIFY_SEARCH_TRACK) != 0U) ? r->tracks.info.fetched : 0U;
    total += ((r->types & SPOTIFY_SEARCH_ALBUM) != 0U) ? r->albums.info.fetched : 0U;
    total += ((r->types & SPOTIFY_SEARCH_ARTIST) != 0U) ? r->artists.info.fetched : 0U;
    total += ((r->types & SPOTIFY_SEARCH_PLAYLIST) != 0U) ? r->playlists.info.fetched : 0U;
    total += ((r->types & SPOTIFY_SEARCH_SHOW) != 0U) ? r->shows.info.fetched : 0U;
    total += ((r->types & SPOTIFY_SEARCH_EPISODE) != 0U) ? r->episodes.info.fetched : 0U;
    return total;
}

/** True when any requested type has more results (the next page starts at offset + limit for all). */
static bool spotify_search_has_next(const spotify_search_result_t *r)
{
    return (((r->types & SPOTIFY_SEARCH_TRACK) != 0U) && r->tracks.info.has_next) ||
           (((r->types & SPOTIFY_SEARCH_ALBUM) != 0U) && r->albums.info.has_next) ||
           (((r->types & SPOTIFY_SEARCH_ARTIST) != 0U) && r->artists.info.has_next) ||
           (((r->types & SPOTIFY_SEARCH_PLAYLIST) != 0U) && r->playlists.info.has_next) ||
           (((r->types & SPOTIFY_SEARCH_SHOW) != 0U) && r->shows.info.has_next) ||
           (((r->types & SPOTIFY_SEARCH_EPISODE) != 0U) && r->episodes.info.has_next);
}

static int spotify_search_text(const spotify_search_args_t *args, const spotify_search_result_t *r)
{
    bool first = true;
    bool ok = true;

    if (spotify_search_fetched(r) == 0U) {
        if (r->offset > 0U) {
            printf("No more results for \"%s\" at offset %u.\n", args->query, (unsigned)r->offset);
        } else {
            printf("No results for \"%s\".\n", args->query);
        }
        return SPOTIC_EXIT_OK;
    }
    if ((r->types & SPOTIFY_SEARCH_TRACK) != 0U) {
        ok = ok && spotify_search_print_section("Tracks", &r->tracks.info, r->tracks.items, sizeof(spotify_track_t),
                                                spotify_row_track, &first);
    }
    if ((r->types & SPOTIFY_SEARCH_ALBUM) != 0U) {
        ok = ok && spotify_search_print_section("Albums", &r->albums.info, r->albums.items, sizeof(spotify_album_t),
                                                spotify_row_album_typed, &first);
    }
    if ((r->types & SPOTIFY_SEARCH_ARTIST) != 0U) {
        ok = ok && spotify_search_print_section("Artists", &r->artists.info, r->artists.items,
                                                sizeof(spotify_artist_t), spotify_row_artist, &first);
    }
    if ((r->types & SPOTIFY_SEARCH_PLAYLIST) != 0U) {
        ok = ok && spotify_search_print_section("Playlists", &r->playlists.info, r->playlists.items,
                                                sizeof(spotify_playlist_t), spotify_row_playlist_search, &first);
    }
    if ((r->types & SPOTIFY_SEARCH_SHOW) != 0U) {
        ok = ok && spotify_search_print_section("Shows", &r->shows.info, r->shows.items, sizeof(spotify_show_t),
                                                spotify_row_show, &first);
    }
    if ((r->types & SPOTIFY_SEARCH_EPISODE) != 0U) {
        ok = ok && spotify_search_print_section("Episodes", &r->episodes.info, r->episodes.items,
                                                sizeof(spotify_episode_t), spotify_row_episode, &first);
    }
    if (!ok) {
        fputs("spotic: out of memory\n", stderr);
        return SPOTIC_EXIT_PROTOCOL;
    }
    if (spotify_search_has_next(r)) {
        printf("\nNext page: --offset %u\n", (unsigned)(r->offset + r->limit));
    } else {
        puts("\nEnd of results.");
    }
    return SPOTIC_EXIT_OK;
}

/** Adds `{"pagination":..., "items":[...]}` under `key`; takes ownership of `items`. */
static bool spotify_search_add_json(cJSON *results, const char *key, const spotify_page_info_t *info, cJSON *items)
{
    cJSON *section = cJSON_CreateObject();
    cJSON *pagination = spotify_json_pagination(info);

    if (section == NULL || pagination == NULL || items == NULL) {
        cJSON_Delete(section);
        cJSON_Delete(pagination);
        cJSON_Delete(items);
        return false;
    }
    cJSON_AddItemToObject(section, "pagination", pagination);
    cJSON_AddItemToObject(section, "items", items);
    cJSON_AddItemToObject(results, key, section);
    return true;
}

static int spotify_search_json(const spotify_search_args_t *args, const spotify_search_result_t *r)
{
    static const struct {
        const char *name;
        uint32_t bit;
    } kinds[] = {
        {"track", SPOTIFY_SEARCH_TRACK},       {"album", SPOTIFY_SEARCH_ALBUM},
        {"artist", SPOTIFY_SEARCH_ARTIST},     {"playlist", SPOTIFY_SEARCH_PLAYLIST},
        {"show", SPOTIFY_SEARCH_SHOW},         {"episode", SPOTIFY_SEARCH_EPISODE},
    };
    cJSON *root = cJSON_CreateObject();
    cJSON *types = cJSON_CreateArray();
    cJSON *results = cJSON_CreateObject();
    char *text = NULL;
    bool ok = (root != NULL && types != NULL && results != NULL);
    int rc = SPOTIC_EXIT_PROTOCOL;
    size_t i;

    for (i = 0U; ok && i < sizeof(kinds) / sizeof(kinds[0]); ++i) {
        if ((r->types & kinds[i].bit) != 0U) {
            cJSON *name = cJSON_CreateString(kinds[i].name);

            if (name == NULL) {
                ok = false;
            } else {
                cJSON_AddItemToArray(types, name);
            }
        }
    }
    if ((r->types & SPOTIFY_SEARCH_TRACK) != 0U) {
        ok = ok && spotify_search_add_json(results, "tracks", &r->tracks.info,
                                           spotify_json_tracks(r->tracks.items, r->tracks.info.count));
    }
    if ((r->types & SPOTIFY_SEARCH_ALBUM) != 0U) {
        ok = ok && spotify_search_add_json(results, "albums", &r->albums.info,
                                           spotify_json_albums(r->albums.items, r->albums.info.count));
    }
    if ((r->types & SPOTIFY_SEARCH_ARTIST) != 0U) {
        ok = ok && spotify_search_add_json(results, "artists", &r->artists.info,
                                           spotify_json_artists(r->artists.items, r->artists.info.count));
    }
    if ((r->types & SPOTIFY_SEARCH_PLAYLIST) != 0U) {
        ok = ok && spotify_search_add_json(results, "playlists", &r->playlists.info,
                                           spotify_json_playlists(r->playlists.items, r->playlists.info.count));
    }
    if ((r->types & SPOTIFY_SEARCH_SHOW) != 0U) {
        ok = ok && spotify_search_add_json(results, "shows", &r->shows.info,
                                           spotify_json_shows(r->shows.items, r->shows.info.count));
    }
    if ((r->types & SPOTIFY_SEARCH_EPISODE) != 0U) {
        ok = ok && spotify_search_add_json(results, "episodes", &r->episodes.info,
                                           spotify_json_episodes(r->episodes.items, r->episodes.info.count));
    }
    if (ok) {
        const bool has_next = spotify_search_has_next(r);

        ok = cJSON_AddStringToObject(root, "kind", "search") != NULL &&
             cJSON_AddStringToObject(root, "query", args->query) != NULL &&
             cJSON_AddNumberToObject(root, "limit", (double)r->limit) != NULL &&
             cJSON_AddNumberToObject(root, "offset", (double)r->offset) != NULL &&
             cJSON_AddBoolToObject(root, "has_next", has_next) != NULL &&
             (has_next ? cJSON_AddNumberToObject(root, "next_offset", (double)(r->offset + r->limit))
                       : cJSON_AddNullToObject(root, "next_offset")) != NULL;
    }
    if (ok) {
        cJSON_AddItemToObject(root, "types", types);
        cJSON_AddItemToObject(root, "results", results);
        types = NULL;
        results = NULL;
        text = cJSON_PrintUnformatted(root);
        if (text != NULL) {
            printf("%s\n", text);
            rc = SPOTIC_EXIT_OK;
        }
    }
    if (rc != SPOTIC_EXIT_OK) {
        fputs("spotic: out of memory\n", stderr);
    }
    free(text);
    cJSON_Delete(types);
    cJSON_Delete(results);
    cJSON_Delete(root);
    return rc;
}

int spotify_cmd_search(const spotify_search_args_t *args)
{
    spotify_browse_args_t session;
    spotify_config_t cfg;
    spotify_credentials_t creds;
    spotify_search_result_t result;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;
    int rc;

    memset(&session, 0, sizeof(session));
    session.data_dir = args->data_dir;
    session.timeout_ms = args->timeout_ms;
    memset(&creds, 0, sizeof(creds));
    rc = spotify_open_session(&session, &cfg, &creds);
    if (rc != SPOTIC_EXIT_OK) {
        return rc;
    }
    err[0] = '\0';
    status = spotify_api_search(&cfg, &creds, args->query, args->types, args->limit, args->offset, &result, err,
                                sizeof(err));
    spotify_credentials_wipe(&creds);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }
    rc = args->json ? spotify_search_json(args, &result) : spotify_search_text(args, &result);
    spotify_search_result_free(&result);
    return rc;
}

/* ---------------------------------------------------------------- auth: login */

/** Reads one line from stdin into `out` (without the line break); false on EOF or an over-long line. */
static bool spotify_read_line(char *out, size_t cap)
{
    size_t len;

    if (fgets(out, (int)cap, stdin) == NULL) {
        return false;
    }
    len = strlen(out);
    if (len > 0U && out[len - 1U] != '\n' && len + 1U >= cap) {
        return false; /* longer than any client id: do not truncate silently */
    }
    while (len > 0U && (out[len - 1U] == '\n' || out[len - 1U] == '\r' || out[len - 1U] == ' ' ||
                        out[len - 1U] == '\t')) {
        out[--len] = '\0';
    }
    return true;
}

int spotify_cmd_auth_login(const spotify_auth_args_t *args)
{
    spotify_config_t cfg;
    spotify_login_t login;
    char err[SPOTIFY_ERR_CAP];
    char typed[SPOTIFY_LOGIN_LINE_CAP];
    const char *client_id = args->client_id;
    spotify_status_t status;
    char path[SPOTIC_PATH_CAP];

    err[0] = '\0';
    status = spotify_config_init(&cfg, args->data_dir, args->timeout_ms, err, sizeof(err));
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }

    /* The guidance comes first: it explains what the client id is before asking for it. */
    printf("=== Spotify Web API Login (OAuth 2.0 PKCE) ===\n"
           "1. Open https://developer.spotify.com/dashboard (Spotify Premium account required).\n"
           "2. Create or open your app and add this exact Redirect URI in Settings:\n"
           "     http://127.0.0.1:%u/callback\n"
           "3. Ensure your Spotify account is listed under User Management (Development Mode).\n\n",
           (unsigned)args->redirect_port);
    if (client_id == NULL) {
        if (!args->use_stdin) {
            fputs("Client ID: ", stdout);
            (void)fflush(stdout);
        }
        if (!spotify_read_line(typed, sizeof(typed))) {
            return spotify_fail(SPOTIFY_ERR_USAGE, "no client id received");
        }
        client_id = typed;
    }

    status = spotify_login_begin(&cfg, client_id, args->redirect_port, &login, err, sizeof(err));
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }
    /* Flushed on purpose: scripts and tests read this URL while the command is still waiting. */
    printf("Open this URL in your browser to authorize spotic:\n\n  %s\n\n"
           "Waiting for callback on %s (timeout: %us)...\n",
           login.authorize_url, login.redirect_uri, (unsigned)(args->timeout_ms / 1000U));
    (void)fflush(stdout);

    status = spotify_login_wait(&cfg, &login, args->timeout_ms, err, sizeof(err));
    spotify_login_end(&login);
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }
    if (platform_path_join(path, sizeof(path), cfg.data_dir, "web_auth.json") != 0) {
        path[0] = '\0';
    }
    printf("Authenticated with Spotify Web API. Credentials saved to %s.\n", path);
    return SPOTIC_EXIT_OK;
}

/* ------------------------------------------------------- auth: status, logout */

int spotify_cmd_auth_status(const spotify_auth_args_t *args)
{
    spotify_config_t cfg;
    spotify_credentials_t creds;
    char err[SPOTIFY_ERR_CAP];
    char masked[16];
    spotify_status_t status;
    const int64_t now = platform_unix_time_s();
    int rc = SPOTIC_EXIT_OK;

    memset(&creds, 0, sizeof(creds));
    err[0] = '\0';
    status = spotify_config_init(&cfg, args->data_dir, args->timeout_ms, err, sizeof(err));
    if (status == SPOTIFY_OK) {
        status = spotify_credentials_load(&cfg, &creds, err, sizeof(err));
    }
    if (status != SPOTIFY_OK) {
        return spotify_fail(status, err);
    }
    spotify_mask_client_id(creds.client_id, masked, sizeof(masked));

    if (args->json) {
        cJSON *root = cJSON_CreateObject();
        char *text;

        if (root == NULL) {
            rc = spotify_fail(SPOTIFY_ERR_PROTOCOL, "out of memory");
        } else {
            (void)cJSON_AddBoolToObject(root, "logged_in", true);
            (void)cJSON_AddStringToObject(root, "client_id", masked);
            (void)cJSON_AddBoolToObject(root, "token_valid", spotify_credentials_token_valid(&creds, now));
            (void)cJSON_AddNumberToObject(root, "expires_at", (double)creds.expires_at);
            (void)cJSON_AddStringToObject(root, "scope", creds.scope);
            text = cJSON_PrintUnformatted(root);
            if (text != NULL) {
                printf("%s\n", text);
            } else {
                rc = spotify_fail(SPOTIFY_ERR_PROTOCOL, "out of memory");
            }
            free(text);
            cJSON_Delete(root);
        }
    } else {
        puts("Spotify Web API: logged in");
        printf("Client ID: %s\n", masked);
        if (spotify_credentials_token_valid(&creds, now)) {
            const int64_t left = creds.expires_at - now;

            printf("Access token: valid (expires in %lldm)\n", (long long)((left + 59) / 60));
        } else {
            puts("Access token: expired (it is renewed automatically on the next request)");
        }
        printf("Scopes: %s\n", creds.scope[0] != '\0' ? creds.scope : "(not reported)");
    }
    spotify_credentials_wipe(&creds);
    return rc;
}

int spotify_cmd_auth_logout(const spotify_auth_args_t *args)
{
    spotify_config_t cfg;
    char err[SPOTIFY_ERR_CAP];
    spotify_status_t status;

    err[0] = '\0';
    status = spotify_config_init(&cfg, args->data_dir, args->timeout_ms, err, sizeof(err));
    if (status == SPOTIFY_OK) {
        const bool existed = spotify_credentials_exist(&cfg);

        status = spotify_credentials_delete(&cfg, err, sizeof(err));
        if (status == SPOTIFY_OK) {
            puts(existed ? "Logged out: the Spotify Web API credentials were deleted."
                         : "Already logged out.");
            return SPOTIC_EXIT_OK;
        }
    }
    return spotify_fail(status, err);
}
