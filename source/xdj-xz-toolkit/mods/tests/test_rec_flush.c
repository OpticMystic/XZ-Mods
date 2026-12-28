/* SPDX-License-Identifier: MIT */
/* rec_flush.c: when a recording is flushed, and what a flush does to the file. Built by verify_rec_flush.py. */
#undef NDEBUG
#define _GNU_SOURCE
#include "../rec_flush.c"
#include <assert.h>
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
    puts("PASS a recording is flushed ten seconds after it began and every ten seconds from the end of the last flush, every 30 after a slow one; the file is only read");
    return 0;
}
