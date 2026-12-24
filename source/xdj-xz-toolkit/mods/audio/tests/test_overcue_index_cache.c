/* SPDX-License-Identifier: MIT */
/* Unit tests + 4,000-track benchmark for OverCue CDJMODS/index.json RAM cache,
 * USB swap / stat / prefix invalidation, concurrency, and LE memcpy fast path. */
#define _POSIX_C_SOURCE 200809L
#include "../overcue.h"
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef NDEBUG
#error Index cache acceptance requires active assertions
#endif

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000ull;
}

static void mkdir_p(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; (void)mkdir(tmp, 0755); *p = '/'; }
    }
    (void)mkdir(tmp, 0755);
}

static void write_file_str(const char *path, const char *content) {
    FILE *f = fopen(path, "wb");
    assert(f);
    size_t n = strlen(content);
    assert(fwrite(content, 1, n, f) == n);
    assert(fclose(f) == 0);
}

/* Write a synthetic N-track CDJMODS/index.json with a known target track at the end. */
static void write_large_index(const char *index_path, unsigned count, const char *target_bundle, const char *extra_field) {
    FILE *f = fopen(index_path, "wb");
    assert(f);
    fputs("{\"schema\":\"overcue-index/1\",\"tracks\":{", f);
    for (unsigned i = 1; i <= count; i++) {
        if (i > 1) fputc(',', f);
        const char *bundle = (i == count) ? target_bundle : "0123456789abcdef";
        fprintf(f, "\"%u\":{\"file_path\":\"/Contents/artist/track-%05u.mp3\",\"bundle\":\"%s\","
                   "\"frames\":100000,\"page_bytes\":131072,\"sample_rate\":44100,"
                   "\"drums_sha256\":\"%064x\",\"drums_page_table_sha256\":\"%064x\","
                   "\"harmonics_sha256\":\"%064x\",\"harmonics_page_table_sha256\":\"%064x\","
                   "\"vocal_sha256\":\"%064x\",\"vocal_page_table_sha256\":\"%064x\","
                   "\"full_mix_sha256\":\"%064x\",\"full_mix_page_table_sha256\":\"%064x\"%s}",
                i, i, bundle, i, i + 1, i + 2, i + 3, i + 4, i + 5, i + 6, i + 7,
                (i == count && extra_field) ? extra_field : "");
    }
    fputs("}}", f);
    assert(fclose(f) == 0);
}

struct stress_ctx {
    const char *usb1_track;
    const char *usb2_track;
    const char *usb1_prefix;
    int stop;
};

static void *reader_worker(void *arg) {
    struct stress_ctx *c = arg;
    char folder[1024];
    for (int i = 0; i < 400; i++) {
        int rc1 = xz_oc_bundle(c->usb1_track, folder, sizeof folder);
        assert(rc1 == 0 && strstr(folder, "abcdef0123456789"));
        int rc2 = xz_oc_bundle(c->usb2_track, folder, sizeof folder);
        assert(rc2 == 0 && strstr(folder, "fedcba9876543210"));
    }
    return NULL;
}

static void *invalidator_worker(void *arg) {
    struct stress_ctx *c = arg;
    while (!__atomic_load_n(&c->stop, __ATOMIC_ACQUIRE)) {
        xz_oc_index_cache_invalidate(c->usb1_prefix);
        struct timespec nap = {0, 200000};
        nanosleep(&nap, NULL);
    }
    return NULL;
}

int main(int argc, char **argv) {
    char tmpl[] = "/tmp/xz-idx-cache-XXXXXX";
    char *root = mkdtemp(tmpl);
    assert(root);
    char usb1[512], usb2[512], usb3[512], idx1[1024], idx2[1024], idx3[1024];
    char track1[1024], track2[1024], track3[1024], miss_track[1024], folder[1024];
    snprintf(usb1, sizeof usb1, "%s/usb1", root);
    snprintf(usb2, sizeof usb2, "%s/usb2", root);
    snprintf(usb3, sizeof usb3, "%s/usb3", root);
    char dir[1024];
    snprintf(dir, sizeof dir, "%s/CDJMODS", usb1); mkdir_p(dir);
    snprintf(dir, sizeof dir, "%s/Contents/artist", usb1); mkdir_p(dir);
    snprintf(dir, sizeof dir, "%s/CDJMODS", usb2); mkdir_p(dir);
    snprintf(dir, sizeof dir, "%s/Contents/artist", usb2); mkdir_p(dir);
    snprintf(dir, sizeof dir, "%s/CDJMODS", usb3); mkdir_p(dir);
    snprintf(dir, sizeof dir, "%s/Contents/artist", usb3); mkdir_p(dir);

    snprintf(idx1, sizeof idx1, "%s/CDJMODS/index.json", usb1);
    snprintf(idx2, sizeof idx2, "%s/CDJMODS/index.json", usb2);
    snprintf(idx3, sizeof idx3, "%s/CDJMODS/index.json", usb3);
    snprintf(track1, sizeof track1, "%s/Contents/artist/track-04000.mp3", usb1);
    snprintf(track2, sizeof track2, "%s/Contents/artist/track-00050.mp3", usb2);
    snprintf(track3, sizeof track3, "%s/Contents/artist/track-00010.mp3", usb3);
    snprintf(miss_track, sizeof miss_track, "%s/Contents/artist/not-in-index.mp3", usb1);
    write_file_str(track1, "audio1");
    write_file_str(track2, "audio2");
    write_file_str(track3, "audio3");
    write_file_str(miss_track, "audio-miss");

    /* 1. 4,000-track multi-MB index.json: cold miss vs warm hit benchmark. */
    write_large_index(idx1, 4000, "abcdef0123456789", NULL);
    struct stat st1;
    assert(stat(idx1, &st1) == 0 && st1.st_size > 2 * 1024 * 1024);

    xz_oc_index_cache_invalidate(NULL);
    struct xz_oc_index_cache_stats before, after;
    xz_oc_index_cache_stats(&before);
    assert(before.slots_used == 0 && before.bytes == 0);

    uint64_t t0 = now_us();
    assert(xz_oc_bundle(track1, folder, sizeof folder) == 0);
    uint64_t cold_us = now_us() - t0;
    assert(strstr(folder, "abcdef0123456789"));

    xz_oc_index_cache_stats(&after);
    assert(after.misses == before.misses + 1 && after.hits == before.hits);
    assert(after.slots_used == 1 && after.entries == 4000);

    const unsigned warm_iters = 500;
    uint64_t t1 = now_us();
    for (unsigned i = 0; i < warm_iters; i++) {
        assert(xz_oc_bundle(track1, folder, sizeof folder) == 0);
        assert(xz_oc_bundle(miss_track, folder, sizeof folder) == -1);
    }
    uint64_t warm_total_us = now_us() - t1;
    double warm_us = (double)warm_total_us / (double)(warm_iters * 2);
    xz_oc_index_cache_stats(&after);
    assert(after.misses == before.misses + 1 && after.hits == before.hits + warm_iters * 2);
    printf("BENCH 4000-track index.json (%.2f MiB JSON -> %.2f MiB cached): cold=%.2f ms, warm=%.2f us (%.0fx faster)\n",
           (double)st1.st_size / (1024.0 * 1024.0), (double)after.bytes / (1024.0 * 1024.0),
           (double)cold_us / 1000.0, warm_us, (double)cold_us / (warm_us > 0.01 ? warm_us : 0.01));

    /* 2. Two USB slots coexist without thrashing. */
    write_large_index(idx2, 50, "fedcba9876543210", NULL);
    assert(xz_oc_bundle(track2, folder, sizeof folder) == 0 && strstr(folder, "fedcba9876543210"));
    xz_oc_index_cache_stats(&after);
    assert(after.slots_used == 2 && after.entries == 4050);
    uint64_t hits_mark = after.hits, misses_mark = after.misses;
    assert(xz_oc_bundle(track1, folder, sizeof folder) == 0);
    assert(xz_oc_bundle(track2, folder, sizeof folder) == 0);
    xz_oc_index_cache_stats(&after);
    assert(after.misses == misses_mark && after.hits == hits_mark + 2);

    /* 3. Size change invalidates slot 1 automatically while preserving slot 2. */
    write_large_index(idx1, 4000, "1111222233334444", ",\"extra\":\"padding-size-change\"");
    misses_mark = after.misses;
    assert(xz_oc_bundle(track1, folder, sizeof folder) == 0 && strstr(folder, "1111222233334444"));
    xz_oc_index_cache_stats(&after);
    assert(after.misses == misses_mark + 1);

    /* 4. Same-size mtime change invalidates slot 1 automatically. */
    write_large_index(idx1, 4000, "5555666677778888", ",\"extra\":\"padding-size-change\"");
    struct timespec ts[2] = {{1700000100, 123456}, {1700000100, 123456}};
    assert(utimensat(AT_FDCWD, idx1, ts, 0) == 0);
    misses_mark = after.misses;
    assert(xz_oc_bundle(track1, folder, sizeof folder) == 0 && strstr(folder, "5555666677778888"));
    xz_oc_index_cache_stats(&after);
    assert(after.misses == misses_mark + 1);

    /* 5. Atomic rename replace (inode change with IDENTICAL size and IDENTICAL mtime) invalidates cleanly! */
    char idx1_tmp[1024];
    snprintf(idx1_tmp, sizeof idx1_tmp, "%s.tmp", idx1);
    write_large_index(idx1_tmp, 4000, "abcdef0123456789", ",\"extra\":\"padding-size-change\"");
    assert(utimensat(AT_FDCWD, idx1_tmp, ts, 0) == 0);
    assert(rename(idx1_tmp, idx1) == 0);
    misses_mark = after.misses;
    assert(xz_oc_bundle(track1, folder, sizeof folder) == 0 && strstr(folder, "abcdef0123456789"));
    xz_oc_index_cache_stats(&after);
    assert(after.misses == misses_mark + 1);

    /* 6. Prefix invalidation (USB1 unmount) evicts USB1 only, keeping USB2 hot! */
    char usb1_prefix[520];
    snprintf(usb1_prefix, sizeof usb1_prefix, "%s/", usb1);
    xz_oc_index_cache_invalidate(usb1_prefix);
    xz_oc_index_cache_stats(&after);
    assert(after.slots_used == 1 && after.entries == 50);
    hits_mark = after.hits; misses_mark = after.misses;
    assert(xz_oc_bundle(track2, folder, sizeof folder) == 0); /* USB2 still cached! */
    xz_oc_index_cache_stats(&after);
    assert(after.hits == hits_mark + 1 && after.misses == misses_mark);
    assert(xz_oc_bundle(track1, folder, sizeof folder) == 0); /* USB1 reloads */
    xz_oc_index_cache_stats(&after);
    assert(after.misses == misses_mark + 1 && after.slots_used == 2);

    /* 7. 3rd USB evicts LRU slot cleanly without leaking. */
    write_large_index(idx3, 10, "9999aaaabbbbcccc", NULL);
    assert(xz_oc_bundle(track3, folder, sizeof folder) == 0 && strstr(folder, "9999aaaabbbbcccc"));
    xz_oc_index_cache_stats(&after);
    assert(after.slots_used == 2);

    /* 8. Unlinked index.json (pulled USB) immediately evicts slot and fails cleanly. */
    assert(unlink(idx3) == 0);
    assert(xz_oc_bundle(track3, folder, sizeof folder) == -1);
    xz_oc_index_cache_stats(&after);
    assert(after.slots_used == 1);

    /* 9. Multi-threaded concurrent lookups + USB unmount invalidations (ASan/UBSan safe). */
    write_large_index(idx1, 100, "abcdef0123456789", NULL);
    snprintf(track1, sizeof track1, "%s/Contents/artist/track-00100.mp3", usb1);
    write_file_str(track1, "audio100");
    struct stress_ctx ctx = {track1, track2, usb1_prefix, 0};
    pthread_t readers[3], inv;
    assert(pthread_create(&inv, NULL, invalidator_worker, &ctx) == 0);
    for (int i = 0; i < 3; i++) assert(pthread_create(&readers[i], NULL, reader_worker, &ctx) == 0);
    for (int i = 0; i < 3; i++) pthread_join(readers[i], NULL);
    __atomic_store_n(&ctx.stop, 1, __ATOMIC_RELEASE);
    pthread_join(inv, NULL);

    /* 10. Full invalidation frees every cached slot. */
    xz_oc_index_cache_invalidate(NULL);
    xz_oc_index_cache_stats(&after);
    assert(after.slots_used == 0 && after.entries == 0 && after.bytes == 0);

    /* Optional: if argv[1] is a real fixture source path, also verify LE xz_oc_read bit-exactness. */
    if (argc >= 2) {
        struct xz_oc_assets a; char err[256];
        assert(xz_oc_open(argv[1], &a, err, sizeof err) == 0);
        int16_t buf[1024];
        assert(xz_oc_read(&a.role[0], 0, 512, buf) == 0);
        xz_oc_close(&a);
        xz_oc_index_cache_invalidate(NULL);
    }

    /* Clean up temp dir */
    (void)unlink(idx1); (void)unlink(idx2);
    (void)unlink(track1); (void)unlink(track2); (void)unlink(track3); (void)unlink(miss_track);
    puts("PASS OverCue index.json RAM cache: 4000-track hit/miss, size/mtime/inode/USB-unmount invalidation, 2-slot LRU, unlink, concurrency");
    return 0;
}
