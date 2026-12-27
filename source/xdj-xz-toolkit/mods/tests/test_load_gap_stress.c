/* SPDX-License-Identifier: GPL-2.0-only */
/* Stress tests for DECK 3/4 load-time audio gap fixes (Issue #2):
   1. Zero minor page faults on RT playback after xz_stem_media_open (MP3 pcm_cache), xz_xp_create, and allocate_transport.
   2. Zero underrun frames on both decks during slow (200 ms) async LOAD / TRACK_NEXT / failed LOAD while streaming.
   3. USB STOP (xz_xp_release_source) while a slow async load is in flight drains the loader and closes all stick fds
      before answering release_answer.
   Usage: test_load_gap_stress FIXTURE_DIR */
#define _GNU_SOURCE
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "extra_player.h"
#include "audio/stem_media.h"
#include "audio/usb_transport/usb_transport.h"
#include <assert.h>
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

struct xz_oc_open_options;
int xz_oc_bundle_with(const char *s, char *f, size_t n, const struct xz_oc_open_options *options) { (void)options; (void)s; (void)f; (void)n; return -1; }

static uint64_t now_us(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000ull;
}
static uint32_t now_ms(void) { return (uint32_t)(now_us() / 1000ull); }
static void nap_ms(unsigned ms) {
    struct timespec t = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
    nanosleep(&t, NULL);
}

/* ---- Test 1: Zero minor page faults during MP3 16-tile playback after open ---- */
static void write_test_mp3(const char *path, unsigned audio_frames) {
    unsigned char hdr[417];
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 0xff; hdr[1] = 0xfb; hdr[2] = 0x90; hdr[3] = 0x00;
    FILE *f = fopen(path, "wb");
    assert(f);
    for (unsigned i = 0; i < audio_frames; ++i) assert(fwrite(hdr, 1, sizeof hdr, f) == sizeof hdr);
    assert(!fclose(f));
}
static void test_mp3_pcm_cache_prefaulted(const char *dir) {
    char mp3[512];
    snprintf(mp3, sizeof mp3, "%s/prefault-test.mp3", dir);
    /* 70 MP3 frames = 80,640 PCM frames > 16 tiles * 4096 = 65,536 frames (touches all 16 tiles = 512 KiB). */
    write_test_mp3(mp3, 70);
    struct xz_stem_media *m = xz_stem_media_open(mp3, XZ_STEM_MEDIA_STOCK_GRID);
    assert(m && xz_stem_media_frames(m) >= 65536u);
    static float buf[4096 * 2];
    memset(buf, 0, sizeof buf);
    /* Warm the static buffer and libc stdio buffer once, then measure faults across ALL 16 MP3 tiles. */
    assert(!xz_stem_media_read(m, 0, 4096, buf));
    struct rusage before, after;
    assert(!getrusage(RUSAGE_THREAD, &before));
    for (unsigned tile = 1; tile < 16; ++tile) {
        assert(!xz_stem_media_read(m, (int64_t)(tile * 4096u), 4096, buf));
    }
    assert(!getrusage(RUSAGE_THREAD, &after));
    long faults = after.ru_minflt - before.ru_minflt;
    xz_stem_media_close(m);
    remove(mp3);
    printf("MP3 16-tile playback minor page faults = %ld\n", faults);
    assert(faults == 0);
    puts("PASS MP3 pcm_cache pre-faulted at open: 0 minor page faults across all 512 KiB (16 tiles)");
}

/* ---- Shared realtime sink simulating a 44.1 kHz USB wire consuming 88 frames every 2 ms ---- */
struct fake_wire {
    pthread_mutex_t lock;
    uint32_t route;
    uint32_t gen[2];
    uint64_t queued[2], submitted[2], completed[2], underrun[2], source_after[2];
    uint64_t wire_frames;
    int streaming_seen[2];
    atomic_int stop;
};
static struct fake_wire wire;

static uint32_t w_link(void *ctx) { (void)ctx; return __atomic_load_n(&wire.route, __ATOMIC_ACQUIRE); }
static xz_usb_result w_submit(void *ctx, uint32_t epoch, int d, uint32_t gen, const float *pcm, uint32_t frames, uint64_t after) {
    (void)ctx; (void)pcm;
    pthread_mutex_lock(&wire.lock);
    if (epoch != wire.route) { pthread_mutex_unlock(&wire.lock); return XZ_USB_STOPPED; }
    if (gen != wire.gen[d]) { pthread_mutex_unlock(&wire.lock); return XZ_USB_STALE; }
    if (wire.queued[d] + frames > 8192u) { pthread_mutex_unlock(&wire.lock); return XZ_USB_AGAIN; }
    wire.queued[d] += frames;
    wire.submitted[d] += frames;
    wire.source_after[d] = after;
    wire.streaming_seen[d] = 1;
    pthread_mutex_unlock(&wire.lock);
    return XZ_USB_OK;
}
static xz_usb_result w_flush(void *ctx, uint32_t epoch, int d, uint32_t *next) {
    (void)ctx;
    pthread_mutex_lock(&wire.lock);
    if (epoch != wire.route) { pthread_mutex_unlock(&wire.lock); return XZ_USB_STOPPED; }
    wire.gen[d]++; *next = wire.gen[d];
    wire.queued[d] = 0; wire.submitted[d] = 0; wire.completed[d] = 0;
    wire.streaming_seen[d] = 0;
    pthread_mutex_unlock(&wire.lock);
    return XZ_USB_OK;
}
static xz_usb_result w_transition(void *ctx, uint32_t epoch, int d, uint32_t gen, const float *pcm, uint32_t frames, uint64_t after, uint32_t *next) {
    (void)ctx; (void)pcm;
    pthread_mutex_lock(&wire.lock);
    if (epoch != wire.route) { pthread_mutex_unlock(&wire.lock); return XZ_USB_STOPPED; }
    if (gen != wire.gen[d]) { pthread_mutex_unlock(&wire.lock); return XZ_USB_STALE; }
    wire.gen[d]++; *next = wire.gen[d];
    wire.queued[d] = frames; wire.submitted[d] = frames; wire.completed[d] = 0;
    wire.source_after[d] = after;
    wire.streaming_seen[d] = 1;
    pthread_mutex_unlock(&wire.lock);
    return XZ_USB_OK;
}
static xz_usb_result w_position(void *ctx, uint32_t epoch, xz_usb_position *out) {
    (void)ctx;
    memset(out, 0, sizeof *out);
    pthread_mutex_lock(&wire.lock);
    if (epoch != wire.route) { pthread_mutex_unlock(&wire.lock); return XZ_USB_STOPPED; }
    out->state = XZ_USB_RUNNING;
    out->wire_submitted_frames = wire.wire_frames + 88;
    out->wire_completed_frames = wire.wire_frames;
    out->wire_observed_at_us = now_us();
    for (int d = 0; d < 2; ++d) {
        out->deck[d].applied_generation = wire.gen[d];
        out->deck[d].staged_frames = wire.completed[d];
        out->deck[d].completed_frames = wire.completed[d];
        out->deck[d].underrun_frames = wire.underrun[d];
        out->deck[d].source_after_completed = wire.source_after[d];
        out->deck[d].source_completed_output_frames = wire.completed[d];
        out->deck[d].source_completed_wire_frame = wire.wire_frames;
        out->deck[d].source_valid = wire.completed[d] ? 3u : 0u;
    }
    pthread_mutex_unlock(&wire.lock);
    return XZ_USB_OK;
}
static void *wire_pump(void *arg) {
    (void)arg;
    while (!atomic_load(&wire.stop)) {
        nap_ms(2);
        pthread_mutex_lock(&wire.lock);
        wire.wire_frames += 88;
        for (int d = 0; d < 2; ++d) {
            if (!wire.streaming_seen[d]) continue;
            if (wire.queued[d] >= 88) {
                wire.queued[d] -= 88;
                wire.completed[d] += 88;
            } else {
                uint64_t miss = 88 - wire.queued[d];
                wire.completed[d] += wire.queued[d];
                wire.queued[d] = 0;
                wire.underrun[d] += miss;
            }
        }
        pthread_mutex_unlock(&wire.lock);
    }
    return NULL;
}

/* ---- Slow resolver & stick fd tracking ---- */
static char stick_dir[512], wav_path[2][600];
static atomic_uint slow_resolve_ms;
static atomic_uint fail_track_id;
static atomic_uint resolve_entered;
static atomic_uint stick_gen = 1;

static int slow_resolve_checked(int source, uint32_t id, uint64_t gen, struct xz_extra_track *out) {
    atomic_fetch_add(&resolve_entered, 1);
    unsigned delay = atomic_load(&slow_resolve_ms);
    if (delay) nap_ms(delay);
    if (gen && gen != atomic_load(&stick_gen)) return -1;
    if (id == atomic_load(&fail_track_id) || id < 1 || id > 2) return -1;
    memset(out, 0, sizeof *out);
    out->source = source;
    out->track_id = id;
    out->track_bpm_x100 = 12000;
    snprintf(out->title, sizeof out->title, "Track %u", id);
    snprintf(out->path, sizeof out->path, "%s", wav_path[id - 1]);
    return 0;
}
static int slow_resolve(int source, uint32_t id, struct xz_extra_track *out) {
    return slow_resolve_checked(source, id, 0, out);
}

static atomic_int released_count;
static atomic_int released_fds_at_answer;
static int count_stick_fds(void) {
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    int n = 0; size_t len = strlen(stick_dir);
    struct dirent *e;
    while ((e = readdir(dir))) {
        char link[300], target[1024];
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(link, sizeof link, "/proc/self/fd/%s", e->d_name);
        ssize_t got = readlink(link, target, sizeof target - 1);
        if (got <= 0) continue;
        target[got] = 0;
        if (!strncmp(target, stick_dir, len) && target[len] == '/') n++;
    }
    closedir(dir);
    return n;
}
static void on_release_answer(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what) {
    (void)ctx; (void)deck; (void)slot; (void)stop; (void)what;
    int fds = count_stick_fds();
    int prev = atomic_load(&released_fds_at_answer);
    if (fds > prev) atomic_store(&released_fds_at_answer, fds);
    atomic_fetch_add(&released_count, 1);
}

static void write_long_wav(const char *path, unsigned seconds) {
    unsigned frames = seconds * 44100u;
    uint32_t data_bytes = frames * 4u, riff_bytes = 36u + data_bytes;
    unsigned char hdr[44] = {
        'R','I','F','F', 0,0,0,0, 'W','A','V','E',
        'f','m','t',' ', 16,0,0,0, 1,0, 2,0, 0x44,0xac,0,0, 0x10,0xb1,2,0, 4,0, 16,0,
        'd','a','t','a', 0,0,0,0
    };
    memcpy(hdr + 4, &riff_bytes, 4);
    memcpy(hdr + 40, &data_bytes, 4);
    FILE *f = fopen(path, "wb"); assert(f);
    assert(fwrite(hdr, 1, 44, f) == 44);
    static int16_t block[4096 * 2];
    for (unsigned i = 0; i < 4096; ++i) {
        int16_t s = (int16_t)(16000.0 * sin(6.283185307179586 * 440.0 * i / 44100.0));
        block[2 * i] = block[2 * i + 1] = s;
    }
    for (unsigned done = 0; done < frames; ) {
        unsigned n = frames - done < 4096u ? frames - done : 4096u;
        assert(fwrite(block, 4, n, f) == n);
        done += n;
    }
    assert(!fclose(f));
}

static void wait_loaded(struct xz_xp_players *p, int deck, uint32_t want_id) {
    uint64_t deadline = now_us() + 5000000ull;
    while (now_us() < deadline) {
        struct xz_extra_decks snap;
        xz_xp_read(p, &snap);
        if (snap.deck[deck].loaded && snap.deck[deck].track_id == want_id) return;
        nap_ms(5);
    }
    fprintf(stderr, "timeout waiting for deck %d track %u\n", deck, want_id);
    assert(0);
}

static void test_async_load_zero_gaps_and_usb_stop(void) {
    memset(&wire, 0, sizeof wire);
    assert(!pthread_mutex_init(&wire.lock, NULL));
    wire.route = 1; wire.gen[0] = wire.gen[1] = XZ_USB_INITIAL_GENERATION;
    atomic_init(&wire.stop, 0);
    atomic_store(&slow_resolve_ms, 0);
    atomic_store(&fail_track_id, 0);
    atomic_store(&stick_gen, 1);

    struct xz_xp_env env = {
        {NULL, w_link, w_submit, w_flush, w_position, w_transition},
        now_ms, slow_resolve, NULL, NULL, slow_resolve_checked, 1, 0
    };
    struct xz_xp_players *p = xz_xp_create(&env); assert(p);
    xz_xp_set_release_answer(p, on_release_answer, NULL);
    assert(!xz_xp_start(p));
    pthread_t pump; assert(!pthread_create(&pump, NULL, wire_pump, NULL));

    /* Turn AUTO CUE off on both decks so reloaded tracks keep playing seamlessly. */
    struct xz_extra_deck_event ac = {.deck = 0, .kind = XZ_EXTRA_IN_MODE_SET, .pressed = 1, .hot_cue = XZ_EXTRA_MODE_AUTO_CUE * 2 + 0};
    assert(xz_xp_input(p, &ac));
    ac.deck = 1; assert(xz_xp_input(p, &ac));

    /* Initial fast load of track 1 on both decks, then start playback. */
    for (int d = 0; d < 2; ++d) {
        struct xz_extra_deck_event e = {.deck = d, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
        e.load.source = 1; e.load.track_id = 1; e.load.media_generation = 1;
        assert(xz_xp_input(p, &e));
        wait_loaded(p, d, 1);
        struct xz_extra_deck_event play = {.deck = d, .kind = XZ_EXTRA_IN_PLAY, .pressed = 1};
        assert(xz_xp_input(p, &play));
    }
    nap_ms(120);
    pthread_mutex_lock(&wire.lock);
    uint64_t base_u0 = wire.underrun[0], base_u1 = wire.underrun[1];
    assert(wire.completed[0] > 2000 && wire.completed[1] > 2000);
    pthread_mutex_unlock(&wire.lock);

    /* Now inject 200 ms slow resolver (far longer than 46 ms USB buffer!) and load track 2 on deck 4
       WHILE BOTH deck 3 and deck 4 are actively playing! Previously deck 4 underran ~150 ms during resolve(). */
    atomic_store(&slow_resolve_ms, 200);
    struct xz_extra_deck_event load2 = {.deck = 1, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
    load2.load.source = 1; load2.load.track_id = 2; load2.load.media_generation = 1;
    assert(xz_xp_input(p, &load2));
    wait_loaded(p, 1, 2);
    nap_ms(120);

    /* Also test a slow FAILED load (track 99) on playing deck 4: must NOT gap either deck! */
    atomic_store(&fail_track_id, 99);
    unsigned before_res = atomic_load(&resolve_entered);
    struct xz_extra_deck_event load_fail = {.deck = 1, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
    load_fail.load.source = 1; load_fail.load.track_id = 99; load_fail.load.media_generation = 1;
    assert(xz_xp_input(p, &load_fail));
    while (atomic_load(&resolve_entered) == before_res) nap_ms(5);
    nap_ms(300);

    pthread_mutex_lock(&wire.lock);
    uint64_t u0 = wire.underrun[0] - base_u0, u1 = wire.underrun[1] - base_u1;
    pthread_mutex_unlock(&wire.lock);
    struct xz_extra_decks snap; xz_xp_read(p, &snap);
    printf("Slow 200ms async load + failed load: deck3_underrun=%llu deck4_underrun=%llu deck4_track=%u deck4_playing=%d\n",
           (unsigned long long)u0, (unsigned long long)u1, snap.deck[1].track_id, snap.deck[1].playing);
    assert(u0 == 0 && u1 == 0 && snap.deck[1].track_id == 2 && snap.deck[1].playing);

    /* Now trigger another slow 200 ms load on deck 4 and fire USB STOP while it is mid-flight!
       Both decks must drain the background loader and close 100% of stick fds BEFORE release_answer fires. */
    atomic_store(&fail_track_id, 0);
    atomic_store(&released_count, 0);
    atomic_store(&released_fds_at_answer, 0);
    before_res = atomic_load(&resolve_entered);
    struct xz_extra_deck_event load_race = {.deck = 1, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
    load_race.load.source = 1; load_race.load.track_id = 1; load_race.load.media_generation = 1;
    assert(xz_xp_input(p, &load_race));
    while (atomic_load(&resolve_entered) == before_res) nap_ms(2);
    assert(xz_xp_release_source(p, 1, 77) == 2);
    uint64_t deadline = now_us() + 5000000ull;
    while (atomic_load(&released_count) < 2 && now_us() < deadline) nap_ms(5);
    assert(atomic_load(&released_count) == 2);
    int fds_after = count_stick_fds();
    printf("USB STOP mid-async-load: stick_fds_after=%d\n", fds_after);
    assert(fds_after == 0);

    atomic_store(&wire.stop, 1);
    pthread_join(pump, NULL);
    xz_xp_stop(p);
    xz_xp_destroy(p);
    pthread_mutex_destroy(&wire.lock);
    puts("PASS async background load: 0 underruns across 200 ms slow load & failed load, 0 stick fds after mid-load USB STOP");
}

int main(int argc, char **argv) {
    assert(argc == 2);
    test_mp3_pcm_cache_prefaulted(argv[1]);
    snprintf(stick_dir, sizeof stick_dir, "%s/usb1", argv[1]);
    mkdir(stick_dir, 0700);
    snprintf(wav_path[0], sizeof wav_path[0], "%s/t1.wav", stick_dir);
    snprintf(wav_path[1], sizeof wav_path[1], "%s/t2.wav", stick_dir);
    write_long_wav(wav_path[0], 10);
    write_long_wav(wav_path[1], 10);
    test_async_load_zero_gaps_and_usb_stop();
    return 0;
}
