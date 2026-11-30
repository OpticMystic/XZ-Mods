/* SPDX-License-Identifier: MIT */
/* The XZ side against OverCue's own live stems server (live_overcue.py runs it: OverCue Desktop's live server on
 * the Windows side of WSL's host-only switch, behind the lab guard; a stand-in stock XZ in WSL that sends Link
 * keep-alives and status and serves a synthetic stick over the Link file service).
 *
 *   overcue <deck.wav> <helper> <unit ip> <iface> <track number> <snapshot>
 *       The real helper on its packet tap (as on the unit) announces the unit with OVPC, asks, and reads the
 *       pages OverCue publishes; the real player half and the stem engine align on OverCue's full mix and build
 *       the store, which is written to <snapshot>. One JSON line of timings ("TIMES {...}").
 *   files <track on a stick> <deck.wav> <snapshot>
 *       The reference: the same stem files read as a prepared stick (overcue_file.c), store written to <snapshot>.
 *
 * live_overcue.py compares the two snapshots: what came over the network must be what the files hold. */
#include "live_common.h"
#include "live_player_host.h"
#include <time.h>

static int16_t *track;
static int64_t track_frames;
static struct timespec t0;

static double ms(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (t.tv_sec - t0.tv_sec) * 1e3 + (t.tv_nsec - t0.tv_nsec) / 1e6;
}
static void read_track(const char *path) {
    int fd = open(path, O_RDONLY); assert(fd >= 0);
    struct stat st; assert(!fstat(fd, &st) && st.st_size > 44);
    unsigned char header[44]; assert(read(fd, header, 44) == 44 && !memcmp(header, "RIFF", 4) && !memcmp(header + 36, "data", 4));
    track_frames = (st.st_size - 44) / 4;
    track = malloc((size_t)track_frames * 4); assert(track);
    assert(read(fd, track, (size_t)track_frames * 4) == (ssize_t)(track_frames * 4));
    close(fd);
}
static void deck_audio(int64_t at, float pcm[4096]) {
    for (unsigned i = 0; i < 2048; i++) for (unsigned c = 0; c < 2; c++) {
        int64_t frame = at + i;
        pcm[i * 2 + c] = frame >= 0 && frame < track_frames ? (float)track[frame * 2 + c] / 32768.0f : 0.0f;
    }
}
static void play_track(struct xz_oc_stream *s, int (*done)(struct xz_oc_stream *), unsigned limit) {
    float pcm[4096], before[4096]; const float unity[3] = {1, 1, 1};
    for (unsigned attempt = 0; attempt < limit; attempt++) {
        int64_t position = 10000 + (attempt % 8) * 3000; deck_audio(position, pcm); memcpy(before, pcm, sizeof(pcm));
        for (unsigned chunk = 0; chunk < 2048; chunk += 64) xz_oc_stream_mix(s, pcm + chunk * 2, 64, position + chunk, unity);
        assert(!memcmp(pcm, before, sizeof(pcm))); /* unity: the deck's own audio, bit for bit, whatever has arrived */
        nap();
        if (done(s)) return;
    }
    assert(!"the stream did not get there in time");
}
static int ready(struct xz_oc_stream *s) {
    struct xz_oc_status status; xz_oc_stream_status(s, &status);
    return status.state == XZ_OC_READY;
}
static void write_snapshot(struct xz_oc_stream *s, const char *path, int16_t **out, size_t *count) {
    size_t samples = 0;
    int16_t *store = snapshot(s, &samples);
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0600); assert(fd >= 0);
    assert(write(fd, store, samples * sizeof(int16_t)) == (ssize_t)(samples * sizeof(int16_t)));
    close(fd);
    *out = store; *count = samples;
}
/* The deck at `at` with these stem levels against the store's singles at the same frames. */
static double against_store(struct xz_oc_stream *s, const int16_t *store, int64_t at, const float levels[3]) {
    float pcm[4096];
    deck_audio(at, pcm); xz_oc_stream_mix(s, pcm, 2048, at, levels); /* may carry the ramp */
    deck_audio(at + 2048, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, at + 2048, levels) == 2048);
    double worst = 0;
    for (unsigned i = 160; i < 2048; i++) for (unsigned c = 0; c < 2; c++) {
        size_t frame = (size_t)(at + 2048 + i);
        size_t chunk = frame / XZ_OC_FLAT_CHUNK, within = frame % XZ_OC_FLAT_CHUNK;
        size_t before_chunk = chunk * XZ_OC_FLAT_CHUNK * 2 * 3;
        double expected = 0;
        for (unsigned r = 0; r < 3; r++) expected += levels[r] * store[before_chunk + (size_t)r * XZ_OC_FLAT_CHUNK * 2 + within * 2 + c] / 32768.0;
        double delta = fabs(pcm[i * 2 + c] - expected);
        if (delta > worst) worst = delta;
    }
    return worst;
}

static int run_overcue(char **argv) {
    static char bus_arg[] = "--bus", log_arg[] = "--log", ip_arg[] = "--unit-ip", if_arg[] = "--iface";
    char *arguments[] = {(char *)XZ_LIVE_HELPER, bus_arg, (char *)XZ_LIVE_BUS, log_arg, (char *)XZ_LIVE_LOG,
                         ip_arg, argv[4], if_arg, argv[5], NULL};
    memcpy(helper_argv, arguments, sizeof(arguments));
    if (!strcmp(argv[4], "learn")) { /* as on the unit: the Link address comes from the stock player's keep-alive */
        helper_argv[5] = arguments[7]; helper_argv[6] = arguments[8]; helper_argv[7] = NULL;
    }
    uint32_t key = (uint32_t)atoi(argv[6]);
    const char *deck_text = getenv("LIVE_DECK");
    int deck = deck_text && atoi(deck_text) == 2 ? 1 : 0; /* 0: DECK 1, 1: DECK 2 */
    read_track(argv[2]);
    mkdir(XZ_LIVE_DIR, 0755);
    copy_file(argv[3], XZ_LIVE_HELPER);
    struct xz_live_test_ops ops = {.loaded = loaded, .spawn = spawn_helper};
    xz_live_stems_test_install(&ops);
    xz_live_stems_set_wake(on_wake);
    setenv("XZ_MODS_LIVE_STEMS", "1", 1);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    assert(!xz_live_stems_start());
    WAIT((bits() & 7) == 7, 60000); /* on, helper alive, provider heard */
    double t_provider = ms();
    printf("provider heard after %.0f ms: %s\n", t_provider, status());
    /* The stand-in's own track: source player 1, the USB slot (3), rekordbox track, no prepared stems. */
    load(deck, 4, (uint8_t)(deck + 1), 3, 1, key);
    xz_live_stems_track(deck, 31, 1);
    WAIT(state_of(deck) == LS_IDLE, 5000);
    double t_ask = ms();
    assert(!xz_live_stems_ask(deck));
    WAIT(state_of(deck) == LS_LISTED || state_of(deck) == LS_RECEIVING || state_of(deck) == LS_COMPLETE, 60000);
    double t_listed = ms();
    struct xz_oc_live live;
    int listed = 0;
    for (unsigned waited = 0; waited < 500 && !listed; waited++) { listed = xz_live_stems_listed(deck, 31, &live); if (!listed) nap(); }
    assert(listed == 1);
    printf("listed after %.0f ms: codec %u, %llu frames, %u pages\n", t_listed - t_ask, live.codec, (unsigned long long)live.frames, live.page_count);
    assert(live.codec == 1 || live.codec == 4); /* OverCue: zlib pages at 96 kHz; the XZ Mods app: FLAC at 44.1 kHz */
    char error[256] = "";
    struct xz_oc_stream *s = xz_oc_stream_open_live(&live, 44100, argv[2], error, sizeof(error));
    if (!s) fprintf(stderr, "live open failed: %s\n", error);
    assert(s && s->live);
    play_track(s, aligned, 6000);
    double t_aligned = ms();
    printf("aligned after %.0f ms: the stems are %.3f deck frames from the deck's own timeline\n", t_aligned - t_ask, s->offset);
    play_track(s, ready, 6000);
    double t_ready = ms();
    const char *fail = getenv("LIVE_FAIL");
    if (fail && !strcmp(fail, "kill")) {
        /* The server goes away mid-transfer (LIVE_KILL_CMD stops it). The deck keeps its own audio at unity,
           the session turns LOST once the provider is silent, and a muted deck never plays stale or silent
           parts: where the store has nothing, the deck plays its own full mix. */
        struct xz_oc_status before; xz_oc_stream_status(s, &before);
        int32_t c0[4]; assert(!xz_live_stems_bench(deck, 0, c0));
        assert(system(getenv("LIVE_KILL_CMD")) == 0);
        double t_kill = ms();
        for (unsigned i = 0; i < 2000 && state_of(deck) != LS_LOST; i++) {
            float pcm[4096], keep[4096]; const float unity[3] = {1, 1, 1};
            deck_audio(10000 + (i % 8) * 3000, pcm); memcpy(keep, pcm, sizeof pcm);
            xz_oc_stream_mix(s, pcm, 2048, 10000 + (i % 8) * 3000, unity);
            assert(!memcmp(pcm, keep, sizeof pcm));
            nap();
        }
        assert(state_of(deck) == LS_LOST);
        double t_lost = ms();
        struct xz_oc_status after; xz_oc_stream_status(s, &after);
        /* A muted deck far ahead of what was built: the full mix, untouched (stems need their parts in RAM). */
        float pcm[4096], keep[4096]; const float mute[3] = {0, 0, 0};
        int64_t far = track_frames - 3 * 2048;
        deck_audio(far, pcm); xz_oc_stream_mix(s, pcm, 2048, far, mute);
        deck_audio(far + 2048, pcm); memcpy(keep, pcm, sizeof pcm);
        xz_oc_stream_mix(s, pcm, 2048, far + 2048, mute);
        int untouched = !memcmp(pcm, keep, sizeof pcm);
        int32_t c1[4]; assert(!xz_live_stems_bench(deck, 0, c1));
        printf("FAILCASE {\"case\":\"kill\",\"lost_after_ms\":%.0f,\"published_before\":%d,\"published_after\":%d,\"chunks_built_before\":%u,"
               "\"chunks_built_after\":%u,\"chunks\":%u,\"stream_state_after\":%d,\"muted_far_block_is_deck_audio\":%d,\"status\":%s}\n",
               t_lost - t_kill, c0[1], c1[1], before.flat_built, after.flat_built, after.flat_chunks, (int)after.state, untouched, status());
        assert(untouched || after.flat_built == after.flat_chunks);
        xz_live_stems_track(deck, 32, 0);
        xz_oc_stream_close(s);
        xz_live_stems_stop();
        pool_empty();
        printf("PASS server gone mid-transfer\n");
        return 0;
    }
    if (fail && !strcmp(fail, "change")) {
        /* The deck loads another track mid-transfer: the old stream's page wishes are over at once, the deck plays
           its own audio; then the first track comes back (a new load) and is asked for again. */
        int32_t c0[4]; assert(!xz_live_stems_bench(deck, 0, c0));
        load(deck, 4, (uint8_t)(deck + 1), 3, 1, key + 1); /* another track number */
        xz_live_stems_track(deck, 32, 1);
        double t_change = ms();
        WAIT(state_of(deck) == LS_IDLE, 5000);
        double t_idle = ms();
        for (unsigned i = 0; i < 100; i++) {
            float pcm[4096], keep[4096]; const float unity[3] = {1, 1, 1};
            deck_audio(10000 + (i % 8) * 3000, pcm); memcpy(keep, pcm, sizeof pcm);
            xz_oc_stream_mix(s, pcm, 2048, 10000 + (i % 8) * 3000, unity);
            assert(!memcmp(pcm, keep, sizeof pcm));
        }
        xz_oc_stream_close(s);
        load(deck, 4, (uint8_t)(deck + 1), 3, 1, key);
        xz_live_stems_track(deck, 33, 1);
        WAIT(state_of(deck) == LS_IDLE, 5000);
        double t_again = ms();
        assert(!xz_live_stems_ask(deck));
        WAIT(state_of(deck) == LS_LISTED || state_of(deck) == LS_RECEIVING || state_of(deck) == LS_COMPLETE, 60000);
        double t_relisted = ms();
        int again = 0;
        for (unsigned waited = 0; waited < 500 && !again; waited++) { again = xz_live_stems_listed(deck, 33, &live); if (!again) nap(); }
        assert(again == 1);
        struct xz_oc_stream *s2 = xz_oc_stream_open_live(&live, 44100, argv[2], error, sizeof(error));
        assert(s2 && s2->live);
        play_track(s2, ready, 6000);
        double t_ready2 = ms();
        printf("FAILCASE {\"case\":\"change\",\"idle_after_ms\":%.0f,\"published_before_change\":%d,\"relisted_after_ask_ms\":%.0f,"
               "\"stems_audible_after_ask_ms\":%.0f,\"status\":%s}\n",
               t_idle - t_change, c0[1], t_relisted - t_again, t_ready2 - t_again, status());
        xz_live_stems_track(deck, 34, 0);
        xz_oc_stream_close(s2);
        xz_live_stems_stop();
        pool_empty();
        printf("PASS track changed mid-transfer, then asked again\n");
        return 0;
    }
    play_track(s, complete, 12000);
    double t_complete = ms();
    struct xz_oc_flat *flat = flat_of(s);
    assert(flat && flat->frames);
    int16_t *store; size_t samples;
    write_snapshot(s, argv[7], &store, &samples);
    /* Solo and mute select whole singles: the deck must play exactly the store's singles. */
    const float drums[3] = {1, 0, 0}, no_vocal[3] = {1, 1, 0}, vocal[3] = {0, 0, 1};
    int64_t at = 3 * 44100;
    double solo = against_store(s, store, at, drums), mute = against_store(s, store, at + 44100, no_vocal),
           mixed = against_store(s, store, at + 2 * 44100, vocal);
    printf("against the store: drums solo %.6f, vocals muted %.6f, vocals solo %.6f (largest sample difference)\n", solo, mute, mixed);
    assert(solo < 0.002 && mute < 0.002 && mixed < 0.002);
    WAIT(state_of(deck) == LS_COMPLETE, 30000);
    double t_session_complete = ms();
    int32_t counts[4]; assert(!xz_live_stems_bench(deck, 0, counts));
    printf("final status: %s\n", status());
    printf("TIMES {\"provider_heard_ms\":%.0f,\"listed_ms\":%.0f,\"aligned_ms\":%.0f,\"stems_audible_ms\":%.0f,\"store_complete_ms\":%.0f,"
           "\"session_complete_ms\":%.0f,\"offset_frames\":%.3f,\"frames\":%llu,\"pages\":%u,\"pages_fetched\":%d,\"solo\":%.6f,\"mute\":%.6f,\"levels\":%.6f}\n",
           t_provider, t_listed - t_ask, t_aligned - t_ask, t_ready - t_ask, t_complete - t_ask, t_session_complete - t_ask, s->offset,
           (unsigned long long)live.frames, live.page_count, counts[3], solo, mute, mixed);
    xz_live_stems_track(deck, 32, 0);
    xz_oc_stream_close(s);
    xz_live_stems_stop();
    free(store);
    pool_empty();
    printf("PASS the XZ side against OverCue's live server: OVPC, ask, %u pages per role received, store built and written\n", live.page_count);
    return 0;
}

static int run_files(char **argv) {
    read_track(argv[3]);
    unsetenv("XZ_MODS_STEMS_FLAT");
    char error[256] = "";
    struct xz_oc_stream *s = xz_oc_stream_open(argv[2], 44100, error, sizeof(error));
    if (!s) fprintf(stderr, "open failed: %s\n", error);
    assert(s && !s->live);
    play_track(s, complete, 12000);
    printf("files: offset %.3f deck frames\n", s->offset);
    int16_t *store; size_t samples;
    write_snapshot(s, argv[4], &store, &samples);
    xz_oc_stream_close(s);
    free(store);
    pool_empty();
    printf("PASS reference store from the stem files: %zu samples\n", samples);
    return 0;
}

/* ---- both stock decks, each with its own track, against one OverCue server ----
 *   both <deck1.wav> <deck2.wav> <helper> <unit ip|learn> <iface> <key1> <key2> <snapshot1> <snapshot2>
 * LIVE_SECOND_MS: deck 2 asks this long after deck 1 (0: together). Each deck plays its own audio at unity until
 * its stems are there; both stores are written for live_overcue.py to compare with OverCue's bank files. */
static int16_t *both_track[2];
static int64_t both_frames[2];
static void both_read(int d, const char *path) {
    read_track(path); both_track[d] = track; both_frames[d] = track_frames; track = NULL;
}
static void both_audio(int d, int64_t at, float pcm[4096]) {
    for (unsigned i = 0; i < 2048; i++) for (unsigned c = 0; c < 2; c++) {
        int64_t frame = at + i;
        pcm[i * 2 + c] = frame >= 0 && frame < both_frames[d] ? (float)both_track[d][frame * 2 + c] / 32768.0f : 0.0f;
    }
}
static void both_block(int d, struct xz_oc_stream *s, unsigned attempt) {
    float pcm[4096], keep[4096]; const float unity[3] = {1, 1, 1};
    int64_t position = 10000 + (attempt % 8) * 3000; both_audio(d, position, pcm); memcpy(keep, pcm, sizeof pcm);
    for (unsigned chunk = 0; chunk < 2048; chunk += 64) xz_oc_stream_mix(s, pcm + chunk * 2, 64, position + chunk, unity);
    assert(!memcmp(pcm, keep, sizeof pcm));
}
static int run_both(char **argv) {
    static char bus_arg[] = "--bus", log_arg[] = "--log", ip_arg[] = "--unit-ip", if_arg[] = "--iface";
    char *arguments[] = {(char *)XZ_LIVE_HELPER, bus_arg, (char *)XZ_LIVE_BUS, log_arg, (char *)XZ_LIVE_LOG,
                         ip_arg, argv[5], if_arg, argv[6], NULL};
    memcpy(helper_argv, arguments, sizeof(arguments));
    if (!strcmp(argv[5], "learn")) { helper_argv[5] = arguments[7]; helper_argv[6] = arguments[8]; helper_argv[7] = NULL; }
    uint32_t key[2] = {(uint32_t)atoi(argv[7]), (uint32_t)atoi(argv[8])};
    both_read(0, argv[2]); both_read(1, argv[3]);
    const char *second = getenv("LIVE_SECOND_MS");
    double second_ms = second ? atof(second) : 0;
    mkdir(XZ_LIVE_DIR, 0755);
    copy_file(argv[4], XZ_LIVE_HELPER);
    struct xz_live_test_ops ops = {.loaded = loaded, .spawn = spawn_helper};
    xz_live_stems_test_install(&ops);
    xz_live_stems_set_wake(on_wake);
    setenv("XZ_MODS_LIVE_STEMS", "1", 1);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    assert(!xz_live_stems_start());
    WAIT((bits() & 7) == 7, 60000);
    for (int d = 0; d < 2; d++) { load(d, 4, (uint8_t)(d + 1), 3, 1, key[d]); xz_live_stems_track(d, (uint32_t)(41 + d), 1); }
    WAIT(state_of(0) == LS_IDLE && state_of(1) == LS_IDLE, 5000);
    double asked[2] = {0, 0}, listed[2] = {0, 0}, audible[2] = {0, 0}, done_at[2] = {0, 0};
    struct xz_oc_stream *s[2] = {NULL, NULL};
    double start = ms();
    assert(!xz_live_stems_ask(0)); asked[0] = ms();
    char error[256] = "";
    for (unsigned attempt = 0; attempt < 30000 && !(done_at[0] && done_at[1]); attempt++) {
        if (!asked[1] && ms() - start >= second_ms) { assert(!xz_live_stems_ask(1)); asked[1] = ms(); }
        for (int d = 0; d < 2; d++) {
            if (!asked[d]) continue;
            int32_t st = state_of(d);
            assert(st != LS_REFUSED && st != LS_ERROR && st != LS_LOST); /* never refused or dropped because the other asked */
            if (!s[d]) {
                struct xz_oc_live live;
                if (xz_live_stems_listed(d, (uint32_t)(41 + d), &live) == 1) {
                    listed[d] = ms();
                    assert(live.codec == 1 || live.codec == 4);
                    s[d] = xz_oc_stream_open_live(&live, 44100, argv[2 + d], error, sizeof error);
                    if (!s[d]) fprintf(stderr, "deck %d open failed: %s\n", d + 1, error);
                    assert(s[d]);
                }
                continue;
            }
            both_block(d, s[d], attempt);
            if (!audible[d] && ready(s[d])) audible[d] = ms();
            if (!done_at[d] && complete(s[d])) done_at[d] = ms();
        }
        nap();
    }
    assert(done_at[0] && done_at[1]);
    for (int d = 0; d < 2; d++) {
        int16_t *store; size_t samples;
        write_snapshot(s[d], argv[9 + d], &store, &samples);
        free(store);
    }
    WAIT(state_of(0) == LS_COMPLETE && state_of(1) == LS_COMPLETE, 60000);
    printf("final status: %s\n", status());
    printf("BOTH {\"second_ms\":%.0f,\"deck1\":{\"listed_ms\":%.0f,\"audible_ms\":%.0f,\"complete_ms\":%.0f,\"offset\":%.3f},"
           "\"deck2\":{\"listed_ms\":%.0f,\"audible_ms\":%.0f,\"complete_ms\":%.0f,\"offset\":%.3f}}\n", second_ms,
           listed[0] - asked[0], audible[0] - asked[0], done_at[0] - asked[0], s[0]->offset,
           listed[1] - asked[1], audible[1] - asked[1], done_at[1] - asked[1], s[1]->offset);
    for (int d = 0; d < 2; d++) { xz_live_stems_track(d, (uint32_t)(51 + d), 0); xz_oc_stream_close(s[d]); }
    xz_live_stems_stop();
    pool_empty();
    printf("PASS both decks against OverCue's live server: both listed, both complete, neither refused\n");
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc == 11 && !strcmp(argv[1], "both")) return run_both(argv);
    if (argc == 8 && !strcmp(argv[1], "overcue")) return run_overcue(argv);
    if (argc == 5 && !strcmp(argv[1], "files")) return run_files(argv);
    return 2;
}
