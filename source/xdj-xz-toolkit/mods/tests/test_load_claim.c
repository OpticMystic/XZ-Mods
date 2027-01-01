/* DECK 3/4 loads and the stick (ram/budget.h xz_ram_track_load_begin): a load has it from its first read to its last, on
   the background loader and on the deck's own thread alike, also when it fails or is overtaken by another, and not a
   moment longer. The stem service is asked only when the claim is gone: it may wait for the stem worker, which waits for
   the claim.  Usage: test-load-claim FIXTURE_DIR (holding track-1.wav and track-2.wav) */
#define main retained_player_acceptance
#include "test_extra_player.c"
#undef main
#include "audio/stem_media.h"
#include "extra_stems.h"
#include "ram/budget.h"
#include <stdatomic.h>

static atomic_uint opens, unclaimed, prepared, prepared_in_claim, reads, unclaimed_reads;
static atomic_int loading, slow_ms;
static void nap(int ms) { struct timespec t = {0, ms * 1000000L}; nanosleep(&t, NULL); }
struct xz_stem_media *__real_xz_stem_media_open_why(const char *, int, int *);
struct xz_stem_media *__wrap_xz_stem_media_open_why(const char *path, int untrimmed, int *why) {
 atomic_fetch_add(&opens, 1);
 if (!xz_ram_track_load_window()) atomic_fetch_add(&unclaimed, 1);
 nap(atomic_load(&slow_ms));
 atomic_store(&loading, 1);
 return __real_xz_stem_media_open_why(path, untrimmed, why);
}
/* The cue pre-read (cue_preread.h) opens its reader on the same thread, after the load: its reads are not the load's. */
struct xz_media_index;
struct xz_stem_media *__real_xz_stem_media_open_indexed(const char *, int, struct xz_media_index *);
struct xz_stem_media *__wrap_xz_stem_media_open_indexed(const char *path, int untrimmed, struct xz_media_index *x) {
 atomic_store(&loading, 0);
 return __real_xz_stem_media_open_indexed(path, untrimmed, x);
}
int __real_xz_stem_media_read(struct xz_stem_media *, int64_t, size_t, float *);
int __wrap_xz_stem_media_read(struct xz_stem_media *m, int64_t first, size_t count, float *out) {
 if (atomic_load(&loading)) { atomic_fetch_add(&reads, 1); if (!xz_ram_track_load_window()) atomic_fetch_add(&unclaimed_reads, 1); }
 return __real_xz_stem_media_read(m, first, count, out);
}
static uint32_t s_prepare(void *c, int d, const char *path, uint32_t rate, uint64_t frames, int media) {
 (void)c; (void)d; (void)path; (void)rate; (void)frames; (void)media;
 atomic_store(&loading, 0);
 if (xz_ram_track_load_window()) atomic_fetch_add(&prepared_in_claim, 1);
 return atomic_fetch_add(&prepared, 1) + 1u;
}
static void s_commit(void *c, int d, uint32_t token) { (void)c; (void)d; (void)token; }
static void s_begin(void *c, int d, struct xz_xp_stem_block *b) { (void)c; (void)d; b->stream = NULL; b->active = 0; for (int i = 0; i < XZ_XP_STEMS; i++) b->level[i] = 1; }
static void s_mix(void *c, struct xz_xp_stem_block *b, float *p, size_t n, int64_t at, const float l[XZ_XP_STEMS]) { (void)c; (void)b; (void)p; (void)n; (void)at; (void)l; }
static void s_hint(void *c, struct xz_xp_stem_block *b, int64_t f, int on, int64_t l, const int32_t *a, unsigned n) { (void)c; (void)b; (void)f; (void)on; (void)l; (void)a; (void)n; }
static void s_end(void *c, int d, struct xz_xp_stem_block *b) { (void)c; (void)d; (void)b; }
static const struct xz_xp_stem_service service = {NULL, s_prepare, s_commit, s_begin, s_mix, s_hint, s_end};

static int claim_resolve(int source, uint32_t id, uint64_t g, struct xz_extra_track *out) {
 (void)g; if (source != 1 || id > 9) return -1;
 memset(out, 0, sizeof *out); out->source = source; out->track_id = id;
 snprintf(out->path, sizeof out->path, "%s/track-%u.wav", fixtures, id); return 0;
}
#define UNTIL(condition) do { uint32_t since = real_ms(); \
 while (!(condition)) { if (real_ms() - since > 15000u) { fprintf(stderr, "timeout: %s\n", #condition); assert(0); } nap(1); } } while (0)
static struct xz_extra_deck look(int d) { struct xz_extra_decks v; xz_xp_read(p, &v); return v.deck[d]; }
static void ask(int d, uint32_t id) {
 struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = 1; e.load.track_id = id; e.load.media_generation = 99; assert(input(e));
}
static void checked(const char *what) {
 fprintf(stderr, "%s: %u opens, %u of them without the stick; %u reads, %u without; %u asked for stems, %u during the claim\n", what,
         atomic_load(&opens), atomic_load(&unclaimed), atomic_load(&reads), atomic_load(&unclaimed_reads),
         atomic_load(&prepared), atomic_load(&prepared_in_claim));
 assert(!atomic_load(&unclaimed) && !atomic_load(&unclaimed_reads) && !atomic_load(&prepared_in_claim));
 /* Over when the load is (a busy machine may take a moment to get there), not in six seconds. */
 for (uint32_t since = real_ms(); xz_ram_track_load_window() && real_ms() - since < 3000u;) nap(1);
 assert(!xz_ram_track_load_window() && !xz_ram_track_load_busy());
}
int main(int argc, char **argv) {
 assert(argc == 2); assert(!pthread_mutex_init(&f.lock, NULL)); owner_thread = pthread_self();
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]); threaded_clock = 1;
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, worker_enter_test, claim_resolve, 0, 0};

 /* By hand: no loader thread, the load runs on the deck's own. */
 p = xz_xp_create(&env); assert(p); fake_route(777); xz_xp_set_stem_service(p, &service);
 xz_xp_step(p, 0);
 ask(0, 1); xz_xp_step(p, 0); assert(look(0).loaded && atomic_load(&opens) == 1 && atomic_load(&prepared) == 1);
 checked("on the deck's thread");
 ask(0, 7); xz_xp_step(p, 0); assert(atomic_load(&opens) == 2); atomic_store(&loading, 0); /* no such file */
 checked("a load that fails there");
 xz_xp_destroy(p);

 p = xz_xp_create(&env); assert(p); fake_route(777); xz_xp_set_stem_service(p, &service);
 assert(!xz_xp_start(p)); pthread_t wire; assert(!pthread_create(&wire, NULL, usb, NULL));
 atomic_store(&slow_ms, 30);
 ask(0, 1); UNTIL(look(0).loaded); checked("on the loader");
 ask(1, 2); UNTIL(look(1).loaded); checked("the other deck");
 unsigned before = atomic_load(&opens);
 ask(0, 8); UNTIL(atomic_load(&opens) > before); atomic_store(&loading, 0); nap(100); checked("a load that fails there");
 /* One overtaking the other, on both decks. */
 for (int i = 0; i < 12; i++) { ask(i & 1, 1u + (unsigned)(i / 2) % 2u); nap(17); }
 nap(600); atomic_store(&loading, 0); checked("loads that overtake each other");
 xz_xp_stop(p); __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE); assert(!pthread_join(wire, NULL));
 xz_xp_destroy(p); p = NULL;
 puts("PASS a DECK 3/4 load has the stick while it reads, and lets go when it has read"); return 0;
}
