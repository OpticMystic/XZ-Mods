/* SPDX-License-Identifier: MIT */
/* How often a jump of DECK 3/4 in a FLAC waits for a drive that has nothing of the file in memory. See
   verify_flac_jump_reads.py.

     test_flac_jump_reads FILE STREAM_BUFFER MOST_WAITS MEAN_WAITS [list]

   The reader's stream is a real C library stream over a model of the player's kernel (Linux 3.0.101) reading a file
   from a drive: the page cache with the read-ahead of mm/readahead.c, and a drive that answers requests of at most
   64 KiB in the order they were asked (stick_queue.c). The stream's buffer is the file system's block size, as the C
   library takes it from stat: 4 KiB, or a FAT32 volume's cluster. A wait is a read that finds its page not there yet:
   the thread sleeps until the drive has answered. What the model leaves out: the FAT chain of a place never visited
   (one more wait in both builds), and time. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "../stem_media.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PAGE 4096u
#define RA_PAGES 32u      /* read_ahead_kb 128 */
#define REQUEST_PAGES 16u /* max_sectors_kb 64 */
enum { ABSENT, ASKED };
static struct {
    int fd; uint64_t bytes, pages, at;
    unsigned char *state, *marker; uint32_t *request; /* of a page: the drive's request it came or comes with */
    uint32_t asked, answered;                         /* requests */
    uint64_t start, size, async_size, prev;           /* struct file_ra_state, in pages */
    unsigned buffer;
    /* of the jump being counted */
    unsigned waits, hints; uint64_t fetched, lowest, highest;
} disk;
static int there(uint64_t page) { return disk.state[page] == ASKED; }
static int arrived(uint64_t page) { return there(page) && disk.request[page] <= disk.answered; }
/* __do_page_cache_readahead */
static void submit(uint64_t first, uint64_t count, uint64_t lookahead) {
    uint64_t run = 0;
    for (uint64_t i = 0; i < count && first + i < disk.pages; i++) {
        uint64_t page = first + i;
        if (there(page)) { run = 0; continue; }
        if (!run) disk.asked++;
        run = (run + 1u) % REQUEST_PAGES;
        disk.state[page] = ASKED; disk.request[page] = disk.asked; disk.marker[page] = i == count - lookahead;
        disk.fetched++;
        if (page < disk.lowest) disk.lowest = page;
        if (page > disk.highest) disk.highest = page;
    }
}
static uint64_t pow2(uint64_t n) { uint64_t p = 1; while (p < n) p <<= 1; return p; }
static uint64_t init_size(uint64_t size, uint64_t max) {
    uint64_t n = pow2(size);
    return n <= max / 32u ? n * 4u : n <= max / 4u ? n * 2u : max;
}
static uint64_t next_size(uint64_t max) {
    uint64_t n = disk.size < max / 16u ? 4u * disk.size : 2u * disk.size;
    return n < max ? n : max;
}
/* ondemand_readahead */
static void ondemand(int marker, uint64_t offset, uint64_t wanted) {
    uint64_t max = RA_PAGES;
    if (!offset) goto initial;
    if (offset == disk.start + disk.size - disk.async_size || offset == disk.start + disk.size) {
        disk.start += disk.size; disk.size = next_size(max); disk.async_size = disk.size;
        goto readit;
    }
    if (marker) {
        uint64_t hole = offset + 1u;
        while (hole < disk.pages && hole - offset <= max && there(hole)) hole++;
        if (hole - offset > max) return;
        disk.start = hole; disk.size = hole - offset + wanted; disk.size = next_size(max); disk.async_size = disk.size;
        goto readit;
    }
    if (wanted > max) goto initial;
    if (offset - disk.prev <= 1u) goto initial;
    {
        uint64_t history = 0;
        while (history < max && history < offset && there(offset - 1u - history)) history++;
        if (history) {
            if (history >= offset) history *= 2u;
            disk.start = offset; disk.size = init_size(history + wanted, max); disk.async_size = disk.size;
            goto readit;
        }
    }
    submit(offset, wanted, 0);
    return;
initial:
    disk.start = offset; disk.size = init_size(wanted, max);
    disk.async_size = disk.size > wanted ? disk.size - wanted : disk.size;
readit:
    if (offset == disk.start && disk.size == disk.async_size) { disk.async_size = next_size(max); disk.size += disk.async_size; }
    submit(disk.start, disk.size, disk.async_size);
}
/* do_generic_file_read */
static ssize_t disk_read(void *cookie, char *out, size_t bytes) {
    (void)cookie;
    if (disk.at >= disk.bytes || !bytes) return 0;
    if (bytes > disk.bytes - disk.at) bytes = (size_t)(disk.bytes - disk.at);
    uint64_t last = (disk.at + bytes + PAGE - 1u) / PAGE;
    for (uint64_t page = disk.at / PAGE; page < last; page++) {
        if (!there(page)) { ondemand(0, page, last - page); if (!there(page)) submit(page, 1, 0); }
        if (disk.marker[page]) { disk.marker[page] = 0; ondemand(1, page, last - page); }
        if (!arrived(page)) { disk.waits++; disk.answered = disk.request[page]; }
        disk.prev = page;
    }
    ssize_t got = pread(disk.fd, out, bytes, (off_t)disk.at);
    if (got > 0) disk.at += (uint64_t)got;
    return got;
}
static int disk_seek(void *cookie, off64_t *offset, int whence) {
    (void)cookie;
    int64_t to = *offset + (whence == SEEK_CUR ? (int64_t)disk.at : whence == SEEK_END ? (int64_t)disk.bytes : 0);
    if (to < 0) return -1;
    disk.at = (uint64_t)to; *offset = to;
    return 0;
}
/* Nothing of the file is in memory, as before a jump to a place that was never played. */
static void forget(void) {
    memset(disk.state, 0, disk.pages); memset(disk.marker, 0, disk.pages);
    disk.answered = disk.asked;
    disk.waits = disk.hints = 0; disk.fetched = 0; disk.lowest = UINT64_MAX; disk.highest = 0;
}
/* The reader's own calls. */
static FILE *xz_test_fopen(const char *path, const char *mode) {
    (void)mode;
    struct stat s;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || fstat(fd, &s)) return NULL;
    if (disk.state) { close(disk.fd); free(disk.state); free(disk.marker); free(disk.request); }
    unsigned buffer = disk.buffer;
    memset(&disk, 0, sizeof disk);
    disk.fd = fd; disk.buffer = buffer; disk.bytes = (uint64_t)s.st_size; disk.pages = (disk.bytes + PAGE - 1u) / PAGE;
    disk.state = calloc(disk.pages, 1); disk.marker = calloc(disk.pages, 1); disk.request = calloc(disk.pages, sizeof *disk.request);
    FILE *f = fopencookie(NULL, "r", (cookie_io_functions_t){disk_read, NULL, disk_seek, NULL});
    static char *buffer_memory; /* without memory of the caller's the C library keeps its own size */
    free(buffer_memory); buffer_memory = malloc(disk.buffer);
    if (f) setvbuf(f, buffer_memory, _IOFBF, disk.buffer);
    return f;
}
static int xz_test_fileno(FILE *f) { (void)f; return disk.fd; }
/* fadvise64_64, POSIX_FADV_WILLNEED: force_page_cache_readahead. It asks the drive and does not wait. */
static int xz_test_fadvise(int fd, off_t offset, off_t bytes, int advice) {
    if (fd != disk.fd || advice != POSIX_FADV_WILLNEED || offset < 0 || bytes <= 0) return 0;
    disk.hints++;
    submit((uint64_t)offset / PAGE, ((uint64_t)offset + (uint64_t)bytes - 1u) / PAGE - (uint64_t)offset / PAGE + 1u, 0);
    return 0;
}

/* The reader itself, with these three calls in the place of the C library's (a macro on the compiler's command line
   would rename the library's own declarations, which name fopen64 and posix_fadvise64 behind them). */
#define fopen xz_test_fopen
#define fileno xz_test_fileno
#define posix_fadvise xz_test_fadvise
#include "../stem_media.c"
#undef fopen
#undef fileno
#undef posix_fadvise

int main(int argc, char **argv) {
    if (argc < 5) return 2;
    unsigned most_allowed = (unsigned)atoi(argv[3]), verbose = argc > 5;
    double mean_allowed = atof(argv[4]);
    disk.buffer = 1u << 20; /* the reference reads in order: how it is fetched does not matter */
    struct xz_stem_media *m = xz_stem_media_open(argv[1], 0);
    if (!m) { puts("cannot open"); return 1; }
    uint64_t frames = xz_stem_media_frames(m);
    int16_t *whole = malloc((frames + 4097u) * 2u * sizeof *whole);
    static float part[4097 * 2];
    for (uint64_t at = 0; at < frames; at += 4096) {
        size_t n = frames - at < 4096 ? (size_t)(frames - at) : 4096;
        if (xz_stem_media_read(m, (int64_t)at, n, part)) { puts("cannot read in order"); return 1; }
        for (size_t i = 0; i < n * 2; i++) whole[at * 2 + i] = (int16_t)(part[i] * 32768.0f);
    }
    xz_stem_media_close(m);

    disk.buffer = (unsigned)atoi(argv[2]);
    m = xz_stem_media_open(argv[1], 0);
    if (!m) { puts("cannot open"); return 1; }
    unsigned seeks = 0, failed = 0, wrong = 0, worst = 0, hinted = 0, count[8] = {0};
    uint64_t waits = 0, fetched = 0, widest = 0, most = 0, at = 0, state = 12345;
    /* A deck that plays, and is sent to another place of the track every second or so (needle search, a beat jump of
       many beats, a memory point that is not decoded ahead): tiles of 4096 frames and one more, as the deck reads. */
    for (unsigned jump = 0; jump < 300; jump++) {
        for (unsigned tile = 0; tile < 3 && at + 4097u < frames; tile++, at += 4096)
            if (xz_stem_media_read(m, (int64_t)at, 4097, part)) failed++;
        /* Not within six seconds of the reader: there it is led (ram/extra.c) or has just played, and the seek is another. */
        for (uint64_t from = at, away = 0; away < 300000u; away = at < from ? from - at : at - from) {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            at = (state >> 20) % (frames - 5u * 4096u) / 4096u * 4096u;
        }
        forget();
        seeks++;
        if (xz_stem_media_read(m, (int64_t)at, 4097, part)) failed++;
        else for (size_t i = 0; i < 4097u * 2u; i++) if ((int16_t)(part[i] * 32768.0f) != whole[at * 2 + i]) { wrong++; break; }
        uint64_t span = disk.fetched ? disk.highest - disk.lowest + 1u : 0;
        if (verbose) printf("jump to %7.2f s: %u waits, %u hints, %3u KiB fetched over %5u KiB\n", (double)at / 44100.0,
                            disk.waits, disk.hints, (unsigned)(disk.fetched * 4u), (unsigned)(span * 4u));
        waits += disk.waits; fetched += disk.fetched; hinted += disk.hints;
        if (disk.waits > worst) worst = disk.waits;
        if (disk.fetched > most) most = disk.fetched;
        if (span > widest) widest = span;
        count[disk.waits < 7 ? disk.waits : 7]++;
        at += 4096;
    }
    printf("%u jumps, stream buffer %u KiB: %u failed, %u wrong; waits for the drive: mean %.2f, most %u (", seeks,
           disk.buffer >> 10, failed, wrong, (double)waits / seeks, worst);
    for (unsigned i = 1; i < 8; i++) printf("%s%u", i > 1 ? " " : "", count[i]);
    printf(" jumps with 1 2 3 4 5 6 7+); fetched: mean %u KiB, most %u KiB over %u KiB; hints %u\n", (unsigned)(fetched * 4u / seeks),
           (unsigned)(most * 4u), (unsigned)(widest * 4u), hinted);
    free(whole); xz_stem_media_close(m);
    return failed || wrong || worst > most_allowed || (double)waits / seeks > mean_allowed;
}
