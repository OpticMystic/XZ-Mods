/* SPDX-License-Identifier: MIT */
/* A stem store filled from a live source against the same stems from files.
 *
 *   store <source> [lag]   the store a live stream builds, page by page, with pages published late and out of
 *                          order, is compared bit for bit with the store the same stream code builds from the
 *                          stem files. Before a part has arrived the deck gets the full mix, untouched.
 *   direct <source> <lag>  44.1 kHz stems and a whole-frame lag: the live store is compared bit for bit with
 *                          the PCM decoded straight from the stem files.
 *   over <source>          a source that ends (another track, provider's files unusable) ends the stems.
 *
 * The live source here reads the fixture's own stem files and hands out their pages when the test says they are
 * published. The whole chain with the helper and a provider is test_live_chain.c. */
#include "live_common.h"

/* ---- a live source over the fixture's files ---- */
struct fake_file { int fd; uint32_t pages; struct xz_oc_page *entry; uint8_t *published; };
struct fake {
    struct fake_file file[4];
    uint64_t frames; unsigned codec;
    pthread_t audio; /* the thread that mixes: the source must never be called from it */
    uint32_t calls, served, later, wrong_thread, reports, released, over;
    uint32_t playhead, chunks, built;
};
static uint32_t get32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void fake_open(struct fake *f, const char *source) {
    static const char *const names[4] = {"drums", "harmonics", "vocal", "full-mix"};
    char folder[4096], path[4200];
    memset(f, 0, sizeof(*f));
    assert(!xz_oc_bundle(source, folder, sizeof(folder)));
    for (unsigned r = 0; r < 4; r++) {
        unsigned char header[24];
        snprintf(path, sizeof(path), "%s/stems-sidecar-%s.s16le.pgz", folder, names[r]);
        f->file[r].fd = open(path, O_RDONLY); assert(f->file[r].fd >= 0);
        assert(pread(f->file[r].fd, header, 24, 0) == 24 && !memcmp(header, "OVPGZ00", 7));
        f->codec = (unsigned)(header[7] - '0');
        f->file[r].pages = get32(header + 12);
        f->frames = ((uint64_t)get32(header + 16) << 32 | get32(header + 20)) / 4;
        f->file[r].entry = calloc(f->file[r].pages, sizeof(struct xz_oc_page));
        f->file[r].published = calloc(f->file[r].pages, 1);
        for (uint32_t i = 0; i < f->file[r].pages; i++) {
            unsigned char raw[48];
            assert(pread(f->file[r].fd, raw, 48, 24 + (off_t)i * 48) == 48);
            f->file[r].entry[i].offset = (uint64_t)get32(raw) << 32 | get32(raw + 4);
            f->file[r].entry[i].compressed = get32(raw + 8); f->file[r].entry[i].bytes = get32(raw + 12);
            memcpy(f->file[r].entry[i].sha, raw + 16, 32);
        }
    }
    f->audio = pthread_self();
}
static void fake_close(struct fake *f) {
    for (unsigned r = 0; r < 4; r++) { close(f->file[r].fd); free(f->file[r].entry); free(f->file[r].published); }
}
static void publish(struct fake *f, unsigned role, uint32_t page) {
    if (page < f->file[role].pages) __atomic_store_n(&f->file[role].published[page], 1, __ATOMIC_RELEASE);
}
static void publish_all(struct fake *f, unsigned role) { for (uint32_t p = 0; p < f->file[role].pages; p++) publish(f, role, p); }
static int fake_have(void *context, unsigned role, uint32_t first, uint32_t count) {
    struct fake *f = context;
    if (pthread_equal(pthread_self(), f->audio)) __atomic_fetch_add(&f->wrong_thread, 1, __ATOMIC_RELAXED);
    for (uint32_t p = first; p < first + count; p++)
        if (p >= f->file[role].pages || !__atomic_load_n(&f->file[role].published[p], __ATOMIC_ACQUIRE)) return 0;
    return 1;
}
static int fake_page(void *context, unsigned role, uint32_t index, struct xz_oc_page *entry, unsigned char *compressed, uint32_t capacity) {
    struct fake *f = context;
    __atomic_fetch_add(&f->calls, 1, __ATOMIC_RELAXED);
    if (pthread_equal(pthread_self(), f->audio)) __atomic_fetch_add(&f->wrong_thread, 1, __ATOMIC_RELAXED);
    if (__atomic_load_n(&f->over, __ATOMIC_ACQUIRE)) return -1;
    if (!fake_have(context, role, index, 1)) { __atomic_fetch_add(&f->later, 1, __ATOMIC_RELAXED); return 1; }
    *entry = f->file[role].entry[index];
    assert(entry->compressed <= capacity);
    assert(pread(f->file[role].fd, compressed, entry->compressed, (off_t)entry->offset) == (ssize_t)entry->compressed);
    __atomic_fetch_add(&f->served, 1, __ATOMIC_RELAXED);
    return 0;
}
static void fake_report(void *context, uint32_t playhead, uint32_t chunks, uint32_t built) {
    struct fake *f = context;
    __atomic_store_n(&f->playhead, playhead, __ATOMIC_RELAXED); __atomic_store_n(&f->chunks, chunks, __ATOMIC_RELAXED);
    __atomic_store_n(&f->built, built, __ATOMIC_RELAXED); __atomic_fetch_add(&f->reports, 1, __ATOMIC_RELAXED);
}
static void fake_release(void *context) { struct fake *f = context; __atomic_fetch_add(&f->released, 1, __ATOMIC_RELAXED); }
/* A counter of the source as the test reads it while the stream's worker may still be counting. */
static uint32_t seen(const uint32_t *counter) { return __atomic_load_n(counter, __ATOMIC_RELAXED); }
static const struct xz_oc_page_source fake_source = {fake_page, fake_have, fake_report, fake_release, NULL, NULL, NULL};
static struct xz_oc_stream *live_open(struct fake *f, const char *source) {
    char error[256] = "";
    struct xz_oc_live live = {f->frames, f->codec, f->file[0].pages, &fake_source, f, 0};
    struct xz_oc_stream *s = xz_oc_stream_open_live(&live, 44100, source, error, sizeof(error));
    if (!s) fprintf(stderr, "live open failed: %s\n", error);
    assert(s && s->live && !s->window_block && !s->window[0].pcm[0] && !strcmp(xz_oc_stream_format(s), "LIVE 3"));
    return s;
}

static void store(const char *source) {
    unsetenv("XZ_MODS_STEMS_FLAT");
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    /* The reference: the store the stream builds from the stem files. */
    struct xz_oc_stream *filed = xz_oc_stream_open(source, 44100, error, sizeof(error)); assert(filed && !filed->live);
    play(filed, &assets, complete, 600);
    size_t samples = 0, live_samples = 0; double offset = filed->offset;
    int16_t *expected = snapshot(filed, &samples);
    uint32_t chunks = filed->flat->chunks;
    xz_oc_stream_close(filed); pool_empty();

    struct fake fake; fake_open(&fake, source);
    struct xz_oc_stream *s = live_open(&fake, source);
    struct xz_oc_status status; float pcm[4096], before[4096]; const float mute[3] = {0, 0, 0};
    /* Nothing has arrived: stems muted, and the deck still plays its own audio, bit for bit. */
    for (unsigned i = 0; i < 5; i++) {
        native(&assets, 20000 + i * 2048, pcm); memcpy(before, pcm, sizeof(pcm));
        size_t mixed = xz_oc_stream_mix(s, pcm, 2048, 20000 + i * 2048, mute);
        if (mixed || memcmp(pcm, before, sizeof(pcm)))
            printf("block %u: mixed %zu, capture state %d, stream state %d, served %u\n", i, mixed, s->capture_state, s->state, seen(&fake.served));
        assert(!mixed && !memcmp(pcm, before, sizeof(pcm)));
        nap();
    }
    xz_oc_stream_status(s, &status);
    assert(status.state == XZ_OC_ALIGNING && !status.flat_chunks && !aligned(s));
    /* The full mix arrives: the timeline aligns, exactly as from the file. No single has arrived: full mix. */
    publish_all(&fake, 3);
    play(s, &assets, aligned, 600);
    assert(fabs(s->offset - offset) < 1e-9);
    for (unsigned waited = 0; waited < 100 && !flat_of(s); waited++) nap();
    assert(flat_of(s) && flat_of(s)->chunks == chunks && !built_of(s));
    assert(full_mix(s, &assets, 30000));
    xz_oc_stream_status(s, &status);
    assert(status.state == XZ_OC_BUFFERING && status.starvation == XZ_OC_STARVE_UNITY);
    /* Singles arrive for the first pages, the vocal last: nothing is built until all three are there. */
    const uint32_t first_pages = 14; /* 4.8 s at 96 kHz */
    for (uint32_t p = 0; p < first_pages; p++) { publish(&fake, 0, p); publish(&fake, 1, p); }
    for (unsigned waited = 0; waited < 15; waited++) nap();
    assert(!built_of(s) && full_mix(s, &assets, 30000));
    for (uint32_t p = first_pages; p-- > 0;) { publish(&fake, 2, p); nap(); } /* out of order */
    /* Exactly the chunks whose stem frames lie inside those pages get built; the rest waits. */
    uint32_t early = 0;
    for (uint32_t c = 0; c < chunks; c++) {
        int64_t low; size_t count; xz_oc_flat_chunk_span(flat_of(s), c, &low, &count);
        early += low + (int64_t)count <= (int64_t)first_pages * (XZ_OC_PAGE / 4);
    }
    assert(early >= 12 && early < chunks); /* enough for four seconds ahead of the track's start */
    for (unsigned waited = 0; waited < 400 && built_of(s) < early; waited++) nap();
    for (unsigned waited = 0; waited < 10; waited++) nap();
    assert(built_of(s) == early);
    native(&assets, 2000, pcm); xz_oc_stream_mix(s, pcm, 2048, 2000, mute);
    native(&assets, 4048, pcm);
    assert(xz_oc_stream_mix(s, pcm, 2048, 4048, mute) == 2048);
    for (unsigned i = 0; i < 4096; i++) assert(pcm[i] == 0); /* all three stems muted: silence, from the store */
    const float drums[3] = {1, 0, 0};
    native(&assets, 6096, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, 6096, drums) == 2048);
    native(&assets, 8144, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, 8144, drums) == 2048);
    printf("stems from a live store with %u of %u chunks built: rms distance %.5f\n", built_of(s), chunks, distance(&assets, 8144, pcm, 1));
    assert(distance(&assets, 8144, pcm, 1) < 0.006);
    /* A jump to a part that has not arrived: the full mix at once, and the worker says which page it waits on. */
    int64_t far = (int64_t)(early + 2) * XZ_OC_FLAT_CHUNK + 1000;
    assert(full_mix(s, &assets, far));
    for (unsigned waited = 0; waited < 50; waited++) { native(&assets, far, pcm); xz_oc_stream_mix(s, pcm, 2048, far, mute); nap(); }
    uint32_t want = (uint32_t)(((double)far + offset) * assets.sample_rate / 44100 * 4 / XZ_OC_PAGE);
    assert(__atomic_load_n(&fake.playhead, __ATOMIC_RELAXED) == want || __atomic_load_n(&fake.playhead, __ATOMIC_RELAXED) == want + 1);
    xz_oc_stream_status(s, &status);
    assert(status.state == XZ_OC_BUFFERING && status.flat_built == early);
    /* Back inside the built part with a full four seconds ahead: stems again. */
    native(&assets, 2000, pcm); xz_oc_stream_mix(s, pcm, 2048, 2000, mute);
    native(&assets, 4048, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, 4048, mute) == 2048);
    for (unsigned i = 0; i < 4096; i++) assert(pcm[i] == 0);
    /* Close to the edge of the built part less than four seconds lie ahead: the stems stay while the block is
       built (no flapping), and a fresh entry there is refused. */
    assert(full_mix(s, &assets, far));
    assert(full_mix(s, &assets, (int64_t)early * XZ_OC_FLAT_CHUNK - 40000)); /* built, but less than a second ahead of it is */
    /* The rest arrives last page first. */
    for (unsigned r = 0; r < 3; r++) for (uint32_t p = fake.file[r].pages; p-- > first_pages;) { publish(&fake, r, p); if (!(p % 4)) nap(); }
    play(s, &assets, complete, 800);
    int16_t *built = snapshot(s, &live_samples);
    assert(live_samples == samples && fabs(s->offset - offset) < 1e-9);
    size_t differing = 0;
    for (size_t i = 0; i < samples; i++) differing += built[i] != expected[i];
    printf("live store against the store from files: %zu samples, %zu differ\n", samples, differing);
    assert(!differing && !memcmp(built, expected, samples * sizeof(int16_t)));
    /* Whole: everything plays with stems, wherever the deck goes. */
    native(&assets, far, pcm); xz_oc_stream_mix(s, pcm, 2048, far, drums);
    native(&assets, far + 2048, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, far + 2048, drums) == 2048 && distance(&assets, far + 2048, pcm, 1) < 0.006);
    xz_oc_stream_status(s, &status);
    assert(status.state == XZ_OC_READY && status.stems_whole && !status.waiting_ram);
    assert(xz_oc_stream_ram_bytes(s) == (size_t)status.store_held * XZ_STEM_EXTENT_BYTES);
    /* The source was only ever called from the stream's worker, and was told the store's progress. */
    assert(!seen(&fake.wrong_thread) && seen(&fake.reports) && seen(&fake.chunks) == chunks && seen(&fake.built) == chunks);
    assert(seen(&fake.served) >= 3u * fake.file[0].pages && !seen(&fake.released));
    printf("pages served %u, asked too early %u, reports %u\n", seen(&fake.served), seen(&fake.later), seen(&fake.reports));
    /* A stick that goes means nothing to a live stream. */
    xz_oc_stream_close(s);
    assert(fake.released == 1);
    free(built); free(expected); fake_close(&fake); xz_oc_close(&assets);
    pool_empty();
    puts("PASS live store: bit for bit the store from files; full mix until a part has arrived; stems only with four seconds built ahead");
}

/* 44.1 kHz stems, a whole-frame lag: the store is a plain copy, so it must equal the files' own PCM. */
static void direct(const char *source) {
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)) && assets.sample_rate == 44100);
    struct fake fake; fake_open(&fake, source); assert(fake.codec == 4);
    struct xz_oc_stream *s = live_open(&fake, source);
    publish_all(&fake, 3);
    /* Every second page first, then the others. */
    for (unsigned r = 0; r < 3; r++) for (uint32_t p = 0; p < fake.file[r].pages; p += 2) publish(&fake, r, p);
    play(s, &assets, aligned, 600);
    for (unsigned r = 0; r < 3; r++) for (uint32_t p = 1; p < fake.file[r].pages; p += 2) { publish(&fake, r, p); nap(); }
    play(s, &assets, complete, 800);
    assert(flat_of(s)->direct && flat_of(s)->direct_shift == (int64_t)lag);
    size_t samples = 0, differing = 0, at = 0;
    int16_t *built = snapshot(s, &samples), *raw = malloc(XZ_OC_FLAT_CHUNK * 2 * sizeof(int16_t)); assert(raw);
    for (uint32_t c = 0; c < flat_of(s)->chunks; c++) {
        uint64_t begin = (uint64_t)c * XZ_OC_FLAT_CHUNK, end = begin + XZ_OC_FLAT_CHUNK; if (end > flat_of(s)->frames) end = flat_of(s)->frames;
        for (unsigned r = 0; r < 3; r++) {
            assert(!xz_oc_read(&assets.role[r], (int64_t)begin + (int64_t)lag, (size_t)(end - begin), raw));
            for (size_t i = 0; i < (end - begin) * 2; i++) differing += built[at + i] != raw[i];
            at += (end - begin) * 2;
        }
    }
    printf("live store against the files' PCM (44.1 kHz, copy): %zu samples, %zu differ\n", samples, differing);
    assert(at == samples && !differing && !seen(&fake.wrong_thread));
    xz_oc_stream_close(s); free(built); free(raw); fake_close(&fake); xz_oc_close(&assets);
    pool_empty();
    puts("PASS live store, 44.1 kHz FLAC pages: bit for bit the PCM of the stem files");
}

static void over(const char *source) {
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    struct fake fake; fake_open(&fake, source);
    struct xz_oc_stream *s = live_open(&fake, source);
    for (unsigned r = 0; r < 4; r++) publish_all(&fake, r);
    play(s, &assets, complete, 800);
    float pcm[4096]; const float mute[3] = {0, 0, 0}; struct xz_oc_status status;
    native(&assets, 20000, pcm); xz_oc_stream_mix(s, pcm, 2048, 20000, mute);
    native(&assets, 22048, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, 22048, mute) == 2048);
    /* A whole store keeps playing when the source ends: nothing more is asked of it. */
    __atomic_store_n(&fake.over, 1, __ATOMIC_RELEASE);
    for (unsigned waited = 0; waited < 20; waited++) nap();
    xz_oc_stream_status(s, &status); assert(status.state == XZ_OC_READY);
    native(&assets, 24096, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, 24096, mute) == 2048);
    for (unsigned i = 0; i < 4096; i++) assert(pcm[i] == 0);
    xz_oc_stream_close(s); assert(fake.released == 1); pool_empty();
    /* A source that ends while the store is being fed: the stems end, the deck plays the full mix. */
    struct fake second; fake_open(&second, source);
    s = live_open(&second, source);
    publish_all(&second, 3);
    for (unsigned r = 0; r < 3; r++) for (uint32_t p = 0; p < 6; p++) publish(&second, r, p);
    play(s, &assets, aligned, 600);
    for (unsigned waited = 0; waited < 200 && built_of(s) < 3; waited++) nap();
    for (unsigned r = 0; r < 3; r++) publish_all(&second, r);
    __atomic_store_n(&second.over, 1, __ATOMIC_RELEASE);
    for (unsigned waited = 0; waited < 400; waited++) { xz_oc_stream_status(s, &status); if (status.state == XZ_OC_ERROR) break; nap(); }
    assert(status.state == XZ_OC_ERROR);
    assert(full_mix(s, &assets, 20000));
    for (unsigned waited = 0; waited < 100 && xz_oc_stream_ram_bytes(s); waited++) nap();
    assert(!xz_oc_stream_ram_bytes(s)); /* every segment went back to the pool */
    /* A description that does not hold is refused, and its context released. */
    struct xz_oc_live bad = {second.frames, 2, second.file[0].pages, &fake_source, &second, 0};
    assert(!xz_oc_stream_open_live(&bad, 44100, source, error, sizeof(error)) && second.released == 1);
    bad.codec = second.codec; bad.page_count++;
    assert(!xz_oc_stream_open_live(&bad, 44100, source, error, sizeof(error)) && second.released == 2);
    xz_oc_stream_close(s); assert(second.released == 3);
    fake_close(&fake); fake_close(&second); xz_oc_close(&assets);
    pool_empty();
    puts("PASS live source that ends: a whole store plays on, an unfinished one ends the stems and frees the pool");
}

/* The deck's audio as a 44.1 kHz WAV file (the full mix at 1.5 times its level, `lag` + shift deck frames late): the
   track file a paused deck lines up from. */
static uint64_t write_deck_file(const char *path, struct xz_oc_assets *a, double shift) {
    uint64_t frames = (uint64_t)((double)a->frames * 44100 / a->sample_rate) - 6000;
    FILE *f = fopen(path, "wb"); assert(f);
    unsigned char header[44] = "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x44\xac\0\0\x10\xb1\x02\0\x04\0\x10\0data";
    uint32_t data = (uint32_t)(frames * 4), riff = data + 36;
    for (unsigned i = 0; i < 4; i++) { header[4 + i] = (unsigned char)(riff >> (8 * i)); header[40 + i] = (unsigned char)(data >> (8 * i)); }
    assert(fwrite(header, 1, 44, f) == 44);
    double saved = lag; lag += shift;
    float pcm[4096]; int16_t out[4096];
    for (uint64_t at = 0; at < frames; at += 2048) {
        native(a, (int64_t)at, pcm);
        size_t n = frames - at < 2048 ? (size_t)(frames - at) : 2048;
        for (size_t i = 0; i < n * 2; i++) { double v = pcm[i] * 32768.0; out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrint(v)); }
        assert(fwrite(out, 4, n, f) == n);
    }
    lag = saved;
    fclose(f);
    return frames;
}

/* A deck cued and paused while the transfer completes (2026-11-27): the stems line up from the track file and the
   whole store is built with no deck audio at all; the first block after PLAY plays stems; the playing deck then
   checks the file's offset. A file shifted against what the deck plays is caught and lined up again from the deck. */
static void paused(const char *source) {
    unsetenv("XZ_MODS_STEMS_FLAT");
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    /* What the playing path finds for this deck audio. */
    struct xz_oc_stream *filed = xz_oc_stream_open(source, 44100, error, sizeof(error)); assert(filed);
    play(filed, &assets, aligned, 600);
    double playing = filed->offset;
    xz_oc_stream_close(filed); pool_empty();
    const float mute[3] = {0, 0, 0}, unity[3] = {1, 1, 1};
    /* Round 0: the file is what the deck plays. Round 1: shifted 5 frames, nothing tells it: caught after PLAY.
       Round 2: the stock reader's track is 1152 frames longer at its start (an MP3 info frame decoded as silence):
       the length difference says so, and the file is read that much later. */
    for (unsigned round = 0; round < 3; round++) {
        double shift = round == 1 ? 5.0 : round == 2 ? 1152.0 : 0.0;
        char deck_file[] = "/tmp/xz-paused-XXXXXX";
        int fd = mkstemp(deck_file); assert(fd >= 0); close(fd);
        uint64_t frames = write_deck_file(deck_file, &assets, shift);
        struct fake fake; fake_open(&fake, source);
        for (unsigned r = 0; r < 4; r++) publish_all(&fake, r);
        char err[256] = "";
        struct xz_oc_live live = {fake.frames, fake.codec, fake.file[0].pages, &fake_source, &fake, round == 2 ? frames + 1152 : frames};
        struct xz_oc_stream *s = xz_oc_stream_open_live(&live, 44100, deck_file, err, sizeof(err)); assert(s);
        /* Paused: the audio thread never mixes. Lined up and the whole store built anyway. */
        unsigned waited = 0;
        for (; waited < 3000 && !complete(s); waited++) nap();
        struct xz_oc_status status; xz_oc_stream_status(s, &status);
        printf("paused deck (file shifted %.0f): aligned from %d at %.3f frames (playing path %.3f) after %.1f s, store %u/%u\n",
               shift, status.aligned_from, s->offset, playing, waited * 0.02, status.flat_built, status.flat_chunks);
        assert(complete(s) && aligned(s) && status.aligned_from == XZ_OC_ALIGNED_FILE);
        assert(fabs(s->offset - (lag + (round == 1 ? shift : 0))) < 0.05);
        if (round != 1) assert(fabs(s->offset - playing) < 0.05); /* the same offset as the playing deck finds */
        /* PLAY with the vocals muted: the first full block after the 128-frame ramp is from the store. */
        float pcm[4096];
        int64_t position = 50000;
        native(&assets, position, pcm); xz_oc_stream_mix(s, pcm, 2048, position, mute);
        position += 2048; native(&assets, position, pcm);
        size_t mixed = xz_oc_stream_mix(s, pcm, 2048, position, mute);
        assert(mixed == 2048);
        if (round != 1) for (unsigned i = 0; i < 4096; i++) assert(pcm[i] == 0); /* all stems muted: silence */
        /* Playing on: the deck's own audio checks the file's offset. */
        for (unsigned i = 0; i < 300; i++) {
            position += 2048; native(&assets, position, pcm); xz_oc_stream_mix(s, pcm, 2048, position, unity);
            nap();
            xz_oc_stream_status(s, &status);
            if (status.aligned_from == XZ_OC_ALIGNED_FILE_CHECKED || status.aligned_from == XZ_OC_ALIGNED_FILE_CORRECTED) break;
        }
        printf("  after PLAY: aligned from %d, checked at %.3f frames\n", status.aligned_from, status.checked_offset);
        if (round != 1) {
            assert(status.aligned_from == XZ_OC_ALIGNED_FILE_CHECKED && fabs(status.checked_offset - s->offset) <= 0.25);
        } else {
            /* Caught: the store was given up and the playing deck lines the stems up again, at its own offset. */
            assert(fabs(status.checked_offset - lag) < 0.3);
            play(s, &assets, complete, 1500);
            xz_oc_stream_status(s, &status);
            printf("  lined up again from the playing deck: %.3f frames (aligned from %d), store %u/%u\n", s->offset,
                   status.aligned_from, status.flat_built, status.flat_chunks);
            assert(status.aligned_from == XZ_OC_ALIGNED_FILE_CORRECTED && fabs(s->offset - lag) < 0.05 && complete(s));
            native(&assets, 30000, pcm); xz_oc_stream_mix(s, pcm, 2048, 30000, mute);
            native(&assets, 32048, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, 32048, mute) == 2048);
            for (unsigned i = 0; i < 4096; i++) assert(pcm[i] == 0);
        }
        assert(!seen(&fake.wrong_thread));
        xz_oc_stream_close(s); fake_close(&fake); unlink(deck_file);
        pool_empty();
    }
    xz_oc_close(&assets);
    puts("PASS paused deck: lined up from the track file, whole store built before PLAY, stems at the first block, the playing deck's check confirms or corrects");
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc == 3 && !strcmp(argv[1], "paused")) { paused(argv[2]); return 0; }
    if (argc >= 3 && !strcmp(argv[1], "store")) { if (argc == 4) lag = atof(argv[3]); store(argv[2]); return 0; }
    if (argc == 4 && !strcmp(argv[1], "direct")) { lag = atof(argv[3]); direct(argv[2]); return 0; }
    if (argc == 3 && !strcmp(argv[1], "over")) { over(argv[2]); return 0; }
    return 2;
}
