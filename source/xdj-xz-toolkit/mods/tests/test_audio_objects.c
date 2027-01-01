/* SPDX-License-Identifier: MIT */
/* Driver for verify_audio_objects.py: the audio sample loops over the same input, once with the software-float
 * objects and once with the shipped ARM GCC objects. Every mode writes its samples for a byte comparison. */
#define _POSIX_C_SOURCE 200809L
#include "audio/stem_media.h"
#include "audio/stems.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int xz_usb_clock_gettime(clockid_t clock, struct timespec *t); /* extra_decks.c's, for the transport */
int xz_usb_clock_gettime(clockid_t clock, struct timespec *t) { return clock_gettime(clock, t); }
int xz_test_pack(const float *pcm, unsigned frames, uint8_t *out); /* test_audio_pack.c */

static uint32_t seed = 0x2545f491u;
static uint32_t next(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static float from_bits(uint32_t bits) { float f; memcpy(&f, &bits, 4); return f; }
static void put(const void *data, size_t bytes, FILE *f) { if (fwrite(data, 1, bytes, f) != bytes) abort(); }

/* The deck's float reads: in order with uneven sizes (vector bodies and their tails), then after seeks. */
static int media(const char *path, int untrimmed, FILE *f) {
    static float pcm[4097 * 2];
    struct xz_stem_media *m = xz_stem_media_open(path, untrimmed);
    if (!m) return 1;
    uint64_t total = xz_stem_media_frames(m), at = 0;
    put(&total, sizeof(total), f);
    while (at < total) {
        size_t n = 1 + next() % 4097; if (n > total - at) n = (size_t)(total - at);
        if (xz_stem_media_read(m, (int64_t)at, n, pcm)) return 2;
        put(pcm, n * 8, f); at += n;
    }
    for (int i = 0; i < 24; ++i) {
        int64_t first = (int64_t)(next() % total);
        if (xz_stem_media_read(m, first, 777, pcm)) return 3;
        put(pcm, 777 * 8, f);
    }
    xz_stem_media_close(m);
    return 0;
}

/* The legacy stem cache: s16 PCM of both parts. */
static int stems(const char *a, const char *b, FILE *f) {
    struct xz_stem_entry e = {.harmonics_gain = 1, .vocals_gain = 1};
    struct xz_stem_decoded d = {0};
    snprintf(e.harmonics, sizeof(e.harmonics), "%s", a); snprintf(e.vocals, sizeof(e.vocals), "%s", b);
    if (xz_stem_decode(&e, 44100, 64u << 20, NULL, NULL, &d)) return 1;
    put(d.pcm.harmonics, (size_t)d.pcm.frames * 4, f); put(d.pcm.vocals, (size_t)d.pcm.frames * 4, f);
    xz_stem_decoded_free(&d);
    return 0;
}

static int mix(FILE *f) {
    enum { N = 513 };
    static float dst[N * 2]; static int16_t h[N * 2], v[N * 2];
    for (int round = 0; round < 1500; ++round) {
        for (int i = 0; i < N * 2; ++i) {
            uint32_t r = next();
            h[i] = (int16_t)r; v[i] = (int16_t)(r >> 16);
            /* Audio, then above full scale, then tiny values down to denormals. */
            dst[i] = (float)(int32_t)next() / 2147483648.0f * (round % 3 == 0 ? 1.0f : round % 3 == 1 ? 7.5f : 1e-38f);
        }
        struct xz_stem_pcm pcm = {h, v, N, 0.05f + (float)(next() % 1000) / 500.0f, 0.05f + (float)(next() % 1000) / 500.0f};
        struct xz_stem_levels l = {(float)(next() % 101) / 100.0f, (float)(next() % 101) / 100.0f, (float)(next() % 101) / 100.0f};
        uint32_t done = (uint32_t)xz_stem_mix(dst, 1 + next() % N, next() % N, &pcm, l);
        put(&done, 4, f); put(dst, sizeof(dst), f);
    }
    return 0;
}

/* pack_block: a stride through every finite and non-finite float, and each neighbour of the clamps. */
static int pack(FILE *f) {
    static const uint32_t edge[] = {0, 0x80000000u, 1, 0x80000001u, 0x3f800000u, 0xbf800000u, 0x33800000u, 0x34000000u,
                                    0xb4000000u, 0x7f7fffffu, 0xff7fffffu, 0x7f800000u, 0xff800000u, 0x7fc00000u};
    uint8_t out[6];
    for (unsigned i = 0; i < sizeof(edge) / sizeof(*edge); ++i) for (int d = -3; d <= 3; ++d) {
        float in[2] = {from_bits(edge[i] + (uint32_t)d), from_bits(edge[i] - (uint32_t)d)};
        memset(out, 0, 6); uint8_t ok = (uint8_t)xz_test_pack(in, 1, out);
        put(&ok, 1, f); if (ok) put(out, 6, f);
    }
    for (uint64_t bits = 0; bits < 0x100000000ull; bits += 2 * 509) {
        float in[2] = {from_bits((uint32_t)bits), from_bits((uint32_t)bits + 509)};
        uint8_t ok = (uint8_t)xz_test_pack(in, 1, out);
        put(&ok, 1, f); if (ok) put(out, 6, f);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) return 64;
    FILE *f = fopen(argv[1], "wb");
    if (!f) return 65;
    int result = !strcmp(argv[2], "media") && argc == 5 ? media(argv[3], atoi(argv[4]), f) :
                 !strcmp(argv[2], "stems") && argc == 5 ? stems(argv[3], argv[4], f) :
                 !strcmp(argv[2], "mix") ? mix(f) : !strcmp(argv[2], "pack") ? pack(f) : 64;
    return fclose(f) ? 66 : result;
}
