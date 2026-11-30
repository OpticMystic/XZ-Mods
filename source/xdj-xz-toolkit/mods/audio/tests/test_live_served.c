/* SPDX-License-Identifier: MIT */
/* The XZ side against the XZ Mods app's own live stems server (live_served.py runs the server from the app's
 * source tree, with a stand-in unit that serves a synthetic stick):
 *
 *   served <track.wav> <helper binary> <helper control port> <track number> <snapshot file>
 *
 * The deck "plays" the track itself: the 44.1 kHz WAV the stand-in unit serves. The real helper asks the app's
 * server, which fetches that file from the stand-in unit, separates it and serves FLAC pages at 44.1 kHz. The
 * deck plays its own audio until stems are there, the stream aligns on the full mix it is sent, and the store
 * it ends with is written to the snapshot file. live_served.py compares that with the stems in the server's
 * cache: the deck and the stems share one timeline, so the store must be those stems, sample for sample. */
#include "live_common.h"
#include "live_player_host.h"

static int16_t *track;
static int64_t track_frames;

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
/* Plays unity blocks through the stream, as a deck with its stem controls untouched, until `done`. */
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

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 7 || strcmp(argv[1], "served")) return 2;
    static char unit[] = "127.0.0.1";
    char *arguments[] = {(char *)XZ_LIVE_HELPER, (char *)"--bus", (char *)XZ_LIVE_BUS, (char *)"--log", (char *)XZ_LIVE_LOG,
                         (char *)"--unit-ip", unit, (char *)"--control-port", argv[4], NULL};
    memcpy(helper_argv, arguments, sizeof(arguments));
    uint32_t key = (uint32_t)atoi(argv[5]);
    read_track(argv[2]);
    mkdir(XZ_LIVE_DIR, 0755);
    copy_file(argv[3], XZ_LIVE_HELPER);
    struct xz_live_test_ops ops = {.loaded = loaded, .spawn = spawn_helper};
    xz_live_stems_test_install(&ops);
    xz_live_stems_set_wake(on_wake);
    setenv("XZ_MODS_LIVE_STEMS", "1", 1);
    assert(!xz_live_stems_start());
    WAIT((bits() & 7) == 7, 10000);
    WAIT(status_has("\"name\":\"XZ Mods Stems\",\"device\":40"), 5000);
    /* A track from the stick in slot 3, without prepared stems. */
    load(0, 4, 1, 3, 1, key);
    xz_live_stems_track(0, 31, 1);
    WAIT(state_of(0) == LS_IDLE, 3000);
    assert(!xz_live_stems_ask(0));
    struct xz_oc_live live;
    WAIT(state_of(0) == LS_LISTED || state_of(0) == LS_RECEIVING || state_of(0) == LS_COMPLETE, 20000);
    int listed = 0; /* a one-time answer: asked once per look, not through WAIT, which looks twice */
    for (unsigned waited = 0; waited < 150 && !listed; waited++) { listed = xz_live_stems_listed(0, 31, &live); if (!listed) nap(); }
    assert(listed == 1);
    assert(live.codec == 4 && live.frames == (uint64_t)track_frames); /* FLAC pages at 44.1 kHz, the track's own length */
    char error[256] = "";
    struct xz_oc_stream *s = xz_oc_stream_open_live(&live, 44100, argv[2], error, sizeof(error));
    if (!s) fprintf(stderr, "live open failed: %s\n", error);
    assert(s && s->live);
    play_track(s, aligned, 1500);
    printf("aligned: the stems are %.3f frames from the deck's own timeline\n", s->offset);
    assert(fabs(s->offset) < 1e-6); /* one file, one decoder: no shift */
    play_track(s, complete, 3000);
    struct xz_oc_flat *flat = flat_of(s);
    assert(flat && flat->direct && flat->direct_shift == 0 && flat->frames == (uint64_t)track_frames);
    size_t samples = 0;
    int16_t *store = snapshot(s, &samples);
    assert(samples == (size_t)track_frames * 2 * 3);
    int out = open(argv[6], O_CREAT | O_TRUNC | O_WRONLY, 0600); assert(out >= 0);
    assert(write(out, store, samples * sizeof(int16_t)) == (ssize_t)(samples * sizeof(int16_t)));
    close(out);
    /* With the drums alone the deck gets the store's drums: what was fetched is what plays. */
    float pcm[4096]; const float drums[3] = {1, 0, 0};
    int64_t at = 40000;
    deck_audio(at, pcm); xz_oc_stream_mix(s, pcm, 2048, at, drums);
    deck_audio(at + 2048, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, at + 2048, drums) == 2048);
    double worst = 0;
    for (unsigned i = 160; i < 2048; i++) for (unsigned c = 0; c < 2; c++) {
        size_t frame = (size_t)(at + 2048 + i);
        size_t chunk = frame / XZ_OC_FLAT_CHUNK, within = frame % XZ_OC_FLAT_CHUNK;
        /* snapshot layout: chunk after chunk, in each the three singles one after the other */
        size_t before_chunk = chunk * XZ_OC_FLAT_CHUNK * 2 * 3;
        double expected = store[before_chunk + within * 2 + c] / 32768.0, delta = fabs(pcm[i * 2 + c] - expected);
        if (delta > worst) worst = delta;
    }
    printf("drums alone against the store's drums: largest difference %.6f\n", worst);
    assert(worst < 0.002);
    WAIT(state_of(0) == LS_COMPLETE, 8000);
    int32_t counts[4]; assert(!xz_live_stems_bench(0, 0, counts) && counts[1] == (int32_t)live.page_count && counts[2] == counts[1]);
    printf("pages fetched by the player %d (%u pages in each of four files)\n", counts[3], live.page_count);
    xz_live_stems_track(0, 32, 0);
    xz_oc_stream_close(s);
    xz_live_stems_stop();
    free(store); free(track);
    pool_empty();
    printf("PASS the XZ side against the app's server: %lld frames aligned at 0, store written\n", (long long)track_frames);
    return 0;
}
