/* SPDX-License-Identifier: MIT */
#ifndef XZ_PLUS_ROWS_H
#define XZ_PLUS_ROWS_H
#include <stddef.h>
#include <stdint.h>
/* Tracks only in Device Library Plus on decks 1 and 2 (rbp 1.26).

   Stock loads a deck by export.pdb track id: it asks its database layer for the track's row (djdbContent, keyed by
   idxContent) and its names (djdbArtist / Album / Genre / Key / Label by id), reads the file path from the row and
   finds the analysis itself from that path (MAnlz_ReadAnlzFile: the P-folder hash of the path, then the PPTH tag).
   A track only in Device Library Plus has no export row. Before MODERN posts the LOAD of such a track (row id
   XZ_SHLIB_PLUS_BASE + content id) it puts the track's row here; the database seam (plus_rows_hook.c) answers stock's
   keyed selects for that id from these rows, at the call sites a load, a play, the hot cues and the info lines use,
   and nowhere else. Stock then loads the file and reads its grid, waveform and cues as for any track.

   Columns are the ones stock reads at those sites (traced on the unit, rbp 1.26): see XZ_PLUS_COL_*. Text is kept
   as stock's own text form (UTF-16LE, NUL-terminated) so the answer is a copy. */

#define XZ_PLUS_ROWS 32            /* registered tracks; the oldest not on deck 1/2 makes room */
#define XZ_PLUS_INTS 48            /* djdbContent columns 0..47 as integers */
#define XZ_PLUS_PATH_UNITS 261     /* stock refuses a path over 0x104 characters (DsqlContent_GetFilePath) */
#define XZ_PLUS_TEXT_UNITS 256

/* djdbContent columns (rbp 1.26, traced 2026-11-30: DsqlContent_GetSongInf, Get_DsqlTableString,
   DsqlContent_GetFilePath / GetAutoLoadHotcue / GetImageID / GetBPM, Dsql_getContentNewKeyID, ContentAnalyzed_Check). */
enum {
 XZ_PLUS_COL_PATH=1, XZ_PLUS_COL_TITLE=4, XZ_PLUS_COL_ARTIST=5, XZ_PLUS_COL_ALBUM=6, XZ_PLUS_COL_GENRE=7,
 XZ_PLUS_COL_TEMPO=8, XZ_PLUS_COL_SECONDS=9, XZ_PLUS_COL_BITRATE=11, XZ_PLUS_COL_COMMENT=13, XZ_PLUS_COL_FILE_TYPE=14,
 XZ_PLUS_COL_RATING=15, XZ_PLUS_COL_YEAR=16, XZ_PLUS_COL_REMIXER=17, XZ_PLUS_COL_LABEL=18, XZ_PLUS_COL_ORIGINAL=19,
 XZ_PLUS_COL_KEY=20, XZ_PLUS_COL_DATE2=21, XZ_PLUS_COL_COLOR=22, XZ_PLUS_COL_ARTWORK=24, XZ_PLUS_COL_FILE_SIZE=29,
 XZ_PLUS_COL_ANALYSED=35, XZ_PLUS_COL_DATE_ADDED=37, XZ_PLUS_COL_AUTOLOAD=41
};
/* The value every analysed export row carries in column 35 (all 1,559 rows of the owner's export); stock reads only
   "nonzero" (ContentAnalyzed_Check). */
#define XZ_PLUS_ANALYSED 41u

/* The tables an answer can come from. */
enum xz_plus_table { XZ_PLUS_T_NONE=-1, XZ_PLUS_T_CONTENT=0, XZ_PLUS_T_ARTIST, XZ_PLUS_T_ALBUM, XZ_PLUS_T_GENRE,
                     XZ_PLUS_T_KEY, XZ_PLUS_T_LABEL, XZ_PLUS_T_COUNT };
enum xz_plus_table xz_plus_table_of(const char *name);  /* "djdbContent" -> CONTENT, ...; NONE for any other */

/* rekordbox file type numbers as export.pdb and exportLibrary.db carry them (owner's export: 1 MP3, 4 M4A, 5 FLAC,
   11 WAV). From a file name when the library has none. */
unsigned xz_plus_file_type(const char *file_name);

struct xz_plus_name { uint32_t id; uint16_t text[XZ_PLUS_TEXT_UNITS]; };
struct xz_plus_row {
 int slot;                                  /* 0 USB 1, 1 USB 2 (stock's device kind 2 / 3) */
 uint32_t id;                               /* the row id stock is given: XZ_SHLIB_PLUS_BASE + content id */
 uint32_t ints[XZ_PLUS_INTS];
 uint16_t path[XZ_PLUS_PATH_UNITS], title[XZ_PLUS_TEXT_UNITS], date_added[16], autoload[4];
 struct xz_plus_name names[XZ_PLUS_T_COUNT]; /* [ARTIST..LABEL]: a name only Plus has (id >= XZ_SHLIB_PLUS_BASE) */
};
/* What MODERN knows of a Plus row (shell_library.h's track, as UTF-8). Names given with their ids; an id below
   XZ_SHLIB_PLUS_BASE is the export's own row (stock reads its name itself). */
struct xz_plus_source {
 int slot; uint32_t id;
 const char *path, *title, *date_added, *file_name;
 uint32_t artist_id, album_id, genre_id, key_id;
 const char *artist, *album, *genre, *key;
 uint32_t bpm_x100, duration_ms, bitrate, file_size, file_type;
 unsigned rating, color_id, autoload_hot_cues;
};
/* 0 built; -1 the path does not fit stock's limit, or a field is missing (no path, no id, bad slot). */
int xz_plus_row_build(struct xz_plus_row *out, const struct xz_plus_source *in);
/* UTF-8 to stock's text (UTF-16LE, NUL-terminated, at most cap-1 units). -1 when it does not fit or is not UTF-8. */
int xz_plus_utf16(uint16_t *out, size_t cap, const char *utf8);

/* The store. put: copies the row in (a row of the same slot and id is replaced); keep[] are row ids on deck 1/2 that
   must stay. 0 ok, -1 no room (every row is kept). Any thread; never blocks for longer than a copy. */
int xz_plus_rows_put(const struct xz_plus_row *row, const uint32_t *keep, int keep_count);
void xz_plus_rows_clear_slot(int slot);    /* the stick in that slot left: its rows go */
int xz_plus_rows_count(void);
/* Nonzero once any row was put since start (the seam's one-load fast check). */
int xz_plus_rows_active(void);

/* One answer: the row (or name row) for table and id. slot: the drive stock is reading (0/1), or -1 when unknown, in
   which case an id held by exactly one slot answers. 0 found (out filled), -1 not. */
struct xz_plus_answer {
 enum xz_plus_table table; int slot; uint32_t id;
 uint32_t ints[XZ_PLUS_INTS];
 uint16_t path[XZ_PLUS_PATH_UNITS], title[XZ_PLUS_TEXT_UNITS], date_added[16], autoload[4], name[XZ_PLUS_TEXT_UNITS];
};
int xz_plus_rows_find(enum xz_plus_table table, int slot, uint32_t id, struct xz_plus_answer *out);

/* A column of an answer. XZ_PLUS_INT: *value points to the 32-bit value (stock reads 8, 16 or 32 bits of it);
   XZ_PLUS_TEXT: *text and *units (including the NUL) of stock's text form. */
enum xz_plus_kind { XZ_PLUS_INT=0, XZ_PLUS_TEXT=1 };
enum xz_plus_kind xz_plus_column(const struct xz_plus_answer *a, int column, const uint32_t **value,
                                 const uint16_t **text, size_t *units);

/* Counters for the status port: answers given, rows put, HISTORY and TAG TRACK writes kept off the export. */
struct xz_plus_counters { uint32_t put, answers, missed, history_skipped, tag_refused, slot_unknown; };
extern struct xz_plus_counters xz_plus_counters;
#endif
