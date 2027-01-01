/* SPDX-License-Identifier: MIT */
/* A long set on four decks (verify_stem_set.py): the real stem workers of decks 1/2 (runtime.c) and 3/4 (extra_stems.c),
   catalog, streams, store, pool and RAM ledger over sets of four stems. Each deck has a player thread that loads,
   jumps, plays backward, mutes, unloads; a stick is stopped now and then.
     test_stem_set USB SECONDS SEED
   While stems play, every sample is the four stems of the track on that deck at that frame. After every round all
   decks are empty: the pool gives everything back, and descriptors, threads and heap are where they were. */
#ifdef NDEBUG
#error these checks are assertions
#endif
#include "stem_load_host.h"
#include "../../extra_stems.h"
#include "../../usb_release.h"
#include "../../audio/stem_pool.h"
#include <assert.h>
#include <malloc.h>
#include <stdatomic.h>
#define MOST 16
enum { ROUND_S = 6 };
static struct source { char path[1024]; int16_t *pcm, *stem[4]; size_t frames; } sources[MOST];
static unsigned source_count;
static char root[160]; /* XZ_UR_POINT holds it */
static _Atomic int stop_round, stops_asked, stops_answered;
static _Atomic unsigned loads, jumps, blocks, exact, silent, plain, waiting, between, unloads;
static void nap_ms(unsigned ms) { struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L}; nanosleep(&t, NULL); }

/* ---- the stick stops: both stem engines are asked, and each request is answered once ---- */
static unsigned (*holder[4])(void *, int, uint32_t); static int holders;
int xz_usb_release_holder(const char *name, unsigned (*ask)(void *, int, uint32_t), void *context) { (void)name; (void)context; holder[holders] = ask; return holders++; }
void xz_usb_release_answer(int who, int slot, uint32_t stop) { (void)who; (void)slot; (void)stop; stops_answered++; }
enum xz_ur_part xz_usb_release_part(int slot, char out[XZ_UR_POINT]) { (void)slot; snprintf(out, XZ_UR_POINT, "%s", root); return XZ_UR_PART_STICK; }

static int16_t *read_all(const char *file, size_t *count) {
    FILE *f = fopen(file, "rb"); if (!f) perror(file);
    assert(f);
    fseek(f, 0, SEEK_END); long bytes = ftell(f); rewind(f);
    int16_t *pcm = malloc((size_t)bytes); assert(pcm && __real_fread(pcm, 1, (size_t)bytes, f) == (size_t)bytes); fclose(f);
    *count = (size_t)bytes / 4; return pcm;
}
static uint32_t dice(uint32_t *x) { *x ^= *x << 13; *x ^= *x >> 17; return *x ^= *x << 5; }
static float clamp(float v) { return v > 1 ? 1 : v < -1 ? -1 : v; }

/* What a block may be: the stems at these levels; the track itself; where the part is not decoded, the share every stem has
   (nothing, with a stem muted); or, on decks 1/2, the mix before, while the part the new levels need is not decoded
   (overcue.h: a pending selection keeps the current mix) - for ten seconds at most. That mix is the one compared last, or
   one asked for since: `asked` has a bit for each set of mutes. Levels have been in force for a block. */
struct heard { unsigned asked, last; double since; };
static unsigned set_of(const float level[4]) { return (level[0] != 0) | (level[1] != 0) << 1 | (level[2] != 0) << 2 | (level[3] != 0) << 3; }
static int is_mix(const struct source *t, const float *pcm, int64_t at, const float level[4]) {
    for (int i = 0; i < 1024; i++) {
        int32_t sum = 0;
        for (unsigned r = 0; r < 4; r++) if (level[r] != 0) sum += t->stem[r][at * 2 + i];
        if (pcm[i] != clamp((float)sum / 32768.f)) return 0;
    }
    return 1;
}
static void check(int deck, const struct source *t, const float *pcm, int64_t at, const float level[4], struct heard *heard) {
    int is_track = 1, is_silent = 1; float least = 1;
    for (unsigned r = 0; r < 4; r++) if (level[r] < least) least = level[r];
    for (int i = 0; i < 1024; i++) {
        const float track = t->pcm[at * 2 + i] / 32768.f;
        is_track &= pcm[i] == track; is_silent &= pcm[i] == track * least;
    }
    blocks++;
    if (is_mix(t, pcm, at, level)) { exact++; heard->last = set_of(level); heard->asked = 1u << heard->last; heard->since = 0; return; }
    if (is_track || is_silent) { if (is_track) plain++; else silent++; heard->since = 0; return; }
    if (!heard->since) heard->since = now_s();
    for (unsigned set = 0; set < 16 && deck < 2 && now_s() - heard->since < 10; set++) {
        const float before[4] = {(float)(set & 1u), (float)(set >> 1 & 1u), (float)(set >> 2 & 1u), (float)(set >> 3)};
        if (!(heard->asked >> set & 1u) || !is_mix(t, pcm, at, before)) continue;
        waiting++; between += set != heard->last; return;
    }
    fprintf(stderr, "%s frame %lld, deck %d: neither its stems at %g %g %g %g nor the track, nor a mix asked for since (%x) for %.1f s\n", t->path, (long long)at, deck + 1,
            (double)level[0], (double)level[1], (double)level[2], (double)level[3],
            heard->asked, now_s() - heard->since);
    abort();
}
/* One block as the deck plays it. */
static void mix(int deck, uint32_t token, float *pcm, int64_t at, const float level[4]) {
    if (deck < 2) { /* stream_hook's part for a proven block */
        struct publication *p = acquire(&decks[deck]);
        if (!p) return;
        if (p->prepared && p->generation == __atomic_load_n(&decks[deck].generation, __ATOMIC_SEQ_CST)) xz_oc_stream_mix4_trace(p->prepared, pcm, 512, at, level, NULL);
        release(&decks[deck]);
        return;
    }
    (void)token;
    const struct xz_xp_stem_service *s = xz_extra_stems_service(); struct xz_xp_stem_block b;
    const int32_t cues[] = {0, (int32_t)(at / 2)};
    s->begin(s->context, deck - 2, &b); s->hint(s->context, &b, at, 1, -1, cues, 2);
    s->mix(s->context, &b, pcm, 512, at, level); s->end(s->context, deck - 2, &b);
}
struct player { int deck; uint32_t seed; pthread_t thread; };
static void *play(void *context) {
    struct player *me = context; const int deck = me->deck; const struct xz_xp_stem_service *s = xz_extra_stems_service();
    float pcm[1024], level[4], before[4]; int32_t token = 0;
    while (!stop_round) {
        const struct source *t = &sources[dice(&me->seed) % source_count];
        if (deck < 2) {
            snprintf(path[deck], sizeof path[deck], "%s", t->path); frames[deck] = (uint32_t)t->frames;
            load(deck); xz_ram_track_loading_seen(); xz_ram_native_loads_settled();
        } else {
            xz_ram_track_load_begin(); nap_ms(dice(&me->seed) % 5); xz_ram_track_load_end();
            token = (int32_t)s->prepare(s->context, deck - 2, t->path, 44100, t->frames, XZ_STEM_MEDIA_STOCK_GRID);
            s->commit(s->context, deck - 2, (uint32_t)token);
        }
        loads++;
        for (unsigned r = 0; r < 4; r++) level[r] = 1;
        struct heard heard = {1u << 15, 15, 0};
        const unsigned most = dice(&me->seed) % 4 ? 500 + dice(&me->seed) % 2000 : 1 + dice(&me->seed) % 8; /* one load in four is replaced at once */
        int64_t at = 0; int back = 0, settled = 0;
        for (unsigned n = 0; n < most && !stop_round; n++) {
            const unsigned what = dice(&me->seed) % 400;
            memcpy(before, level, sizeof before);
            if (what < 4 && t->frames > 2048) { at = (int64_t)(dice(&me->seed) % (t->frames - 1024)); back = 0; jumps++; }
            else if (what < 6) back = !back;
            else if (what < 14) level[dice(&me->seed) & 3u] = (float)(dice(&me->seed) & 1u);
            heard.asked |= 1u << set_of(level);
            if (at < 0) { at = 0; back = 0; }
            if ((size_t)at + 512 > t->frames) at = 0;
            settled = memcmp(before, level, sizeof level) ? 0 : settled + 1;
            for (int i = 0; i < 1024; i++) pcm[i] = t->pcm[at * 2 + i] / 32768.f;
            mix(deck, (uint32_t)token, pcm, at, level);
            /* A change of levels or of what plays fades over 128 frames: such a block is heard, not compared. */
            struct xz_audio_status now;
            if (deck < 2) xz_audio_get_status(deck, &now); else xz_extra_stems_get_status(deck - 2, &now);
            for (int i = 0; i < 1024; i++) assert(isfinite(pcm[i]) && fabsf(pcm[i]) <= 1);
            if (settled > 1) {
                float again[1024]; for (int i = 0; i < 1024; i++) again[i] = t->pcm[at * 2 + i] / 32768.f;
                mix(deck, (uint32_t)token, again, at, level); /* the same place once more: any fade is behind it now */
                float third[1024]; for (int i = 0; i < 1024; i++) third[i] = t->pcm[at * 2 + i] / 32768.f;
                mix(deck, (uint32_t)token, third, at, level);
                if (!memcmp(again, third, sizeof again)) check(deck, t, again, at, level, &heard);
            }
            at += back ? -512 : 512;
            nap_ms(1);
        }
        if (dice(&me->seed) % 3 == 0) {
            unloads++;
            if (deck < 2) cancel_deck(deck, XZ_AUDIO_WAITING_TRACK); else { s->commit(s->context, deck - 2, 0); }
        }
    }
    if (deck < 2) cancel_deck(deck, XZ_AUDIO_WAITING_TRACK); else s->commit(s->context, deck - 2, 0);
    return NULL;
}

struct room { unsigned descriptors, threads, mapped, lost; size_t heap; uint64_t ledger; };
static unsigned entries(const char *folder) {
    DIR *d = opendir(folder); unsigned n = 0; assert(d);
    while (readdir(d)) n++;
    closedir(d); return n;
}
static struct room room_now(void) {
    struct room r = {0}; struct xz_stem_pool_status pool; struct xz_ram_usage ram;
    for (int i = 0, still = 0; i < 2000 && still < 40; i++) { /* the workers close what is off the decks: 200 ms without a change */
        const unsigned files = entries("/proc/self/fd"), tasks = entries("/proc/self/task");
        xz_stem_pool_status(&pool); unsigned joined = 0;
        for (unsigned h = 0; h < XZ_STEM_HOLDERS; h++) joined += pool.holder[h].joined;
        still = !joined && !pool.mapped && files == r.descriptors && tasks == r.threads ? still + 1 : 0;
        r.descriptors = files; r.threads = tasks;
        nap_ms(5);
    }
    xz_oc_index_cache_invalidate(NULL);
    nap_ms(30);
    xz_stem_pool_status(&pool); xz_ram_usage(&ram);
    r.mapped = pool.mapped; r.lost = pool.lost; r.ledger = ram.assets_held + ram.assets_pending + ram.original_held + ram.original_pending;
    r.descriptors = entries("/proc/self/fd"); r.threads = entries("/proc/self/task"); r.heap = mallinfo2().uordblks;
    return r;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0); assert(argc == 4);
    snprintf(root, sizeof root, "%s", argv[1]);
    for (int n = 0; n < MOST; n++) {
        struct source *t = &sources[source_count]; char file[1200]; size_t count;
        static const char *const names[4] = {"drums", "inst", "vocal", "bass"};
        snprintf(t->path, sizeof t->path, "%s/Contents/a/track%d.wav", root, n);
        if (access(t->path, R_OK)) break;
        snprintf(file, sizeof file, "%s/pcm/%d/deck.s16", root, n); t->pcm = read_all(file, &t->frames);
        for (unsigned r = 0; r < 4; r++) { snprintf(file, sizeof file, "%s/pcm/%d/%s.s16", root, n, names[r]); t->stem[r] = read_all(file, &count); assert(count == t->frames); }
        source_count++;
    }
    assert(source_count >= 3);
    put(0x1000c, 0x10100); put(0x10010, 0x10108); put(0x10100, 0x11000); put(0x10104, 0x13000);
    began = now_s(); assert(!xz_audio_start()); xz_audio_set_enabled(1); assert(!xz_extra_stems_start()); xz_extra_stems_set_enabled(1);
    const double seconds = atof(argv[2]); uint32_t seed = (uint32_t)strtoul(argv[3], NULL, 10) | 1u;
    struct room first = {0}; unsigned rounds = 0, most = 0;
    for (; now_s() - began < seconds || rounds < 3; rounds++) {
        struct player player[4]; stop_round = 0;
        for (int d = 0; d < 4; d++) { player[d].deck = d; player[d].seed = dice(&seed) | 1u; assert(!pthread_create(&player[d].thread, NULL, play, &player[d])); }
        for (double end = now_s() + ROUND_S; now_s() < end;) {
            nap_ms(200);
            struct xz_stem_pool_status pool; xz_stem_pool_status(&pool); if (pool.mapped > most) most = pool.mapped;
            assert(pool.mapped <= pool.limit && !pool.lost);
            if (dice(&seed) % 20 == 0) for (int h = 0; h < holders; h++) stops_asked += (int)holder[h](NULL, 1, 1 + rounds);
        }
        stop_round = 1;
        for (int d = 0; d < 4; d++) pthread_join(player[d].thread, NULL);
        struct room now = room_now();
        if (rounds == 1) first = now; /* the first round fills caches that stay */
        if (rounds < 2 || rounds % 5 == 0) printf("  round %u: %u descriptors, %u threads, %zu KB of heap, %u extents\n", rounds + 1, now.descriptors - 2, now.threads - 2, now.heap >> 10, now.mapped);
        assert(!now.mapped && !now.lost && !now.ledger && stops_asked == stops_answered);
        if (rounds > 1) assert(now.descriptors == first.descriptors && now.threads == first.threads && now.heap <= first.heap + (512u << 10));
    }
    xz_extra_stems_stop(); xz_audio_stop();
    printf("PASS %u rounds in %.0f s: %u loads, %u unloads, %u jumps, %d stick stops, at most %u extents; %u blocks compared, %u their stems, %u the track, %u held, %u the mix before (%u of them one never compared); no growth\n",
           rounds, now_s() - began, loads, unloads, jumps, (int)stops_asked, most, blocks, exact, plain, silent, waiting, between);
    assert(exact > blocks / 4 && loads > 4 * rounds);
    for (unsigned i = 0; i < source_count; i++) { free(sources[i].pcm); for (unsigned r = 0; r < 4; r++) free(sources[i].stem[r]); }
    return 0;
}
