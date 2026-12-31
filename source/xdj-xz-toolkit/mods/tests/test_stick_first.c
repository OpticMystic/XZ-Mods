/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* stick_first.c on the free runs of the drive it was found on, and on FAT32 images and folders of the test's own: where a
   recording has room, how the table is read, how many clusters are taken, where and when, and every case in which none
   is. Built by verify_stick_first.py; run in an empty folder. */
#undef NDEBUG
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define XZ_STICK_FIRST_NO_RUNTIME
#define XZ_STICK_FIRST_MOUNTS "mounts"
#define XZ_STICK_FIRST_OFF "off"
#define XZ_STICK_FIRST_MEDIA "media/usb"
#define XZ_STICK_FIRST_AGAIN_MS 0u
#define XZ_STICK_FIRST_DRY "dry"
#define XZ_STICK_FIRST_PLAYS_MS 0u
#define XZ_STICK_FIRST_DROP_BYTES 65536u
static int plays_now(void);
#define XZ_STICK_FIRST_PLAYS() plays_now()
static uint64_t folder_bytes = 32768;
#define XZ_STICK_FIRST_FOLDER_BYTES(s) ((void)(s), folder_bytes)
static int io_class, idle_reads, other_reads, creates, creates_idle, deletes, device_opens, busy, busy_after_reads, busy_after_bytes;
static long stick_reads, reads_a_cluster; /* what the stick has read; what the kernel reads of it for a cluster it takes */
static uint64_t bytes_written;
static size_t largest_read;
static int plays, plays_after_reads, records_after_bytes, drops; /* plays: 1 a deck plays, -1 it cannot be told */
static uint64_t largest_drop, dropped_bytes;
static int plays_now(void)
{
    if (plays) return plays;
    if (plays_after_reads && idle_reads + other_reads >= plays_after_reads) return 1;  /* PLAY pressed while the table is read */
    return records_after_bytes && bytes_written >= (uint64_t)records_after_bytes;      /* REC pressed while clusters are taken */
}
static int counted_fadvise(int fd, off_t at, off_t bytes, int advice)
{
    if (advice == POSIX_FADV_DONTNEED) { drops++; dropped_bytes += (uint64_t)bytes; if ((uint64_t)bytes > largest_drop) largest_drop = (uint64_t)bytes; }
    return posix_fadvise(fd, at, bytes, advice);
}
#define XZ_STICK_FIRST_IO_CLASS(value) (io_class = (value) >> 13)
#define XZ_STICK_FIRST_READS(name) ((void)(name), stick_reads)
static ssize_t counted_pread(int fd, void *out, size_t n, off_t at)
{
    if (io_class == 3) idle_reads++; else other_reads++;
    if (at >= 16384 && n > largest_read) largest_read = n; /* the table's */
    return pread(fd, out, n, at);
}
static int counted_open(const char *path, int flags, ...)
{
    if (flags & O_CREAT) { creates++; creates_idle += io_class == 3; }
    if (strstr(path, ".img")) device_opens++;
    return open(path, flags, 0644);
}
static int counted_unlink(const char *path) { const int r = unlink(path); deletes += !r; return r; }
static ssize_t counted_write(int fd, const void *data, size_t n)
{
    if (bytes_written % 32768u == 0) stick_reads += reads_a_cluster; /* a new cluster: the kernel searches */
    bytes_written += n;
    return write(fd, data, n);
}
#define pread counted_pread
#define open counted_open
#define unlink counted_unlink
#define write counted_write
#define posix_fadvise counted_fadvise
#include "../stick_first.c"
#undef posix_fadvise
#undef pread
#undef open
#undef unlink
#undef write
static unsigned lines;
static char last[700];
void xz_log(const char *text) { lines++; snprintf(last, sizeof last, "%s", text); }
int xz_ram_track_load_busy(void)
{
    return busy || (busy_after_reads && idle_reads + other_reads >= busy_after_reads) || (busy_after_bytes && bytes_written >= (uint64_t)busy_after_bytes);
}

/* A FAT32 partition of CLUSTERS clusters of 32 KiB (a file with a hole for the data): boot sector, FSINFO with `hint` and
   `free_count`, and a table in which everything is taken but the runs given as pairs (first, length), ended by 0. */
enum { RESERVED = 32, CLUSTERS = 200000, PER_CLUSTER = 64 };
static uint32_t fat_sectors(void) { return (CLUSTERS + 2u) * 4u / 512u + 1u; }
static void put32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }
static void image(const char *path, const uint32_t *runs, uint32_t hint, uint32_t free_count, int valid, int fat16)
{
    unsigned char b[512] = {0}, *table = calloc(fat_sectors(), 512);
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0 && table);
    b[11] = 0; b[12] = 2; b[13] = PER_CLUSTER; b[14] = RESERVED; b[16] = 1; b[22] = (unsigned char)fat16;
    put32(b + 32, RESERVED + fat_sectors() + CLUSTERS * PER_CLUSTER); put32(b + 36, fat_sectors()); b[44] = 2; b[48] = 1; b[510] = 0x55; b[511] = 0xaa;
    assert(pwrite(fd, b, 512, 0) == 512);
    memset(b, 0, 512);
    if (valid) { put32(b, 0x41615252u); put32(b + 484, 0x61417272u); put32(b + 488, free_count); put32(b + 492, hint); }
    assert(pwrite(fd, b, 512, 512) == 512);
    for (uint32_t c = 0; c < CLUSTERS + 2u; c++) put32(table + c * 4u, 0xffffffffu);
    for (; runs && runs[0]; runs += 2)
        for (uint32_t c = runs[0]; c < runs[0] + runs[1]; c++) put32(table + c * 4u, c == runs[0] ? 0xf0000000u : 0u); /* free: the top four bits are not the entry's */
    assert(pwrite(fd, table, fat_sectors() * 512u, RESERVED * 512) == (ssize_t)(fat_sectors() * 512u));
    assert(!ftruncate(fd, (off_t)(RESERVED + fat_sectors()) * 512 + (off_t)CLUSTERS * PER_CLUSTER * 512) && !close(fd));
    free(table);
}
static void file(const char *path, const char *text) { FILE *f = fopen(path, "w"); assert(f && fputs(text, f) >= 0 && !fclose(f)); }
static int there(const char *path) { struct stat s; return !stat(path, &s); }
static void again(void) { lines = 0; last[0] = 0; idle_reads = other_reads = creates = creates_idle = deletes = device_opens = drops = 0; largest_read = 0; bytes_written = largest_drop = dropped_bytes = 0; }
static void table(const char *text) { file("mounts", "\n"); assert(!xz_stick_first_look()); file("mounts", text); again(); } /* every stick pulled, then these */
static int never(void *c) { (void)c; return 0; }
static int at_once(void *c) { (void)c; return 1; }
#define M "media/usb2/sda1"
int main(void)
{
    struct xz_first_fat fat;
    struct xz_first_plan plan;
    uint32_t entries;

    /* The drive it was found on, as its table was read on the unit: the search begins at 32643700; 1,827 table sectors on
       one free cluster, 3,966 further one, 23,260 further one, and then room. Three hours are 58,140 clusters of 32 KiB. */
    static const uint32_t t9[][2] = {{32877429, 1}, {33385115, 1}, {36362469, 1}, {36362471, 686}, {36365259, 690}, {36366604, 1576},
                                     {36368184, 1}, {36371083, 1032}, {36372712, 1969}};
    const uint32_t begins = 32643700, need = 58140, gap = 64 * 128;
    xz_first_plan_begin(&plan, need, gap, 511);
    for (unsigned i = 0; i < 9; i++) assert(!xz_first_plan_run(&plan, t9[i][0] - begins, t9[i][0], t9[i][1]));
    uint32_t at = 36372712 + 1969, fed = 9;
    for (;; fed++) { at += 400; if (xz_first_plan_run(&plan, at - begins, at, 2000)) break; at += 2000; } /* runs of 450 to 3,800 with small gaps */
    assert(plan.have && plan.enough && !plan.over && plan.cluster == 36362469 && plan.walk == 36362469 - begins && plan.room == need);
    assert(plan.cost == 2 && plan.places == 2 && plan.first_walk == 32877429 - begins); /* two single clusters before it; the room's own first is the third */
    assert(plan.free_walks == 512 && plan.free_walk[0] == 32877429 - begins && plan.free_walk[1] == 33385115 - begins && plan.free_walk[2] == 36362469 - begins &&
           plan.free_walk[3] == 36362471 - begins && plan.free_walk[4] == 36362472 - begins); /* the clusters that are taken, in the kernel's order */
    assert((32877429 - begins) / 128 + 1 == 1827 && (36362469 - begins) / 128 + 1 == 29053);
    /* The same with stretches of 4 sectors allowed only: the room is in smaller pieces, and none is three hours. */
    xz_first_plan_begin(&plan, need, 4 * 128, 100000);
    for (unsigned i = 0; i < 9; i++) assert(!xz_first_plan_run(&plan, t9[i][0] - begins, t9[i][0], t9[i][1]));
    xz_first_plan_end(&plan);
    assert(plan.have && !plan.enough && !plan.over && plan.cluster == 36372712 && plan.room == 1969 && plan.cost == 3 + 686 + 690 + 1576 + 1 + 1032 && plan.places == 8);
    /* More free clusters before any room than may be taken: the best place within the bound, and it says that it left some. */
    xz_first_plan_begin(&plan, need, gap, 2);
    for (unsigned i = 0; i < 9; i++) if (xz_first_plan_run(&plan, t9[i][0] - begins, t9[i][0], t9[i][1])) break;
    xz_first_plan_end(&plan);
    assert(plan.have && plan.enough == 0 && plan.cluster == 36362469 && plan.cost == 2); /* still open when the runs ended: 2 is within 2 */
    xz_first_plan_begin(&plan, need, gap, 1);
    unsigned stopped_at = 99;
    for (unsigned i = 0; i < 9; i++) if (xz_first_plan_run(&plan, t9[i][0] - begins, t9[i][0], t9[i][1])) { stopped_at = i; break; }
    assert(stopped_at == 2 && plan.over && plan.have && !plan.enough && plan.cluster == 32877429 && plan.cost == 0 && plan.room == 1);
    /* Room at once: nothing before it. No free run at all: no place. */
    xz_first_plan_begin(&plan, 100, gap, 511);
    assert(xz_first_plan_run(&plan, 5, 1005, 300) && plan.enough && !plan.cost && plan.walk == 5 && plan.room == 100);
    xz_first_plan_begin(&plan, 100, gap, 511); xz_first_plan_end(&plan); assert(!plan.have);

    assert(!system("mkdir -p '" M "/PIONEER REC' media/usb1/sdb1 media/usb1/sdc1 other/sde1/'PIONEER REC'"));
    /* The partition: FAT32 with its numbers, or left alone. The same shape as that drive, smaller. */
    static const uint32_t far_runs[] = {20000, 1, 40000, 1, 70000, 1, 70002, 686, 70700, 100000, 0};
    image("far.img", far_runs, 100, 150000, 1, 0);
    int fd = open("far.img", O_RDONLY);
    assert(fd >= 0 && !xz_first_fat_read(fd, &fat));
    assert(fat.sector == 512 && fat.reserved == RESERVED && fat.fat_sectors == fat_sectors() && fat.max_cluster == CLUSTERS + 2u && fat.cluster_bytes == 32768 &&
           fat.has_info && fat.hint == 100 && fat.free_count == 150000);
    /* Where Linux begins: after the hint; the remainder of a hint beyond the end; 2 for one below; the start when it is the last. */
    assert(xz_first_begins(&fat) == 101);
    fat.hint = 0xffffffffu; assert(xz_first_begins(&fat) == 0xffffffffu % (CLUSTERS + 2u) + 1u);
    fat.hint = 0; assert(xz_first_begins(&fat) == 3); fat.hint = 1; assert(xz_first_begins(&fat) == 3);
    fat.hint = CLUSTERS + 1; assert(xz_first_begins(&fat) == 2);
    fat.has_info = 0; fat.hint = 500; assert(xz_first_begins(&fat) == 3); /* no FSINFO: the kernel's own start, not the field */
    fat.has_info = 1; fat.hint = 100;
    assert(xz_first_sectors(&fat, 0) == 1 && xz_first_sectors(&fat, 70000 - 101) == 70000 / 128 - 101 / 128 + 1);
    /* Where entries of the search lie on the partition: straight on, round the table's end, nothing. */
    uint64_t pieces[2][2];
    assert(xz_first_bytes(&fat, 0, 1000, pieces) == 1 && pieces[0][0] == RESERVED * 512u + 101u * 4u && pieces[0][1] == 4000);
    assert(xz_first_bytes(&fat, CLUSTERS + 2 - 101 - 10, CLUSTERS + 2 - 101 + 5, pieces) == 2 && pieces[0][0] == RESERVED * 512u + (CLUSTERS + 2u - 10u) * 4u &&
           pieces[0][1] == 40 && pieces[1][0] == RESERVED * 512u + 8u && pieces[1][1] == 20);
    assert(xz_first_bytes(&fat, CLUSTERS + 2 - 101 + 5, CLUSTERS + 2 - 101 + 9, pieces) == 1 && pieces[0][0] == RESERVED * 512u + 7u * 4u && pieces[0][1] == 16);
    assert(!xz_first_bytes(&fat, 50, 50, pieces) && !xz_first_bytes(&fat, CLUSTERS, CLUSTERS + 50, pieces));
    /* The table into the plan: read on from where the kernel begins, in large reads, and no further than the room. */
    again(); xz_first_plan_begin(&plan, need, gap, 511);
    assert(xz_first_scan(fd, &fat, &plan, never, NULL, &entries) == XZ_FIRST_PLANNED && plan.have && plan.enough && plan.cluster == 70000 && plan.cost == 2 && plan.places == 2);
    assert(plan.walk == 70000 - 101 && plan.first_walk == 20000 - 101 && largest_read == 131072 && idle_reads + other_reads <= 5 && entries < 70700 + need + 32768);
    again(); xz_first_plan_begin(&plan, need, gap, 511);
    assert(xz_first_scan(fd, &fat, &plan, at_once, NULL, &entries) == XZ_FIRST_STOPPED && !entries && !(idle_reads + other_reads)); /* asked before each read */
    close(fd);
    static const uint32_t round_runs[] = {150, 1, 1000, 70000, 0}; /* the hint behind all the room: round the end */
    image("round.img", round_runs, 180000, 70001, 1, 0);
    fd = open("round.img", O_RDONLY); assert(fd >= 0 && !xz_first_fat_read(fd, &fat));
    xz_first_plan_begin(&plan, need, gap, 511);
    assert(xz_first_scan(fd, &fat, &plan, never, NULL, &entries) == XZ_FIRST_PLANNED && plan.enough && plan.cluster == 150 && plan.cost == 0 && plan.walk == (CLUSTERS + 2 - 180001) + (150 - 2));
    assert(xz_first_sectors(&fat, plan.walk) == ((CLUSTERS + 1) / 128 - 180001 / 128 + 1) + 150 / 128 + 1);
    close(fd);
    image("full.img", NULL, 100, 0, 1, 0);
    fd = open("full.img", O_RDONLY); assert(fd >= 0 && !xz_first_fat_read(fd, &fat));
    xz_first_plan_begin(&plan, need, gap, 511);
    assert(xz_first_scan(fd, &fat, &plan, never, NULL, &entries) == XZ_FIRST_PLANNED && !plan.have && entries == CLUSTERS);
    close(fd);
    image("fat16.img", far_runs, 100, 150000, 1, 9);
    fd = open("fat16.img", O_RDONLY); assert(fd >= 0 && xz_first_fat_read(fd, &fat) == -1); close(fd);
    file("junk.img", "not a partition");
    fd = open("junk.img", O_RDONLY); assert(fd >= 0 && xz_first_fat_read(fd, &fat) == -1); close(fd);
    image("near.img", far_runs, 69000, 150000, 1, 0);     /* the room 1000 entries on: 8 table sectors */
    image("nohint.img", far_runs, 100, 150000, 0, 0);
    image("tight.img", far_runs, 100, 20, 1, 0);          /* FSINFO: 20 clusters free */
    static const uint32_t gappy[] = {20000, 100000, 0};   /* room at the first free cluster, far from the hint: its first is taken */
    image("one.img", gappy, 100, 100000, 1, 0);

    /* A folder has room for one more name for certain, or not: by its size against the most its names can take. */
    assert(xz_first_room(M "/PIONEER REC"));                    /* 7 entries at most (a label, and the dot entries as readdir gives them), of 1024 */
    folder_bytes = 8 * 32; assert(xz_first_room(M "/PIONEER REC")); folder_bytes = 7 * 32; assert(!xz_first_room(M "/PIONEER REC"));
    file(M "/PIONEER REC/A recording with a long name.WAV", ""); /* 31 letters: 3 long entries and the short one */
    folder_bytes = 12 * 32; assert(xz_first_room(M "/PIONEER REC")); folder_bytes = 11 * 32; assert(!xz_first_room(M "/PIONEER REC"));
    folder_bytes = 32768; assert(!xz_first_room("media/usb1/none"));
    /* Taking clusters: one file, written a cluster at a time, gone after; ended when asked to; an error is told. */
    again();
    assert(xz_first_take(M "/PIONEER REC", 3, 32768, NULL, NULL) == 3 && creates == 1 && deletes == 1 && bytes_written == 3 * 32768 && !there(M "/PIONEER REC/XZFIRST.TMP"));
    file(M "/PIONEER REC/XZFIRST.TMP", "left"); again();
    assert(xz_first_take(M "/PIONEER REC", 1, 4096, NULL, NULL) == 1 && creates == 1 && deletes == 2 && bytes_written == 4096);
    errno = 0; assert(xz_first_take("media/usb1/none", 1, 4096, NULL, NULL) == -1 && errno == ENOENT);

    /* A recording stick whose hint is far from the room: the table in the idle class, then three clusters, not in it. */
    assert(!xz_stick_first_look() && !lines); /* no table */
    table("rootfs / rootfs rw 0 0\nshort\nfar.img " M " vfat rw,noatime,usefree 0 0\n");
    assert(xz_stick_first_look() == 1 && lines == 1);
    assert(strstr(last, "STICK far.img first write: room for a recording (58140 clusters with no used stretch over 64 table sectors) begins at 70000, "
                        "547 table sectors from where the search begins (101, FSINFO has a hint), past 2 free clusters in 2 places; table read in "));
    assert(strstr(last, "; 3 of 3 clusters taken and given back in ") && strstr(last, "(the first, 157 table sectors on, in ") && strstr(last, ": a recording begins there"));
    assert(creates == 1 && !creates_idle && deletes == 1 && bytes_written == 3 * 32768 && !there(M "/PIONEER REC/XZFIRST.TMP") && !there(M "/XZFIRST.TMP"));
    assert(idle_reads >= 1 && idle_reads <= 5 && other_reads == 2 && io_class == 0 && device_opens == 1); /* the two sectors before the table are not it */
    /* What was read of the table is given back a stretch at a time and never in one call: here every entry that was read. */
    assert(idle_reads == 4 && drops == 2 + 2 + 2 + 4 && largest_drop == 65536 && dropped_bytes == 4 * 131072); /* three stretches and what was read of the room, a piece a call */
    again(); assert(!xz_stick_first_look() && !lines && !device_opens);            /* once a mount */
    table("nohint.img " M " vfat rw 0 0\n");
    assert(xz_stick_first_look() == 1 && strstr(last, "begins (3, FSINFO is not valid)") && bytes_written == 3 * 32768);
    table("one.img " M " vfat rw 0 0\n");
    assert(xz_stick_first_look() == 1 && strstr(last, "begins at 20000, 157 table sectors") && strstr(last, "past 0 free clusters in 0 places") && strstr(last, "1 of 1 clusters taken") && bytes_written == 32768);
    /* The kernel reads the first stretch from the stick again (as many reads as it has sectors): ended after that one cluster. */
    table("far.img " M " vfat rw 0 0\n"); reads_a_cluster = 157;
    assert(xz_stick_first_look() == 1 && strstr(last, "1 of 3 clusters taken") && strstr(last, "in ") && strstr(last, " ms with 157)") &&
           strstr(last, "the kernel read the table from the stick again, so it was not gone on with") && bytes_written == 32768 && deletes == 1);
    reads_a_cluster = 70; /* fewer than half: other readers of the stick, not the search */
    table("far.img " M " vfat rw 0 0\n"); assert(xz_stick_first_look() == 1 && strstr(last, "3 of 3 clusters taken") && strstr(last, "with 210 reads of the stick"));
    reads_a_cluster = 0;
    /* Near: no write. And what a pull left is taken away all the same. */
    table("near.img " M " vfat rw 0 0\n"); file(M "/PIONEER REC/XZFIRST.TMP", "left"); again();
    assert(xz_stick_first_look() == 1 && strstr(last, "begins at 70000, 8 table sectors from where the search begins (69001") && strstr(last, ": nothing to do"));
    assert(!creates && deletes == 1 && !there(M "/PIONEER REC/XZFIRST.TMP"));
    /* A stick with little free: nothing is taken from it. */
    table("tight.img " M " vfat rw 0 0\n");
    assert(xz_stick_first_look() == 1 && strstr(last, "too full to take 3 clusters") && !creates);
    /* Not our stick: neither folder nor loader. It is not opened, nothing is said, nothing written. Nor a mount elsewhere,
       another file system, a read-only mount. */
    table("far.img media/usb1/sdb1 vfat rw 0 0\nfar.img other/sde1 vfat rw 0 0\nfar.img " M " fuseblk rw 0 0\nfar.img " M " vfat ro,noatime 0 0\n");
    assert(xz_stick_first_look() == 1 && !lines && !device_opens && !creates && !deletes && !(idle_reads + other_reads)); /* done with the one on a port: nothing to do */
    /* The loader's stick without a recordings folder: beside the loader. A folder named like the loader is not one. */
    assert(!mkdir("media/usb1/sdc1/autoexec.bin", 0755));
    table("far.img media/usb1/sdc1 vfat rw 0 0\n");
    assert(xz_stick_first_look() == 1 && !lines && !device_opens);
    assert(!rmdir("media/usb1/sdc1/autoexec.bin")); file("media/usb1/sdc1/autoexec.bin", "image");
    table("far.img media/usb1/sdc1 vfat rw 0 0\n");
    assert(xz_stick_first_look() == 1 && strstr(last, "a recording begins there") && creates == 1 && deletes == 1 && !there("media/usb1/sdc1/XZFIRST.TMP"));
    /* No room for a name for certain: read, said, not written. */
    folder_bytes = 5 * 32; table("far.img " M " vfat rw 0 0\n");
    assert(xz_stick_first_look() == 1 && strstr(last, "nothing is written") && !creates && idle_reads >= 1);
    folder_bytes = 32768;
    /* A full stick, FAT16, something unreadable: left as they are. */
    table("full.img " M " vfat rw 0 0\n"); assert(xz_stick_first_look() == 1 && strstr(last, "no free cluster") && !creates);
    table("fat16.img " M " vfat rw 0 0\n"); assert(xz_stick_first_look() == 1 && !lines && !creates);
    table("none.img " M " vfat rw 0 0\n"); assert(xz_stick_first_look() == 1 && !lines && !creates);
    /* A deck plays, MASTER REC records, or it cannot be told, when the stick comes: not begun, nothing said, the partition not opened. */
    for (int state = -1; state <= 1; state += 2) {
        table("far.img " M " vfat rw 0 0\n"); plays = state;
        for (int i = 0; i < 8; i++) assert(!xz_stick_first_look());
        assert(!lines && !device_opens && !creates && !(idle_reads + other_reads));
        plays = 0; /* quiet: now, however long it was */
        assert(xz_stick_first_look() == 1 && strstr(last, "3 of 3 clusters taken") && strstr(last, "a recording begins there"));
    }
    table("far.img " M " vfat rw 0 0\n"); busy = 1;   /* a load, a RAM copy, an urgent stem: the same */
    assert(!xz_stick_first_look() && !lines && !device_opens);
    busy = 0;
    /* PLAY is pressed while the table is read (the boot sector, FSINFO and one piece of it are): ended before the next piece,
       nothing written, what was read given back, said once, and tried again for as long as it takes, not five times. */
    table("far.img " M " vfat rw 0 0\n"); plays_after_reads = 3;
    assert(!xz_stick_first_look() && lines == 1 && strstr(last, "was ended after") && strstr(last, "; again when all is quiet") && !creates && idle_reads == 1 && dropped_bytes == 131072);
    again(); assert(!xz_stick_first_look() && !lines && idle_reads == 1 && !creates); /* begun again, interrupted again: not said again */
    plays = 1; plays_after_reads = 0;
    for (int i = 0; i < 12; i++) { again(); assert(!xz_stick_first_look() && !lines && !creates && !device_opens); } /* it plays on: not even opened */
    plays = 0; again();
    assert(xz_stick_first_look() == 1 && lines == 1 && strstr(last, "3 of 3 clusters taken") && strstr(last, "a recording begins there"));
    /* ... or when the table has just been read (two sectors and four reads of it): nothing is taken. */
    table("far.img " M " vfat rw 0 0\n"); plays_after_reads = 6;
    assert(!xz_stick_first_look() && strstr(last, "before the kernel was told; again when all is quiet") && !creates && idle_reads == 4 && dropped_bytes == 4 * 131072);
    plays_after_reads = 0;
    /* REC is pressed while clusters are taken: the file is deleted after the cluster under way, the stretches so far and the
       rest of what was read are given back, and it goes on later from where the kernel then is. */
    table("far.img " M " vfat rw 0 0\n"); records_after_bytes = 32768;
    assert(!xz_stick_first_look() && strstr(last, "1 of 3 clusters taken") && strstr(last, "; something began to play, record or load; again when all is quiet") &&
           creates == 1 && deletes == 1 && bytes_written == 32768 && !there(M "/PIONEER REC/XZFIRST.TMP") && dropped_bytes == 4 * 131072);
    plays = 1; records_after_bytes = 0; again(); assert(!xz_stick_first_look() && !creates && !device_opens); /* it records on */
    plays = 0; again();
    assert(xz_stick_first_look() == 1 && strstr(last, "a recording begins there") && creates == 1);
    /* The same for a load that comes in the middle. */
    table("far.img " M " vfat rw 0 0\n"); busy_after_bytes = 32768;
    assert(!xz_stick_first_look() && strstr(last, "1 of 3 clusters taken") && creates == 1 && deletes == 1 && bytes_written == 32768);
    busy_after_bytes = 0; busy_after_reads = 0;
    /* A search that the stick never has time for is ended after its minute like one that something interrupts (search_over). */
    /* All but the clusters, for telling the read from the taking: the file /dev/shm/xz-first-write.dry. */
    file("dry", ""); table("far.img " M " vfat rw 0 0\n");
    assert(xz_stick_first_look() == 1 && strstr(last, "no cluster is taken while dry is there") && !creates && idle_reads == 4 && dropped_bytes == 4 * 131072);
    assert(!unlink("dry"));
    /* The switch: a stick mounted while it is there is left alone, also after it is taken away. */
    file("off", ""); table("far.img " M " vfat rw 0 0\n");
    assert(!xz_stick_first_look() && !lines && !device_opens);
    assert(!unlink("off") && !xz_stick_first_look() && !device_opens);
    table("far.img " M " vfat rw 0 0\n"); assert(xz_stick_first_look() == 1 && creates == 1); /* pulled and back: again */
    puts("PASS room for a recording is looked for after a stick's mount, read only and idle, and the clusters before it are taken only where it is far");
    return 0;
}
