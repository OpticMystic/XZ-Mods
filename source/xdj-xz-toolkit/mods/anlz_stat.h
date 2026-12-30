/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_ANLZ_STAT_H
#define XZ_ANLZ_STAT_H
#include <stddef.h>
#include <stdint.h>
/* The player's look for a track's analysis folder no longer reads every folder beside it from the stick. See anlz_stat.c.
 * Call from the runtime's constructor, before the player's own code has run. 0, or -1 when nothing was changed. */
int xz_anlz_stat_start(void) __attribute__((weak)); /* some host tests link runtime.c alone */
/* About once a second from one normal-priority thread: reads the switch and says what was answered. */
void xz_anlz_stat_service(void);
/* Answers so far: folders of one analysis, and the folders that hold them. */
void xz_anlz_stat_read(uint32_t *analysis, uint32_t *groups);

/* ---- Host-testable parts ---- */
typedef int (*xz126_anlz_read_fn)(void *context, uint32_t address, void *out, size_t n);
int xz126_anlz_stat_check(xz126_anlz_read_fn read, void *context); /* 0 firmware 1.26 */
#define XZ126_ANLZ_STAT_RETURN 0x1486ecu /* where get_directory_entry's stat returns to */
/* What stock's `struct stat` is to this file: 88 bytes, of which get_directory_entry reads two words. */
#define XZ_ANLZ_STAT_BYTES 88u
enum { XZ_ANLZ_ST_INO = 12, XZ_ANLZ_ST_MODE = 16, XZ_ANLZ_ST_NLINK = 20, XZ_ANLZ_ST_SIZE = 44, XZ_ANLZ_ST_BLKSIZE = 48, XZ_ANLZ_ST_BLOCKS = 52 };
/* 0 not such a path; 1 MOUNT/PIONEER/USBANLZ/Pxxx; 2 MOUNT/PIONEER/USBANLZ/Pxxx/XXXXXXXX, with MOUNT = /media/usbN/PART,
 * x a hexadecimal digit, and nothing after it. *mount and *parent are the lengths of MOUNT and of the folder it is in. */
int xz_anlz_stat_path(const char *path, size_t *mount, size_t *parent);
/* The kernel's stat of a path into stock's 88 bytes (0, or -1 with errno), and whether MOUNT is a FAT stick (1, 0). */
struct xz_anlz_stat_host {
    int (*stat)(void *context, const char *path, unsigned char out[XZ_ANLZ_STAT_BYTES]);
    int (*fat)(void *context, const char *mount, const unsigned char parent[XZ_ANLZ_STAT_BYTES]);
    void *context;
};
/* The answer for `path` into out: its kind (1, 2) when it was answered, 0 when the kernel must be asked. errno is as it
 * was either way. */
int xz_anlz_stat_answer(const struct xz_anlz_stat_host *host, const char *path, unsigned char out[XZ_ANLZ_STAT_BYTES]);
#endif
