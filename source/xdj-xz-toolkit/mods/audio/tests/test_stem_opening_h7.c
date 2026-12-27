/* SPDX-License-Identifier: MIT */
/* Fail-on-revert regression test for [H7]:
 *  - test_stem_opening_self_no_deadlock: callers holding xz_oc_stems_opening(1) (1 thread and 2 concurrent
 *    threads) never self- or mutually deadlock in usb_stand_back when hashing >= 256 KiB uncached files,
 *    while non-opening threads still stand back cleanly.
 *  - test_defer_source_hash_single_lookup: xz_oc_open_with(..., defer_source_hash=1) handles uncached deferral,
 *    cached digest match, and cached digest mismatch in a single hash_cache_lookup without TOCTOU fallback.
 */
#define _GNU_SOURCE
#ifdef NDEBUG
#error H7 regression test requires active assertions
#endif
#include "../overcue.h"
#include "../vendor/sha256/sha256.h"
#include <assert.h>
#include <ftw.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern uint32_t xz_oc_usb_waiting;
void xz_log(const char *msg) { (void)msg; }

static uint64_t wall_ms(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
static void sleep_ms(unsigned ms) {
    struct timespec t = {ms / 1000u, (long)(ms % 1000u) * 1000000L};
    nanosleep(&t, NULL);
}

static void be32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);  p[3] = (unsigned char)v;
}
static void be64(unsigned char *p, uint64_t v) {
    be32(p, (uint32_t)(v >> 32)); be32(p + 4, (uint32_t)v);
}
static void hex32(const unsigned char sum[32], char out[65]) {
    static const char h[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; i++) { out[i * 2] = h[sum[i] >> 4]; out[i * 2 + 1] = h[sum[i] & 15]; }
    out[64] = 0;
}

/* Build stored-block zlib stream (RFC 1950 + RFC 1951 type-0 stored blocks) for 131072 bytes. */
static size_t zlib_store_128k(const unsigned char *raw, size_t len, unsigned char *out) {
    size_t pos = 0;
    out[pos++] = 0x78; out[pos++] = 0x01;
    uint32_t s1 = 1, s2 = 0;
    for (size_t off = 0; off < len;) {
        size_t chunk = len - off > 65535u ? 65535u : len - off;
        int final_blk = (off + chunk == len);
        out[pos++] = (unsigned char)(final_blk ? 0x01 : 0x00);
        uint16_t l = (uint16_t)chunk, nl = (uint16_t)~l;
        out[pos++] = (unsigned char)(l & 0xff);  out[pos++] = (unsigned char)(l >> 8);
        out[pos++] = (unsigned char)(nl & 0xff); out[pos++] = (unsigned char)(nl >> 8);
        memcpy(out + pos, raw + off, chunk); pos += chunk;
        for (size_t i = 0; i < chunk; i++) {
            s1 = (s1 + raw[off + i]) % 65521u;
            s2 = (s2 + s1) % 65521u;
        }
        off += chunk;
    }
    be32(out + pos, (s2 << 16) | s1); pos += 4;
    return pos;
}

static void write_file_all(const char *path, const void *buf, size_t len) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(buf, 1, len, f) == len);
    assert(fclose(f) == 0);
}

static void write_bundle(const char *usb_root, const char *bundle_id, const char *src_sha_hex) {
    char dir[1024], path[1200];
    snprintf(dir, sizeof dir, "%s/CDJMODS/stems/%s", usb_root, bundle_id);
    assert(mkdir(dir, 0700) == 0);

    const size_t raw_len = 131072u;
    unsigned char *raw = calloc(1, raw_len);
    unsigned char *packed = malloc(raw_len + 64u);
    assert(raw && packed);
    for (size_t i = 0; i < raw_len; i++) raw[i] = (unsigned char)(i * 31u + 7u);
    size_t packed_len = zlib_store_128k(raw, raw_len, packed);

    unsigned char raw_sha[32], tbl_sha[32];
    SHA256_CTX ctx;
    sha256_init(&ctx); sha256_update(&ctx, raw, raw_len); sha256_final(&ctx, raw_sha);

    unsigned char table[72];
    memcpy(table, "OVPGZ001", 8);
    be32(table + 8, 131072u); be32(table + 12, 1u); be64(table + 16, raw_len);
    be64(table + 24, 72u); be32(table + 32, (uint32_t)packed_len); be32(table + 36, (uint32_t)raw_len);
    memcpy(table + 40, raw_sha, 32);
    sha256_init(&ctx); sha256_update(&ctx, table, sizeof table); sha256_final(&ctx, tbl_sha);
    char tbl_hex[65]; hex32(tbl_sha, tbl_hex);

    static const char *const roles[4] = {"drums", "harmonics", "vocal", "full-mix"};
    unsigned char *pgz = malloc(sizeof(table) + packed_len);
    assert(pgz);
    memcpy(pgz, table, sizeof table);
    memcpy(pgz + sizeof table, packed, packed_len);
    for (int r = 0; r < 4; r++) {
        snprintf(path, sizeof path, "%s/stems-sidecar-%s.s16le.pgz", dir, roles[r]);
        write_file_all(path, pgz, sizeof(table) + packed_len);
    }

    char manifest[2048];
    int n = snprintf(manifest, sizeof manifest,
        "{\"schema\":\"overcue-stems/4\","
        "\"runtime\":{\"sample_rate\":96000,\"channels\":2,\"format\":\"s16le\",\"frames\":%zu},"
        "\"source\":{\"sha256\":\"%s\"},"
        "\"roles\":{"
        "\"drums\":{\"loudness_gain\":1.0,\"bytes\":%zu,\"page_table_sha256\":\"%s\"},"
        "\"harmonics\":{\"loudness_gain\":1.0,\"bytes\":%zu,\"page_table_sha256\":\"%s\"},"
        "\"vocal\":{\"loudness_gain\":1.0,\"bytes\":%zu,\"page_table_sha256\":\"%s\"},"
        "\"full-mix\":{\"loudness_gain\":1.0,\"bytes\":%zu,\"page_table_sha256\":\"%s\"}"
        "}}",
        raw_len / 4u, src_sha_hex,
        raw_len, tbl_hex, raw_len, tbl_hex, raw_len, tbl_hex, raw_len, tbl_hex);
    assert(n > 0 && (size_t)n < sizeof manifest);
    snprintf(path, sizeof path, "%s/overcue-manifest.json", dir);
    write_file_all(path, manifest, (size_t)n);

    free(pgz); free(packed); free(raw);
}

static void make_track(const char *path, size_t bytes, unsigned seed, char sha_hex_out[65]) {
    unsigned char *buf = malloc(bytes);
    assert(buf != NULL);
    for (size_t i = 0; i < bytes; i++) buf[i] = (unsigned char)((i * 131u + seed) & 0xffu);
    write_file_all(path, buf, bytes);
    unsigned char sum[32];
    SHA256_CTX ctx;
    sha256_init(&ctx); sha256_update(&ctx, buf, bytes); sha256_final(&ctx, sum);
    hex32(sum, sha_hex_out);
    free(buf);
}

struct h7_worker_arg {
    const char *track_path;
    atomic_int *barrier_ready;
    atomic_int *barrier_go;
};

static void *h7_two_thread_opener(void *arg) {
    struct h7_worker_arg *a = arg;
    xz_oc_stems_opening(1);
    assert(xz_oc_stems_opening_held() == 1);
    assert(xz_oc_stems_urgent() == 1);
    atomic_fetch_add(a->barrier_ready, 1);
    while (!atomic_load(a->barrier_go)) sleep_ms(1);

    struct xz_oc_assets assets;
    char err[160] = "";
    const struct xz_oc_open_options defer_opts = {NULL, NULL, 1};
    assert(xz_oc_open_with(a->track_path, &assets, err, sizeof err, &defer_opts) == 0);
    assert(assets.source_hash_pending == 1 && assets.source_hash_verified == 0);
    xz_oc_close(&assets);

    xz_oc_index_cache_invalidate(NULL);
    unsigned char sum[32];
    assert(xz_oc_file_hash(a->track_path, sum, NULL) == 1);

    xz_oc_index_cache_invalidate(NULL);
    const struct xz_oc_open_options sync_opts = {NULL, NULL, 0};
    assert(xz_oc_open_with(a->track_path, &assets, err, sizeof err, &sync_opts) == 0);
    assert(assets.source_hash_verified == 1 && assets.source_hash_pending == 0);
    xz_oc_close(&assets);

    xz_oc_stems_opening(0);
    assert(xz_oc_stems_opening_held() == 0);
    return NULL;
}

struct h7_standback_arg {
    const char *track_path;
    atomic_int done;
};
static void *h7_non_opening_hasher(void *arg) {
    struct h7_standback_arg *s = arg;
    assert(xz_oc_stems_opening_held() == 0);
    unsigned char sum[32];
    assert(xz_oc_file_hash(s->track_path, sum, NULL) == 1);
    atomic_store(&s->done, 1);
    return NULL;
}

static void test_stem_opening_self_no_deadlock(const char *track_a, const char *track_b) {
    xz_oc_index_cache_invalidate(NULL);
    assert(xz_oc_stems_urgent() == 0);

    uint64_t t0 = wall_ms();
    xz_oc_stems_opening(1);
    assert(xz_oc_stems_opening_held() == 1 && xz_oc_stems_urgent() == 1);

    struct h7_standback_arg bg = {.track_path = track_b, .done = 0};
    pthread_t bg_thread;
    assert(!pthread_create(&bg_thread, NULL, h7_non_opening_hasher, &bg));
    uint64_t wait_dl = wall_ms() + 3000;
    while (__atomic_load_n(&xz_oc_usb_waiting, __ATOMIC_RELAXED) == 0) {
        assert(wall_ms() < wait_dl);
        sleep_ms(1);
    }
    assert(atomic_load(&bg.done) == 0);

    unsigned char sum[32];
    assert(xz_oc_file_hash(track_a, sum, NULL) == 1);
    assert(wall_ms() - t0 < 2000);

    xz_oc_stems_opening(0);
    assert(!pthread_join(bg_thread, NULL));
    assert(atomic_load(&bg.done) == 1);
    assert(__atomic_load_n(&xz_oc_usb_waiting, __ATOMIC_RELAXED) == 0);
    assert(xz_oc_stems_urgent() == 0);

    xz_oc_index_cache_invalidate(NULL);
    atomic_int ready = 0, go = 0;
    struct h7_worker_arg w0 = {track_a, &ready, &go};
    struct h7_worker_arg w1 = {track_b, &ready, &go};
    pthread_t th[2];
    t0 = wall_ms();
    assert(!pthread_create(&th[0], NULL, h7_two_thread_opener, &w0));
    assert(!pthread_create(&th[1], NULL, h7_two_thread_opener, &w1));
    while (atomic_load(&ready) < 2) sleep_ms(1);
    atomic_store(&go, 1);
    assert(!pthread_join(th[0], NULL));
    assert(!pthread_join(th[1], NULL));
    assert(wall_ms() - t0 < 3000);
    assert(xz_oc_stems_urgent() == 0 && __atomic_load_n(&xz_oc_usb_waiting, __ATOMIC_RELAXED) == 0);
    puts("PASS [H7] test_stem_opening_self_no_deadlock: 0 self/mutual deadlock while non-opening hashers stand back");
}

static void test_defer_source_hash_single_lookup(const char *track_a, const char *track_bad, const char *track_small) {
    struct xz_oc_assets assets;
    char err[160] = "";
    const struct xz_oc_open_options defer_opts = {NULL, NULL, 1};

    /* 1. Uncached >= 256 KiB file defers cleanly. */
    xz_oc_index_cache_invalidate(NULL);
    assert(xz_oc_open_with(track_a, &assets, err, sizeof err, &defer_opts) == 0);
    assert(assets.source_hash_pending == 1 && assets.source_hash_verified == 0);
    xz_oc_close(&assets);

    /* 2. Cached matching >= 256 KiB file verifies immediately from single cache lookup (no pending deferral). */
    unsigned char sum[32];
    assert(xz_oc_file_hash(track_a, sum, NULL) == 1);
    assert(xz_oc_open_with(track_a, &assets, err, sizeof err, &defer_opts) == 0);
    assert(assets.source_hash_verified == 1 && assets.source_hash_pending == 0);
    xz_oc_close(&assets);

    /* 3. Cached mismatching >= 256 KiB file fails immediately instead of deferring a known wrong file. */
    assert(xz_oc_file_hash(track_bad, sum, NULL) == 1);
    err[0] = 0;
    assert(xz_oc_open_with(track_bad, &assets, err, sizeof err, &defer_opts) != 0);
    assert(strstr(err, "do not match") != NULL);

    /* 4. Small (< 256 KiB) uncached file hashes synchronously even when defer_source_hash=1. */
    xz_oc_index_cache_invalidate(NULL);
    assert(xz_oc_open_with(track_small, &assets, err, sizeof err, &defer_opts) == 0);
    assert(assets.source_hash_verified == 1 && assets.source_hash_pending == 0);
    xz_oc_close(&assets);

    puts("PASS [H7] test_defer_source_hash_single_lookup: uncached defer, cached match, cached mismatch, and small sync verified");
}

static int unlink_cb(const char *fpath, const struct stat *sb, int typeflag, struct FTW *ftwbuf) {
    (void)sb; (void)typeflag; (void)ftwbuf;
    return remove(fpath);
}

int main(void) {
    char root_tpl[] = "/tmp/xz-stem-h7-XXXXXX";
    char *root = mkdtemp(root_tpl);
    assert(root != NULL);

    char sub[1100], track_a[1100], track_b[1100], track_bad[1100], track_small[1100], idx_path[1100];
    snprintf(sub, sizeof sub, "%s/Contents", root); assert(mkdir(sub, 0700) == 0);
    snprintf(sub, sizeof sub, "%s/Contents/Artist", root); assert(mkdir(sub, 0700) == 0);
    snprintf(sub, sizeof sub, "%s/CDJMODS", root); assert(mkdir(sub, 0700) == 0);
    snprintf(sub, sizeof sub, "%s/CDJMODS/stems", root); assert(mkdir(sub, 0700) == 0);

    char sha_a[65], sha_b[65], sha_bad_actual[65], sha_small[65];
    snprintf(track_a, sizeof track_a, "%s/Contents/Artist/track_a.wav", root);
    snprintf(track_b, sizeof track_b, "%s/Contents/Artist/track_b.wav", root);
    snprintf(track_bad, sizeof track_bad, "%s/Contents/Artist/track_bad.wav", root);
    snprintf(track_small, sizeof track_small, "%s/Contents/Artist/track_small.wav", root);

    make_track(track_a, 350000u, 11u, sha_a);
    make_track(track_b, 350000u, 22u, sha_b);
    make_track(track_bad, 350000u, 33u, sha_bad_actual);
    make_track(track_small, 32768u, 44u, sha_small);

    write_bundle(root, "0000000000000001", sha_a);
    write_bundle(root, "0000000000000002", sha_b);
    /* Bundle 3 deliberately records sha_a for track_bad so cached sha_bad_actual mismatches! */
    write_bundle(root, "0000000000000003", sha_a);
    write_bundle(root, "0000000000000004", sha_small);

    char index_json[1024];
    int n = snprintf(index_json, sizeof index_json,
        "{\"schema\":\"overcue-index/1\",\"tracks\":{"
        "\"1\":{\"file_path\":\"/Contents/Artist/track_a.wav\",\"bundle\":\"0000000000000001\"},"
        "\"2\":{\"file_path\":\"/Contents/Artist/track_b.wav\",\"bundle\":\"0000000000000002\"},"
        "\"3\":{\"file_path\":\"/Contents/Artist/track_bad.wav\",\"bundle\":\"0000000000000003\"},"
        "\"4\":{\"file_path\":\"/Contents/Artist/track_small.wav\",\"bundle\":\"0000000000000004\"}"
        "}}");
    assert(n > 0 && (size_t)n < sizeof index_json);
    snprintf(idx_path, sizeof idx_path, "%s/CDJMODS/index.json", root);
    write_file_all(idx_path, index_json, (size_t)n);

    test_stem_opening_self_no_deadlock(track_a, track_b);
    test_defer_source_hash_single_lookup(track_a, track_bad, track_small);

    assert(nftw(root, unlink_cb, 32, FTW_DEPTH | FTW_PHYS) == 0);
    return 0;
}
