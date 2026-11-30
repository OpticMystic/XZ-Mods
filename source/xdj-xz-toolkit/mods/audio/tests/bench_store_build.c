/* SPDX-License-Identifier: MIT */
/* Store build benchmark for live stems (2026-11-27): the stream engine's own page decode (zlib or FLAC, SHA-256
 * check) and its store build (96 kHz -> the deck's rate, or a copy at 44.1 kHz), fed from memory, so the network is
 * out of the measure. The pages are an OverCue bank's own (three singles), cycled to make a track of the asked
 * length.
 *
 *   bench_store_build <bank folder> [seconds=180] [deck rate=44100] [lag=29.4]
 *
 * Prints one JSON line: chunks, CPU seconds in all, of which the page reader (decode + check) and the resampler,
 * chunks per CPU second and seconds of audio per CPU second. Run on the unit at the stem worker's nice (10). */
#include "../overcue_stream.c"
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

struct bank_file { uint8_t *data; size_t bytes; uint32_t pages; struct xz_oc_page *entry; };
static struct bank_file bank[3];
static uint32_t cycle; /* full pages to cycle through */
static unsigned codec;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int load(const char *folder, unsigned role, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/stems-sidecar-%s.s16le.pgz", folder, name);
    int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) { perror(path); return -1; }
    struct bank_file *b = &bank[role];
    b->bytes = (size_t)st.st_size;
    b->data = malloc(b->bytes);
    if (!b->data || read(fd, b->data, b->bytes) != (ssize_t)b->bytes) { perror(path); return -1; }
    close(fd);
    if (memcmp(b->data, "OVPGZ00", 7)) return -1;
    codec = (unsigned)(b->data[7] - '0');
    b->pages = be32(b->data + 12);
    b->entry = calloc(b->pages, sizeof *b->entry);
    for (uint32_t i = 0; i < b->pages; i++) {
        const uint8_t *raw = b->data + 24 + (size_t)i * 48;
        b->entry[i].offset = (uint64_t)be32(raw) << 32 | be32(raw + 4);
        b->entry[i].compressed = be32(raw + 8);
        b->entry[i].bytes = be32(raw + 12);
        memcpy(b->entry[i].sha, raw + 16, 32);
    }
    return 0;
}

static int src_page(void *context, unsigned role, uint32_t index, struct xz_oc_page *entry, unsigned char *compressed, uint32_t capacity) {
    (void)context;
    if (role > 2) return -1;
    const struct bank_file *b = &bank[role];
    *entry = b->entry[index % cycle];
    if (entry->compressed > capacity) return -1;
    memcpy(compressed, b->data + entry->offset, entry->compressed);
    return 0;
}
static int src_have(void *context, unsigned role, uint32_t first, uint32_t count) { (void)context; (void)role; (void)first; (void)count; return 1; }
static const struct xz_oc_page_source source = {src_page, src_have, NULL, NULL, NULL, NULL, NULL};

static double cpu_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}
static double reading;
static int timed_read(void *context, unsigned single, int64_t first, size_t frames, int16_t *stereo) {
    double before = cpu_now();
    int got = flat_read(context, single, first, frames, stereo);
    reading += cpu_now() - before;
    return got;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: bench_store_build <bank> [seconds] [deck rate] [lag]\n"); return 2; }
    double seconds = argc > 2 ? atof(argv[2]) : 180, lag = argc > 4 ? atof(argv[4]) : 29.4;
    uint32_t deck_rate = argc > 3 ? (uint32_t)atoi(argv[3]) : 44100;
    static const char *const names[3] = {"drums", "harmonics", "vocal"};
    for (unsigned r = 0; r < 3; r++) if (load(argv[1], r, names[r])) return 1;
    cycle = bank[0].pages - 1; /* the last page is short */
    unsigned stem_rate = codec == 4 ? 44100u : XZ_OC_RATE;
    uint64_t frames = (uint64_t)(seconds * stem_rate) / (XZ_OC_PAGE / 4) * (XZ_OC_PAGE / 4);
    struct xz_oc_live live = {frames, codec, (uint32_t)(frames * 4 / XZ_OC_PAGE), &source, NULL, 0};
    struct xz_oc_stream *s = calloc(1, sizeof *s);
    if (!s || live_assets_open(&s->assets, &live)) { fprintf(stderr, "assets\n"); return 1; }
    s->live = 1; s->live_source = &source; s->rate = deck_rate; s->source_rate = 0;
    struct xz_oc_flat *f = xz_oc_flat_create(deck_rate, stem_rate, frames, lag, 3, timed_read, s);
    if (!f) { fprintf(stderr, "flat\n"); return 1; }
    int16_t *extent = malloc((size_t)XZ_OC_FLAT_SEGMENT * XZ_OC_FLAT_MAX_SINGLES * XZ_OC_FLAT_SINGLE * sizeof(int16_t));
    if (!extent) return 1;
    struct timespec w0, w1;
    clock_gettime(CLOCK_MONOTONIC, &w0);
    double start = cpu_now();
    uint64_t hash = 1469598103934665603u; double hashing = 0;
    for (uint32_t c = 0; c < f->chunks; c++) {
        if (xz_oc_flat_build(f, c, extent)) { fprintf(stderr, "chunk %u failed\n", c); return 1; }
        /* FNV-1a of what the chunk holds, so two builds of the engine can be compared bit for bit. */
        double h0 = cpu_now();
        const uint8_t *bytes = (const uint8_t *)(extent + (size_t)(c % XZ_OC_FLAT_SEGMENT) * XZ_OC_FLAT_MAX_SINGLES * XZ_OC_FLAT_SINGLE);
        uint64_t n = (uint64_t)(c + 1 < f->chunks ? XZ_OC_FLAT_CHUNK : f->frames - (uint64_t)c * XZ_OC_FLAT_CHUNK) * 4;
        for (unsigned r = 0; r < 3; r++)
            for (uint64_t b = 0; b < n; b++) hash = (hash ^ bytes[(size_t)r * XZ_OC_FLAT_SINGLE * 2 + b]) * 1099511628211u;
        hashing += cpu_now() - h0;
    }
    double cpu = cpu_now() - start - hashing;
    clock_gettime(CLOCK_MONOTONIC, &w1);
    double wall = (double)(w1.tv_sec - w0.tv_sec) + (double)(w1.tv_nsec - w0.tv_nsec) / 1e9;
    double audio = (double)f->frames / deck_rate;
    printf("{\"codec\":%u,\"stem_rate\":%u,\"deck_rate\":%u,\"direct\":%d,\"taps\":%u,\"chunks\":%u,\"audio_s\":%.1f,"
           "\"cpu_s\":%.3f,\"wall_s\":%.3f,\"read_cpu_s\":%.3f,\"resample_cpu_s\":%.3f,\"chunks_per_cpu_s\":%.2f,"
           "\"audio_s_per_cpu_s\":%.2f,\"ms_per_chunk\":%.2f,\"store_fnv\":\"%016llx\"}\n",
           codec, stem_rate, deck_rate, f->direct, f->taps, f->chunks, audio, cpu, wall, reading, cpu - reading,
           f->chunks / cpu, audio / cpu, cpu * 1000 / f->chunks, (unsigned long long)hash);
    return 0;
}
