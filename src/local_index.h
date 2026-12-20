#ifndef SPOTIC_LOCAL_INDEX_H
#define SPOTIC_LOCAL_INDEX_H

/**
 * @file local_index.h
 * @brief The index behind the local search (Iteration 5.7): the names of everything the TUI has saved on disk.
 *
 * The sources are the local library (artists, playlists, podcasts: library.json) and every list kept in the
 * `webcache/` directory (the albums of an artist, the tracks of an album, the items of a playlist, the episodes
 * of a show), whatever the age of the copy. Nothing is asked of Spotify.
 *
 * The index lives in memory only (it is never saved) and is built in one go by li_index_build(). The caller drops
 * it with li_index_free() whenever a list is saved or the library changes, and builds it again at the next search.
 * A zeroed li_index_t is an empty index that was never built.
 *
 * Matching is as free as possible: letters are compared without case and without the accents of the Latin
 * alphabets (`e`, `è`, `É`, `ê` are the same letter; `ß` is `ss`), a query is a list of words separated by
 * spaces, and an entry matches when every word occurs *anywhere* in its name or its context (the artists, the
 * album or the playlist it is in), in any order. The same song in two places gives two entries (one per place).
 *
 * A hit is a self-contained copy of what the caller needs (strings and ids), so it stays valid after the index
 * was freed. Texts come from files that are untrusted, but they passed web_cache_from_json() and
 * library_store_from_json() (sanitised, ids in Base62), so they are as safe as the lists on screen.
 *
 * The module never prints and never touches the network or the terminal; it reads the files of the cache.
 */

#include "library_store.h"
#include "spotify_api.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Longest context text of a hit (artists, album or playlist name, year...). */
#define LI_CONTEXT_CAP 640U
/** Words of a query that count (the rest are ignored). */
#define LI_MAX_WORDS 16U

/** What an entry is, in display order (it is also the order of the results within a rank). */
typedef enum {
    LI_ARTIST = 0,
    LI_ALBUM,
    LI_PLAYLIST,
    LI_PODCAST,
    LI_TRACK,
    LI_EPISODE,
    LI_TYPE_COUNT
} li_type_t;

/** Where an entry was found: what the TUI has to open to show it. */
typedef enum {
    LI_IN_LIBRARY = 0, /**< A root list: an artist, a playlist or a podcast of the library. */
    LI_IN_ARTIST,      /**< An album of the saved albums of an artist. */
    LI_IN_ALBUM,       /**< A track of the saved tracks of an album. */
    LI_IN_PLAYLIST,    /**< A track or an episode of the saved items of a playlist. */
    LI_IN_SHOW         /**< An episode of the saved episodes of a show. */
} li_place_t;

/** One result, a copy that does not depend on the index. */
typedef struct {
    li_type_t type;
    li_place_t place;
    bool appears_on;  /**< Album only: listed under the artist because the artist appears on it. */
    bool restricted;  /**< Playlist only: its items cannot be read (Development Mode). */
    char name[SPOTIFY_NAME_CAP];
    char context[LI_CONTEXT_CAP];   /**< Artists, album, playlist, show... (may be empty). */
    char id[SPOTIFY_ID_CAP];        /**< Id of the entity (empty for a local file of a playlist). */
    char parent_id[SPOTIFY_ID_CAP]; /**< Album: its artist; track: its album; playlist item: the playlist; episode: the show. */
    char parent_name[SPOTIFY_NAME_CAP];
    char artist_id[SPOTIFY_ID_CAP]; /**< Track of an album: the artist the album is saved under (empty: unknown). */
    char artist_name[SPOTIFY_NAME_CAP];
} li_hit_t;

/** One indexed entry: offsets into the string pool (0 is the empty string). */
typedef struct {
    uint8_t type;
    uint8_t place;
    uint8_t flags;
    uint32_t name;
    uint32_t context;
    uint32_t fold; /**< The lower-case, accent-free "name context" text the words are looked for in. */
    uint32_t id;
    uint32_t parent_id;
    uint32_t parent_name;
    uint32_t artist_id;
    uint32_t artist_name;
} li_entry_t;

/** The index. Zero it before the first use (it is then empty and not built); release with li_index_free(). */
typedef struct {
    li_entry_t *entries;
    size_t count;
    size_t capacity;
    char *pool;
    size_t pool_len;
    size_t pool_cap;
    bool built;      /**< li_index_build() finished (an empty cache gives a built index with only the library). */
    bool truncated;  /**< Not everything fitted (out of memory, or more text than 4 GiB): the index is partial. */
} li_index_t;

/** @brief Frees everything and leaves `idx` empty and not built (idempotent, NULL-safe). */
void li_index_free(li_index_t *idx);

/**
 * @brief Builds the index from `lib` and the lists saved in `cache_dir`. A previous content is dropped first.
 *
 * A file that cannot be read or does not pass the checks of the cache codec is skipped, like everywhere else.
 * The albums are read before the tracks so a track can be tied to the artist its album is saved under.
 *
 * @param lib The library (read only); may be NULL.
 * @param cache_dir The webcache directory; NULL or "" means no saved lists (the library alone is indexed).
 * @return true when the index is built (check `idx->truncated`); false only when nothing could be done at all.
 */
bool li_index_build(li_index_t *idx, const library_store_t *lib, const char *cache_dir);

/** @brief True when the index was built and not dropped since. */
bool li_index_ready(const li_index_t *idx);

/**
 * @brief Looks for `query` and copies the best results into `out`.
 *
 * The results come in this order: the ones whose name starts with the first word of the query, then the others;
 * inside each group by type (artists, albums, playlists, podcasts, tracks, episodes), then in the order the index
 * holds them. An empty query (no word) has no results.
 *
 * @param out Array of `max` hits (the caller allocates it).
 * @param max Capacity of `out` (1..4096).
 * @return Number of hits written.
 */
size_t li_index_search(const li_index_t *idx, const char *query, li_hit_t *out, size_t max);

/** @brief Lower-cases `in`, drops the accents of the Latin alphabets and the combining marks, writes at most `cap - 1` bytes and a terminator. Returns the bytes written. */
size_t li_fold(const char *in, char *out, size_t cap);

/** @brief "Artist", "Album", "Playlist", "Podcast", "Track" or "Episode". */
const char *li_type_label(li_type_t type);

#endif /* SPOTIC_LOCAL_INDEX_H */
