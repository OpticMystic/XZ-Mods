/* SPDX-License-Identifier: MIT */
#ifndef XZ_PDB_H
#define XZ_PDB_H
#include <stddef.h>
#include <stdint.h>

typedef struct pdb pdb;
typedef struct { const char *data; size_t len; } pdb_text;
/* Return zero only after filling exactly length bytes. No read exceeds file_size. */
typedef int (*pdb_read_fn)(void *user, uint64_t offset, void *bytes, size_t length);
enum { PDB_OK = 0, PDB_STOP = 1, PDB_EINVAL = -1, PDB_ENOMEM = -2,
       PDB_EIO = -3, PDB_EFORMAT = -4, PDB_EBUSY = -5 };
typedef struct {
    uint32_t id, artist_id, album_id, genre_id, key_id, label_id, artwork_id;
    uint32_t bpm_x100, track_number, bitrate, sample_rate;
    uint16_t duration_seconds;
    uint8_t rating, color_id;
    pdb_text title, artist, album, genre, key, label, color, file_path, artwork_path, date_added, analysis_path;
    pdb_text comment; /* string 16 of the track row, the DJ's own note */
    pdb_text autoload_hot_cues; /* string 7 of the track row: "ON" when rekordbox sets Hot Cue Auto Load for the track */
} pdb_track;
typedef struct {
    uint32_t id, parent_id, sort_order;
    int is_folder;
    pdb_text name;
} pdb_playlist;
typedef struct { uint32_t track_id, sort_order; } pdb_entry;
typedef struct { uint64_t corrupt_pages, io_errors, cache_hits, cache_misses; } pdb_stats;
typedef int (*pdb_track_fn)(void *, const pdb_track *);
typedef int (*pdb_playlist_fn)(void *, const pdb_playlist *);
typedef enum {
    PDB_ARTIST, PDB_ALBUM, PDB_TRACK, PDB_GENRE, PDB_KEY,
    PDB_BPM, PDB_RATING, PDB_COLOR
} pdb_category;
/* One entry per track, grouped/sorted by category. Group ID is the side-table ID;
 * numeric categories use the numeric value. Ties sort by folded title then ID. */
typedef struct { uint32_t track_id, group_id; pdb_text name, title; } pdb_index_entry;
typedef struct { const pdb_index_entry *entries; size_t count; } pdb_index;

/* arena may have any alignment; db and result allocations live in it. The file
 * must remain immutable until the caller discards db. No close or allocation.
 * Optional lookup-cache storage is supplied separately by the caller. */
int pdb_open(pdb **out, pdb_read_fn read, void *user, uint64_t file_size,
             void *arena, size_t arena_size);
/* Optional caller-owned metadata lookup storage, independent of arena results.
 * Set only while idle; keep storage alive and unmodified until cleared with NULL/0 or db is
 * discarded. malloc alignment and at least 64 cache entries are required.
 * No heap allocation occurs in the reader. Existing low-memory callers keep
 * the original small cache when this is not configured. */
int pdb_set_lookup_cache(pdb *db, void *storage, size_t bytes);
/* Sizing that cache from the export (GitHub #8): the row slots of every name table the track rows join
 * (genres, artists, albums, labels, keys, colours, artwork), counted from page headers only (one read per
 * page, no row decoded); then the bytes of the smallest cache that holds that many names without filling,
 * or 0 when they exceed max_bytes (the caller then gives max_bytes: misses past it walk the table). */
int pdb_name_rows(pdb *db, size_t *rows);
/* The page numbers of one table's chain (its index page included), in chain order, up to capacity; count is the
 * chain's length (pass capacity 0 to learn it). A caller that keeps only some tables in memory (MODERN keeps the
 * playlist and history entries after open) serves every later read of that table from these pages. */
int pdb_table_pages(pdb *db, uint32_t type, uint32_t *pages, size_t capacity, size_t *count);
uint32_t pdb_page_size(const pdb *db);
size_t pdb_lookup_cache_bytes(size_t names, size_t max_bytes);
/* exportExt.pdb (rekordbox's MY TAG tables; Crate Digger rekordbox_pdb.ksy tag_row / tag_track_row): table 3 holds
 * the categories (is_category, category 0, position = the category's place) and the tags (category = their
 * category's id, position = place in it); table 4 links tracks of export.pdb to tags. Missing tables are empty.
 * The track, playlist, index and search calls refuse such a db (PDB_EINVAL), and these refuse an export.pdb. */
typedef struct { uint32_t id, category, position; int is_category; pdb_text name; } pdb_tag;
typedef struct { uint32_t track_id, tag_id; } pdb_tag_track;
typedef int (*pdb_tag_fn)(void *, const pdb_tag *);
typedef int (*pdb_tag_track_fn)(void *, const pdb_tag_track *);
int pdb_open_ext(pdb **out, pdb_read_fn read, void *user, uint64_t file_size, void *arena, size_t arena_size);
int pdb_each_tag(pdb *db, pdb_tag_fn fn, void *user);
int pdb_each_tag_track(pdb *db, pdb_tag_track_fn fn, void *user);
/* Track/tree strings expire when the callback returns. Nonzero callback result
 * stops iteration with PDB_STOP. Operations on one db are not reentrant. */
int pdb_each_track(pdb *db, pdb_track_fn fn, void *user);
int pdb_each_playlist(pdb *db, pdb_playlist_fn fn, void *user);
int pdb_each_history(pdb *db, pdb_playlist_fn fn, void *user);
/* Results persist until pdb_reset. Missing tables/playlists produce empty lists.
 * ENOMEM rolls back the entire result; partial success is never reported. */
int pdb_playlist_entries(pdb *db, uint32_t id, int history,
                         const pdb_entry **entries, size_t *count);
/* Every entry of the playlist (or history) entry table in one walk: fn(user, playlist id, track id); nonzero stops.
 * (pdb_playlist_entries walks the whole table for one playlist.) */
typedef int (*pdb_entry_fn)(void *user, uint32_t playlist_id, uint32_t track_id);
int pdb_each_entry(pdb *db, int history, pdb_entry_fn fn, void *user);
int pdb_build_index(pdb *db, pdb_category category, pdb_index *out);
/* Unicode default casefold, AND of whitespace-delimited substring terms. Each
 * term may match a different field among title/artist/album. No normalization. */
int pdb_search(pdb *db, pdb_text query, const uint32_t **ids, size_t *count);
/* The same order and the same match for rows a caller already holds (MODERN builds its lists from the track
 * table it read at open instead of walking the export again for each list, GitHub #8). pdb_sort_index gives
 * pdb_build_index's order: by folded name, group, folded title and track id (BPM, RATING and COLOR: group,
 * title, id). pdb_query_valid: the query is UTF-8, as pdb_search requires. pdb_track_matches: pdb_search's
 * test of one track, every whitespace-separated term found in its title, artist or album. */
void pdb_sort_index(pdb_index_entry *entries, size_t count, pdb_category category);
/* The comparison pdb_sort_index sorts by (<0, 0, >0), for a caller's own sort. */
int pdb_index_compare(const pdb_index_entry *a, const pdb_index_entry *b, pdb_category category);
int pdb_query_valid(pdb_text query);
int pdb_track_matches(pdb_text title, pdb_text artist, pdb_text album, pdb_text query);
size_t pdb_mark(const pdb *db);
int pdb_reset(pdb *db, size_t mark);
size_t pdb_memory_used(const pdb *db);
pdb_stats pdb_get_stats(const pdb *db);
#endif
