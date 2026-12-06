/** @file tui_web.c
 *  @brief The Web API worker thread of the TUI (see tui_web.h).
 */

#include "tui_web.h"

#include "http_client.h"
#include "platform.h"

#include <stdio.h>
#include <string.h>

#define TUI_WEB_WAIT_MS 200U

size_t tui_web_item_size(tui_web_kind_t kind)
{
    switch (kind) {
    case TUI_WEB_ARTISTS:
        return sizeof(spotify_artist_t);
    case TUI_WEB_ARTIST_ALBUMS:
        return sizeof(spotify_album_t);
    case TUI_WEB_ALBUM_TRACKS:
        return sizeof(spotify_track_t);
    case TUI_WEB_PLAYLISTS:
        return sizeof(spotify_playlist_t);
    case TUI_WEB_PLAYLIST_ITEMS:
        return sizeof(spotify_playlist_item_t);
    case TUI_WEB_SHOWS:
        return sizeof(spotify_show_t);
    case TUI_WEB_SHOW_EPISODES:
        return sizeof(spotify_episode_t);
    case TUI_WEB_SEARCH:
    case TUI_WEB_EPISODE_SHOW:
    case TUI_WEB_GET_ARTIST:
    case TUI_WEB_GET_PLAYLIST:
    case TUI_WEB_GET_SHOW:
    case TUI_WEB_KIND_COUNT:
    default:
        return 0U; /* not a list: nothing to cache */
    }
}

uint32_t tui_web_page_limit(tui_web_kind_t kind)
{
    if (kind == TUI_WEB_SEARCH) {
        return SPOTIFY_SEARCH_DEFAULT_LIMIT;
    }
    return (kind == TUI_WEB_ARTIST_ALBUMS) ? SPOTIFY_ARTIST_ALBUMS_MAX_LIMIT : SPOTIFY_MAX_LIMIT;
}

bool tui_web_result_page(const tui_web_result_t *res, const spotify_page_info_t **info, const void **items)
{
    if (res == NULL || res->status != SPOTIFY_OK) {
        return false;
    }
    switch (res->kind) {
    case TUI_WEB_ARTISTS:
        *info = &res->page.artists.info;
        *items = res->page.artists.items;
        return true;
    case TUI_WEB_ARTIST_ALBUMS:
        *info = &res->page.albums.info;
        *items = res->page.albums.items;
        return true;
    case TUI_WEB_ALBUM_TRACKS:
        *info = &res->page.tracks.info;
        *items = res->page.tracks.items;
        return true;
    case TUI_WEB_PLAYLISTS:
        *info = &res->page.playlists.info;
        *items = res->page.playlists.items;
        return true;
    case TUI_WEB_PLAYLIST_ITEMS:
        *info = &res->page.items.info;
        *items = res->page.items.items;
        return true;
    case TUI_WEB_SHOWS:
        *info = &res->page.shows.info;
        *items = res->page.shows.items;
        return true;
    case TUI_WEB_SHOW_EPISODES:
        *info = &res->page.episodes.info;
        *items = res->page.episodes.items;
        return true;
    case TUI_WEB_SEARCH:
    case TUI_WEB_EPISODE_SHOW:
    case TUI_WEB_GET_ARTIST:
    case TUI_WEB_GET_PLAYLIST:
    case TUI_WEB_GET_SHOW:
    case TUI_WEB_KIND_COUNT:
    default:
        return false;
    }
}

void tui_web_result_free(tui_web_result_t *res)
{
    if (res == NULL) {
        return;
    }
    switch (res->kind) {
    case TUI_WEB_ARTISTS:
        spotify_artist_page_free(&res->page.artists);
        break;
    case TUI_WEB_ARTIST_ALBUMS:
        spotify_album_page_free(&res->page.albums);
        break;
    case TUI_WEB_ALBUM_TRACKS:
        spotify_track_page_free(&res->page.tracks);
        break;
    case TUI_WEB_PLAYLISTS:
        spotify_playlist_page_free(&res->page.playlists);
        break;
    case TUI_WEB_PLAYLIST_ITEMS:
        spotify_playlist_item_page_free(&res->page.items);
        break;
    case TUI_WEB_SHOWS:
        spotify_show_page_free(&res->page.shows);
        break;
    case TUI_WEB_SHOW_EPISODES:
        spotify_episode_page_free(&res->page.episodes);
        break;
    case TUI_WEB_SEARCH:
        spotify_search_result_free(&res->page.search);
        break;
    case TUI_WEB_EPISODE_SHOW:
    case TUI_WEB_GET_ARTIST:
    case TUI_WEB_GET_PLAYLIST:
    case TUI_WEB_GET_SHOW:
    case TUI_WEB_KIND_COUNT:
    default:
        break;
    }
    memset(&res->page, 0, sizeof(res->page));
}

/* ------------------------------------------------------------------ thread */

static bool tui_web_abort_check(void *ctx)
{
    tui_web_t *w = (tui_web_t *)ctx;
    bool stop;

    platform_mutex_lock(&w->mutex);
    stop = w->stop;
    platform_mutex_unlock(&w->mutex);
    return stop;
}

/** Runs one request; `res` is cleared first and receives either a page or the failure. */
static void tui_web_execute(tui_web_t *w, spotify_credentials_t *creds, const tui_web_request_t *req,
                            tui_web_result_t *res)
{
    const uint32_t limit = tui_web_page_limit(req->kind);
    const char *after = (req->after[0] != '\0') ? req->after : NULL;
    spotify_status_t status = SPOTIFY_ERR_USAGE;

    switch (req->kind) {
    case TUI_WEB_ARTISTS:
        status = spotify_api_get_artists(&w->config, creds, limit, after, &res->page.artists, res->error,
                                         sizeof(res->error));
        break;
    case TUI_WEB_ARTIST_ALBUMS:
        status = spotify_api_get_artist_albums(&w->config, creds, req->id, limit, req->offset, req->groups,
                                               &res->page.albums, res->error, sizeof(res->error));
        break;
    case TUI_WEB_ALBUM_TRACKS:
        status = spotify_api_get_album_tracks(&w->config, creds, req->id, limit, req->offset, &res->page.tracks,
                                              res->error, sizeof(res->error));
        break;
    case TUI_WEB_PLAYLISTS:
        status = spotify_api_get_playlists(&w->config, creds, limit, req->offset, &res->page.playlists, res->error,
                                           sizeof(res->error));
        break;
    case TUI_WEB_PLAYLIST_ITEMS:
        status = spotify_api_get_playlist_items(&w->config, creds, req->id, limit, req->offset, &res->page.items,
                                                res->error, sizeof(res->error));
        break;
    case TUI_WEB_SHOWS:
        status = spotify_api_get_shows(&w->config, creds, limit, req->offset, &res->page.shows, res->error,
                                       sizeof(res->error));
        break;
    case TUI_WEB_SHOW_EPISODES:
        status = spotify_api_get_show_episodes(&w->config, creds, req->id, limit, req->offset, &res->page.episodes,
                                               res->error, sizeof(res->error));
        break;
    case TUI_WEB_SEARCH:
        /* spotify_api_search() validates the query and percent-encodes it: it can never add a parameter. */
        status = spotify_api_search(&w->config, creds, req->query, SPOTIFY_SEARCH_ALL_TYPES, limit, req->offset,
                                    &res->page.search, res->error, sizeof(res->error));
        break;
    case TUI_WEB_EPISODE_SHOW:
        status = spotify_api_get_episode_show(&w->config, creds, req->id, &res->page.episode_show, res->error,
                                              sizeof(res->error));
        break;
    case TUI_WEB_GET_ARTIST:
        status = spotify_api_get_artist(&w->config, creds, req->id, &res->page.artist, res->error,
                                        sizeof(res->error));
        break;
    case TUI_WEB_GET_PLAYLIST:
        status = spotify_api_get_playlist(&w->config, creds, req->id, &res->page.playlist, res->error,
                                          sizeof(res->error));
        break;
    case TUI_WEB_GET_SHOW:
        status = spotify_api_get_show(&w->config, creds, req->id, &res->page.show, res->error, sizeof(res->error));
        break;
    case TUI_WEB_KIND_COUNT:
    default:
        break;
    }
    res->status = status;
    if (status != SPOTIFY_OK) {
        res->http_status = w->error_info.http_status;
        res->retry_after_s = w->error_info.retry_after_s;
        if (res->error[0] == '\0') {
            (void)snprintf(res->error, sizeof(res->error), "%s", "the request failed");
        }
    }
}

/** Pushes `res` into the result ring, waiting while it is full. Returns false when the worker must stop. */
static bool tui_web_publish(tui_web_t *w, const tui_web_result_t *res)
{
    bool stored = false;

    platform_mutex_lock(&w->mutex);
    while (!w->stop && w->result_count >= TUI_WEB_RESULT_CAP) {
        (void)platform_cond_wait_ms(&w->cond, &w->mutex, TUI_WEB_WAIT_MS);
    }
    if (!w->stop) {
        w->results[(w->result_head + w->result_count) % TUI_WEB_RESULT_CAP] = *res;
        ++w->result_count;
        stored = true;
    }
    platform_mutex_unlock(&w->mutex);
    return stored;
}

/**
 * Waits until `ready_at_ms` (the end of the last request plus the pause) so that two requests to Spotify are never
 * closer than that. @return false when the worker was stopped meanwhile.
 */
static bool tui_web_pace(tui_web_t *w, uint64_t ready_at_ms)
{
    bool go = true;

    platform_mutex_lock(&w->mutex);
    for (;;) {
        const uint64_t now = platform_now_ms();

        if (w->stop) {
            go = false;
            break;
        }
        if (now >= ready_at_ms) {
            break;
        }
        /* A post wakes the wait too: the loop simply goes back to sleep for what is left. */
        (void)platform_cond_wait_ms(&w->cond, &w->mutex, (uint32_t)(ready_at_ms - now));
    }
    platform_mutex_unlock(&w->mutex);
    return go;
}

static void tui_web_thread(void *arg)
{
    tui_web_t *w = (tui_web_t *)arg;
    spotify_credentials_t creds;
    bool have_creds = false;
    uint64_t blocked_until_ms = 0U;
    uint64_t ready_at_ms = 0U; /* when the next call to Spotify may start */

    memset(&creds, 0, sizeof(creds));
    http_client_set_abort_check(tui_web_abort_check, w);
    for (;;) {
        tui_web_request_t req;
        tui_web_result_t res;
        uint64_t now;

        platform_mutex_lock(&w->mutex);
        while (!w->stop && w->queue_count == 0U) {
            (void)platform_cond_wait_ms(&w->cond, &w->mutex, TUI_WEB_WAIT_MS);
        }
        if (w->stop) {
            platform_mutex_unlock(&w->mutex);
            break;
        }
        req = w->queue[w->queue_head];
        w->queue_head = (w->queue_head + 1U) % TUI_WEB_QUEUE_CAP;
        --w->queue_count;
        platform_mutex_unlock(&w->mutex);

        memset(&res, 0, sizeof(res));
        res.request_id = req.request_id;
        res.kind = req.kind;
        res.offset = req.offset;
        memcpy(res.id, req.id, sizeof(res.id));
        memcpy(res.after, req.after, sizeof(res.after));
        res.id[sizeof(res.id) - 1U] = '\0';
        res.after[sizeof(res.after) - 1U] = '\0';

        now = platform_now_ms();
        if (now < blocked_until_ms) {
            const unsigned wait_s = (unsigned)((blocked_until_ms - now + 999U) / 1000U);
            char wait_text[32];

            res.status = SPOTIFY_ERR_PROTOCOL;
            res.http_status = 429L;
            res.retry_after_s = wait_s;
            spotify_format_wait(wait_text, sizeof(wait_text), wait_s);
            (void)snprintf(res.error, sizeof(res.error),
                           "Spotify rate limit reached: waiting %s before the next request.", wait_text);
        } else {
            if (!tui_web_pace(w, ready_at_ms)) {
                break; /* `res` holds nothing yet */
            }
            if (!have_creds || !spotify_credentials_token_valid(&creds, platform_unix_time_s())) {
                have_creds = (spotify_auth_ensure_valid_token(&w->config, &creds, res.error, sizeof(res.error)) ==
                              SPOTIFY_OK);
                if (!have_creds) {
                    spotify_credentials_wipe(&creds);
                    res.status = SPOTIFY_ERR_PROTOCOL;
                    if (res.error[0] == '\0') {
                        (void)snprintf(res.error, sizeof(res.error), "%s", "the Web API login is not usable");
                    }
                }
            }
            if (have_creds) {
                res.error[0] = '\0';
                tui_web_execute(w, &creds, &req, &res);
                if (res.http_status == 429L) {
                    uint32_t block_s = res.retry_after_s;

                    if (block_s == 0U) {
                        block_s = 1U;
                    }
                    blocked_until_ms = platform_now_ms() + (uint64_t)block_s * 1000U;
                }
            }
            ready_at_ms = platform_now_ms() + w->min_gap_ms; /* also after a failed login: it was a call too */
        }
        if (!tui_web_publish(w, &res)) {
            tui_web_result_free(&res);
            break;
        }
    }
    http_client_set_abort_check(NULL, NULL);
    spotify_credentials_wipe(&creds);
}

/* --------------------------------------------------------------------- API */

int tui_web_start(tui_web_t *w, const spotify_config_t *config, uint32_t min_gap_ms)
{
    memset(w, 0, sizeof(*w));
    w->min_gap_ms = (min_gap_ms > TUI_WEB_MIN_GAP_MAX_MS) ? TUI_WEB_MIN_GAP_MAX_MS : min_gap_ms;
    w->config = *config;
    w->config.error_info = &w->error_info;
    if (platform_mutex_init(&w->mutex) != 0) {
        return -1;
    }
    if (platform_cond_init(&w->cond) != 0) {
        platform_mutex_destroy(&w->mutex);
        return -1;
    }
    if (platform_thread_create(&w->thread, tui_web_thread, w) != 0) {
        platform_cond_destroy(&w->cond);
        platform_mutex_destroy(&w->mutex);
        return -1;
    }
    w->started = true;
    return 0;
}

int tui_web_post(tui_web_t *w, const tui_web_request_t *req)
{
    int rc = -1;

    if (!w->started || (unsigned)req->kind >= (unsigned)TUI_WEB_KIND_COUNT ||
        memchr(req->id, '\0', sizeof(req->id)) == NULL || memchr(req->after, '\0', sizeof(req->after)) == NULL ||
        memchr(req->query, '\0', sizeof(req->query)) == NULL) {
        return -1;
    }
    platform_mutex_lock(&w->mutex);
    if (!w->stop && w->queue_count < TUI_WEB_QUEUE_CAP) {
        w->queue[(w->queue_head + w->queue_count) % TUI_WEB_QUEUE_CAP] = *req;
        ++w->queue_count;
        rc = 0;
        platform_cond_broadcast(&w->cond);
    }
    platform_mutex_unlock(&w->mutex);
    return rc;
}

bool tui_web_take_result(tui_web_t *w, tui_web_result_t *out)
{
    bool found = false;

    if (!w->started) {
        return false;
    }
    platform_mutex_lock(&w->mutex);
    if (w->result_count > 0U) {
        *out = w->results[w->result_head];
        memset(&w->results[w->result_head], 0, sizeof(w->results[w->result_head]));
        w->result_head = (w->result_head + 1U) % TUI_WEB_RESULT_CAP;
        --w->result_count;
        found = true;
        platform_cond_broadcast(&w->cond); /* the worker may be waiting for room */
    }
    platform_mutex_unlock(&w->mutex);
    return found;
}

void tui_web_stop(tui_web_t *w)
{
    unsigned i;

    if (!w->started) {
        return;
    }
    platform_mutex_lock(&w->mutex);
    w->stop = true;
    platform_cond_broadcast(&w->cond);
    platform_mutex_unlock(&w->mutex);
    (void)platform_thread_join(&w->thread);
    for (i = 0U; i < w->result_count; ++i) {
        tui_web_result_free(&w->results[(w->result_head + i) % TUI_WEB_RESULT_CAP]);
    }
    w->result_count = 0U;
    platform_cond_destroy(&w->cond);
    platform_mutex_destroy(&w->mutex);
    w->started = false;
}
