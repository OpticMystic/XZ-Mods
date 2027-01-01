/* SPDX-License-Identifier: MIT */
/* A jump to a part whose stems are not decoded yet (docs/STOCK-PARITY.md U-T4), on a deck of 1/2 and, with a second argument
 * ("34"), on one of 3/4: the same is heard on both.
 *
 * A model of the deck's audio path: the real mixer, stream worker, store and pool, a deck reader that plays a track
 * made of three stems, and a stem decoder on a stick this test can stall. The full mix is the exact sum of its three
 * stems at every frame, so the output for any stem levels is known sample for sample.
 *
 * One case per process; verify_stem_jump.py runs all of them. */
#include "../overcue_stream.c"
#include "../stem_pool.c"
#include <assert.h>
#include <stdio.h>

#define RATE 44100
#define BLOCK 64
#define TRACK (RATE * 60)
#define SCALE (1.0 / 32768.0)

static int16_t stem_at(unsigned r, int64_t n, unsigned c) {
    if (n < 0 || n >= TRACK) return 0;
    uint32_t x = (uint32_t)n * 2654435761u + (r * 2u + c) * 2246822519u;
    x ^= x >> 16; x *= 2246822519u; x ^= x >> 13;
    return (int16_t)((int)(x % 12001u) - 6000 + (r == 2 ? 3000 : 0));
}
static int16_t mix_at(int64_t n, unsigned c) { return (int16_t)(stem_at(0, n, c) + stem_at(1, n, c) + stem_at(2, n, c)); }

static struct xz_oc_assets *assets_now;
static int stalled;        /* atomic: the stick gives no stem frame from stall_from on */
static int64_t stall_from; /* atomic */
uint32_t xz_oc_usb_waiting;
float xz_oc_mix_gain(const struct xz_oc_assets *a, unsigned m) { (void)a; (void)m; return 1; }
int xz_oc_hold(struct xz_oc_file *f, const struct xz_oc_room *room, int64_t frame, uint32_t most, int read) { (void)f; (void)room; (void)frame; (void)most; (void)read; return 0; }
void xz_oc_hold_over(struct xz_oc_file *f) { (void)f; }
uint32_t xz_oc_hold_need(const struct xz_oc_file *f) { (void)f; return 0; }
uint32_t xz_oc_hold_have(const struct xz_oc_file *f) { (void)f; return 0; }
int xz_oc_hold_whole(const struct xz_oc_file *f) { (void)f; return 0; }
int xz_oc_near(struct xz_oc_file *f, int64_t frame, uint32_t most, int read) { (void)f; (void)frame; (void)most; (void)read; return 0; }
void xz_oc_near_over(struct xz_oc_file *f) { (void)f; }
int xz_oc_hold_has(const struct xz_oc_file *f, int64_t first, size_t frames) { (void)f; (void)first; (void)frames; return 0; }
struct xz_oc_file *xz_oc_mix_file(struct xz_oc_assets *a, unsigned m) { return m == 1 ? &a->role[0] : m == 2 ? &a->role[1] : m == 4 ? &a->role[2] : NULL; }
void xz_oc_ask(struct xz_oc_file *f,int64_t first,size_t n){(void)f;(void)first;(void)n;}
int xz_oc_read(struct xz_oc_file *f, int64_t first, size_t n, int16_t *out) {
    int full = f == &assets_now->reference;
    unsigned r = full ? 0 : (unsigned)(f - assets_now->role);
    while (!full && __atomic_load_n(&stalled, __ATOMIC_ACQUIRE) && first + (int64_t)n > __atomic_load_n(&stall_from, __ATOMIC_ACQUIRE)) {
        struct timespec t = {0, 1000000}; nanosleep(&t, NULL);
    }
    for (size_t i = 0; i < n; i++) for (unsigned c = 0; c < 2; c++)
        out[i * 2 + c] = full ? mix_at(first + (int64_t)i, c) : stem_at(r, first + (int64_t)i, c);
    return 0;
}
int xz_oc_source_check(struct xz_oc_assets *a, const char *p) { (void)a; (void)p; return 1; }
void xz_oc_source_check_stop(struct xz_oc_assets *a) { (void)a; }
int xz_oc_open_with(const char *p, struct xz_oc_assets *a, char *e, size_t n, const struct xz_oc_open_options *o) { (void)o; (void)p; (void)a; (void)e; (void)n; abort(); }
int xz_oc_bundle(const char *p, char *e, size_t n) { (void)p; (void)e; (void)n; abort(); }
void xz_oc_close(struct xz_oc_assets *a) { (void)a; }
int xz_oc_assets_pin_supported(void) { return 0; }
int xz_oc_assets_pin_polled(struct xz_oc_assets *a, int (*poll)(void *), void *context) { (void)a; (void)poll; (void)context; return 1; }
void xz_oc_assets_release_audio(struct xz_oc_assets *a) { (void)a; }
size_t xz_oc_assets_ram_bytes(const struct xz_oc_assets *a) { (void)a; return 0; }
struct xz_foreign_stems *xz_foreign_open(const char *p, char *e, size_t n) { (void)p; (void)e; (void)n; abort(); }
void xz_foreign_close(struct xz_foreign_stems *f) { (void)f; }
void xz_foreign_release_audio(struct xz_foreign_stems *f) { (void)f; }
unsigned xz_foreign_stem_count(const struct xz_foreign_stems *f) { (void)f; abort(); }
uint32_t xz_foreign_rate(const struct xz_foreign_stems *f) { (void)f; abort(); }
uint64_t xz_foreign_frames(const struct xz_foreign_stems *f) { (void)f; abort(); }
enum xz_foreign_format xz_foreign_format(const struct xz_foreign_stems *f) { (void)f; abort(); }
int xz_foreign_read(struct xz_foreign_stems *f, unsigned m, int64_t p, size_t n, float *b) { (void)f; (void)m; (void)p; (void)n; (void)b; abort(); }
int xz_foreign_reference(struct xz_foreign_stems *f, int64_t p, size_t n, float *b) { (void)f; (void)p; (void)n; (void)b; abort(); }

#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __func__, __LINE__, #x); exit(1); } } while (0)
static void nap(void) { struct timespec t = {0, 1000000}; nanosleep(&t, NULL); }
static const float unity[3] = {1, 1, 1}, no_vocals[3] = {1, 1, 0}, only_drums[3] = {1, 0, 0}, no_drums[3] = {0, 1, 1}, half_vocals[3] = {1, 1, .5f};

static int owned; /* the deck is one of 3/4 */
/* A deck whose stems have just lined up. store: with the RAM store, as on the unit; else windows only. */
static void deck_open(struct xz_oc_stream *s, int store) {
    memset(s, 0, sizeof *s);
    s->rate = s->source_rate = RATE; s->role_count = 3; s->scale = 1; s->capture_state = 3; s->state = XZ_OC_READY;
    s->published = s->loop_published = -1; s->loop_start = -1; s->last_position = -1; s->flat_policy = store;
    s->assets.frames = TRACK; s->assets.sample_rate = RATE;
    s->owned = s->store_coming = owned; /* there is room for its store */
    const float one = 1; for (unsigned r = 0; r < 4; r++) memcpy(&s->previous_levels[r], &one, 4);
    publish_alignment(s);
    assets_now = &s->assets;
}
/* Starts the worker with the deck's own audio at `at` captured, so it lines the stems up itself. */
static void deck_start(struct xz_oc_stream *s, int64_t at) {
    s->capture_state = 2; capture_whole(&s->capture, at, CAPTURE); s->previous_position = at - 20000; s->confirmations = 1;
    for (unsigned i = 0; i < CAPTURE; i++) for (unsigned c = 0; c < 2; c++) s->capture.pcm[i * 2 + c] = (float)(mix_at(at + i, c) * SCALE);
    s->desired = at; s->running = 1;
    EXPECT(!pthread_create(&s->worker, NULL, stream_worker, s));
    for (int i = 0; i < 20000 && __atomic_load_n(&s->capture_state, __ATOMIC_ACQUIRE) != 3; i++) nap();
    EXPECT(__atomic_load_n(&s->capture_state, __ATOMIC_ACQUIRE) == 3);
    EXPECT(fabs(stream_offset(s)) < 1e-9 && fabs(stream_scale(s) - 1) < 1e-6);
}
static void deck_stop(struct xz_oc_stream *s) {
    __atomic_store_n(&stalled, 0, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&s->running, 0, __ATOMIC_ACQ_REL)) pthread_join(s->worker, NULL);
}
static void deck_close(struct xz_oc_stream *s) {
    deck_stop(s);
    xz_oc_flat_destroy(s->flat); xz_oc_flat_destroy(s->retired);
    for (unsigned i = 0; i < 4; i++) for (unsigned r = 0; r < 2; r++) xz_lowzone_free(s->window[i].pcm[r], WINDOW * 2 * sizeof(float));
}

/* Blocks by what was heard. exact: every sample is the asked mix (well inside half a 16-bit step). held: every sample
 * is the share of the full mix that the lowest level allows. full: the untouched full mix. */
struct heard { unsigned exact, held, full, other; float loudest; };
static struct heard heard;
static float out[BLOCK * 2];
static void listen_again(void) { memset(&heard, 0, sizeof heard); }
static void classify(int64_t at, const float levels[3]) {
    float low = levels[0]; for (unsigned r = 1; r < 3; r++) if (levels[r] < low) low = levels[r];
    unsigned exact = 0, held = 0, full = 0;
    for (unsigned i = 0; i < BLOCK * 2; i++) {
        int64_t n = at + i / 2; unsigned c = i % 2;
        double want = 0, native = mix_at(n, c) * SCALE;
        for (unsigned r = 0; r < 3; r++) want += (double)levels[r] * stem_at(r, n, c) * SCALE;
        exact += fabs((double)out[i] - want) < 1e-6; held += fabs((double)out[i] - (double)low * native) < 1e-7; full += out[i] == (float)native;
        if (fabsf(out[i]) > heard.loudest) heard.loudest = fabsf(out[i]);
    }
    if (exact == BLOCK * 2) heard.exact++; else if (held == BLOCK * 2) heard.held++;
    else if (full == BLOCK * 2) heard.full++; else heard.other++;
}
/* One block, as stream_hook gives it: the deck's own audio (the full mix), mixed in place. */
static int64_t play(struct xz_oc_stream *s, int64_t at, const float levels[3]) {
    for (unsigned i = 0; i < BLOCK * 2; i++) out[i] = (float)(mix_at(at + i / 2, i % 2) * SCALE);
    if (owned) { /* extra_stems.c: every pass says where the deck is, and at unity nothing asks for a mix */
        const int active = memcmp(levels, unity, sizeof unity) || !xz_oc_stream_neutral(s);
        xz_oc_stream_position(s, (int32_t)at);
        if (active) xz_oc_stream_mix(s, out, BLOCK, at, levels); else xz_oc_stream_unmixed(s, (int32_t)at);
    } else xz_oc_stream_mix(s, out, BLOCK, at, levels);
    classify(at, levels);
    return at + BLOCK;
}
static int64_t play_for(struct xz_oc_stream *s, int64_t at, unsigned blocks, const float levels[3]) {
    for (unsigned n = 0; n < blocks; n++) at = play(s, at, levels);
    return at;
}
#define BLOCKS_MS(ms) ((unsigned)((uint64_t)(ms) * RATE / 1000 / BLOCK))
/* Plays on, slowly, until the asked mix is heard exactly; the position after that block. */
static int64_t until_exact(struct xz_oc_stream *s, int64_t at, const float levels[3]) {
    for (int i = 0; i < 20000; i++) {
        listen_again(); at = play(s, at, levels);
        if (heard.exact) return at;
        nap();
    }
    fprintf(stderr, "FAIL the stems never came back\n"); exit(1);
}
static void report(const char *what) {
    printf("  %s: %u exact, %u held, %u full mix, %u other blocks; loudest %.4f\n", what, heard.exact, heard.held, heard.full, heard.other, (double)heard.loudest);
}

/* The reported case. A stem is muted and heard muted; the deck jumps to 30 s, where nothing is decoded, and the busy
 * stick takes six seconds of audio. The deck keeps to the muted share throughout. Every sample before the jump, and
 * from the stems' return on, is exact. */
static void muted_jump(int store, const float levels[3]) {
    static struct xz_oc_stream s; deck_open(&s, store);
    __atomic_store_n(&stall_from, RATE * 8, __ATOMIC_RELEASE); __atomic_store_n(&stalled, 1, __ATOMIC_RELEASE);
    deck_start(&s, RATE);
    int64_t at = until_exact(&s, RATE, levels);
    /* The deck has been playing for a while: 3 s of the store are ahead of it. */
    for (int i = 0; store && i < 20000; i++) {
        const struct xz_oc_flat *flat = __atomic_load_n(&s.flat, __ATOMIC_SEQ_CST);
        if (flat && xz_oc_flat_covers(flat, at, RATE * 3)) break;
        nap();
    }
    listen_again(); play_for(&s, at, 200, levels);
    report("before the jump"); EXPECT(heard.exact == 200);
    listen_again(); at = play(&s, RATE * 30, levels); EXPECT(!heard.full);
    listen_again(); at = play_for(&s, at, BLOCKS_MS(6000), levels);
    report("6 s after the jump, stick busy"); EXPECT(heard.held == BLOCKS_MS(6000));
    __atomic_store_n(&stalled, 0, __ATOMIC_RELEASE);
    at = until_exact(&s, at, levels);
    listen_again();
    for (int i = 0; i < 400; i++) { at = play(&s, at, levels); if (!(i % 2)) nap(); }
    report("the stems are back"); EXPECT(heard.exact == 400);
    struct xz_oc_status status; xz_oc_stream_status(&s, &status);
    EXPECT(status.starvation == XZ_OC_STARVE_NONE && status.starve_fallback == XZ_OC_STARVE_HELD && status.starve_last_ms >= 6000);
    deck_close(&s);
}

/* The mute is pressed and the deck jumps before the mute could be heard: from the jump on it is in force. Without a
 * jump the pending mute waits with the full mix, as before; and a loop's wrap is not a jump. */
static void pending_mute(void) {
    static struct xz_oc_stream s; deck_open(&s, 1); /* no worker: nothing is ever decoded */
    int64_t at = play_for(&s, RATE, 50, unity);
    listen_again(); play_for(&s, at, 50, no_vocals);
    report("mute pressed, nothing decoded, no jump"); EXPECT(heard.full == 50);
    xz_oc_stream_loop_start(&s, RATE);
    listen_again(); play_for(&s, RATE + 20000, 2, no_vocals); play(&s, RATE + 9, no_vocals);
    report("the same, a loop wraps"); EXPECT(heard.full == 3);
    xz_oc_stream_loop_start(&s, -1);
    listen_again(); at = play(&s, RATE * 30, no_vocals); EXPECT(!heard.full && out[BLOCK * 2 - 1] == 0);
    listen_again(); at = play_for(&s, at, BLOCKS_MS(4000), no_vocals);
    report("4 s after a jump"); EXPECT(heard.held == BLOCKS_MS(4000) && heard.loudest == 0);
    at = play(&s, at, unity);
    listen_again(); play_for(&s, at, 20, unity);
    report("levels back at unity"); EXPECT(heard.exact == 20);
    deck_close(&s);
}

/* The jump comes inside the 128-frame slew of the mute (runtime.c): the held share follows the levels down and does
 * not stay at the slew's value. A level moved later while held is followed the same way, without a step. */
static void slewed_mute(void) {
    static struct xz_oc_stream s; deck_open(&s, 1);
    int64_t at = play_for(&s, RATE, 50, unity);
    play(&s, at, half_vocals);
    listen_again(); at = play(&s, RATE * 30, half_vocals); at = play(&s, at, no_vocals); EXPECT(!heard.full);
    listen_again(); at = play_for(&s, at, 100, no_vocals);
    report("jump inside the slew"); EXPECT(heard.held == 100 && heard.loudest == 0);
    float first = (float)fabs(mix_at(at, 0) * SCALE * .5 / BLOCK);
    at = play(&s, at, half_vocals); EXPECT(fabsf(out[0]) <= first + 1e-6f);
    listen_again(); play_for(&s, at, 100, half_vocals);
    report("a level raised while held"); EXPECT(heard.held == 100);
    deck_close(&s);
}

/* The jump lands where a window holds the mix heard before: that mix plays on until the new selection is decoded. */
static void covered_previous_mix(void) {
    static struct xz_oc_stream s; deck_open(&s, 0); EXPECT(!ensure_windows(&s));
    struct window *w = &s.window[0]; w->first = RATE * 30 - 9600; w->masks = 1 | 2 << 4; w->valid = 1; s.published = 0;
    for (size_t i = 0; i < WINDOW; i++) for (unsigned c = 0; c < 2; c++) for (unsigned r = 0; r < 2; r++)
        w->pcm[r][i * 2 + c] = (float)(stem_at(r, w->first + (int64_t)i, c) * SCALE);
    int64_t at = play_for(&s, RATE * 30, 4, no_vocals);
    listen_again(); play(&s, at, no_vocals); EXPECT(heard.exact == 1);
    play(&s, RATE * 31, no_drums); listen_again(); classify(RATE * 31, no_vocals);
    report("previous mix covered at the jump"); EXPECT(heard.exact == 1);
    deck_close(&s);
}

/* The playing deck corrects the alignment (file_check) while a stem is muted, and the deck jumps. */
static void realign(void) {
    static struct xz_oc_stream s; deck_open(&s, 1); deck_start(&s, RATE);
    int64_t at = until_exact(&s, RATE, no_vocals);
    deck_stop(&s);
    flat_retire(&s); s.capture.count = 0; s.capture_state = 0; /* as file_check does */
    play(&s, at, no_vocals);
    listen_again(); at = play_for(&s, RATE * 30, 10, no_vocals);
    report("lining up again"); EXPECT(heard.held == 10);
    deck_close(&s);
    /* Never lined up yet: the stems are not known to fit the track, so the deck plays as stock. */
    deck_open(&s, 1); s.capture_state = 0;
    listen_again(); play_for(&s, RATE, 5, no_vocals); play_for(&s, RATE * 30, 5, no_vocals);
    report("never lined up"); EXPECT(heard.full == 10);
    deck_close(&s);
}

/* Blocks the deck reader cannot vouch for, as stock's ring gives them for some milliseconds around a jump: no stem is
 * mixed into them, and a muted stem is not heard through them either. */
static void unproven(void) {
    static struct xz_oc_stream s; const float zero = 0, half = .5f;
    const float muted[4] = {1, 1, 0, 1}, down[4] = {1, 1, .5f, 1}, all[4] = {1, 1, 1, 1};
#define UNPROVEN(at, levels) (__extension__({ for (unsigned i = 0; i < BLOCK * 2; i++) out[i] = .75f; xz_oc_stream_unproven(&s, out, BLOCK, at, levels); }))
#define ALL(value) (__extension__({ int same = 1; for (unsigned i = 0; i < BLOCK * 2; i++) same &= out[i] == (value); same; }))
    deck_open(&s, 1); int64_t at = play_for(&s, RATE, 4, unity);
    EXPECT(!UNPROVEN(at, all) && ALL(.75f));
    EXPECT(!UNPROVEN(at, muted) && ALL(.75f)); /* pending, no jump: as the mixer leaves it */
    EXPECT(UNPROVEN(RATE * 30, muted) == BLOCK && ALL(0)); /* pending at a jump: in force */
    memcpy(&s.previous_levels[2], &zero, 4);
    EXPECT(UNPROVEN(at, muted) == BLOCK && ALL(0));
    memcpy(&s.previous_levels[2], &half, 4);
    EXPECT(UNPROVEN(at, down) == BLOCK && ALL(.375f));
    s.capture_state = 0; EXPECT(UNPROVEN(at, muted) == BLOCK && ALL(0)); s.capture_state = 3;
    s.state = XZ_OC_ERROR; EXPECT(!UNPROVEN(at, muted) && ALL(.75f)); s.state = XZ_OC_READY;
    s.owned = 1; EXPECT(!UNPROVEN(at, muted) && ALL(.75f)); s.owned = 0;
    s.live = 1; EXPECT(!UNPROVEN(at, muted) && ALL(.75f)); s.live = 0;
    puts("  unproven blocks keep the lowest level's share, and only while stems are in use");
    deck_close(&s);
}

/* [H5] & [H6] (stream half): Stem mute armed while paused before first proven block after load (s->last_position == -1,
 * aligned == 1) holds 0.000000 silence across unproven and unbuilt blocks on PLAY / Hot Cue / paused seek; and muting
 * while paused after playing at unity clears pre-pause last_output and latches held_source = 0.0f with 0 pop. */
static void paused_armed_mute(void) {
    static struct xz_oc_stream s;
    const float muted4[4] = {1, 1, 0, 1};
    /* Blocks that are not the track's audio are stock's: decks 3/4 have none (xz_oc_stream_unproven). */
#define NOT_THE_TRACK(at) do { for (unsigned i = 0; i < BLOCK * 2; i++) out[i] = .75f; if (!owned) { EXPECT(xz_oc_stream_unproven(&s, out, BLOCK, (at), muted4) == BLOCK); \
        for (unsigned i = 0; i < BLOCK * 2; i++) EXPECT(out[i] == 0.0f); } } while (0)
    /* 1. [H5] Armed mute before first proven block (last_position == -1, aligned == 1), both with and without paused=1. */
    for (int with_pause_hint = 0; with_pause_hint < 2; ++with_pause_hint) {
        deck_open(&s, 1); /* capture_state == 3 (aligned from file), last_position == -1, no store/window built */
        if (with_pause_hint) xz_oc_stream_paused(&s, 1);
        NOT_THE_TRACK(RATE * 10);
        EXPECT(s.last_position == -1);
        if (with_pause_hint) xz_oc_stream_paused(&s, 0);
        listen_again();
        int64_t at = play_for(&s, RATE * 10, 40, no_vocals);
        report(with_pause_hint ? "armed mute before first block (paused->play)" : "armed mute before first block (hot cue/seek)");
        EXPECT(heard.held == 40 && heard.full == 0 && heard.other == 0 && heard.loudest == 0.0f);
        (void)at;
        deck_close(&s);
    }
    /* 2. [H5] Paused seek while deck_paused == 1 before first proven block holds 0.0f without counting misses. */
    deck_open(&s, 1);
    xz_oc_stream_paused(&s, 1);
    listen_again();
    play_for(&s, RATE * 20, 4, no_vocals);
    EXPECT(heard.held == 4 && heard.full == 0 && heard.loudest == 0.0f);
    xz_oc_stream_paused(&s, 0);
    listen_again();
    play_for(&s, RATE * 20 + BLOCK * 4, 20, no_vocals);
    EXPECT(heard.held == 20 && heard.full == 0 && heard.loudest == 0.0f);
    deck_close(&s);

    /* 3. [H6] Playing at unity (non-zero last_output), pause, mute stem, resume/jump: zero ramp pop from pre-pause audio. */
    deck_open(&s, 1);
    play_for(&s, RATE, 8, unity);
    EXPECT(owned || (s.last_output_valid && (fabsf(s.last_output[0]) > 1e-3f || fabsf(s.last_output[1]) > 1e-3f)));
    xz_oc_stream_paused(&s, 1);
    NOT_THE_TRACK(RATE + BLOCK * 8);
    xz_oc_stream_paused(&s, 0);
    listen_again();
    play_for(&s, RATE + BLOCK * 9, 16, no_vocals);
    report("mute while paused then resume without jump");
    EXPECT(heard.held == 16 && heard.full == 0 && heard.other == 0 && heard.loudest == 0.0f);
    deck_close(&s);

    /* 4. A pause, PLAY at unity, and a while later a mute whose part is not decoded: it waits with the full mix like any
       other. It is not one that was pressed while the deck stood. */
    deck_open(&s, 1);
    int64_t at = play_for(&s, RATE, 8, unity);
    xz_oc_stream_paused(&s, 1); xz_oc_stream_paused(&s, 0);
    for (int i = 0; i < 4; i++) { at = play_for(&s, at, 8, unity); xz_oc_stream_paused(&s, 0); }
    listen_again(); play_for(&s, at, 20, no_vocals);
    report("a mute long after a pause"); EXPECT(heard.full == 20);
    deck_close(&s);
}

/* What still ends in the full mix: stems that are over for the track, at once; a refused RAM copy, and a deck of
 * 3/4 the pool has no room for, after 1.5 s. */
static void fail_open(void) {
    static struct xz_oc_stream s; const float zero = 0;
    deck_open(&s, 1); memcpy(&s.previous_levels[2], &zero, 4);
    int64_t at = play_for(&s, RATE, 2, no_vocals); s.state = XZ_OC_ERROR; at = play(&s, at, no_vocals);
    listen_again(); play_for(&s, at, 5, no_vocals);
    report("stems ended"); EXPECT(heard.full == 5);
    for (owned = 0; owned < 2; owned++) {
        deck_open(&s, 1); memcpy(&s.previous_levels[2], &zero, 4);
        if (owned) s.store_coming = 0; else s.waiting_ram = 1;
        play(&s, RATE, no_vocals);
        listen_again(); at = play_for(&s, RATE * 30, BLOCKS_MS(1400), no_vocals);
        report(owned ? "decks 3/4 without room, 1.4 s" : "RAM copy refused, 1.4 s"); EXPECT(!heard.full);
        at = play_for(&s, at, BLOCKS_MS(200), no_vocals);
        listen_again(); play_for(&s, at, 5, no_vocals); EXPECT(heard.full == 5);
    }
}

int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "";
    owned = argc > 2 && !strcmp(argv[2], "34");
    printf("%s%s\n", name, owned ? ", a deck of 3/4" : "");
    if (!strcmp(name, "store")) muted_jump(1, no_vocals);
    else if (!strcmp(name, "store-two")) muted_jump(1, only_drums);
    else if (!strcmp(name, "store-level")) muted_jump(1, half_vocals);
    else if (!strcmp(name, "windows")) muted_jump(0, no_vocals);
    else if (!strcmp(name, "pending")) pending_mute();
    else if (!strcmp(name, "slew")) slewed_mute();
    else if (!strcmp(name, "previous")) covered_previous_mix();
    else if (!strcmp(name, "realign")) realign();
    else if (!strcmp(name, "unproven")) unproven();
    else if (!strcmp(name, "paused-armed")) paused_armed_mute();
    else if (!strcmp(name, "fail-open")) fail_open();
    else return 2;
    printf("PASS %s\n", name);
    return 0;
}
