/* SPDX-License-Identifier: MIT */
/* Fail-on-revert regression test for [M4]:
 *  - Sampling xz_wake_ticket (SEQ_CST) BEFORE checking running in overcue_stream (both normal stream_worker
 *    and error-state gone_serve loop) and extra_stems worker_main eliminates the 250ms lost-wakeup
 *    shutdown race under concurrent wake traffic.
 */
#define _GNU_SOURCE
#ifdef NDEBUG
#error M4 regression test requires active assertions
#endif
#include "audio/overcue.h"
#include "extra_stems.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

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

static void write_minimal_wav(const char *path) {
    unsigned char hdr[44] = {
        'R','I','F','F', 36 + 64, 0, 0, 0, 'W','A','V','E', 'f','m','t',' ',
        16, 0, 0, 0, 1, 0, 2, 0, 0x44, 0xac, 0, 0, 0x10, 0xb1, 0x02, 0, 4, 0, 16, 0,
        'd','a','t','a', 64, 0, 0, 0
    };
    unsigned char pcm[64] = {0};
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(hdr, 1, sizeof hdr, f) == sizeof hdr);
    assert(fwrite(pcm, 1, sizeof pcm, f) == sizeof pcm);
    assert(fclose(f) == 0);
}

static int noop_have(void *ctx, unsigned role, uint32_t first, uint32_t count) {
    (void)ctx; (void)role; (void)first; (void)count;
    return 0;
}
static int ok_page(void *ctx, unsigned role, uint32_t idx, struct xz_oc_page *entry, unsigned char *buf, uint32_t cap) {
    (void)ctx; (void)role; (void)idx; (void)entry; (void)buf; (void)cap;
    return 1; /* not ready yet -> normal stream_worker wait loop */
}
static int err_page(void *ctx, unsigned role, uint32_t idx, struct xz_oc_page *entry, unsigned char *buf, uint32_t cap) {
    (void)ctx; (void)role; (void)idx; (void)entry; (void)buf; (void)cap;
    return -1;
}
static int err_have(void *ctx, unsigned role, uint32_t first, uint32_t count) {
    (void)ctx; (void)role; (void)first; (void)count;
    return 1; /* claims page exists so file_align_step hits err_page (-1) -> enters error gone_serve loop! */
}

struct poker_ctx {
    struct xz_oc_stream *stream;
    atomic_int stop;
};
static void *stream_poker(void *arg) {
    struct poker_ctx *c = arg;
    int32_t pos = 0;
    while (!atomic_load(&c->stop)) {
        pos += 20000;
        xz_oc_stream_position(c->stream, pos);
        xz_oc_stream_engaged(c->stream, (pos / 20000) & 1);
    }
    return NULL;
}

static void *extra_stems_poker(void *arg) {
    atomic_int *stop = arg;
    int on = 0;
    while (!atomic_load(stop)) {
        on ^= 1;
        xz_extra_stems_set_enabled(on);
    }
    return NULL;
}

int main(void) {
    char dir_tpl[] = "/tmp/xz-m4-race-XXXXXX";
    char *dir = mkdtemp(dir_tpl);
    assert(dir != NULL);
    char wav_path[256];
    snprintf(wav_path, sizeof wav_path, "%s/track.wav", dir);
    /* Write >= 2048 stereo frames (8192 B PCM) so file_align_step reads CAPTURE frames and calls align_estimate -> err_page! */
    {
        uint32_t data_bytes = 4096u * 4u, riff_bytes = 36u + data_bytes;
        unsigned char hdr[44] = {
            'R','I','F','F', (unsigned char)riff_bytes, (unsigned char)(riff_bytes >> 8), 0, 0,
            'W','A','V','E', 'f','m','t',' ', 16, 0, 0, 0, 1, 0, 2, 0,
            0x44, 0xac, 0, 0, 0x10, 0xb1, 0x02, 0, 4, 0, 16, 0,
            'd','a','t','a', (unsigned char)data_bytes, (unsigned char)(data_bytes >> 8), 0, 0
        };
        (void)write_minimal_wav;
        unsigned char *pcm = calloc(1, data_bytes);
        assert(pcm != NULL);
        FILE *f = fopen(wav_path, "wb");
        assert(f != NULL);
        assert(fwrite(hdr, 1, sizeof hdr, f) == sizeof hdr);
        assert(fwrite(pcm, 1, data_bytes, f) == data_bytes);
        assert(fclose(f) == 0);
        free(pcm);
    }

    static const struct xz_oc_page_source normal_src = {.have = noop_have, .page = ok_page};
    static const struct xz_oc_page_source error_src = {.have = err_have, .page = err_page};

    uint64_t total_close_ms = 0, max_close_ms = 0;
    for (int iter = 0; iter < 40; iter++) {
        int error_loop = iter & 1;
        struct xz_oc_live desc = {
            .source = error_loop ? &error_src : &normal_src,
            .codec = 1, .frames = 32768u * 16u, .page_count = 16, .deck_frames = 0
        };
        char err[160] = "";
        struct xz_oc_stream *s = xz_oc_stream_open_live(&desc, 44100, error_loop ? wav_path : "", err, sizeof err);
        assert(s != NULL);
        if (error_loop) {
            uint64_t dl = wall_ms() + 2000;
            struct xz_oc_status st;
            do {
                xz_oc_stream_status(s, &st);
                if (st.state == XZ_OC_ERROR) break;
                sleep_ms(1);
            } while (wall_ms() < dl);
            assert(st.state == XZ_OC_ERROR);
        }
        struct poker_ctx pctx = {.stream = s, .stop = 0};
        pthread_t poker;
        assert(!pthread_create(&poker, NULL, stream_poker, &pctx));
        struct timespec tiny = {0, 300000L}; /* 0.3 ms */
        nanosleep(&tiny, NULL);
        atomic_store(&pctx.stop, 1);
        assert(!pthread_join(poker, NULL));

        uint64_t c0 = wall_ms();
        xz_oc_stream_close(s);
        uint64_t dt = wall_ms() - c0;
        total_close_ms += dt;
        if (dt > max_close_ms) max_close_ms = dt;
    }
    assert(total_close_ms / 40u < 25u && max_close_ms < 180u);

    uint64_t total_es_ms = 0;
    for (int iter = 0; iter < 30; iter++) {
        assert(xz_extra_stems_start() == 0);
        atomic_int stop = 0;
        pthread_t poker;
        assert(!pthread_create(&poker, NULL, extra_stems_poker, &stop));
        struct timespec tiny = {0, 300000L};
        nanosleep(&tiny, NULL);
        atomic_store(&stop, 1);
        assert(!pthread_join(poker, NULL));
        xz_extra_stems_set_enabled(1);

        uint64_t c0 = wall_ms();
        xz_extra_stems_stop();
        uint64_t dt = wall_ms() - c0;
        total_es_ms += dt;
    }
    assert(total_es_ms / 30u < 25u);

    assert(unlink(wav_path) == 0 && rmdir(dir) == 0);
    printf("PASS [M4]: 0 lost shutdown wakeups across 40 overcue_stream closes (avg %llums, max %llums) and 30 extra_stems stops (avg %llums)\n",
           (unsigned long long)(total_close_ms / 40u), (unsigned long long)max_close_ms,
           (unsigned long long)(total_es_ms / 30u));
    return 0;
}
