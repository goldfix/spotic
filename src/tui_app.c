/** @file tui_app.c
 *  @brief TUI state machine, Help text and main loop (see tui_app.h).
 */

#include "tui_app.h"

#include "exit_codes.h"
#include "platform.h"
#include "tui_render.h"
#include "tui_screen.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TUI_POLL_MS 100U
#define TUI_HELP_MAX_W 84U
#define TUI_HELP_MAX_H 24U

/* ------------------------------------------------------------------ Help */

/* Every line must fit 50 columns so the popup works at the minimum terminal size (60 x 16). The text is
 * ASCII on purpose: arrows would not survive an ASCII-only terminal. */
static const char *const k_help_lines[] = {
    "Sections",
    "  A         Artists (again: A-Z / Spotify order)",
    "  P         Playlists",
    "  C         Podcasts",
    "  R         Radio (again: A-Z / Spotify order)",
    "  F or /    Search the catalog (see below)",
    "",
    "Navigation",
    "  Tab       Move focus left <-> right",
    "  Up/Down   Previous / next item",
    "  PgUp/PgDn Previous / next page",
    "  Enter     Open, confirm or play",
    "  Esc       Go back, close search or this help",
    "",
    "Search",
    "  Type      Words go in the Search: box. While",
    "            typing no other key is a shortcut",
    "  Left/Right/Home/End/Del/Backspace  Edit",
    "  Enter     Search; then open the selected",
    "            result (the search closes)",
    "  Up/Down   Select a result (PgUp/PgDn: page)",
    "  F or /    Edit the query again",
    "  Esc       Close the search",
    "  Space, Left, Right, S, T work on results",
    "",
    "Playback",
    "  Space     Play / Pause",
    "  Left      Previous track",
    "  Right     Next track",
    "  S         Shuffle on / off",
    "  T         Repeat: off > context > track > off",
    "",
    "Library",
    "  Y         Sync artists, playlists & podcasts",
    "",
    "System",
    "  H or F1   Open or close this help",
    "  Q         Quit",
};

unsigned tui_help_line_count(void)
{
    return (unsigned)(sizeof(k_help_lines) / sizeof(k_help_lines[0]));
}

const char *tui_help_line(unsigned index)
{
    return (index < tui_help_line_count()) ? k_help_lines[index] : NULL;
}

void tui_help_geometry(unsigned cols, unsigned rows, unsigned *x, unsigned *y, unsigned *w, unsigned *h,
                       unsigned *content_rows)
{
    unsigned width = (cols > 4U) ? cols - 4U : 1U;
    unsigned height = (rows > 4U) ? rows - 4U : 1U;

    if (width > TUI_HELP_MAX_W) {
        width = TUI_HELP_MAX_W;
    }
    if (height > TUI_HELP_MAX_H) {
        height = TUI_HELP_MAX_H;
    }
    *w = width;
    *h = height;
    *x = (cols > width) ? (cols - width) / 2U : 0U;
    *y = (rows > height) ? (rows - height) / 2U : 0U;
    /* top border, bottom border and the indicator row are not text */
    *content_rows = (height > 3U) ? height - 3U : 1U;
}

unsigned tui_app_help_max_scroll(const tui_app_t *app)
{
    unsigned x;
    unsigned y;
    unsigned w;
    unsigned h;
    unsigned content;

    tui_help_geometry(app->cols, app->rows, &x, &y, &w, &h, &content);
    return (tui_help_line_count() > content) ? tui_help_line_count() - content : 0U;
}

/* ------------------------------------------------------------- environment */

static bool tui_utf8_named(const char *locale)
{
    size_t i;

    for (i = 0U; locale[i] != '\0'; ++i) {
        if (tolower((unsigned char)locale[i]) == 'u' && tolower((unsigned char)locale[i + 1U]) == 't' &&
            tolower((unsigned char)locale[i + 2U]) == 'f') {
            const char *rest = &locale[i + 3U];

            if (*rest == '-') {
                ++rest;
            }
            if (*rest == '8') {
                return true;
            }
        }
    }
    return false;
}

bool tui_ascii_mode(const char *spotic_ascii, const char *term, const char *lc_all, const char *lc_ctype,
                    const char *lang, bool windows)
{
    const char *locale = NULL;

    if (spotic_ascii != NULL && spotic_ascii[0] != '\0') {
        return strcmp(spotic_ascii, "0") != 0;
    }
    if (term != NULL && (strcmp(term, "linux") == 0 || strcmp(term, "dumb") == 0)) {
        return true;
    }
    if (windows) {
        return false;
    }
    if (lc_all != NULL && lc_all[0] != '\0') {
        locale = lc_all;
    } else if (lc_ctype != NULL && lc_ctype[0] != '\0') {
        locale = lc_ctype;
    } else if (lang != NULL && lang[0] != '\0') {
        locale = lang;
    }
    return locale != NULL && !tui_utf8_named(locale);
}

bool tui_ascii_wanted(void)
{
#if defined(_WIN32)
    const bool windows = true;
#else
    const bool windows = false;
#endif
    return tui_ascii_mode(getenv("SPOTIC_ASCII"), getenv("TERM"), getenv("LC_ALL"), getenv("LC_CTYPE"),
                          getenv("LANG"), windows);
}

/* ------------------------------------------------------------------- state */

void tui_app_init(tui_app_t *app, unsigned cols, unsigned rows, bool ascii)
{
    memset(app, 0, sizeof(*app));
    app->section = TUI_SECTION_ARTISTS;
    app->focus = TUI_FOCUS_LEFT;
    app->cols = cols;
    app->rows = rows;
    app->ascii = ascii;
    app->dirty = true;
    tui_views_init(&app->views, cols, rows, 0U);
    tui_search_init(&app->search);
    tui_search_resize(&app->search, cols, rows);
    library_store_init(&app->library);
    library_store_init(&app->sync.staged);
}

void tui_app_free(tui_app_t *app)
{
    tui_views_free(&app->views);
    tui_search_free(&app->search);
    library_store_free(&app->library);
    library_store_free(&app->sync.staged);
}

void tui_app_set_library(tui_app_t *app, library_store_t *lib, const char *spotic_dir)
{
    library_store_free(&app->library);
    app->library = *lib;
    library_store_init(lib); /* moved: the caller's copy is empty and owns nothing */
    (void)snprintf(app->spotic_dir, sizeof(app->spotic_dir), "%s", (spotic_dir != NULL) ? spotic_dir : "");
    tui_views_load_library(&app->views, &app->library, app->now_ms);
    app->dirty = true;
}

/* -------------------------------------------------------------- library sync */

static const tui_web_kind_t k_sync_kinds[4] = {TUI_WEB_KIND_COUNT, TUI_WEB_ARTISTS, TUI_WEB_PLAYLISTS, TUI_WEB_SHOWS};

bool tui_library_sync_active(const tui_app_t *app)
{
    return app->sync.phase != TUI_SYNC_IDLE;
}

/** How many items of the list being fetched have arrived. */
static size_t tui_sync_loaded(const tui_sync_t *s)
{
    switch (s->phase) {
    case TUI_SYNC_ARTISTS:
        return s->staged.artist_count;
    case TUI_SYNC_PLAYLISTS:
        return s->staged.playlist_count;
    case TUI_SYNC_PODCASTS:
        return s->staged.podcast_count;
    case TUI_SYNC_IDLE:
    default:
        return 0U;
    }
}

void tui_library_sync_text(const tui_app_t *app, char *out, size_t cap)
{
    static const char *const k_names[4] = {"", "Artists", "Playlists", "Podcasts"};

    if (cap == 0U) {
        return;
    }
    if (app->sync.phase == TUI_SYNC_IDLE) {
        out[0] = '\0';
        return;
    }
    (void)snprintf(out, cap, "Fetching %s... (%u loaded)", k_names[app->sync.phase],
                   (unsigned)tui_sync_loaded(&app->sync));
}

/** Ends the sync without writing anything: what was fetched is dropped. */
static void tui_sync_end(tui_app_t *app)
{
    library_store_free(&app->sync.staged);
    library_store_init(&app->sync.staged);
    app->sync.phase = TUI_SYNC_IDLE;
    app->sync.inflight_id = 0U;
    app->sync.next_offset = 0U;
    app->sync.next_after[0] = '\0';
    app->dirty = true;
}

static void tui_sync_abort(tui_app_t *app, const char *why)
{
    tui_sync_end(app);
    tui_app_set_toast(app, why, app->now_ms);
}

/** Queues the request of the page the sync is at. False when the outbox is full. */
static bool tui_sync_request(tui_app_t *app)
{
    tui_sync_t *s = &app->sync;
    tui_web_request_t req;

    memset(&req, 0, sizeof(req));
    req.request_id = tui_views_new_request_id(&app->views);
    req.kind = k_sync_kinds[s->phase];
    req.offset = s->next_offset;
    (void)snprintf(req.after, sizeof(req.after), "%s", s->next_after);
    if (!tui_views_push_request(&app->views, &req)) {
        return false;
    }
    s->inflight_id = req.request_id;
    return true;
}

static void tui_library_sync_start(tui_app_t *app)
{
    if (tui_library_sync_active(app)) {
        return;
    }
    library_store_init(&app->sync.staged);
    app->sync.phase = TUI_SYNC_ARTISTS;
    app->sync.next_offset = 0U;
    app->sync.next_after[0] = '\0';
    app->dirty = true;
    if (!tui_sync_request(app)) {
        tui_sync_abort(app, "Too many pending requests.");
    }
}

/** What a finished sync tells the user: what was added, what changed, what did not fit. */
static void tui_sync_summary(const library_merge_stats_t *st, char *out, size_t cap)
{
    const size_t updated = st->artists_updated + st->playlists_updated + st->podcasts_updated;
    const size_t skipped = st->artists_skipped + st->playlists_skipped + st->podcasts_skipped;
    size_t used = (size_t)snprintf(out, cap, "Sync complete:");
    bool any = false;

#define TUI_SYNC_PART(count, label)                                                                        \
    do {                                                                                                   \
        if ((count) > 0U && used < cap) {                                                                  \
            used += (size_t)snprintf(out + used, cap - used, "%s +%u %s", any ? "," : "", (unsigned)(count), \
                                     (label));                                                             \
            any = true;                                                                                    \
        }                                                                                                  \
    } while (0)
    TUI_SYNC_PART(st->artists_added, "artists");
    TUI_SYNC_PART(st->playlists_added, "playlists");
    TUI_SYNC_PART(st->podcasts_added, "podcasts");
#undef TUI_SYNC_PART
    if (updated > 0U && used < cap) {
        used += (size_t)snprintf(out + used, cap - used, "%s %u updated", any ? "," : "", (unsigned)updated);
        any = true;
    }
    if (!any && used < cap) {
        used += (size_t)snprintf(out + used, cap - used, " library is up to date");
    }
    if (skipped > 0U && used < cap) {
        (void)snprintf(out + used, cap - used, " (limit %u reached, %u not added)", (unsigned)LIBRARY_MAX_ITEMS,
                       (unsigned)skipped);
    }
}

/** Every page arrived: merge into a copy, save it, and only then swap it in (all or nothing). */
static void tui_sync_commit(tui_app_t *app)
{
    library_store_t merged;
    library_merge_stats_t stats;
    char err[SPOTIFY_ERR_CAP];
    char text[TUI_SOLOIST_ERROR_CAP];
    bool changed;

    if (!library_store_clone(&merged, &app->library)) {
        tui_sync_abort(app, "Out of memory.");
        return;
    }
    memset(&stats, 0, sizeof(stats));
    changed = library_store_merge_artists(&merged, app->sync.staged.artists, app->sync.staged.artist_count, &stats);
    changed = library_store_merge_playlists(&merged, app->sync.staged.playlists, app->sync.staged.playlist_count,
                                            &stats) ||
              changed;
    changed = library_store_merge_podcasts(&merged, app->sync.staged.podcasts, app->sync.staged.podcast_count,
                                           &stats) ||
              changed;
    if (changed && app->spotic_dir[0] != '\0') {
        err[0] = '\0';
        if (library_store_save(app->spotic_dir, &merged, err, sizeof(err)) != SPOTIFY_OK) {
            library_store_free(&merged);
            (void)snprintf(text, sizeof(text), "Sync failed, library not saved: %s", err);
            tui_sync_abort(app, text);
            return;
        }
    }
    library_store_free(&app->library); /* unchanged, `merged` is an equal copy: swapping it is harmless */
    app->library = merged;
    tui_views_load_library(&app->views, &app->library, app->now_ms);
    tui_sync_end(app);
    tui_sync_summary(&stats, text, sizeof(text));
    tui_app_set_toast(app, text, app->now_ms);
}

/** Takes the answer to the page the sync asked for. */
static void tui_sync_apply(tui_app_t *app, const tui_web_result_t *res)
{
    tui_sync_t *s = &app->sync;
    const spotify_page_info_t *info = NULL;
    const void *items = NULL;
    size_t i;
    bool more;

    s->inflight_id = 0U;
    if (!tui_web_result_page(res, &info, &items)) {
        tui_sync_abort(app, (res->error[0] != '\0') ? res->error : "The sync failed.");
        return;
    }
    for (i = 0U; info->count > 0U && items != NULL && i < info->count; ++i) {
        int rc = 0;

        if (s->phase == TUI_SYNC_ARTISTS) {
            rc = library_store_upsert_artist(&s->staged, &((const spotify_artist_t *)items)[i], NULL);
        } else if (s->phase == TUI_SYNC_PLAYLISTS) {
            rc = library_store_upsert_playlist(&s->staged, &((const spotify_playlist_t *)items)[i], NULL);
        } else {
            rc = library_store_upsert_podcast(&s->staged, &((const spotify_show_t *)items)[i], NULL);
        }
        if (rc != 0 && tui_sync_loaded(s) < LIBRARY_MAX_ITEMS) {
            tui_sync_abort(app, "Out of memory.");
            return;
        }
    }
    /* A page without items ends the list whatever it claims, like in the views: no endless requests. */
    more = info->has_next && info->count > 0U && tui_sync_loaded(s) < LIBRARY_MAX_ITEMS;
    if (more) {
        s->next_offset = info->next_offset;
        (void)snprintf(s->next_after, sizeof(s->next_after), "%s", info->next_after);
    } else if (s->phase == TUI_SYNC_PODCASTS) {
        tui_sync_commit(app);
        return;
    } else {
        s->phase = (tui_sync_phase_t)((int)s->phase + 1);
        s->next_offset = 0U;
        s->next_after[0] = '\0';
    }
    app->dirty = true;
    if (!tui_sync_request(app)) {
        tui_sync_abort(app, "Too many pending requests.");
    }
}

/** Shows what the views want the user to know (a local file that cannot be played, a failed page, ...). */
static void tui_app_take_notice(tui_app_t *app)
{
    char text[TUI_VIEWS_NOTICE_CAP];

    if (tui_views_take_notice(&app->views, text, sizeof(text)) ||
        tui_search_take_notice(&app->search, text, sizeof(text))) {
        tui_app_set_toast(app, text, app->now_ms);
    }
}

/** Queues a request for the worker; when the outbox is full the search shows that it could not be sent. */
static void tui_app_send(tui_app_t *app, const tui_web_request_t *req)
{
    if (!tui_views_push_request(&app->views, req)) {
        tui_search_request_failed(&app->search, req);
    }
}

/** Shows `target` in its section (the search closes) and gives the focus to the panel that has it. */
static void tui_app_open_target(tui_app_t *app, const tui_open_target_t *target)
{
    app->section = tui_views_open(&app->views, target, &app->focus, app->now_ms);
    tui_search_close(&app->search);
    app->dirty = true;
}

bool tui_app_apply_result(tui_app_t *app, const tui_web_result_t *res)
{
    if (tui_library_sync_active(app) && res->request_id == app->sync.inflight_id) {
        tui_sync_apply(app, res);
        return true;
    }
    if (res->kind == TUI_WEB_SEARCH) {
        return tui_search_apply_result(&app->search, res);
    }
    if (res->kind == TUI_WEB_EPISODE_SHOW) {
        tui_open_target_t target;

        if (tui_search_take_lookup(&app->search, res, &target)) {
            tui_app_open_target(app, &target);
        }
        return true;
    }
    return tui_views_apply_result(&app->views, app->section, res, app->now_ms);
}

void tui_app_request_not_sent(tui_app_t *app, const tui_web_request_t *req)
{
    if (tui_library_sync_active(app) && req->request_id == app->sync.inflight_id) {
        tui_sync_abort(app, "The Web API worker is busy.");
    } else if (req->kind == TUI_WEB_SEARCH || req->kind == TUI_WEB_EPISODE_SHOW) {
        tui_search_request_failed(&app->search, req);
    } else {
        tui_views_request_failed(&app->views, req);
    }
    app->dirty = true;
}

bool tui_app_pump_web(tui_app_t *app, tui_web_t *web)
{
    tui_web_result_t res;
    tui_web_request_t req;
    bool changed = false;

    while (tui_web_take_result(web, &res)) {
        changed = tui_app_apply_result(app, &res) || changed;
        tui_web_result_free(&res);
    }
    while (tui_views_take_request(&app->views, &req)) {
        if (tui_web_post(web, &req) != 0) {
            tui_app_request_not_sent(app, &req);
            changed = true;
        }
    }
    tui_app_take_notice(app);
    if (changed) {
        app->dirty = true;
    }
    return changed;
}

void tui_app_resize(tui_app_t *app, unsigned cols, unsigned rows)
{
    unsigned max_scroll;

    app->cols = cols;
    app->rows = rows;
    tui_views_resize(&app->views, app->section, cols, rows);
    tui_search_resize(&app->search, cols, rows);
    max_scroll = tui_app_help_max_scroll(app);
    if (app->help_scroll > max_scroll) {
        app->help_scroll = max_scroll;
    }
    app->dirty = true;
}

bool tui_app_toast_active(const tui_app_t *app, uint64_t now_ms)
{
    return app->toast_until_ms != 0U && now_ms < app->toast_until_ms;
}

void tui_app_set_toast(tui_app_t *app, const char *text, uint64_t now_ms)
{
    (void)snprintf(app->toast, sizeof(app->toast), "%s", text);
    app->toast_until_ms = now_ms + TUI_TOAST_MS;
    app->dirty = true;
}

uint32_t tui_app_elapsed_second(const tui_app_t *app, uint64_t now_ms)
{
    return soloist_playback_position_at(&app->snap.playback, now_ms) / 1000U;
}

bool tui_app_sync(tui_app_t *app, const tui_soloist_snapshot_t *snap, uint64_t now_ms)
{
    if (snap->version == app->snap.version) {
        return false;
    }
    app->snap = *snap;
    if (snap->error_seq != app->seen_error_seq) {
        app->seen_error_seq = snap->error_seq;
        tui_app_set_toast(app, snap->last_error, now_ms);
    }
    app->dirty = true;
    return true;
}

void tui_app_tick(tui_app_t *app, uint64_t now_ms)
{
    if (tui_app_elapsed_second(app, now_ms) != app->drawn_second ||
        tui_app_toast_active(app, now_ms) != app->drawn_toast) {
        app->dirty = true;
    }
}

void tui_app_mark_drawn(tui_app_t *app, uint64_t now_ms)
{
    app->drawn_second = tui_app_elapsed_second(app, now_ms);
    app->drawn_toast = tui_app_toast_active(app, now_ms);
    app->dirty = false;
}

/* --------------------------------------------------------------------- keys */

/** Lower-case ASCII letter of a one-byte character key, '/' included; 0 for anything else. */
static char tui_key_letter(const tui_input_event_t *ev)
{
    if (ev->kind != TUI_KEY_CHAR || ev->utf8_len != 1U) {
        return '\0';
    }
    return (char)tolower((unsigned char)ev->utf8[0]);
}

static void tui_app_select(tui_app_t *app, tui_section_t section)
{
    tui_search_close(&app->search);
    app->section = section;
    app->focus = TUI_FOCUS_LEFT;
    app->dirty = true;
    (void)tui_views_select_section(&app->views, section, app->now_ms);
}

static void tui_app_scroll_help(tui_app_t *app, const tui_input_event_t *ev)
{
    unsigned x;
    unsigned y;
    unsigned w;
    unsigned h;
    unsigned content;
    const unsigned max_scroll = tui_app_help_max_scroll(app);
    const unsigned before = app->help_scroll;
    unsigned page;

    tui_help_geometry(app->cols, app->rows, &x, &y, &w, &h, &content);
    page = (content > 1U) ? content - 1U : 1U;
    switch (ev->kind) {
    case TUI_KEY_UP:
        app->help_scroll = (app->help_scroll > 0U) ? app->help_scroll - 1U : 0U;
        break;
    case TUI_KEY_DOWN:
        app->help_scroll = (app->help_scroll < max_scroll) ? app->help_scroll + 1U : max_scroll;
        break;
    case TUI_KEY_PGUP:
        app->help_scroll = (app->help_scroll > page) ? app->help_scroll - page : 0U;
        break;
    case TUI_KEY_PGDN:
        app->help_scroll = (max_scroll - app->help_scroll > page) ? app->help_scroll + page : max_scroll;
        break;
    case TUI_KEY_HOME:
        app->help_scroll = 0U;
        break;
    case TUI_KEY_END:
        app->help_scroll = max_scroll;
        break;
    default:
        break;
    }
    if (app->help_scroll != before) {
        app->dirty = true;
    }
}

static void tui_app_toggle_help(tui_app_t *app)
{
    app->help_open = !app->help_open;
    app->help_scroll = 0U;
    app->dirty = true;
}

/** Esc in the box or in the results: the search closes and the focus goes to the left panel underneath. */
static void tui_app_close_search(tui_app_t *app)
{
    tui_search_close(&app->search);
    app->focus = TUI_FOCUS_LEFT;
    app->dirty = true;
}

/** Enter in the results: opens, plays, looks up or pages, as tui_search_enter() says. True when `out_cmd` is set. */
static bool tui_app_search_enter(tui_app_t *app, tui_scmd_t *out_cmd)
{
    const tui_search_action_t act = tui_search_enter(&app->search);
    tui_web_request_t req;

    switch (act.kind) {
    case TUI_SA_OPEN:
        tui_app_open_target(app, &act.target);
        break;
    case TUI_SA_PLAY:
        out_cmd->kind = TUI_SCMD_PLAY_URI;
        (void)snprintf(out_cmd->uri, sizeof(out_cmd->uri), "%s", act.uri);
        return true;
    case TUI_SA_LOOKUP:
        if (tui_search_start_lookup(&app->search, act.id, tui_views_new_request_id(&app->views), &req)) {
            tui_app_send(app, &req);
            tui_app_set_toast(app, "Looking for the podcast of this episode...", app->now_ms);
        }
        break;
    case TUI_SA_MORE:
        if (tui_search_more(&app->search, tui_views_new_request_id(&app->views), &req)) {
            tui_app_send(app, &req);
        }
        break;
    case TUI_SA_RETRY:
        if (tui_search_retry(&app->search, tui_views_new_request_id(&app->views), &req)) {
            tui_app_send(app, &req);
        }
        break;
    case TUI_SA_NONE:
    default:
        break;
    }
    app->dirty = true;
    return false;
}

/** Keys of the `Search:` box: only these do anything; the rest of the keyboard is text or ignored. */
static void tui_app_search_typing(tui_app_t *app, const tui_input_event_t *ev)
{
    tui_web_request_t req;

    switch (ev->kind) {
    case TUI_KEY_ENTER:
        if (tui_search_submit(&app->search, tui_views_new_request_id(&app->views), &req)) {
            tui_app_send(app, &req);
        } else {
            tui_app_set_toast(app, "Type something to search for.", app->now_ms);
        }
        app->dirty = true;
        break;
    case TUI_KEY_ESC:
        tui_app_close_search(app);
        break;
    default:
        if (tui_search_edit(&app->search, ev)) {
            app->dirty = true;
        }
        break;
    }
}

/**
 * Keys that mean something else while results are shown. Returns true when the key was taken; the keys that
 * are not listed here (playback, sections, Help, quit) go on to the normal map.
 */
static bool tui_app_search_results_key(tui_app_t *app, const tui_input_event_t *ev, tui_scmd_t *out_cmd, bool *has_cmd)
{
    const char letter = tui_key_letter(ev);
    tui_move_t move;

    *has_cmd = false;
    switch (ev->kind) {
    case TUI_KEY_UP:
    case TUI_KEY_DOWN:
    case TUI_KEY_PGUP:
    case TUI_KEY_PGDN:
        move = (ev->kind == TUI_KEY_UP)     ? TUI_MOVE_UP
               : (ev->kind == TUI_KEY_DOWN) ? TUI_MOVE_DOWN
               : (ev->kind == TUI_KEY_PGUP) ? TUI_MOVE_PAGE_UP
                                            : TUI_MOVE_PAGE_DOWN;
        if (tui_search_move(&app->search, move)) {
            app->dirty = true;
        }
        return true;
    case TUI_KEY_TAB: /* there is no panel to move the focus to */
        return true;
    case TUI_KEY_ENTER:
        *has_cmd = tui_app_search_enter(app, out_cmd);
        return true;
    case TUI_KEY_ESC:
        tui_app_close_search(app);
        return true;
    default:
        break;
    }
    if (letter == 'f' || letter == '/') {
        tui_search_open(&app->search);
        app->dirty = true;
        return true;
    }
    return false;
}

bool tui_app_handle_key(tui_app_t *app, const tui_input_event_t *ev, tui_scmd_t *out_cmd)
{
    const char letter = tui_key_letter(ev);
    const soloist_playback_t *pb = &app->snap.playback;
    const bool typing = (app->search.mode == TUI_SEARCH_INPUT) && !app->help_open;

    memset(out_cmd, 0, sizeof(*out_cmd));
    if (ev->kind == TUI_KEY_CTRL_C || (letter == 'q' && !typing)) {
        app->should_quit = true; /* works with Help open as well; typing a q in the box is just text */
        return false;
    }
    if (ev->kind == TUI_KEY_RESIZE) {
        app->dirty = true; /* the caller reads the new size */
        return false;
    }
    if (tui_library_sync_active(app)) {
        return false; /* modal: Q, Ctrl+C and a resize were taken above, nothing else does anything */
    }
    if (app->toast_until_ms != 0U) { /* a key dismisses the toast (what this key does may raise a new one) */
        app->toast_until_ms = 0U;
        app->dirty = true;
    }

    if (app->help_open) {
        /* Modal: only scrolling and closing; nothing underneath may react. */
        if (ev->kind == TUI_KEY_ESC || ev->kind == TUI_KEY_F1 || letter == 'h') {
            tui_app_toggle_help(app);
        } else {
            tui_app_scroll_help(app, ev);
        }
        return false;
    }

    if (ev->kind == TUI_KEY_F1 || (letter == 'h' && !typing)) {
        tui_app_toggle_help(app);
        return false;
    }
    if (typing) {
        tui_app_search_typing(app, ev);
        return false;
    }
    if (app->search.mode == TUI_SEARCH_RESULTS) {
        bool has_cmd = false;

        if (tui_app_search_results_key(app, ev, out_cmd, &has_cmd)) {
            return has_cmd;
        }
    }
    switch (ev->kind) {
    case TUI_KEY_SPACE:
        out_cmd->kind = (strcmp(pb->status, "playing") == 0) ? TUI_SCMD_PAUSE : TUI_SCMD_PLAY_RESUME;
        return true;
    case TUI_KEY_LEFT:
        out_cmd->kind = TUI_SCMD_SKIP_PREV;
        return true;
    case TUI_KEY_RIGHT:
        out_cmd->kind = TUI_SCMD_SKIP_NEXT;
        return true;
    case TUI_KEY_TAB:
        app->focus = (app->focus == TUI_FOCUS_LEFT) ? TUI_FOCUS_RIGHT : TUI_FOCUS_LEFT;
        app->dirty = true;
        return false;
    case TUI_KEY_UP:
    case TUI_KEY_DOWN:
    case TUI_KEY_PGUP:
    case TUI_KEY_PGDN: {
        const tui_move_t move = (ev->kind == TUI_KEY_UP)     ? TUI_MOVE_UP
                                : (ev->kind == TUI_KEY_DOWN) ? TUI_MOVE_DOWN
                                : (ev->kind == TUI_KEY_PGUP) ? TUI_MOVE_PAGE_UP
                                                             : TUI_MOVE_PAGE_DOWN;

        if (tui_views_move(&app->views, app->section, app->focus, move)) {
            app->dirty = true;
        }
        return false;
    }
    case TUI_KEY_ENTER:
        app->dirty = true;
        if (tui_views_enter(&app->views, app->section, &app->focus, app->now_ms, out_cmd->uri, sizeof(out_cmd->uri))) {
            out_cmd->kind = TUI_SCMD_PLAY_URI;
            return true;
        }
        tui_app_take_notice(app);
        return false;
    case TUI_KEY_ESC: /* level 1: nothing to go back to, and Esc never quits */
        if (tui_views_back(&app->views, app->section, &app->focus)) {
            app->dirty = true;
        }
        return false;
    default:
        break;
    }

    switch (letter) {
    case 's':
        out_cmd->kind = TUI_SCMD_SET_SHUFFLE;
        out_cmd->enabled = !pb->shuffle;
        return true;
    case 't':
        out_cmd->kind = TUI_SCMD_SET_REPEAT;
        out_cmd->repeat = (soloist_repeat_t)(((int)pb->repeat + 1) % 3);
        return true;
    case 'a':
        if (app->section == TUI_SECTION_ARTISTS && !tui_search_active(&app->search) &&
            tui_views_nav(&app->views, TUI_SECTION_ARTISTS)->level == 1U) {
            (void)tui_views_toggle_artist_order(&app->views, app->section); /* already here: change the order */
            app->dirty = true;
            break;
        }
        tui_app_select(app, TUI_SECTION_ARTISTS);
        break;
    case 'p':
        tui_app_select(app, TUI_SECTION_PLAYLISTS);
        break;
    case 'c':
        tui_app_select(app, TUI_SECTION_PODCASTS);
        break;
    case 'r':
        if (app->section == TUI_SECTION_RADIO && !tui_search_active(&app->search)) {
            (void)tui_views_toggle_artist_order(&app->views, app->section);
            app->dirty = true;
            break;
        }
        tui_app_select(app, TUI_SECTION_RADIO);
        break;
    case 'f':
    case '/':
        tui_search_open(&app->search);
        app->dirty = true;
        break;
    case 'y':
        if (tui_search_active(&app->search)) {
            tui_app_close_search(app); /* like a section key: the results make room */
        }
        tui_library_sync_start(app);
        break;
    default:
        break;
    }
    return false;
}

/* --------------------------------------------------------------------- loop */

static void tui_app_read_size(unsigned *cols, unsigned *rows)
{
    if (platform_tui_size(cols, rows) != 0) {
        *cols = TUI_MIN_COLS;
        *rows = TUI_MIN_ROWS;
    }
    if (*cols > TUI_MAX_COLS) {
        *cols = TUI_MAX_COLS;
    }
    if (*rows > TUI_MAX_ROWS) {
        *rows = TUI_MAX_ROWS;
    }
}

int tui_app_run(const tui_app_env_t *env)
{
    tui_app_t app;
    tui_screen_t screen;
    tui_soloist_snapshot_t snap;
    tui_input_event_t ev;
    tui_scmd_t cmd;
    char message[SPOTIC_PATH_CAP + 128U];
    unsigned cols = 0U;
    unsigned rows = 0U;
    int result = SPOTIC_EXIT_OK;

    message[0] = '\0';
    memset(&screen, 0, sizeof(screen));
    if (platform_tui_enter() != 0) {
        fputs("spotic: cannot take over the terminal\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }
    tui_app_read_size(&cols, &rows);
    tui_app_init(&app, cols, rows, tui_ascii_wanted());
    if (env->library != NULL) {
        tui_app_set_library(&app, env->library, env->spotic_dir);
    }
    if (tui_screen_init(&screen, cols, rows) != 0) {
        platform_tui_leave();
        tui_app_free(&app);
        fputs("spotic: cannot allocate the screen (out of memory)\n", stderr);
        return SPOTIC_EXIT_PROTOCOL;
    }
    screen.ascii_borders = app.ascii;

    while (!app.should_quit && !platform_stop_requested()) {
        const uint64_t now = platform_now_ms();
        int poll_rc;

        app.now_ms = now;
        if (env->web != NULL) {
            (void)tui_app_pump_web(&app, env->web);
        }

        if (env->supervisor != NULL) {
            int exit_code = 0;
            const int alive = soloist_supervisor_poll(env->supervisor, &exit_code);

            if (alive == 1) {
                (void)snprintf(message, sizeof(message), "spotic: Soloist exited unexpectedly (exit code %d). See %s.",
                               exit_code, env->supervisor->paths.log);
                result = (exit_code == SOLOIST_EXIT_BUILD_EXPIRED) ? SPOTIC_EXIT_EXPIRED : SPOTIC_EXIT_PROTOCOL;
                break;
            }
            if (alive < 0) {
                (void)snprintf(message, sizeof(message), "spotic: lost track of the Soloist process. See %s.",
                               env->supervisor->paths.log);
                result = SPOTIC_EXIT_PROTOCOL;
                break;
            }
        }
        tui_soloist_snapshot(env->worker, &snap);
        (void)tui_app_sync(&app, &snap, now);
        tui_app_tick(&app, now);
        if (app.dirty) {
            tui_render(&app, &screen, now);
            if (tui_screen_present(&screen) != 0) {
                (void)snprintf(message, sizeof(message), "spotic: cannot write to the terminal");
                result = SPOTIC_EXIT_PROTOCOL;
                break;
            }
            tui_app_mark_drawn(&app, now);
        }

        poll_rc = platform_tui_poll_event(TUI_POLL_MS, &ev);
        if (poll_rc < 0) {
            (void)snprintf(message, sizeof(message), "spotic: the terminal input was closed");
            result = SPOTIC_EXIT_PROTOCOL;
            break;
        }
        if (poll_rc == 0) {
            continue;
        }
        if (ev.kind == TUI_KEY_RESIZE) {
            tui_app_read_size(&cols, &rows);
            if ((cols != screen.cols || rows != screen.rows) && tui_screen_resize(&screen, cols, rows) == 0) {
                tui_app_resize(&app, cols, rows);
            }
        }
        if (tui_app_handle_key(&app, &ev, &cmd) && tui_soloist_post(env->worker, &cmd) != 0) {
            tui_app_set_toast(&app, snap.connected ? "Too many pending commands" : "Not connected to Soloist",
                              platform_now_ms());
        }
    }

    platform_tui_leave();
    tui_screen_free(&screen);
    tui_app_free(&app);
    if (message[0] != '\0') {
        fprintf(stderr, "%s\n", message);
    }
    return result;
}
