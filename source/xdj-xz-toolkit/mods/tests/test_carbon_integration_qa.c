/* SPDX-License-Identifier: GPL-2.0-only */
#ifdef NDEBUG
#error Carbon integration QA regression tests require active assertions
#endif
#define _GNU_SOURCE
/* Cross-feature integration QA regression tests:
 *  1. anlz_extra.c: >100,000-beat long-set PQTZ beatgrids clamp to 100,000 after bounds check instead of failing.
 *  2. overcue_file.c: xz_oc_index_cache_invalidate("/.../sda1") respects path boundary and preserves "/.../sda10".
 *  3. overcue_stream.c: file_align_step's track FILE* (s->media) is closed on xz_oc_stream_source_gone (0 leaked FDs).
 *  4. extra_stems.c: USB hub sibling stick pull via xz_usb_release_part leaves Deck 3 OverCue stems on another hub drive alive.
 *  5. extra_player.c: stem_hint passes next/back memory cues and armed active_loop.in as store anchors.
 */
#include "anlz_extra.h"
#include "extra_player.h"
#include "extra_stems.h"
#include "usb_release.h"
#include "audio/overcue.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void nap_ms(unsigned ms) {
    struct timespec ts = { (time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L };
    nanosleep(&ts, NULL);
}

static void mkdirs(const char *path) {
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(buf, 0755); *p = '/'; }
    }
    mkdir(buf, 0755);
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}
static void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}
static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}

static void write_wav_stereo(const char *path, uint32_t frames) {
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    assert(slash);
    *slash = 0;
    mkdirs(dir);
    FILE *f = fopen(path, "wb");
    assert(f);
    uint32_t data_bytes = frames * 4u;
    uint8_t hdr[44] = {0};
    memcpy(hdr + 0, "RIFF", 4);
    put_le32(hdr + 4, 36u + data_bytes);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    put_le32(hdr + 16, 16u);
    put_le16(hdr + 20, 1u);
    put_le16(hdr + 22, 2u);
    put_le32(hdr + 24, 44100u);
    put_le32(hdr + 28, 44100u * 4u);
    put_le16(hdr + 32, 4u);
    put_le16(hdr + 34, 16u);
    memcpy(hdr + 36, "data", 4);
    put_le32(hdr + 40, data_bytes);
    assert(fwrite(hdr, 1, sizeof hdr, f) == sizeof hdr);
    int16_t block[2048];
    uint32_t done = 0;
    while (done < frames) {
        uint32_t n = frames - done > 1024u ? 1024u : frames - done;
        for (uint32_t i = 0; i < n; i++) {
            int16_t s = (int16_t)(((done + i) * 97u) % 8000u - 4000);
            block[i * 2] = s;
            block[i * 2 + 1] = (int16_t)-s;
        }
        assert(fwrite(block, 4, n, f) == n);
        done += n;
    }
    assert(!fclose(f));
}

static int fds_under(const char *prefix) {
    DIR *d = opendir("/proc/self/fd");
    assert(d);
    int dfd = dirfd(d), count = 0;
    size_t plen = strlen(prefix);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (atoi(e->d_name) == dfd) continue;
        char link[1024];
        ssize_t n = readlinkat(dfd, e->d_name, link, sizeof link - 1);
        if (n <= 0) continue;
        link[n] = 0;
        if (!strncmp(link, prefix, plen) && (prefix[plen - 1] == '/' || !link[plen] || link[plen] == '/'))
            count++;
    }
    closedir(d);
    return count;
}

/* ---- 1. anlz_extra.c: >100,000-beat long-set PQTZ beatgrid clamp ---- */
static void test_anlz_long_beatgrid(void) {
    const uint32_t beats = 100005u;
    const uint32_t pqtz_head = 24u;
    const uint32_t pqtz_total = pqtz_head + beats * 8u;
    const size_t file_len = 12u + pqtz_total;
    uint8_t *buf = calloc(1, file_len);
    assert(buf);
    memcpy(buf, "PMAI", 4);
    put_be32(buf + 4, 12u);
    put_be32(buf + 8, (uint32_t)file_len);
    memcpy(buf + 12, "PQTZ", 4);
    put_be32(buf + 16, pqtz_head);
    put_be32(buf + 20, pqtz_total);
    put_be32(buf + 32, beats);
    for (uint32_t i = 0; i < beats; i++) {
        uint8_t *e = buf + 12u + pqtz_head + i * 8u;
        put_be16(e + 0, (uint16_t)((i % 4u) + 1u));
        put_be16(e + 2, 12800u);
        put_be32(e + 4, i * 468u);
    }
    struct xz_extra_beat *grid = NULL;
    uint32_t count = 0;
    int32_t bpm = 0;
    assert(xz_anlz_beat_grid(buf, file_len, &grid, &count, &bpm) == 0);
    assert(grid && count == 100000u && bpm == 12800);
    assert(grid[0].ms == 0 && grid[99999].ms == (int32_t)(99999u * 468u));
    free(grid);

    /* Truncated PQTZ claiming 100,005 beats with only 99,999 entries must still be rejected! */
    const uint32_t trunc_total = pqtz_head + 99999u * 8u;
    put_be32(buf + 8, 12u + trunc_total);
    put_be32(buf + 20, trunc_total);
    grid = NULL; count = 0; bpm = 0;
    assert(xz_anlz_beat_grid(buf, 12u + trunc_total, &grid, &count, &bpm) == -1);
    assert(!grid && !count);
    free(buf);
    puts("PASS anlz_extra: >100,000-beat long sets clamp cleanly to 100,000 while truncated PQTZ sections are rejected");
}

/* ---- 2. overcue_file.c: sda1 vs sda10 cache invalidation boundary ---- */
static void test_overcue_cache_prefix_boundary(const char *base) {
    char sda1[512], sda10[512], idx1[640], idx10[640], trk1[640], trk10[640];
    snprintf(sda1, sizeof sda1, "%s/media/usb1/sda1", base);
    snprintf(sda10, sizeof sda10, "%s/media/usb1/sda10", base);
    char cdj1[600], cdj10[600];
    snprintf(cdj1, sizeof cdj1, "%s/CDJMODS", sda1);
    snprintf(cdj10, sizeof cdj10, "%s/CDJMODS", sda10);
    mkdirs(cdj1);
    mkdirs(cdj10);
    snprintf(idx1, sizeof idx1, "%s/index.json", cdj1);
    snprintf(idx10, sizeof idx10, "%s/index.json", cdj10);
    const char *json = "{\"schema\":\"overcue-index/1\",\"tracks\":{\"1\":{\"file_path\":\"/Contents/a/track.wav\",\"bundle\":\"0123456789abcdef\"}}}";
    FILE *f = fopen(idx1, "w"); assert(f); fputs(json, f); fclose(f);
    f = fopen(idx10, "w"); assert(f); fputs(json, f); fclose(f);
    snprintf(trk1, sizeof trk1, "%s/Contents/a/track.wav", sda1);
    snprintf(trk10, sizeof trk10, "%s/Contents/a/track.wav", sda10);
    write_wav_stereo(trk1, 44100u);
    write_wav_stereo(trk10, 44100u);

    xz_oc_index_cache_invalidate(NULL);
    assert(xz_oc_listed(trk1) == 1);
    assert(xz_oc_listed(trk10) == 1);
    struct xz_oc_index_cache_stats before, after, hit_after;
    xz_oc_index_cache_stats(&before);
    assert(before.slots_used == 2);

    /* Invalidating sda1 MUST NOT evict sda10, and invalidating drive sda MUST NOT evict drive sdaa1! */
    char sdaa1[512], cdjaa1[600], idxaa1[640], trkaa1[640], sda_drive[512];
    snprintf(sda_drive, sizeof sda_drive, "%s/media/usb1/sda", base);
    snprintf(sdaa1, sizeof sdaa1, "%s/media/usb1/sdaa1", base);
    snprintf(cdjaa1, sizeof cdjaa1, "%s/CDJMODS", sdaa1);
    mkdirs(cdjaa1);
    snprintf(idxaa1, sizeof idxaa1, "%s/index.json", cdjaa1);
    f = fopen(idxaa1, "w"); assert(f); fputs(json, f); fclose(f);
    snprintf(trkaa1, sizeof trkaa1, "%s/Contents/a/track.wav", sdaa1);
    write_wav_stereo(trkaa1, 44100u);

    assert(xz_oc_listed(trkaa1) == 1);
    xz_oc_index_cache_stats(&before);
    assert(before.slots_used == 3);

    xz_oc_index_cache_invalidate(sda1);
    xz_oc_index_cache_stats(&after);
    assert(after.slots_used == 2);
    assert(xz_oc_listed(trk10) == 1);
    xz_oc_index_cache_stats(&hit_after);
    assert(hit_after.hits == after.hits + 1 && hit_after.misses == after.misses);

    xz_oc_index_cache_invalidate(sda_drive);
    xz_oc_index_cache_stats(&after);
    assert(after.slots_used == 1);
    assert(xz_oc_listed(trkaa1) == 1);
    puts("PASS overcue_file: invalidating /media/usb1/sda1 preserves sda10 and invalidating drive sda preserves sdaa1");
}

/* ---- 3. overcue_stream.c: file_align_step s->media FD closed on source_gone ---- */
static int live_page_never(void *ctx, unsigned role, uint32_t idx, struct xz_oc_page *e, unsigned char *c, uint32_t cap) {
    (void)ctx; (void)role; (void)idx; (void)e; (void)c; (void)cap;
    return 1;
}
static int live_have_never(void *ctx, unsigned role, uint32_t first, uint32_t count) {
    (void)ctx; (void)role; (void)first; (void)count;
    return 0;
}
static atomic_int stream_gone_outcome;
static void stream_gone_cb(uint32_t token, int outcome, const char *why) {
    (void)why;
    if (token == 77u) atomic_store(&stream_gone_outcome, outcome);
}
static void test_overcue_stream_media_fd_release(const char *base) {
    char stick[512], track[640];
    snprintf(stick, sizeof stick, "%s/media/usb1/live_stick", base);
    snprintf(track, sizeof track, "%s/Contents/a/live.wav", stick);
    const uint32_t frames = 44100u * 10u;
    write_wav_stereo(track, frames);
    assert(fds_under(stick) == 0);

    static const struct xz_oc_page_source live_src = {
        .page = live_page_never,
        .have = live_have_never,
    };
    struct xz_oc_live desc = {
        .frames = frames,
        .codec = 4u,
        .page_count = (frames * 4u + XZ_OC_PAGE - 1u) / XZ_OC_PAGE,
        .source = &live_src,
        .deck_frames = frames,
    };
    char err[160] = "";
    struct xz_oc_stream *s = xz_oc_stream_open_live(&desc, 44100u, track, err, sizeof err);
    assert(s);

    /* Wait until stream_worker enters file_align_step and opens s->media on track. */
    int opened = 0;
    for (unsigned i = 0; i < 200; i++) {
        if (fds_under(stick) > 0) { opened = 1; break; }
        nap_ms(10);
    }
    assert(opened && fds_under(stick) == 1);

    /* Trigger USB STOP / source_gone on stick: s->media MUST close and never reopen, while live network stems keep running! */
    atomic_store(&stream_gone_outcome, -1);
    xz_oc_stream_source_gone(s, stick, stream_gone_cb, 77u);
    for (unsigned i = 0; i < 200 && atomic_load(&stream_gone_outcome) < 0; i++) nap_ms(10);
    assert(atomic_load(&stream_gone_outcome) == XZ_OC_GONE_NOTHING);
    assert(fds_under(stick) == 0);
    nap_ms(80); /* wait past the 50 ms file_align_step interval to prove it stays disabled */
    assert(fds_under(stick) == 0);

    xz_oc_stream_close(s);
    assert(fds_under(stick) == 0);
    puts("PASS overcue_stream: file_align_step s->media FD is closed on source_gone and stays closed");
}

/* ---- 4. extra_stems.c: USB hub sibling stick pull via xz_usb_release_part ---- */
static xz_ur_ask stems_release_fn;
static void *stems_release_ctx;
static char active_release_part[XZ_UR_POINT];
static atomic_uint release_answers;

int xz_usb_release_holder(const char *name, xz_ur_ask ask, void *ctx) {
    if (name && !strcmp(name, "stems of decks 3/4")) {
        stems_release_fn = ask;
        stems_release_ctx = ctx;
    }
    return 1;
}
void xz_usb_release_answer(int holder, int slot, uint32_t stop) {
    (void)holder; (void)slot; (void)stop;
    atomic_fetch_add(&release_answers, 1u);
}
enum xz_ur_part xz_usb_release_part(int slot, char out[XZ_UR_POINT]) {
    (void)slot;
    if (!active_release_part[0]) return XZ_UR_PART_PORT;
    snprintf(out, XZ_UR_POINT, "%s", active_release_part);
    return XZ_UR_PART_OTHER;
}

static void test_extra_stems_hub_sibling_isolation(const char *stick_a_track, const char *stick_a_root, const char *stick_b_root) {
    /* Force a 2-segment stem pool so a 50-second track runs as a bubble holding open sidecar FILE*s on stick_a_root! */
    setenv("XZ_MODS_STEM_POOL_EXTENTS", "2", 1);
    assert(xz_extra_stems_start() == 0);
    xz_extra_stems_set_enabled(1);
    assert(stems_release_fn != NULL);
    const struct xz_xp_stem_service *svc = xz_extra_stems_service();
    assert(svc);

    const uint64_t frames = 44100ULL * 50ULL;
    uint32_t tok = svc->prepare(svc->context, 0, stick_a_track, 44100u, frames, 0);
    assert(tok != 0);
    svc->commit(svc->context, 0, tok);

    struct xz_audio_status st;
    int ready = 0;
    for (unsigned i = 0; i < 400; i++) {
        struct xz_xp_stem_block blk;
        svc->begin(svc->context, 0, &blk);
        svc->hint(svc->context, &blk, 0, 0, -1, NULL, 0);
        svc->end(svc->context, 0, &blk);
        if (!xz_extra_stems_get_status(0, &st) && st.state == XZ_AUDIO_EXPERIMENTAL_READY && st.flat_built >= 16u) {
            ready = 1;
            break;
        }
        nap_ms(15);
    }
    assert(ready);
    assert(fds_under(stick_a_root) >= 4);

    /* Sibling drive B on the SAME USB 1 hub is pulled: xz_usb_release_part returns stick_b_root (XZ_UR_PART_OTHER).
     * Deck 3's OverCue stems on stick_a_root MUST remain XZ_AUDIO_EXPERIMENTAL_READY with open sidecars! */
    snprintf(active_release_part, sizeof active_release_part, "%s", stick_b_root);
    atomic_store(&release_answers, 0);
    unsigned asked = stems_release_fn(stems_release_ctx, 1, 10u);
    assert(asked >= 1u);
    for (unsigned i = 0; i < 200 && atomic_load(&release_answers) < asked; i++) nap_ms(10);
    assert(atomic_load(&release_answers) == asked);
    assert(!xz_extra_stems_get_status(0, &st) && st.state == XZ_AUDIO_EXPERIMENTAL_READY);
    assert(fds_under(stick_a_root) >= 4);

    /* Now stick A itself is pulled on USB 1: Deck 3's bubble stems on stick_a_root release all FDs! */
    snprintf(active_release_part, sizeof active_release_part, "%s", stick_a_root);
    atomic_store(&release_answers, 0);
    asked = stems_release_fn(stems_release_ctx, 1, 11u);
    assert(asked >= 1u);
    for (unsigned i = 0; i < 200 && atomic_load(&release_answers) < asked; i++) nap_ms(10);
    assert(atomic_load(&release_answers) == asked);
    assert(fds_under(stick_a_root) == 0);

    svc->commit(svc->context, 0, 0);
    xz_extra_stems_stop();
    unsetenv("XZ_MODS_STEM_POOL_EXTENTS");
    active_release_part[0] = 0;
    puts("PASS extra_stems: pulling sibling hub stick leaves live Deck 3 OverCue stems intact; pulling own stick releases all FDs");
}

/* ---- 5. extra_player.c: start_with_remain / TIME MODE sync + stem_hint memory-cue/active-loop anchors ---- */
static pthread_mutex_t hint_lock = PTHREAD_MUTEX_INITIALIZER;
static int32_t captured_anchors[XZ_XP_STEM_ANCHORS];
static unsigned captured_anchor_count;
static int captured_any;
static int dummy_stream_tag;

static uint32_t spy_prepare(void *c, int d, const char *p, uint32_t r, uint64_t n, int m) {
    (void)c; (void)d; (void)p; (void)r; (void)n; (void)m;
    return 1u;
}
static void spy_commit(void *c, int d, uint32_t t) { (void)c; (void)d; (void)t; }
static void spy_begin(void *c, int d, struct xz_xp_stem_block *b) {
    (void)c; (void)d;
    memset(b, 0, sizeof *b);
    b->stream = &dummy_stream_tag;
    for (unsigned i = 0; i < XZ_XP_STEMS; i++) b->level[i] = 1.0f;
}
static void spy_mix(void *c, struct xz_xp_stem_block *b, float *p, size_t n, int64_t at, const float l[XZ_XP_STEMS]) {
    (void)c; (void)b; (void)p; (void)n; (void)at; (void)l;
}
static void spy_hint(void *c, struct xz_xp_stem_block *b, int64_t f, int p, int64_t l, const int32_t *a, unsigned n) {
    (void)c; (void)b; (void)f; (void)p; (void)l;
    if (!a) return;
    pthread_mutex_lock(&hint_lock);
    captured_anchor_count = n > XZ_XP_STEM_ANCHORS ? XZ_XP_STEM_ANCHORS : n;
    memcpy(captured_anchors, a, captured_anchor_count * sizeof(int32_t));
    captured_any = 1;
    pthread_mutex_unlock(&hint_lock);
}
static void spy_end(void *c, int d, struct xz_xp_stem_block *b) { (void)c; (void)d; (void)b; }
static const struct xz_xp_stem_service spy_stems = {
    NULL, spy_prepare, spy_commit, spy_begin, spy_mix, spy_hint, spy_end
};

static atomic_uint sink_gen[2];
static uint32_t stub_now_ms(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static uint32_t stub_link(void *c) { (void)c; return 1u; }
static xz_usb_result stub_submit(void *c, uint32_t e, int d, uint32_t g, const float *p, uint32_t n, uint64_t a) {
    (void)c; (void)e; (void)d; (void)g; (void)p; (void)n; (void)a;
    return XZ_USB_OK;
}
static xz_usb_result stub_flush(void *c, uint32_t e, int d, uint32_t *g) {
    (void)c; (void)e; *g = atomic_fetch_add(&sink_gen[d], 1u) + 1u; return XZ_USB_OK;
}
static xz_usb_result stub_pos(void *c, uint32_t e, xz_usb_position *o) {
    (void)c; (void)e;
    memset(o, 0, sizeof *o);
    o->state = XZ_USB_RUNNING;
    o->requested_generation[0] = atomic_load(&sink_gen[0]);
    o->requested_generation[1] = atomic_load(&sink_gen[1]);
    return XZ_USB_OK;
}
static xz_usb_result stub_trans(void *c, uint32_t e, int d, uint32_t old, const float *p, uint32_t n, uint64_t a, uint32_t *g) {
    (void)c; (void)e; (void)old; (void)p; (void)n; (void)a; *g = atomic_fetch_add(&sink_gen[d], 1u) + 1u; return XZ_USB_OK;
}

static char hint_track_path[512];
static char hint_anlz_dir[512];
static int stub_resolve(int source, uint32_t id, struct xz_extra_track *o) {
    if (id != 1u) return -1;
    memset(o, 0, sizeof *o);
    o->source = source;
    o->physical_source = 1;
    o->track_id = id;
    o->track_bpm_x100 = 12000;
    snprintf(o->path, sizeof o->path, "%s", hint_track_path);
    snprintf(o->anlz_dir, sizeof o->anlz_dir, "%s", hint_anlz_dir);
    snprintf(o->title, sizeof o->title, "HintTrack");
    return 0;
}

static void write_memory_anlz_dat(const char *anlz_dir) {
    mkdirs(anlz_dir);
    char dat_path[700];
    snprintf(dat_path, sizeof dat_path, "%s/ANLZ0000.DAT", anlz_dir);
    /* PMAI (12 B) + PCOB (24 B header + 4 * 40 B PCPT entries = 184 B) = 196 B */
    uint8_t buf[196] = {0};
    memcpy(buf + 0, "PMAI", 4);
    put_be32(buf + 4, 12u);
    put_be32(buf + 8, sizeof buf);
    memcpy(buf + 12, "PCOB", 4);
    put_be32(buf + 16, 24u);
    put_be32(buf + 20, 184u);
    put_be32(buf + 24, 0u); /* memory points */
    put_be16(buf + 28, 4u);
    const struct { uint32_t status; uint8_t type; uint32_t ms, end; } pts[4] = {
        { 0u, 1u, 1000u, 0xffffffffu }, /* auto-cue memory cue */
        { 0u, 1u, 2000u, 0xffffffffu }, /* back memory cue after seek to 3,500 ms (distinct from cue!) */
        { 0u, 1u, 5000u, 0xffffffffu }, /* next memory cue after seek to 3,500 ms */
        { 4u, 2u, 8000u, 9000u },       /* armed active loop */
    };
    for (unsigned i = 0; i < 4u; i++) {
        uint8_t *e = buf + 36u + i * 40u;
        memcpy(e + 0, "PCPT", 4);
        put_be32(e + 4, 28u);
        put_be32(e + 8, 40u);
        put_be32(e + 12, 0u);
        put_be32(e + 16, pts[i].status);
        e[28] = pts[i].type;
        put_be32(e + 32, pts[i].ms);
        put_be32(e + 36, pts[i].end);
    }
    FILE *f = fopen(dat_path, "wb");
    assert(f && fwrite(buf, 1, sizeof buf, f) == sizeof buf && !fclose(f));
}

static int has_anchor_near(int32_t target, int32_t tol) {
    int found = 0;
    pthread_mutex_lock(&hint_lock);
    for (unsigned i = 0; i < captured_anchor_count; i++) {
        if (abs(captured_anchors[i] - target) <= tol) { found = 1; break; }
    }
    pthread_mutex_unlock(&hint_lock);
    return found;
}

static void test_extra_player_stem_hint_memory_anchors(const char *base) {
    snprintf(hint_track_path, sizeof hint_track_path, "%s/media/usb1/hint/Contents/a/hint.wav", base);
    snprintf(hint_anlz_dir, sizeof hint_anlz_dir, "%s/media/usb1/hint/ANLZ", base);
    write_memory_anlz_dat(hint_anlz_dir);
    write_wav_stereo(hint_track_path, 44100u * 12u);

    struct xz_xp_env env = {
        .sink = { NULL, stub_link, stub_submit, stub_flush, stub_pos, stub_trans },
        .now_ms = stub_now_ms,
        .resolve = stub_resolve,
        .start_in_vinyl = 1,
        .start_with_quantize = 1,
    };
    struct xz_xp_players *p = xz_xp_create(&env);
    assert(p);
    xz_xp_set_start_remain(p, 1);
    xz_xp_set_stem_service(p, &spy_stems);
    assert(xz_xp_start(p) == 0);

    /* Verify Decks 3 & 4 publish TIME MODE = REMAIN (1) at startup when start_with_remain = 1,
     * toggle together on unshifted XZ_EXTRA_IN_TIME_MODE, and follow XZ_EXTRA_IN_MODE_SET (MYSETTING2.DAT sync). */
    struct xz_extra_decks view;
    int remain_ready = 0;
    for (unsigned i = 0; i < 200; i++) {
        xz_xp_read(p, &view);
        if ((view.deck[0].known & XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIME_MODE)) &&
            (view.deck[1].known & XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIME_MODE)) &&
            view.deck[0].remain == 1 && view.deck[1].remain == 1) {
            remain_ready = 1;
            break;
        }
        nap_ms(10);
    }
    assert(remain_ready);

    struct xz_extra_deck_event tm_toggle = { .deck = 0, .kind = XZ_EXTRA_IN_TIME_MODE, .pressed = 1, .shift = 0 };
    assert(xz_xp_input(p, &tm_toggle) == 1);
    int toggled_elapsed = 0;
    for (unsigned i = 0; i < 200; i++) {
        xz_xp_read(p, &view);
        if (view.deck[0].remain == 0 && view.deck[1].remain == 0) { toggled_elapsed = 1; break; }
        nap_ms(10);
    }
    assert(toggled_elapsed);

    for (int d = 0; d < 2; d++) {
        struct xz_extra_deck_event ms_set = {
            .deck = d, .kind = XZ_EXTRA_IN_MODE_SET, .pressed = 1, .hot_cue = XZ_EXTRA_MODE_REMAIN * 2 + 1
        };
        assert(xz_xp_input(p, &ms_set) == 1);
    }
    int synced_remain = 0;
    for (unsigned i = 0; i < 200; i++) {
        xz_xp_read(p, &view);
        if (view.deck[0].remain == 1 && view.deck[1].remain == 1) { synced_remain = 1; break; }
        nap_ms(10);
    }
    assert(synced_remain);

    struct xz_extra_deck_event ev = { .kind = XZ_EXTRA_IN_LOAD, .deck = 0, .pressed = 1, .load = { .source = 1, .track_id = 1 } };
    assert(xz_xp_input(p, &ev) == 1);

    int loaded_ok = 0;
    for (unsigned i = 0; i < 300; i++) {
        xz_xp_read(p, &view);
        if (view.deck[0].loaded && view.deck[0].track_id == 1u) { loaded_ok = 1; break; }
        nap_ms(10);
    }
    assert(loaded_ok);

    /* Seek to 3,500 ms (between the 2,000 ms back memory cue and 5,000 ms next memory cue), while 8,000 ms is armed active_loop. */
    pthread_mutex_lock(&hint_lock);
    captured_any = 0;
    captured_anchor_count = 0;
    pthread_mutex_unlock(&hint_lock);

    struct xz_extra_deck_event seek_ev = { .kind = XZ_EXTRA_IN_SEEK, .deck = 0, .pressed = 1, .seek_ms = 3500 };
    assert(xz_xp_input(p, &seek_ev) == 1);

    int got_all = 0;
    for (unsigned i = 0; i < 200; i++) {
        if (has_anchor_near(44100 * 2, 100) &&  /* back memory cue at 2,000 ms = 88,200 frames (distinct from cue!) */
            has_anchor_near(44100 * 5, 100) &&  /* next memory cue at 5,000 ms = 220,500 frames */
            has_anchor_near(44100 * 8, 100)) {  /* armed active_loop.in at 8,000 ms = 352,800 frames */
            got_all = 1;
            break;
        }
        nap_ms(10);
    }
    assert(got_all);

    xz_xp_destroy(p);
    puts("PASS extra_player: Decks 3 & 4 follow TIME MODE = REMAIN/ELAPSED and stem_hint passes back/next memory cues + active_loop.in");
}

int main(int argc, char **argv) {
    assert(argc == 5);
    const char *base = argv[1];
    const char *stick_a_track = argv[2];
    const char *stick_a_root = argv[3];
    const char *stick_b_root = argv[4];

    test_anlz_long_beatgrid();
    test_overcue_cache_prefix_boundary(base);
    test_overcue_stream_media_fd_release(base);
    test_extra_stems_hub_sibling_isolation(stick_a_track, stick_a_root, stick_b_root);
    test_extra_player_stem_hint_memory_anchors(base);
    return 0;
}
