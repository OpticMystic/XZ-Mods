/* SPDX-License-Identifier: MIT */
#ifndef XZ_SHELL_LIBRARY_H
#define XZ_SHELL_LIBRARY_H
/* One USB's export.pdb, read with mods/pdb, for the FLAGSHIP shell's BROWSE,
   PLAYLIST, SEARCH and INFO screens.

   xz_shlib_open copies every track's display fields and the playlist and
   history trees into the library, so window and INFO lookups never touch the
   reader. List building (xz_shlib_build) reuses the reader's arena and must
   run on one thread (the runtime worker); window and info lookups are
   read-only and may run on another thread while a build runs. Portable C11:
   files are read with stdio. */
#include <stddef.h>
#include <stdint.h>
#include "shell/shell_browse.h"
#include "shell/shell_info.h"
#include "shell_playlists.h"

#define XZ_SHLIB_PATH_DEPTH 8
#define XZ_SHLIB_COMMENT 160 /* bytes of a comment kept: more than INFO's line shows, and a bound on a large library's pool */
struct xz_shlib;
struct xz_shlib_track {
 uint32_t id, artist_id, album_id, genre_id, key_id, bpm_x100, duration_ms, bitrate;
 uint8_t rating, color_id;
 uint8_t autoload_hot_cues; /* rekordbox Hot Cue Auto Load is set for the track (export string 7 is "ON") */
 uint8_t file_type;  /* a Plus-only row: rekordbox file type (1 MP3, 4 M4A, 5 FLAC, 11 WAV, 12 AIFF); 0 unknown */
 uint32_t title, artist, album, genre, label, key, file_name, date_added; /* offsets into the text pool */
 uint32_t analysis_path; /* database path of the track analysis file */
 uint32_t artwork_path;  /* database path of the album cover file (/PIONEER/Artwork/...); 0 if none */
 uint32_t file_path;   /* the full path below the USB root, e.g. /Contents/Artist/Album/track.mp3 */
 uint32_t color;       /* the colour's name from the export (COLOR list group names) */
 uint32_t comment;     /* the DJ's note, at most XZ_SHLIB_COMMENT bytes */
 uint32_t file_size;   /* a Plus-only row: the file's size in bytes from Device Library Plus; 0 unknown */
};
/* The track filter, applied on the worker over the whole list (tracks only; folders stay). Zero = none. */
#define XZ_SHLIB_FILTER_TAGS 32
struct xz_shlib_filter {
 int on;
 uint32_t my_tags[XZ_SHLIB_FILTER_TAGS];  /* MY TAG ids (exportExt.pdb); my_tag_count 0: any */
 int my_tag_count, my_tags_any;          /* my_tags_any 0: a track carries every tag (AND), 1: any of them (OR) */
 int32_t bpm_min_x100, bpm_max_x100;    /* both 0: no BPM limit */
 int rating_min;                        /* 0: any */
 int rating_exact;                      /* rating_min stars and no others */
 uint32_t colors;                       /* bit (colour id - 1), shell_browse.h XZ_SHELL_TAG_COLOR_*; 0: any */
 char master_key[32];                   /* the master's or a chosen key: only keys xz_shell_key_match marks GREEN or
                                           AMBER against it; empty: any */
};
/* arena_size: the reader arena for list builds (see shell_runtime.c for the deck size). */
int xz_shlib_open(const char *path, size_t arena_size, struct xz_shlib **out);
/* The same open, abandoned as soon as *cancel turns nonzero (read atomically before every read of the export):
   the shell's opener threads stop an open whose stick left or was replaced (GitHub #8). -1 when abandoned. */
int xz_shlib_open_cancellable(const char *path, size_t arena_size, const int *cancel, struct xz_shlib **out);
void xz_shlib_free(struct xz_shlib *);
uint32_t xz_shlib_track_count(const struct xz_shlib *);
/* MY TAGs from the stick's PIONEER/rekordbox/exportExt.pdb beside the export, read at open (none when the file is
   missing or unreadable: the library still opens). Tags only, by their category's place, then their place in it;
   tracks = how many of the export's tracks carry the tag. name: text offset (xz_shlib_text). */
struct xz_shlib_tag { uint32_t id, category, category_position, position, name, tracks; };
uint32_t xz_shlib_tag_count(const struct xz_shlib *);
const struct xz_shlib_tag *xz_shlib_tag_at(const struct xz_shlib *, uint32_t index);
int xz_shlib_track_has_tag(const struct xz_shlib *, uint32_t track_id, uint32_t tag_id);
const struct xz_shlib_track *xz_shlib_track_at(const struct xz_shlib *, uint32_t index);
const struct xz_shlib_track *xz_shlib_track(const struct xz_shlib *, uint32_t id);
const char *xz_shlib_text(const struct xz_shlib *, uint32_t offset);

/* One list level. depth 0 is the category top; path[i] is the id opened at level i+1. */
struct xz_shlib_request {
 enum xz_shell_screen screen;          /* BROWSE, PLAYLIST or SEARCH */
 enum xz_shell_browse_category category;
 int depth;
 uint32_t path[XZ_SHLIB_PATH_DEPTH];
 char query[XZ_SHELL_BROWSE_QUERY];
 int sort_set, sort_column, sort_descending;
 struct xz_shlib_filter filter;
 const struct xz_shpl_set *edits;       /* playlist edits merged into PLAYLIST lists; NULL = none. Read only */
 struct xz_shlib_filter matching;       /* MATCHING: the tracks it keeps (on = the master deck is known) */
};
struct xz_shlib_list {
 enum xz_shell_screen screen;
 enum xz_shell_browse_category category;
 int depth, folders;                    /* folders: rows are folders (groups, playlist folders) */
 uint32_t list_id;
 int32_t total;
 uint8_t *kind;                         /* enum xz_shell_browse_row_kind per row */
 uint32_t *id, *name;                   /* row id; folder name offset into names */
 char *names; size_t names_used, names_cap;
 uint32_t level_name, parent_name;      /* offsets into names; parent_name only when has_parent */
 int has_parent;
 int sort_column, sort_descending;
 uint32_t folder_id;                    /* FOLDER on a stick listed by folder: the folder this list shows (0 = the root) */
 int folder_unread;                     /* ... and the walk has not read it yet: no rows yet (the runtime asks for it) */
 struct xz_shell_browse_letter letters[27];
 int letter_count;
};
/* Categories xz_shlib_build serves. */
uint32_t xz_shlib_categories(void);
/* The categories this library has data for: every one, or FOLDER and TRACK for a stick listed by folder. */
uint32_t xz_shlib_categories_of(const struct xz_shlib *);
/* 0 on success. A failure leaves *out NULL and the caller shows the list as unknown. A list whose index does not
   fit the reader's arena (a large library) is built again on a reader with twice the arena, up to 48 MiB. */
int xz_shlib_build(struct xz_shlib *, const struct xz_shlib_request *, struct xz_shlib_list **out);
/* The reader's arena now: the size it was opened with, or what list building grew it to. */
size_t xz_shlib_arena_size(const struct xz_shlib *);
void xz_shlib_list_free(struct xz_shlib_list *);
/* Fills up to XZ_SHELL_BROWSE_WINDOW rows from start; returns the count. on_deck[d]: deck d's loaded
   track id from this library, 0 = none or unknown (on_deck_known says which decks are known). */
int xz_shlib_window(const struct xz_shlib *, const struct xz_shlib_list *, int32_t start,
                    const uint32_t on_deck[2], unsigned on_deck_known, struct xz_shell_browse_row rows[XZ_SHELL_BROWSE_WINDOW]);
/* INFO record for one track; returns 0 when the id is not in the library. */
int xz_shlib_info(const struct xz_shlib *, uint32_t track_id, enum xz_shell_source source, struct xz_shell_info_track *out);
uint32_t xz_shlib_color_rgb(unsigned color_id);
/* Columns the rows carry and every list can sort by (bit per enum xz_shell_browse_column). */
uint32_t xz_shlib_sort_keys(void);
/* Worker only (uses the reader): a stick playlist's tracks in stick order, malloc'd (free it). */
int xz_shlib_playlist_tracks(struct xz_shlib *, uint32_t id, uint32_t **tracks, uint32_t *count);
/* The stick's HISTORY session ids (up to cap). Returns how many. */
int xz_shlib_history_ids(const struct xz_shlib *, uint32_t *out, int cap);
/* A stick playlist's (or folder's) name, "" when unknown. */
const char *xz_shlib_playlist_name(const struct xz_shlib *, uint32_t id);
/* 1: a stick playlist folder, 0: a stick playlist, -1: not a stick playlist node (a shell-made one or unknown). */
int xz_shlib_playlist_is_folder(const struct xz_shlib *, uint32_t id);
/* Worker only: the playlists (not folders) merged with edits, for ADD TO PLAYLIST. Names are copied. */
struct xz_shlib_playlist_ref { uint32_t id; char name[XZ_SHELL_NAME_MAX]; int32_t tracks; };
int xz_shlib_playlist_refs(struct xz_shlib *, const struct xz_shpl_set *, struct xz_shlib_playlist_ref *out, int capacity);
/* The most rows xz_shlib_playlist_refs can write: the capacity that never cuts the list short. */
int xz_shlib_playlist_refs_most(const struct xz_shlib *, const struct xz_shpl_set *);

/* ---- Device Library Plus (PIONEER/rekordbox/exportLibrary.db, read by mods/onelib) ----
   A stick can carry both rekordbox libraries, listing different tracks. One row per file: a track both list keeps its
   export.pdb row whole; a track only in Plus is row XZ_SHLIB_PLUS_BASE + its content id (stock cannot load it on
   decks 1/2: it has no export.pdb id; decks 3/4 load it by path). Playlists, HISTORY sessions and MY TAGs merge by
   name. Read and merge on the library opener threads only. */
#define XZ_SHLIB_PLUS_BASE 0x40000000u
static inline int xz_shlib_is_plus_id(uint32_t id) { return id>=XZ_SHLIB_PLUS_BASE; }
struct xz_shlib_plus;
struct xz_shlib_plus_info { int code; uint32_t tracks, playlists, kdf_ms, pages_read; int key_cached; };
/* The whole of Plus that a merge needs, in memory (its tracks' text, names, playlists, history, tags). 0 or an
   XZ_OL_* code (onelib.h); info may be NULL. cancel as xz_shlib_open_cancellable. */
int xz_shlib_plus_read(const char *path, const int *cancel, struct xz_shlib_plus **out, struct xz_shlib_plus_info *info);
void xz_shlib_plus_free(struct xz_shlib_plus *);
uint32_t xz_shlib_plus_tracks(const struct xz_shlib_plus *);
/* Plus tracks whose file the library does not list (0: the export already lists every Plus track). */
uint32_t xz_shlib_plus_missing(const struct xz_shlib *, const struct xz_shlib_plus *);
/* The export's own files as sorted 64-bit hashes of their path keys (malloc'd), and the Plus tracks whose file is not
   among them: the opener keeps the hashes after it has handed the library on, and checks Plus against them. */
int xz_shlib_path_hashes(const struct xz_shlib *, uint64_t **out, uint32_t *count);
uint32_t xz_shlib_plus_missing_hashes(const struct xz_shlib_plus *, const uint64_t *hashes, uint32_t count);
/* Adds what Plus lists and the library lacks. Only on a library no other thread has seen. 0 on success; on failure
   the library must be freed. */
int xz_shlib_merge_plus(struct xz_shlib *, struct xz_shlib_plus *);
/* A library from Plus alone (a stick without export.pdb). 0 on success. */
int xz_shlib_open_plus(const char *path, const int *cancel, struct xz_shlib **out, struct xz_shlib_plus_info *info);
/* An order-free digest of the export's own track paths: equal digests = the same files (the Plus verdict holds). */
uint64_t xz_shlib_path_digest(const struct xz_shlib *);
/* Rows the library has from Plus only. */
uint32_t xz_shlib_plus_count(const struct xz_shlib *);
/* ---- A USB stick without a rekordbox library, listed by folder (usb_folders.h) ----
   A library made from the folder walk as it stands now; rows are music files (id XZ_SHLIB_PLUS_BASE + 1 + walk index,
   titled by file name) in the walk's folders. library_unread: the stick has a library MODERN could not read (2 from
   xz_shlib_by_folder), else it has none (1). Any thread may make one; the walk is only read. */
struct xz_usbf;
int xz_shlib_open_folders(const struct xz_usbf *, int library_unread, struct xz_shlib **out);
int xz_shlib_by_folder(const struct xz_shlib *);        /* 0 a library, 1 listed by folder, 2 by folder: library not read */
uint32_t xz_shlib_folders_unread(const struct xz_shlib *);
#endif
