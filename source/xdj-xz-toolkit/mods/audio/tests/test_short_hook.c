/* SPDX-License-Identifier: MIT */
/* The hook under the stock player's reads on decks 1 and 2 (runtime.c), a frame at a time (verify_short_blocks.py).
     run SEED CALLS     deck 1 through stream_hook with its short path, deck 2 through stream_any alone, both through the same
                        play: the ring moves, is reset or misses before and during a read, levels, pauses, loops, other tracks
     cost CALLS         counted under qemu-arm
     loaded CALLS       the same for a deck just loaded that stands: every stem at 100 %, no store yet, its line-up not checked */
#ifdef NDEBUG
#error these checks are assertions
#endif
#define _GNU_SOURCE
#include "../runtime.c"
#include <assert.h>
#include <stdio.h>
#include <sys/mman.h>
struct xz_oc_stream *short_stream(int all);
float short_native(int64_t frame, unsigned c);
void short_part(struct xz_oc_stream *s, uint32_t what, int64_t at);
void short_fresh(struct xz_oc_stream *s);
void short_check(struct xz_oc_stream *s);
int xz_read_memory(uint32_t at, void *out, size_t n) { memcpy(out, (const void *)(uintptr_t)at, n); return 0; }
int xz_hook_arm(uint32_t at, const unsigned char guard[8], void *replacement, void **original) { (void)at; (void)guard; (void)replacement; (void)original; return 0; }
void xz_log(const char *text) { (void)text; }
#define ROOM 0x2000000u /* one deck's stretcher, reader and cue buffers */
#define LENGTH 1571864u
static uint32_t dice(uint32_t *x) { *x ^= *x << 13; *x ^= *x >> 17; return *x ^= *x << 5; }
static struct side { uint32_t self, reader, x; struct publication p; double place, step; uint32_t during, size; int back; } side[2];
static uint32_t *word(uint32_t at) { return (uint32_t *)(uintptr_t)at; }
static unsigned char *byte(uint32_t at) { return (unsigned char *)(uintptr_t)at; }
static void ring_at(uint32_t r, uint32_t center) {
    *word(r + 0x6c) = *word(r + 0x70) = center; *word(r + 0x74) = *word(r + 0x78) = (center * 7u) % PCM_RING_SLOTS; *word(r + 0x84) = 60000; *word(r + 0x88) = 40000;
}
static void ring_event(struct side *s, uint32_t what) {
    const uint32_t r = s->reader, d = 1 + dice(&s->x) % 3000; struct deck_state *deck = &decks[s - side];
    switch (what % 10) {
    case 0: case 1: *word(r + 0x84) += 10240; break;                                       /* another decoded piece */
    case 2: case 3: if (*word(r + 0x84) > d) { *word(r + 0x6c) += d; *word(r + 0x74) = (*word(r + 0x74) + d) % PCM_RING_SLOTS; *word(r + 0x84) -= d; *word(r + 0x88) += d; } break;
    case 4: *word(r + 0x70) = *word(r + 0x6c); *word(r + 0x78) = *word(r + 0x74); break;   /* prepare(): the same slots by a new base */
    case 5: ring_at(r, (uint32_t)s->place); *word(r + 0x74) = 5; break;                    /* a reset: the base is not there yet */
    case 6: *word(r + PCM_MISS) = (uint32_t)s->place; break;                               /* zero-filled */
    case 7: *byte(r + 0x69) ^= 1; break;
    case 8: __atomic_add_fetch(&deck->generation, 1, __ATOMIC_SEQ_CST); break;             /* another track */
    default: ring_at(r, (uint32_t)s->place);
    }
}
static uint32_t stock(void *self, int32_t position, void *buffer, uint32_t frames) {
    struct side *s = (uint32_t)(uintptr_t)self == side[0].self ? &side[0] : &side[1]; float *out = buffer;
    if (s->during) ring_event(s, s->during);
    for (uint32_t i = 0; i < frames * 2; i++) out[i] = short_native((int64_t)position + i / 2, i & 1);
    return frames ^ 0x55;
}
static void lay_out(int all) {
    unsigned char *memory = mmap((void *)(uintptr_t)0x20000000, 2 * ROOM, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    assert(memory == (void *)(uintptr_t)0x20000000);
    for (int d = 0; d < 2; d++) {
        struct side *s = &side[d]; s->self = 0x20000000u + (uint32_t)d * ROOM; s->reader = s->self + 0x1000;
        *word(s->self + 4) = s->reader; *word(s->reader) = PCM_READER_VPTR; *word(s->reader + 4) = s->self + 0x100; *word(s->reader + PCM_MISS) = UINT32_MAX;
        *byte(s->reader + 0x9c) = *byte(s->reader + 0x69) = 1; ring_at(s->reader, 300000);
        s->p = (struct publication){.reader = s->reader, .reader_impl = s->self + 0x100, .reader_frames = LENGTH, .generation = 1, .prepared = short_stream(all)};
        decks[d].generation = 1; decks[d].known_reader = s->reader; decks[d].published = &s->p;
    }
    original_stream = stock; running = enabled = 1;
}
static size_t play(struct side *s, float *pcm, uint32_t *result) {
    const int d = (int)(s - side); struct deck_state *deck = &decks[d]; const uint32_t what = dice(&s->x) % 3000;
    if (what < 5) { s->place = dice(&s->x) % (LENGTH + 500); if (dice(&s->x) & 3) ring_at(s->reader, (uint32_t)s->place); }
    else if (what < 11) s->back = !s->back;
    else if (what < 26) { float l[4]; for (int r = 0; r < 4; r++) l[r] = (float)(dice(&s->x) % 5) / 4; if (dice(&s->x) & 1) l[0] = l[1] = l[2] = l[3] = 1; store_levels(deck, l); }
    else if (what < 32) s->step = (double)(dice(&s->x) % 6) / 4;
    else if (what < 36) xz_audio_hint_paused(d, (int)(dice(&s->x) & 1));
    else if (what < 42) { *byte(s->self + 0x10) = dice(&s->x) & 1; *word(s->self + 0x14) = dice(&s->x) % LENGTH; *word(s->self + 0x18) = dice(&s->x) % LENGTH; }
    else if (what < 60) ring_event(s, dice(&s->x));
    else if (what < 72) short_part(s->p.prepared, what - 60, (int64_t)s->place);
    else if (what < 90) { static const uint32_t sizes[] = {1, 1, 1, 1, 1, 2, 7, 64, 127, 128, 200}; s->size = sizes[dice(&s->x) % 11]; }
    else if (what < 110) { *byte(s->reader + 0x69) = 1; ring_at(s->reader, (uint32_t)s->place); s->p.generation = deck->generation; request_source_work(deck); }
    else if (what < 116) short_check(s->p.prepared);
    s->during = dice(&s->x) % 60 ? 0 : dice(&s->x);
    s->place += (s->back ? -s->step : s->step) * s->size;
    if (s->place < -300 || s->place > LENGTH + 500.) s->place = 0;
    const int32_t at = (int32_t)s->place;
    *result = d ? stream_any((void *)(uintptr_t)s->self, at, pcm, s->size) : stream_hook((void *)(uintptr_t)s->self, at, pcm, s->size);
    return s->size;
}
int main(int argc, char **argv) {
    assert(argc > 2); static float pcm[2][512];
    if (!strcmp(argv[1], "cost")) {
        const float level[4] = {1, 1, 1, 0}; lay_out(0); store_levels(&decks[0], level);
        for (int i = 0, n = atoi(argv[2]); i < n; i++) stream_hook((void *)(uintptr_t)side[0].self, 300000 + i, pcm[0], 1);
        _exit(decks[0].mixed ? 0 : 3);
    }
    if (!strcmp(argv[1], "loaded")) {
        const float level[4] = {1, 1, 1, 1}; lay_out(0); short_fresh(side[0].p.prepared); store_levels(&decks[0], level); xz_audio_hint_paused(0, 1); request_source_work(&decks[0]);
        for (int i = 0, n = atoi(argv[2]); i < n; i++) stream_hook((void *)(uintptr_t)side[0].self, 300000, pcm[0], 1);
        _exit(decks[0].source_work & 1u && !decks[0].skipped ? 0 : 3);
    }
    lay_out(1);
    for (int d = 0; d < 2; d++) { side[d].x = (uint32_t)atoi(argv[2]) * 2 + 1; side[d].step = 1; side[d].size = 1; side[d].place = 300000; }
    const unsigned calls = (unsigned)atoi(argv[3]);
    for (unsigned i = 0; i < calls; i++) {
        uint32_t result[2]; size_t n[2]; struct xz_oc_status now[2];
        for (int d = 0; d < 2; d++) { n[d] = play(&side[d], pcm[d], &result[d]); xz_oc_stream_status(side[d].p.prepared, &now[d]); }
        const struct deck_state *a = &decks[0], *b = &decks[1];
        assert(n[0] == n[1] && result[0] == result[1] && !memcmp(pcm[0], pcm[1], n[0] * 8) && a->users == 0 && b->users == 0);
        assert(a->mixed == b->mixed && a->skipped == b->skipped && a->moved == b->moved && a->cue == b->cue && a->miss == b->miss && a->unproven == b->unproven && a->identity == b->identity);
        assert(!memcmp(a->slew_levels, b->slew_levels, sizeof a->slew_levels) && a->slew_gen == b->slew_gen && a->was_paused == b->was_paused && (a->source_work & 1u) == (b->source_work & 1u));
        assert(now[0].blocks == now[1].blocks && now[0].misses == now[1].misses && now[0].starvation == now[1].starvation && now[0].starve_last_frames == now[1].starve_last_frames && now[0].starve_runs == now[1].starve_runs);
    }
    const struct deck_state *a = &decks[0];
    printf("PASS the hook, seed %s: %u calls the same; %u mixed, %u moved, %u by a cue buffer, %u missed, %u unproven, %u of another track\n", argv[2], calls, a->mixed, a->moved, a->cue, a->miss, a->unproven, a->identity);
    assert(a->mixed > calls / 10 && a->moved && a->miss && a->unproven && a->identity);
    return 0;
}
