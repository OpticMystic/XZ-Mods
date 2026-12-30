/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "anlz_stat.h"
#include "runtime.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

/* What a track load reads from a stick to find one folder.
 *
 * rekordbox keeps a track's analysis in /PIONEER/USBANLZ/Pxxx/XXXXXXXX/. Stock's database task (DBSA_Task_USB, a
 * real-time thread) gets there through a layer that shows the stick as FAT entries: vfs_readdir (0x149da4) reads the
 * Pxxx folder name by name and calls get_directory_entry (0x1486c8) for each until the name is the one it wants, and
 * that calls stat on the name (0x1486e8). The kernel's FAT has no inode to give for a folder it has not met: it reads
 * the folder to count what is in it (fat_fill_inode, fat_subdirs), one whole cluster. So one load reads every analysis
 * folder that stands before its own.
 *
 * Seen on a unit on 2026-12-30, a 2 TB FAT32 drive of 11,800 tracks, 32 KiB clusters, 42 to 146 folders in a Pxxx
 * (median 99): 1 to 3 MB a first load of a track, in 233 such calls and 6.8 s within five minutes. They are the
 * real-time task's reads, so the stick serves them before the stem workers': the block cache grew in steps of 1 to 3 MB
 * and nearly every stem that was silent for over half a second fell into such a step (9 of 90 jumps; with everything in
 * memory, the run after: 0 of 87). The same for the 128 Pxxx folders when USBANLZ itself is first read.
 *
 * get_directory_entry uses two things of the answer (0x1486f4 to 0x14873c): of st_mode the type and whether anybody
 * may write, and st_size. The entry's place on the stick comes from elsewhere (its second argument). A FAT mount gives
 * every folder the same mode (fat_make_mode: the mount's dmask; a read-only attribute counts for files only, without
 * the rodir option, which stock's mount does not have). So the answer is known from the folder the name is in, which
 * is in memory: it is being read.
 *
 * Only the player's own import of __xstat is changed (as stock_thread.c changes pthread_create), so nothing is exported,
 * nothing is looked up by name, and no other library's stat and no call of the mods go through it; the player's
 * __xstat64, __lxstat and __fxstat are not touched. Of the player's 17 calls of it one is answered here: the one that returns to
 * 0x1486ec, for a path of exactly the form MOUNT/PIONEER/USBANLZ/Pxxx or MOUNT/PIONEER/USBANLZ/Pxxx/XXXXXXXX with
 * MOUNT = /media/usbN/PART and x a hexadecimal digit, on a FAT stick, when the folder it is in can be asked. The answer
 * is that folder's own stat with the size of one cluster (st_blksize is the cluster on FAT) and no inode number.
 * Everything else goes to the kernel as before, also every failure on the way; errno is left as it was.
 *
 *  - A file with such a name: rekordbox makes none. It would be shown as a folder; opening it as one fails as for a
 *    folder that is not there, which is what a file there means to the player anyway.
 *  - A name that is not there: the call is made for names readdir has just given.
 *  - An analysis folder of more than one cluster would be shown with one cluster's size. It holds three or four files
 *    with short names (160 bytes); a FAT folder entry itself says 0.
 *  - exFAT and HFS+ sticks: asked as before. Their folders have modes of their own, and exFAT is answered by a helper
 *    process from a cache of its own. Which mount is FAT is read from the mount table, at most every two seconds.
 *
 * Off within a second: the file /dev/shm/xz-anlz-stat.off. */
#define IMPORT_XSTAT 0x4b5c18u /* what the player's calls of __xstat go through */
#ifndef XZ_ANLZ_STAT_OFF
#define XZ_ANLZ_STAT_OFF "/dev/shm/xz-anlz-stat.off"
#endif
#ifndef XZ_ANLZ_STAT_MOUNTS
#define XZ_ANLZ_STAT_MOUNTS "/proc/mounts"
#endif
int xz126_anlz_stat_check(xz126_anlz_read_fn read, void *context)
{
    static const struct { uint32_t address, word; } guards[] = {
        {0x00fad0u, 0xe28fc604u}, {0x00fad4u, 0xe28ccaa6u}, {0x00fad8u, 0xe5bcf140u}, /* __xstat's stub: add ip; add ip; ldr pc, [ip, #...]! */
        {0x1486d8u, 0xe3a00003u}, {0x1486dcu, 0xe1a01002u}, {0x1486e0u, 0xe1a0200du}, /* get_directory_entry: stat version 3, the path, 88 bytes on its stack */
        {0x1486e8u, 0xebfb1cf8u}, {0x1486ecu, 0xe2507000u}, {0x1486f0u, 0x1a000068u}, /* the call; not 0 is an empty entry */
        {0x1486f4u, 0xe59d2010u}, {0x148700u, 0xe2023a0fu}, {0x148734u, 0xe3120092u}, /* st_mode: the type, the write bits */
        {0x148704u, 0xe59d102cu}, {0x148710u, 0xe5841010u},                           /* st_size, into the entry */
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    return 0;
}
static int hex(const char *s, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'A' && s[i] <= 'F') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    return 1;
}
int xz_anlz_stat_path(const char *path, size_t *mount, size_t *parent)
{
    static const char media[] = "/media/usb", folder[] = "/PIONEER/USBANLZ/P";
    if (!path || strncmp(path, media, sizeof media - 1)) return 0;
    const char *s = path + sizeof media - 1;
    if (*s < '0' || *s > '9' || s[1] != '/') return 0;
    s += 2;
    const char *part = s;
    while (*s && *s != '/') s++;
    if (s == part || part[0] == '.' || strncmp(s, folder, sizeof folder - 1)) return 0;
    const size_t at_mount = (size_t)(s - path);
    s += sizeof folder - 1;
    if (!hex(s, 3)) return 0;
    s += 3;
    if (!*s) {
        if (mount) *mount = at_mount;
        if (parent) *parent = at_mount + sizeof "/PIONEER/USBANLZ" - 1;
        return 1;
    }
    if (*s != '/' || !hex(s + 1, 8) || s[9]) return 0;
    if (mount) *mount = at_mount;
    if (parent) *parent = (size_t)(s - path);
    return 2;
}
static uint32_t word_at(const unsigned char *st, unsigned at) { uint32_t w; memcpy(&w, st + at, 4); return w; }
static void word_to(unsigned char *st, unsigned at, uint32_t w) { memcpy(st + at, &w, 4); }
int xz_anlz_stat_answer(const struct xz_anlz_stat_host *host, const char *path, unsigned char out[XZ_ANLZ_STAT_BYTES])
{
    size_t mount, parent;
    const int kind = xz_anlz_stat_path(path, &mount, &parent), was = errno;
    char in[160];
    unsigned char st[XZ_ANLZ_STAT_BYTES];
    if (!kind || parent >= sizeof in) return 0;
    memcpy(in, path, parent);
    in[parent] = 0;
    /* The folder the name is in: there, a folder, with a cluster size, on a FAT stick. Anything else: the kernel is asked. */
    if (host->stat(host->context, in, st) || (word_at(st, XZ_ANLZ_ST_MODE) & 0170000u) != 0040000u) { errno = was; return 0; }
    const uint32_t cluster = word_at(st, XZ_ANLZ_ST_BLKSIZE);
    in[mount] = 0;
    if (cluster < 512u || cluster > (1u << 20) || (cluster & (cluster - 1u)) || host->fat(host->context, in, st) != 1) { errno = was; return 0; }
    word_to(st, XZ_ANLZ_ST_INO, 0);
    word_to(st, XZ_ANLZ_ST_NLINK, 2);
    word_to(st, XZ_ANLZ_ST_SIZE, cluster);
    word_to(st, XZ_ANLZ_ST_BLOCKS, cluster / 512u);
    memcpy(out, st, XZ_ANLZ_STAT_BYTES);
    errno = was;
    return kind;
}

static uint32_t answered[2];
void xz_anlz_stat_read(uint32_t *analysis, uint32_t *groups)
{
    if (analysis) *analysis = __atomic_load_n(&answered[1], __ATOMIC_RELAXED);
    if (groups) *groups = __atomic_load_n(&answered[0], __ATOMIC_RELAXED);
}
#ifndef XZ_ANLZ_STAT_NO_RUNTIME
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "clock_compat.h"
#if defined(__arm__)
/* The numbers above are stock's struct stat, and it is this build's too: the old one, 88 bytes. */
_Static_assert(sizeof(struct stat) == XZ_ANLZ_STAT_BYTES && __builtin_offsetof(struct stat, st_mode) == XZ_ANLZ_ST_MODE &&
               __builtin_offsetof(struct stat, st_size) == XZ_ANLZ_ST_SIZE && __builtin_offsetof(struct stat, st_blksize) == XZ_ANLZ_ST_BLKSIZE &&
               __builtin_offsetof(struct stat, st_ino) == XZ_ANLZ_ST_INO && __builtin_offsetof(struct stat, st_blocks) == XZ_ANLZ_ST_BLOCKS &&
               __builtin_offsetof(struct stat, st_nlink) == XZ_ANLZ_ST_NLINK, "this file must be built with the player's struct stat");
#endif
extern int __xstat(int version, const char *path, struct stat *out);
static int switched_off;
static int kernel_stat(void *context, const char *path, unsigned char out[XZ_ANLZ_STAT_BYTES])
{
    (void)context;
    return __xstat(3, path, (struct stat *)(void *)out);
}
/* Which mounts are FAT: the mount table, read again when it is two seconds old. One reader at a time; a second one asks the
 * kernel instead of waiting (the database tasks of USB and SD may come at once). */
static struct { char mount[64]; int fat; } table[8];
static unsigned mounts;
static uint32_t table_ms;
static int table_busy;
static uint32_t now_ms(void)
{
    struct timespec t = {0, 0};
    (void)xz_clock_gettime_compat(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u) | 1u;
}
static int fat_mount(void *context, const char *mount, const unsigned char parent[XZ_ANLZ_STAT_BYTES])
{
    (void)context; (void)parent;
    int fat = 0;
    if (__atomic_exchange_n(&table_busy, 1, __ATOMIC_ACQUIRE)) return 0;
    const uint32_t now = now_ms();
    if (!table_ms || (uint32_t)(now - table_ms) >= 2000u) {
        char line[512];
        FILE *f = fopen(XZ_ANLZ_STAT_MOUNTS, "re");
        mounts = 0;
        while (f && mounts < sizeof table / sizeof table[0] && fgets(line, sizeof line, f)) {
            /* "device mount type ...": cut by hand, the C library's sscanf of this standard is newer than the unit's. */
            char *at = strchr(line, ' '), *type = at ? strchr(at + 1, ' ') : NULL, *end = type ? strchr(type + 1, ' ') : NULL;
            if (!end) continue;
            at++; *type++ = 0; *end = 0;
            if (strncmp(at, "/media/usb", 10) || strlen(at) >= sizeof table[0].mount) continue;
            unsigned i = 0;
            for (; i < mounts; i++) if (!strcmp(table[i].mount, at)) break; /* mounted over: the last line counts */
            strcpy(table[i].mount, at);
            table[i].fat = !strcmp(type, "vfat");
            if (i == mounts) mounts++;
        }
        if (f) { fclose(f); table_ms = now; }
    }
    for (unsigned i = 0; i < mounts; i++) if (!strcmp(table[i].mount, mount)) fat = table[i].fat;
    __atomic_store_n(&table_busy, 0, __ATOMIC_RELEASE);
    return fat;
}
static int runtime_read(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    return xz_read_memory(address, out, n);
}
static int import_xstat(int version, const char *path, struct stat *out)
{
    if ((uint32_t)(uintptr_t)__builtin_return_address(0) == XZ126_ANLZ_STAT_RETURN && version == 3 && out &&
        !__atomic_load_n(&switched_off, __ATOMIC_RELAXED)) {
        static const struct xz_anlz_stat_host host = {kernel_stat, fat_mount, NULL};
        const int kind = xz_anlz_stat_answer(&host, path, (unsigned char *)(void *)out);
        if (kind) { __atomic_add_fetch(&answered[kind - 1], 1u, __ATOMIC_RELAXED); return 0; }
    }
    return __xstat(version, path, out);
}
int xz_anlz_stat_start(void)
{
    struct stat here;
    if (xz126_anlz_stat_check(runtime_read, NULL)) return -1;
    (void)__xstat(3, "/", &here); /* our own import of it is bound now, not at a real-time thread's first call */
    __atomic_store_n(&switched_off, !access(XZ_ANLZ_STAT_OFF, F_OK), __ATOMIC_RELAXED);
    __atomic_store_n((uint32_t *)IMPORT_XSTAT, (uint32_t)(uintptr_t)import_xstat, __ATOMIC_SEQ_CST); /* writable data */
    return 0;
}
void xz_anlz_stat_service(void)
{
    static uint32_t told, told_ms; /* the service thread's alone */
    __atomic_store_n(&switched_off, !access(XZ_ANLZ_STAT_OFF, F_OK), __ATOMIC_RELAXED);
    uint32_t analysis, groups;
    xz_anlz_stat_read(&analysis, &groups);
    const uint32_t all = analysis + groups, now = now_ms();
    /* The first time, and then once a minute while there are more. Not from the task that asks: the log opens a file. */
    if (all == told || (told && (uint32_t)(now - told_ms) < 60000u)) return;
    char line[224];
    snprintf(line, sizeof line, "ANLZ STAT the player's look for a track's analysis was answered without reading the folders beside it: "
             "%u analysis folders, %u of their P folders so far (off: " XZ_ANLZ_STAT_OFF ")", (unsigned)analysis, (unsigned)groups);
    xz_log(line);
    told = all;
    told_ms = now;
}
#endif
