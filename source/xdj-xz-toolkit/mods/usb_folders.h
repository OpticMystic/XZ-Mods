/* SPDX-License-Identifier: MIT */
#ifndef XZ_USB_FOLDERS_H
#define XZ_USB_FOLDERS_H
/* A USB stick without a rekordbox library, read by folder for MODERN's BROWSE.

   Stock lists such a stick one folder at a time, when the DJ opens it (DBSMain_GetFolderContents -> DBSA_DirAnalyze,
   rbp 1.26), and so does this walk: a folder is read with one readdir when it is wanted, and otherwise in
   breadth-first order while the stick stays in, so TRACK and SEARCH reach the whole stick. Stock's rules: names that
   start with '.' are skipped, the root's PIONEER folder is rekordbox's (not music), music files are the types stock
   plays (MP3, AAC .m4a .aac .mp4, WAV, AIFF .aif .aiff, FLAC .flac .fla, any case), at most 8 folder levels and 10,000
   folders or files shown per folder. The whole walk is bounded (XZ_USBF_MAX_FILES files, XZ_USBF_MAX_FOLDERS folders).

   Ids never change while the walk lives: folder i (0 = the stick's root) and file j are numbered in the order they
   were found, so a list, a cursor or a deck that holds an id keeps it when the walk goes on. Nothing is ever written.

   One thread owns a walk (the slot's library opener); xz_usbf_want may be called by that thread only. Portable C11 +
   POSIX dirent. */
#include <stddef.h>
#include <stdint.h>

#define XZ_USBF_MAX_DEPTH 8          /* stock: files below the 8th folder level can't be played */
#define XZ_USBF_PER_FOLDER 10000u    /* stock: folders / files beyond the 10,000th in one folder can't be displayed */
#define XZ_USBF_MAX_FILES 40000u     /* this walk's bound (memory): the rest of a larger stick is left out */
#define XZ_USBF_MAX_FOLDERS 20000u

/* rekordbox's file type numbers (as export.pdb carries them): 1 MP3, 4 M4A, 5 FLAC, 11 WAV, 12 AIFF; 0 not music. */
unsigned xz_usbf_type_of(const char *name);

/* Where stock looks for a track's rekordbox analysis (MAnlz_ReadAnlzFile, rbp 1.26): path is the file's path below the
   stick's root ("/Contents/a.mp3"), out gets "/PIONEER/USBANLZ/Pxxx/xxxxxxxx/ANLZ0000.DAT". 0 written, -1 no room. */
uint32_t xz_usbf_anlz_hash(const char *path);
int xz_usbf_anlz_path(const char *path, char *out, size_t capacity);

struct xz_usbf;
enum xz_usbf_folder_state { XZ_USBF_UNREAD, XZ_USBF_READ, XZ_USBF_UNREADABLE };
struct xz_usbf_folder { uint32_t parent, name; uint8_t state, depth; uint32_t files, folders; uint8_t cut; /* more than shown */ };
struct xz_usbf_file { uint32_t folder, name; uint8_t type; };

/* root: the mounted partition ("/media/usb2/sda1"). 0 and *out on success. */
int xz_usbf_begin(const char *root, struct xz_usbf **out);
void xz_usbf_free(struct xz_usbf *);
/* Reads one folder: the wanted one when it is unread, else the next unread in breadth-first order. 1 one folder read
   (or found unreadable), 0 every folder reachable is read, -1 stopped (cancel turned nonzero, or out of memory): the
   walk is then left half way through a folder and must only be freed. */
int xz_usbf_step(struct xz_usbf *, const int *cancel);
/* Read folder id next (an id this walk handed out). */
void xz_usbf_want(struct xz_usbf *, uint32_t folder);
uint32_t xz_usbf_wanted(const struct xz_usbf *);  /* the folder asked for and still unread, or UINT32_MAX */

uint32_t xz_usbf_folder_count(const struct xz_usbf *);
uint32_t xz_usbf_file_count(const struct xz_usbf *);
uint32_t xz_usbf_unread(const struct xz_usbf *);   /* folders found and not read yet */
int xz_usbf_bounded(const struct xz_usbf *);       /* 1: the walk stopped adding at XZ_USBF_MAX_FILES / _FOLDERS */
uint32_t xz_usbf_too_deep(const struct xz_usbf *);  /* folders below the 8th level, left out */
const struct xz_usbf_folder *xz_usbf_folder(const struct xz_usbf *, uint32_t id);
const struct xz_usbf_file *xz_usbf_file(const struct xz_usbf *, uint32_t index);
const char *xz_usbf_text(const struct xz_usbf *, uint32_t offset);
/* A folder's path below the root ("" for the root, "/Contents/Artist"), or a file's ("/Contents/Artist/a.mp3").
   Returns the length, or -1 when it does not fit. */
int xz_usbf_folder_path(const struct xz_usbf *, uint32_t folder, char *out, size_t capacity);
int xz_usbf_file_path(const struct xz_usbf *, uint32_t index, char *out, size_t capacity);
const char *xz_usbf_root(const struct xz_usbf *);
#endif
