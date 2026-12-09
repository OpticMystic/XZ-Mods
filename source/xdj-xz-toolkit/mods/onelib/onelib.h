/* SPDX-License-Identifier: MIT */
#ifndef XZ_ONELIB_H
#define XZ_ONELIB_H
/* Device Library Plus (rekordbox's PIONEER/rekordbox/exportLibrary.db, "OneLibrary"): a read-only reader of its
   tables for the XDJ-XZ, after builder/onelibrary.py (the desktop app's reader and this one's test oracle).

   The file is SQLCipher 4 with default settings: 4096-byte pages, each AES-256-CBC with its own IV and an
   HMAC-SHA512 tag over page and page number, keys from PBKDF2-HMAC-SHA512 (256,000 rounds) over the file's salt.
   rekordbox leaves much of a fresh export in exportLibrary.db-wal; its committed frames are applied (SQLite's
   rules: header salts, running checksum, frames up to the last commit, the latest copy of a page wins).

   Bounded: pages are read, checked and decrypted one at a time when a scan needs them (no image of the file; a
   scan holds a page per tree level and one record), the WAL is kept as an index of frame offsets. Files are
   opened read-only with stdio and nothing is ever written. Not thread-safe per reader; separate readers may run
   on separate threads (the derived keys are shared through a small locked cache keyed by the file's salt). */
#include <stddef.h>
#include <stdint.h>

enum {
 XZ_OL_OK=0, XZ_OL_MISSING=-1, XZ_OL_LOCKED=-2, XZ_OL_DAMAGED=-3, XZ_OL_TOO_LARGE=-4, XZ_OL_NOMEM=-5,
 XZ_OL_CANCELLED=-6, XZ_OL_NO_TABLE=-7, XZ_OL_UNSUPPORTED=-8
};
#define XZ_ONELIB_MAX_BYTES ((uint64_t)1u<<30) /* the database and the WAL, each: as builder/onelibrary.py */

enum xz_onelib_type { XZ_OL_NULL, XZ_OL_INT, XZ_OL_REAL, XZ_OL_TEXT, XZ_OL_BLOB };
struct xz_onelib_value { enum xz_onelib_type type; int64_t i; double r; const char *s; size_t n; };

struct xz_onelib_stats {
 uint64_t file_bytes, wal_bytes;
 uint32_t pages, stored_pages, wal_frames, wal_pages; /* pages = the database's size after the WAL's last commit */
 uint32_t pages_read;  /* pages read, checked and decrypted so far */
 uint32_t kdf_ms;      /* key derivation in this open (0 when the key came from the cache) */
 int key_cached;
};

struct xz_onelib;
/* path: the database file; its -wal beside it is applied when present. cancel: the open and every later scan stop
   (XZ_OL_CANCELLED) at their next page when *cancel turns nonzero; NULL = never. The schema (sqlite_master) is
   read and page 1 checked here: a wrong key reads XZ_OL_LOCKED. */
int xz_onelib_open(const char *path, const int *cancel, struct xz_onelib **out);
void xz_onelib_close(struct xz_onelib *);
const struct xz_onelib_stats *xz_onelib_stats(const struct xz_onelib *);
const char *xz_onelib_error_text(int code);

/* Every row of table (case-insensitive name) in rowid order, with the named columns in the order asked (a column the
   table lacks, or a row shorter than the schema, reads NULL; an INTEGER PRIMARY KEY column reads the rowid). Values
   (text and blobs included) are valid only during the call. fn returns nonzero to stop the scan (then that value is
   returned). XZ_OL_NO_TABLE when the table is missing. */
typedef int (*xz_onelib_row_fn)(void *user, int64_t rowid, const struct xz_onelib_value *values);
int xz_onelib_scan(struct xz_onelib *, const char *table, const char *const *columns, int count, xz_onelib_row_fn fn, void *user);
/* 1 when table exists and has column (case-insensitive), else 0. */
int xz_onelib_has_column(struct xz_onelib *, const char *table, const char *column);

/* Test hook: the passphrase as a NUL-terminated string (static storage). */
const char *xz_onelib_passphrase(void);
#endif
