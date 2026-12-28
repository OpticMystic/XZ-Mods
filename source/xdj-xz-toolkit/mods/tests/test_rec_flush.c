/* SPDX-License-Identifier: MIT */
/* rec_flush.c: when a recording is flushed, and what a flush does to the file. Built by verify_rec_flush.py. */
#undef NDEBUG
#define _GNU_SOURCE
#include <stdint.h>
/* The stick: which pages of the recording wait to be written, as the kernel would have it. */
#define PAGES 4096u
static unsigned char dirty[PAGES];
static unsigned longest_queue, ranges, refuse, header_out, open_page_out;
static uint64_t length; /* of the recording */
static long fs_type = 0x4d44; /* vfat */
static unsigned out(uint64_t from, uint64_t to)
{
    unsigned n = 0;
    for (uint64_t p = from / 4096u; p * 4096u < to; p++) { n += dirty[p]; dirty[p] = 0; }
    return n;
}
static int range_model(int fd, uint64_t from, uint32_t bytes)
{
    (void)fd;
    if (refuse) return -38;
    ranges++;
    if (from < 4096u) header_out++;
    if (from + bytes > length) open_page_out++;
    unsigned n = out(from, from + bytes);
    if (n > longest_queue) longest_queue = n;
    return 0;
}
static long fs_model(int fd) { (void)fd; return fs_type; }
#define XZ_REC_RANGE range_model
#define XZ_REC_FS fs_model
#include "../rec_flush.c"
#include <assert.h>
static void record(int fd, uint32_t bytes) /* as the recorder: the audio at the end, then the header */
{
    for (uint64_t p = length / 4096u; p * 4096u < length + bytes; p++) dirty[p] = 1;
    length += bytes; dirty[0] = 1;
    assert(!ftruncate(fd, (off_t)length));
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    struct xz_rec_flush f = {0};
    struct xz_rec_flush_summary s = {9, 9, 9, 9};
    int ended = 7;
    uint32_t t = 4294960000u; /* the clock wraps during this recording */
    assert(!xz_rec_flush_due(&f, 0, 0, t, &ended, &s) && !ended);                 /* not recording: nothing */
    assert(!xz_rec_flush_due(&f, 1, 5, t, &ended, &s) && !ended);                 /* a file begins: the first flush one interval on */
    assert(!xz_rec_flush_due(&f, 1, 5, t + 5000, &ended, &s));                    /* the clock has not wrapped yet, the due time has */
    assert(!xz_rec_flush_due(&f, 1, 5, t + 9999, &ended, &s));
    assert(xz_rec_flush_due(&f, 1, 5, t + 10000, &ended, &s) && !ended);
    assert(xz_rec_flush_due(&f, 1, 5, t + 10500, &ended, &s));                    /* due until it is done */
    assert(!xz_rec_flush_done(&f, 0, 40, t + 10540));                             /* took 40 ms */
    assert(!xz_rec_flush_due(&f, 1, 5, t + 20539, &ended, &s) && xz_rec_flush_due(&f, 1, 5, t + 20540, &ended, &s)); /* ten seconds from its end */
    assert(xz_rec_flush_done(&f, 0, 3001, t + 23541) == 1);                       /* a slow one: said once, and from now every 30 s */
    assert(!xz_rec_flush_due(&f, 1, 5, t + 23541 + 29999, &ended, &s) && xz_rec_flush_due(&f, 1, 5, t + 23541 + 30000, &ended, &s));
    assert(xz_rec_flush_done(&f, -5, 5000, t + 60000) == 0);                      /* a failed one counts as failed; slow is not said again */
    assert(!xz_rec_flush_due(&f, 1, 5, t + 89999, &ended, &s) && xz_rec_flush_due(&f, 1, 5, t + 90000, &ended, &s));
    assert(xz_rec_flush_done(&f, 0, 3000, t + 93000) == 0);                       /* exactly 3 s is not slow, but this file stays at 30 s */
    assert(!xz_rec_flush_due(&f, 1, 5, t + 122999, &ended, &s));
    /* The next file begins (the split, TRACK MARK): the one before is summed up and the new one starts fresh. */
    assert(!xz_rec_flush_due(&f, 1, 6, t + 123000, &ended, &s) && ended == 1);
    assert(s.flushes == 3 && s.failed == 1 && s.longest_ms == 5000 && s.slow == 2);
    assert(!xz_rec_flush_due(&f, 1, 6, t + 132999, &ended, &s) && !ended && xz_rec_flush_due(&f, 1, 6, t + 133000, &ended, &s));
    assert(!xz_rec_flush_done(&f, 0, 10, t + 133010));
    assert(!xz_rec_flush_due(&f, 0, 0, t + 134000, &ended, &s) && ended == 1 && s.flushes == 1 && !s.failed && s.longest_ms == 10 && !s.slow);
    assert(!xz_rec_flush_due(&f, 0, 0, t + 135000, &ended, &s) && !ended);        /* said once */
    assert(!xz_rec_flush_due(&f, 1, 6, t + 136000, NULL, NULL) && !xz_rec_flush_due(&f, 0, 0, t + 137000, NULL, NULL)); /* nobody listens: fine */

    /* A lapped ring is told once each time, per recording file. */
    struct xz_rec_lap_told told = {0, 0};
    assert(!xz_rec_lap_tell(&told, 3, 0) && !xz_rec_lap_tell(&told, 3, 0));
    assert(xz_rec_lap_tell(&told, 3, 1) && !xz_rec_lap_tell(&told, 3, 1) && !xz_rec_lap_tell(&told, 3, 1));
    assert(xz_rec_lap_tell(&told, 3, 2) && !xz_rec_lap_tell(&told, 3, 2));
    assert(!xz_rec_lap_tell(&told, 4, 0) && xz_rec_lap_tell(&told, 4, 1) && !xz_rec_lap_tell(&told, 4, 1)); /* the next file: from nothing */
    assert(xz_rec_lap_tell(&told, 5, 2) && !xz_rec_lap_tell(&told, 5, 1));     /* two between two looks: one telling */
    char path[64], tight[30];
    assert(!xz_rec_flush_path("/media/usb2/sdb1/PIONEER REC/REC003.WAV", path, sizeof path) && !strcmp(path, "/media/usb2/sdb1/PIONEER REC/RECTMP.WAV"));
    assert(xz_rec_flush_path("REC003.WAV", path, sizeof path) == -1 && xz_rec_flush_path("/REC003.WAV", path, sizeof path) == -1 &&
           xz_rec_flush_path(NULL, path, sizeof path) == -1 && xz_rec_flush_path("", path, sizeof path) == -1);
    assert(xz_rec_flush_path("/media/usb2/sdb1/PIONEER REC/REC003.WAV", tight, sizeof tight) == -1); /* never a cut path */

    /* The file itself: flushed, unchanged, not kept open; nothing but a plain file is opened. */
    char name[512], other[512], link[512];
    snprintf(name, sizeof name, "%s/RECTMP.WAV", argv[1]);
    snprintf(other, sizeof other, "%s/none.WAV", argv[1]);
    snprintf(link, sizeof link, "%s/link.WAV", argv[1]);
    FILE *file = fopen(name, "wb");
    assert(file && fwrite("recorded so far", 1, 15, file) == 15 && !fflush(file));
    int before = open("/dev/null", O_RDONLY); close(before);
    assert(xz_rec_flush_file(name) == 0);
    int after = open("/dev/null", O_RDONLY); close(after);
    assert(after == before);                                                      /* no handle left */
    assert(fwrite(" and more", 1, 9, file) == 9 && !fclose(file));
    struct stat is;
    assert(!stat(name, &is) && is.st_size == 24);
    assert(xz_rec_flush_file(other) == -ENOENT);
    assert(!symlink(name, link) && xz_rec_flush_file(link) == -ELOOP);
    assert(xz_rec_flush_file(argv[1]) == -EINVAL);                                /* a folder */
    assert(!chmod(name, 0444) && xz_rec_flush_file(name) == 0);                   /* reading is all it needs */
    /* In pieces. A minute of recording, 32 KiB every 186 ms: no write and no flush hands the stick more than 64 KiB of audio at once. */
    int rec = open(name, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (rec < 0) { assert(!unlink(name)); rec = open(name, O_RDWR | O_CREAT | O_TRUNC, 0644); }
    assert(rec >= 0);
    struct xz_rec_pace p = {0};
    unsigned longest_flush = 0;
    for (uint32_t ms = 0, made = 0, look = 0; ms < 10000u; ms += 2) {
        if (ms >= made * 186u) { record(rec, 32768u); made++; }
        if (ms >= look) { int r = xz_rec_pace_file(name, &p); assert(r >= 0); look = ms + xz_rec_pace_rest(&p, r ? 60u : 0u) + (r ? 60u : 0u); }
        if (ms % 5000u == 4998u) { for (unsigned k = 0; xz_rec_pace_file(name, &p) > 0; k++) assert(k < 100u); unsigned n = out(0, length); if (n > longest_flush) longest_flush = n; }
    }
    assert(p.pieces == length / XZ_REC_PIECE && ranges == p.pieces);
    assert(longest_queue <= 16u && longest_flush <= 17u); /* the open piece and the header; the flush alone: 216 pages in 5 s */
    assert(!header_out && !open_page_out);
    assert(xz_rec_pace_file(name, &p) == 0 && !p.left);
    /* The next file has the name: from its beginning, and never its first page. */
    length = 0; record(rec, 3u * XZ_REC_PIECE - 1u); ranges = 0;
    assert(xz_rec_pace_file(name, &p) == 1 && p.done == XZ_REC_PIECE && p.left == XZ_REC_PIECE && xz_rec_pace_file(name, &p) == 1 &&
           !xz_rec_pace_file(name, &p) && ranges == 2 && !header_out && !open_page_out && dirty[0]);
    /* Past 4 GiB nothing wraps. */
    struct xz_rec_pace far = {.done = (uint64_t)XZ_REC_PIECE << 17}; uint64_t from; uint32_t bytes;
    assert(xz_rec_pace_next(&far, far.done + XZ_REC_PIECE, &from, &bytes) && from == 8589934592ull && bytes == XZ_REC_PIECE);
    /* Behind the recorder: half of the stick for the readers, all of it for the recording when it is a megabyte behind. */
    assert(xz_rec_pace_rest(&(struct xz_rec_pace){.left = XZ_REC_PIECE}, 60) == 60 && xz_rec_pace_rest(&(struct xz_rec_pace){.left = XZ_REC_PIECE}, 900) == 200 &&
           !xz_rec_pace_rest(&(struct xz_rec_pace){.left = 1u << 20}, 60) && xz_rec_pace_rest(&(struct xz_rec_pace){0}, 60) == 250);
    /* A due flush lets the pieces go first, three seconds at most; without pieces it does not wait. */
    struct xz_rec_flush due = {.recording = 1, .next_ms = 4294967000u};
    assert(!xz_rec_flush_now(&due, &(struct xz_rec_pace){.left = XZ_REC_PIECE}, 0, due.next_ms + 2999u) &&
           xz_rec_flush_now(&due, &(struct xz_rec_pace){.left = XZ_REC_PIECE}, 0, due.next_ms + 3000u) &&
           xz_rec_flush_now(&due, &(struct xz_rec_pace){0}, 0, due.next_ms) && xz_rec_flush_now(&due, &(struct xz_rec_pace){.left = XZ_REC_PIECE, .off = 1}, 0, due.next_ms));
    /* A deck without stems goes first, for three seconds between two flushes and not a look longer, whatever the decks do. */
    struct xz_rec_pace h = {0};
    uint32_t at = 4294960000u, held = 0, runs = 0; /* the clock wraps on the way */
    for (uint32_t k = 0; k < 200u; k++, at += 50u) { if (xz_rec_hold(&h, 1, at)) { held += 50u; runs += k && !held; } } /* jumps for ten seconds */
    assert(held == 3000u && !runs && !xz_rec_hold(&h, 1, at + 60000u));
    xz_rec_held(&h);
    assert(xz_rec_hold(&h, 1, at) && xz_rec_hold(&h, 1, at + 1000u) && !xz_rec_hold(&h, 0, at + 1500u) && h.held_ms == 1500u);
    assert(xz_rec_hold(&h, 1, at + 9000u) && h.held_ms == 1500u && xz_rec_hold(&h, 1, at + 10499u) && !xz_rec_hold(&h, 1, at + 10500u)); /* only what it waited counts */
    assert(!xz_rec_flush_now(&due, &(struct xz_rec_pace){0}, 1, due.next_ms + 2999u) && xz_rec_flush_now(&due, &(struct xz_rec_pace){0}, 1, due.next_ms + 3000u) &&
           !xz_rec_flush_now(&due, &(struct xz_rec_pace){.off = 1}, 1, due.next_ms));
    /* Where it cannot be done: said, nothing counted, no handle kept. */
    record(rec, XZ_REC_PIECE); refuse = 1; ranges = p.pieces;
    assert(xz_rec_pace_file(name, &p) == -38 && p.pieces == ranges);
    refuse = 0; fs_type = 0x65735546; /* exFAT, through FUSE */
    assert(xz_rec_pace_file(name, &p) == -EOPNOTSUPP && p.pieces == ranges);
    assert(xz_rec_pace_file(other, &p) == -ENOENT && xz_rec_pace_file(link, &p) == -ELOOP && xz_rec_pace_file(argv[1], &p) == -EINVAL);
    after = open("/dev/null", O_RDONLY); close(after);
    assert(after == rec + 1); /* no handle left */
    close(rec);
    puts("PASS the recording goes to the stick in pieces of 64 KiB as it grows, without its header and its open end");
    puts("PASS a recording is flushed ten seconds after it began and every ten seconds from the end of the last flush, every 30 after a slow one; the file is only read");
    return 0;
}
