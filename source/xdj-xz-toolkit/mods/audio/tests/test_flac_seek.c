/* SPDX-License-Identifier: MIT */
/* A seek in a FLAC without a seek table searches the file by halves, and its probes land inside frames. Bytes there can pass for a
   frame header until its CRC is looked at. Then the search gave up: the seek decoded the track from its start (0.4 s on the unit, a
   hole in REV and after a jump of DECK 3/4) or failed ("TRACK CANNOT BE READ"). See verify_flac_seek.py. */
#include "../stem_media.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef fread
static uint64_t bytes_read, lowest, highest;
size_t xz_test_fread(void *out, size_t size, size_t count, FILE *file) {
    uint64_t at = (uint64_t)ftello(file);
    size_t got = fread(out, size, count, file);
    bytes_read += got * size;
    if (at < lowest) lowest = at;
    if (at + got * size > highest) highest = at + got * size;
    return got;
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    struct xz_stem_media *all = xz_stem_media_open(argv[1], 0), *m = xz_stem_media_open(argv[1], 0);
    if (!all || !m) { puts("cannot open"); return 1; }
    uint64_t frames = xz_stem_media_frames(m), worst = 0, widest = 0;
    float *whole = calloc(frames + 4097, 2 * sizeof *whole), part[4097 * 2];
    for (uint64_t at = 0; at < frames; at += 4096)
        if (xz_stem_media_read(all, (int64_t)at, 4096, whole + at * 2)) { puts("cannot read in order"); return 1; }
    uint64_t size = xz_stem_media_source_offset(all);
    unsigned failed = 0, wrong = 0, seeks = 0;
    /* As REV reads: tiles of 4096 frames toward the start, each with one frame more; and places in no order, as jumps. */
    for (unsigned pass = 0; pass < 2; pass++) for (uint64_t k = frames / 4096 - 1; k-- > 0;) {
        uint64_t at = pass ? (k * 2654435761u + 977u) % (frames - 4097) : k * 4096;
        bytes_read = highest = 0; lowest = UINT64_MAX; seeks++;
        if (xz_stem_media_read(m, (int64_t)at, 4097, part)) failed++;
        else if (memcmp(part, whole + at * 2, sizeof part)) wrong++;
        if (bytes_read > worst) worst = bytes_read;
        /* REV after its first tile: everything the seek and the read touch lies together, where it can be read ahead. */
        if (!pass && k + 2 < frames / 4096 && highest - lowest > widest) widest = highest - lowest;
    }
    printf("%u seeks: %u failed, %u wrong; the longest read %u%% of the file; REV touches %u KiB at a time\n", seeks, failed, wrong, (unsigned)(worst * 100 / size), (unsigned)(widest >> 10));
    free(whole); xz_stem_media_close(all); xz_stem_media_close(m);
    return failed || wrong || worst * 5 > size || widest > 128u << 10;
}
