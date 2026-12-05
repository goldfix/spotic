#ifndef SPOTIC_LIBRARY_STORE_H
#define SPOTIC_LIBRARY_STORE_H

/**
 * @file library_store.h
 * @brief The user's local library (`<spotic-dir>/library.json`): followed artists, playlists and podcasts.
 *
 * Pure storage module: it never prints, never touches the network and never talks to the terminal.
 * The file is the user's own data, editable by hand, so everything read from it is untrusted: ids are
 * validated as bare Base62, text is sanitized, sizes are capped, and a file that does not parse is an
 * error (nothing is silently dropped). The canonical `uri` of every entry is rebuilt from its id, never read.
 *
 * An id appears at most once in a list: a file with a repeated id is refused as corrupt (the user removes
 * the copy by hand), and adding an id that is already listed changes nothing. So an entry is identified by
 * its id alone.
 */

#include "spotify_api.h"
#include "spotify_common.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LIBRARY_SCHEMA_VERSION 1
#define LIBRARY_FILE_NAME "library.json"
#define LIBRARY_BACKUP_NAME "library.json.bak"
/** A larger file is refused as corrupt (it is read into the heap, never the stack). */
#define LIBRARY_FILE_MAX_BYTES (4U * 1024U * 1024U)
/** Maximum number of entries of each list (the same limit as the lists of the TUI). */
#define LIBRARY_MAX_ITEMS 2000U

/** The library in memory. Initialise with library_store_init(), release with library_store_free(). */
typedef struct {
    spotify_artist_t *artists;
    size_t artist_count;
    size_t artist_cap;

    spotify_playlist_t *playlists;
    size_t playlist_count;
    size_t playlist_cap;

    spotify_show_t *podcasts;
    size_t podcast_count;
    size_t podcast_cap;
} library_store_t;

/** What library_store_add_*() did. */
typedef enum {
    LIBRARY_ADD_FAILED = -1, /**< No id, the list is full (LIBRARY_MAX_ITEMS) or out of memory. */
    LIBRARY_ADD_NEW = 0,     /**< Appended at the end. */
    LIBRARY_ADD_PRESENT = 1  /**< The id was already listed: nothing changed. */
} library_add_t;

/** What a merge did, per list. `*_skipped` counts the new items that did not fit in LIBRARY_MAX_ITEMS. */
typedef struct {
    size_t artists_added;
    size_t artists_updated;
    size_t artists_skipped;
    size_t playlists_added;
    size_t playlists_updated;
    size_t playlists_skipped;
    size_t podcasts_added;
    size_t podcasts_updated;
    size_t podcasts_skipped;
} library_merge_stats_t;

/** @brief Makes `lib` an empty library. */
void library_store_init(library_store_t *lib);

/** @brief Frees every list and leaves `lib` empty (idempotent, NULL-safe). */
void library_store_free(library_store_t *lib);

/**
 * @brief Deep copy of `src` into `dst`. `dst` is overwritten without being freed.
 * @return true on success; on failure `dst` is empty and nothing leaks.
 */
bool library_store_clone(library_store_t *dst, const library_store_t *src);

/**
 * @brief Parses the text of a library file (pure, no disk).
 *
 * Accepts only `{"version":1,"artists":[...],"playlists":[...],"podcasts":[...]}`. Every element needs a
 * bare Base62 `id` and a non-empty `name`; optional members have the documented defaults but a wrong
 * type is an error. More than LIBRARY_MAX_ITEMS elements in a list is an error. A repeated id inside a list is an error.
 *
 * @param json Text (not necessarily terminated).
 * @param len Number of bytes.
 * @param out Receives the library (initialised here; empty on failure).
 * @param err Receives the reason (what and where) on failure; may be NULL.
 * @param err_cap Capacity of `err`.
 * @return SPOTIFY_OK, or SPOTIFY_ERR_PROTOCOL when the text is not a valid library (or out of memory).
 */
spotify_status_t library_store_from_json(const char *json, size_t len, library_store_t *out, char *err,
                                         size_t err_cap);

/**
 * @brief Serializes `lib` as indented JSON (schema version 1).
 * @param out_len Receives the length (without the terminator); may be NULL.
 * @return Text allocated with malloc (the caller frees it), or NULL when out of memory: a partial
 *         document is never returned.
 */
char *library_store_to_json(const library_store_t *lib, size_t *out_len);

/**
 * @brief Loads `<spotic_dir>/library.json`.
 *
 * An absent file is a valid empty library (`*existed` false; nothing is created on disk). A file that
 * exists but cannot be read, is bigger than LIBRARY_FILE_MAX_BYTES or does not parse is an error and is
 * left untouched.
 *
 * @param existed Optional; receives whether the file was there.
 * @return SPOTIFY_OK, SPOTIFY_ERR_USAGE (path too long) or SPOTIFY_ERR_PROTOCOL (unreadable/corrupt).
 */
spotify_status_t library_store_load(const char *spotic_dir, library_store_t *out, bool *existed, char *err,
                                    size_t err_cap);

/**
 * @brief Writes `lib` to `<spotic_dir>/library.json`, keeping the previous content in `library.json.bak`.
 *
 * Order: serialize first; copy the current file (when there is one) to `.bak` atomically; then replace
 * `library.json` atomically. If the backup fails, `library.json` is not touched.
 *
 * @return SPOTIFY_OK, SPOTIFY_ERR_USAGE (path too long) or SPOTIFY_ERR_PROTOCOL (any other failure).
 */
spotify_status_t library_store_save(const char *spotic_dir, const library_store_t *lib, char *err,
                                    size_t err_cap);

/**
 * @brief Additive merge of remote items: new ids are appended in the order given (up to
 *        LIBRARY_MAX_ITEMS, the rest is counted in `stats->*_skipped`); an id already present has its
 *        metadata refreshed. Nothing is ever removed or reordered (see library_store_remove_*).
 *
 * Refresh rules: a text field is replaced only by a non-empty different value (an empty `genres` from
 * Spotify never wipes the local one); numbers and flags follow the remote value.
 *
 * @param stats Optional; counters are added to (not reset).
 * @return true when something was added or changed (so the caller knows the disk needs a write).
 */
bool library_store_merge_artists(library_store_t *lib, const spotify_artist_t *items, size_t count,
                                 library_merge_stats_t *stats);
bool library_store_merge_playlists(library_store_t *lib, const spotify_playlist_t *items, size_t count,
                                   library_merge_stats_t *stats);
bool library_store_merge_podcasts(library_store_t *lib, const spotify_show_t *items, size_t count,
                                  library_merge_stats_t *stats);

/**
 * @brief Appends `item` unless its id is already listed (then nothing changes, not even the name).
 * @return LIBRARY_ADD_NEW, LIBRARY_ADD_PRESENT or LIBRARY_ADD_FAILED.
 */
library_add_t library_store_add_artist(library_store_t *lib, const spotify_artist_t *item);
library_add_t library_store_add_playlist(library_store_t *lib, const spotify_playlist_t *item);
library_add_t library_store_add_podcast(library_store_t *lib, const spotify_show_t *item);

/**
 * @brief Compares two names byte by byte, the case of ASCII letters ignored (accented letters come after `z`).
 * @return A negative, zero or positive value like strcmp().
 */
int library_name_cmp(const char *a, const char *b);

/**
 * @brief Puts the playlists and the podcasts in alphabetical order of their names (`library_name_cmp`).
 *
 * The sort is stable (equal names keep their order). The artists are not touched. Nothing changes when
 * memory runs out.
 *
 * @return false when memory ran out.
 */
bool library_store_sort_names(library_store_t *lib);

/** @brief Removes the entry with this id (the order of the others is kept). @return true when found. */
bool library_store_remove_artist(library_store_t *lib, const char *id);
bool library_store_remove_playlist(library_store_t *lib, const char *id);
bool library_store_remove_podcast(library_store_t *lib, const char *id);

#endif /* SPOTIC_LIBRARY_STORE_H */
