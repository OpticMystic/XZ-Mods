/* SPDX-License-Identifier: MIT */
/* Who builds first after a jump (verify_stem_jumps.py). The streams are the real ones over a real set; every stem page
   costs PAGE_MS on one of two worker cores, as on the unit.
     aim                              the store alone: a chunk the playhead leaves before it can be built is not built first
     turns SOURCE DECK.s16            a deck with seconds ahead stands back for one that has just jumped
     behind SOURCE                    another deck is worse off all the time: a deck still never runs out
     chase SOURCE                     four decks jump together, and a chunk takes longer to build than the playhead stays in it
     check SOURCE                     the playing deck's check of the alignment waits while the deck has no stems, and is cheap
     cues SOURCE                      a jump to any hot cue finds its first seconds built, on decks 1/2 and 3/4
     modest SOURCE                    the cues wait while another playing deck is short, or a track loads
     ask SOURCE                       after a jump the pages of the next seconds are asked for at once, and none twice
     keep SOURCE                      the stems a mix needs are held in memory, packed, in the deck's own extents, and given back
     room                             what two and four decks are granted, and how much of it packed stems may have
     leave SOURCE                     a jump is noticed in the middle of a chunk
     near SOURCE                      a stem the grant has no room for is left in the kernel's cache instead
     gone SOURCE                      a store that fails on a read error gives back its packed stems' extents as well
     late SOURCE                      a deck that found no place in the pool has its store soon after one is free
     stuck SOURCE                     no read for later is begun while another deck loads: a jump finds the worker free
     deaf SOURCE                      a stick that reads nothing ahead when asked is found out, and read as before
     extent SOURCE                    the pool's helper thread asks the system for extents: a jump never waits for that
     quick SOURCE                     with the stems in memory, the first chunk after a jump is the one under the playhead
     wait SOURCE                      each time a deck is heard without stems the log says where the time went
     bench SECONDS EVERY_S:deck12|deck34:TRACK...   up to four decks play and jump; how long their stems are away
                                      (STICK_MBS, 10; PAGE_MS, 12; LOAD_MBS, other use of the stick; NO_ASK=1; MEMORY_MIB, for `keep`; SKIP_S; CALM_S) */
#ifdef NDEBUG
#error these checks are assertions
#endif
#define _GNU_SOURCE
static char keep_off_file[300] = "/nonexistent";
#define KEEP_OFF keep_off_file
#include "../overcue_stream.c"
#include <assert.h>
#include <math.h>
#include <fcntl.h>
#include <semaphore.h>
#include <sys/stat.h>
#include <stdio.h>
#include <unistd.h>
/* The log: the lines that say where a wait went. */
static pthread_mutex_t said_lock = PTHREAD_MUTEX_INITIALIZER;
static char said[8][400]; static unsigned saids;
static unsigned said_deaf; /* atomic: the line that says a stick reads nothing ahead */
static unsigned said_refused, said_admitted; /* atomic */
void xz_log(const char *text) {
    if (strstr(text, "STEMS store refused")) __atomic_add_fetch(&said_refused, 1, __ATOMIC_RELAXED);
    if (strstr(text, "STEMS store admitted")) __atomic_add_fetch(&said_admitted, 1, __ATOMIC_RELAXED);
    if (strstr(text, "does not read ahead when asked")) __atomic_add_fetch(&said_deaf, 1, __ATOMIC_RELAXED);
    if (strncmp(text, "STEM_WAIT:", 10)) return;
    pthread_mutex_lock(&said_lock); if (saids < 8) snprintf(said[saids], sizeof said[0], "%s", text); saids++; pthread_mutex_unlock(&said_lock);
}
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static void rest(double s) { if (s <= 0) return; struct timespec d = {(time_t)s, (long)((s - floor(s)) * 1e9)}; nanosleep(&d, NULL); }

/* ---- the stick (one command of at most 120 KiB at a time, in order) and the cores ---- */
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static double free_at;       /* under gate: when the last command in the queue is done */
static uint64_t bytes_read;  /* atomic */
static double load_mbs;      /* LOAD_MBS: other readers and writers of the stick, 120 KiB at a time */
static double stick_mbs = 10, page_ms = 12;
static int slow; /* atomic */
static sem_t cores;
static double stands_until; /* under gate: the stick answers nothing before */
static double stick(size_t n) { /* into the queue; when it is done */
    pthread_mutex_lock(&gate); const double now = now_s();
    if (free_at < now) free_at = now;
    if (free_at < stands_until) free_at = stands_until;
    const double done = free_at += (double)n / (stick_mbs * 1e6); pthread_mutex_unlock(&gate);
    __atomic_add_fetch(&bytes_read, n, __ATOMIC_RELAXED);
    return done;
}
static void *other_use(void *unused) {
    for (double at = now_s();; at += 122880 / (load_mbs * 1e6)) { rest(at - now_s()); if (__atomic_load_n(&slow, __ATOMIC_ACQUIRE)) stick(122880); }
    return unused;
}
/* The kernel's cache of the stem files: when each of its pages is there (0: it is not), and whether it was asked for before. */
static struct cached { dev_t dev; ino_t file; unsigned pages; double *done; unsigned char *ever; unsigned there, waited; } cache[16];
static unsigned asks, twice, pages_waited, pages_there, asks_later; /* under gate; asks_later: of one page or piece, for later */
static uint64_t asked_bytes;
static struct cached *cache_of(int fd) { /* under gate */
    struct stat is; assert(!fstat(fd, &is));
    for (unsigned i = 0; i < 16; i++) {
        if (cache[i].done && cache[i].file == is.st_ino && cache[i].dev == is.st_dev) return &cache[i];
        if (!cache[i].done) {
            cache[i] = (struct cached){is.st_dev, is.st_ino, (unsigned)(is.st_size / 4096) + 2, NULL, NULL, 0, 0};
            cache[i].done = calloc(cache[i].pages, sizeof(double)); cache[i].ever = calloc(cache[i].pages, 1); return &cache[i];
        }
    }
    abort();
}
static unsigned cached_pages(const struct cached *c) { unsigned n = 0; for (unsigned p = 0; p < c->pages; p++) n += c->done[p] > 0; return n; }
static int ask_brings_nothing; /* atomic: a stick whose file system reads nothing ahead when asked */
int __real_posix_fadvise64(int, off_t, off_t, int);
int __wrap_posix_fadvise64(int fd, off_t at, off_t n, int what) {
    if (what == POSIX_FADV_WILLNEED && __atomic_load_n(&ask_brings_nothing, __ATOMIC_ACQUIRE)) { pthread_mutex_lock(&gate); if (n <= 200000) asks_later++; pthread_mutex_unlock(&gate); }
    else if (what == POSIX_FADV_WILLNEED && !getenv("NO_ASK")) {
        const double queued = __atomic_load_n(&slow, __ATOMIC_ACQUIRE) ? stick((size_t)n) : now_s();
        pthread_mutex_lock(&gate); struct cached *c = cache_of(fd); const int later = n <= 200000; /* one page or piece; after a jump it is three seconds of pages */
        if (later) asks_later++; else { asks++; asked_bytes += (uint64_t)n; }
        for (off_t p = at / 4096; p <= (at + n - 1) / 4096; p++) {
            if (!later && p > at / 4096 && p < (at + n - 1) / 4096) twice += c->ever[p]; /* the ends belong to the pages beside it, too */
            c->ever[p] = 1; if (!c->done[p]) c->done[p] = queued;
        }
        pthread_mutex_unlock(&gate);
    } else if (what == POSIX_FADV_DONTNEED) {
        pthread_mutex_lock(&gate); struct cached *c = cache_of(fd);
        for (off_t p = (at + 4095) / 4096; p < (at + n) / 4096 && p < (off_t)c->pages; p++) c->done[p] = 0;
        pthread_mutex_unlock(&gate);
    }
    return __real_posix_fadvise64(fd, at, n, what);
}
size_t __real_fread(void *, size_t, size_t, FILE *);
static int fread_fails; /* atomic: so many reads of a stem page from the stick fail yet */
size_t __wrap_fread(void *out, size_t size, size_t n, FILE *f) {
    if (size * n > 16384 && size * n < 131072 + 65536) { /* a stem page */
        if (__atomic_load_n(&fread_fails, __ATOMIC_ACQUIRE) > 0 && __atomic_fetch_sub(&fread_fails, 1, __ATOMIC_ACQ_REL) > 0) return 0;
        const int64_t at = ftell(f); double done = 0; int there = 1;
        pthread_mutex_lock(&gate); struct cached *c = cache_of(fileno(f));
        for (int64_t p = at / 4096; p <= (at + (int64_t)(size * n) - 1) / 4096 && p < (int64_t)c->pages; p++) { if (!c->done[p]) there = 0; else if (c->done[p] > done) done = c->done[p]; }
        if (there) { pages_there++; c->there++; } else { pages_waited++; c->waited++; }
        pthread_mutex_unlock(&gate);
        /* Not there: the page reader's buffer is a cluster (32 KiB), and each part is asked for when the one before has come. */
        if (there) rest(done - now_s());
        else {
            if (__atomic_load_n(&slow, __ATOMIC_ACQUIRE)) for (size_t left = size * n; left;) { size_t k = left > 32768 ? 32768 : left; rest(stick(k) - now_s()); left -= k; }
            pthread_mutex_lock(&gate); for (int64_t p = at / 4096; p <= (at + (int64_t)(size * n) - 1) / 4096 && p < (int64_t)c->pages; p++) c->done[p] = now_s(); pthread_mutex_unlock(&gate);
        }
    }
    return __real_fread(out, size, n, f);
}
static int pread_fails; static unsigned preads; /* under gate */
ssize_t __real_pread64(int, void *, size_t, off_t);
ssize_t __wrap_pread64(int fd, void *out, size_t n, off_t at) { /* waits for what was asked for */
    pthread_mutex_lock(&gate); const double done = cache_of(fd)->done[at / 4096]; preads++; const int fails = pread_fails; pthread_mutex_unlock(&gate);
    if (fails) return -1;
    rest(done - now_s()); return __real_pread64(fd, out, n, at);
}
int xz_oc_cache_has(void *window, int fd, uint64_t offset, uint64_t bytes) { /* the model's cache, not the host's */
    (void)window;
    pthread_mutex_lock(&gate); const struct cached *c = cache_of(fd); const double now = now_s(); int all = 1;
    for (uint64_t p = offset / 4096; all && p <= (offset + bytes - 1) / 4096 && p < c->pages; p++) all = c->done[p] > 0 && c->done[p] <= now;
    pthread_mutex_unlock(&gate); return all;
}
static uint64_t memory; /* atomic: what the RAM ledger counts as free; 0: nothing is kept ahead */
uint64_t xz_ram_available_now(void) { return __atomic_load_n(&memory, __ATOMIC_RELAXED); }
static int recording; /* atomic */
int xz_rec_behind(void) { return __atomic_load_n(&recording, __ATOMIC_RELAXED); }
struct drflac;
void *__real_drflac_open_memory(const void *, size_t, const void *);
void *__wrap_drflac_open_memory(const void *data, size_t n, const void *room) {
    if (__atomic_load_n(&slow, __ATOMIC_ACQUIRE)) { while (sem_wait(&cores)) {} rest(page_ms / 1000); sem_post(&cores); }
    return __real_drflac_open_memory(data, n, room);
}

/* ---- aim ---- */
static uint32_t order[64], orders;
static int note(void *context, unsigned single, int64_t first, size_t frames, int16_t *out) {
    (void)context; memset(out, 0, frames * 4);
    if (!single && orders < 64) order[orders++] = (uint32_t)(first / XZ_OC_FLAT_CHUNK);
    return 0;
}
static uint32_t first_built(uint32_t moves, int64_t near, int reverse, uint32_t *second) {
    struct xz_oc_flat *f = xz_oc_flat_create(44100, 44100, 40 * XZ_OC_FLAT_CHUNK, 0, 4, note, NULL); assert(f);
    xz_oc_flat_want(f, XZ_STEM_ENGAGED, 1); f->moves = moves; orders = 0;
    for (int i = 0; i < 3; i++) assert(xz_oc_flat_pass(f, near, reverse, NULL, 0) == 1);
    uint32_t got = order[0]; *second = order[1];
    f->moves = 0; while (xz_oc_flat_pass(f, near, reverse, NULL, 0) == 1) {}
    assert(xz_oc_flat_complete(f)); xz_oc_flat_destroy(f);
    return got;
}
static void aim(void) {
    const int64_t near = 5 * XZ_OC_FLAT_CHUNK + 14000; uint32_t second; /* 2,384 frames before the chunk's end */
    assert(first_built(0, near, 0, &second) == 5 && second == 6);    /* a deck that stands */
    assert(first_built(2384, near, 0, &second) == 5 && second == 6); /* built just in time */
    assert(first_built(2385, near, 0, &second) == 6 && second == 5); /* not in time: the next one, and then this one */
    assert(first_built(40000, near, 0, &second) == 8 && second == 7); /* slow cores: as far ahead as it takes */
    assert(first_built(1u << 30, near, 0, &second) == 5 + XZ_OC_FLAT_AIM_CHUNKS); /* and no further than 4.5 s */
    assert(first_built(30000, near, 1, &second) == 5);               /* backward: as before */
    assert(first_built(1u << 30, 39 * XZ_OC_FLAT_CHUNK + 9, 0, &second) == 39); /* no chunk after the last */
    puts("PASS the chunk the playhead will be in when it is built comes first");
}

/* ---- playing decks ---- */
struct deck { const char *path; struct xz_oc_stream *s; float *pcm; uint64_t frames; int owned; double every; unsigned seed;
              double away[1024], third[1024], lost, played; unsigned aways, thirds, never, late; };
static uint64_t lead_ms(struct xz_oc_stream *s, int64_t at) {
    struct xz_oc_flat *f = __atomic_load_n(&s->flat, __ATOMIC_SEQ_CST); uint64_t lead = 0, behind = 0;
    if (!f || at < 0 || (uint64_t)at >= f->frames) return 0;
    /* As xz_oc_flat_reach, which is the worker's own: from what the deck asked for. */
    const uint32_t word = __atomic_load_n(&s->need_word, __ATOMIC_ACQUIRE); (void)behind;
    const struct xz_oc_need need = {word & 255u ? (uint8_t)word : f->all, __atomic_load_n(&s->minus_ok, __ATOMIC_ACQUIRE) ? (uint8_t)(word >> 8) : 0, (uint8_t)(word >> 16)};
    uint64_t c = (uint64_t)at / XZ_OC_FLAT_CHUNK; while (c < f->chunks && xz_oc_flat_chunk_for(f, c, &need)) c++;
    if (c * XZ_OC_FLAT_CHUNK > (uint64_t)at) lead = c * XZ_OC_FLAT_CHUNK - (uint64_t)at;
    return (uint64_t)at + lead >= f->frames ? 1000000 : lead * 1000 / s->rate;
}
static uint32_t built(struct xz_oc_stream *s) { return __atomic_load_n(&__atomic_load_n(&s->flat, __ATOMIC_SEQ_CST)->built, __ATOMIC_ACQUIRE); }
static uint32_t dice(unsigned *x) { *x ^= *x << 13; *x ^= *x >> 17; return *x ^= *x << 5; }
static void open_deck(struct deck *d) {
    char error[200] = ""; const int mode = d->owned ? XZ_STEM_MEDIA_STOCK_GRID : XZ_STEM_MEDIA_UNTRIMMED_ALL;
    struct xz_stem_media *m = xz_stem_media_open(d->path, mode); assert(m && xz_stem_media_rate(m) == 44100);
    d->frames = xz_stem_media_frames(m); d->pcm = malloc(d->frames * 8); assert(d->pcm);
    for (uint64_t at = 0, n; at < d->frames; at += n) {
        n = d->frames - at < 65536 ? d->frames - at : 65536; assert(!xz_stem_media_read(m, (int64_t)at, n, d->pcm + at * 2));
    }
    xz_stem_media_close(m);
    d->s = d->owned ? xz_oc_stream_open_owned(d->path, 44100, d->frames, mode, error, sizeof error, NULL, NULL)
                    : xz_oc_stream_open(d->path, 44100, error, sizeof error);
    if (!d->s) fprintf(stderr, "%s\n", error);
    assert(d->s);
    if (!d->owned) xz_oc_stream_track_frames(d->s, d->frames);
    const int32_t start = 0; xz_oc_stream_anchors(d->s, &start, 1); xz_oc_stream_engaged(d->s, 1);
}
static const float *levels_now; /* NULL: VOCAL muted */
static void block(struct deck *d, int64_t at) {
    static const float cut[4] = {1, 1, 0, 1}; float pcm[1024];
    memcpy(pcm, d->pcm + at * 2, sizeof pcm); xz_oc_stream_mix4_trace(d->s, pcm, 512, at, levels_now ? levels_now : cut, NULL);
}
/* Two decks. The first has seconds ahead and goes on building. When the second jumps, the first finishes the chunk it is
   at, and at most another until the second one's worker has finished its own and seen the jump: 8 or 9 chunks in five
   jumps. Before decks stood back for a worse one it built 18 to 20. */
static void turns(const char *source) {
    static struct deck d[2]; int64_t at[2] = {44100 * 2, 44100 * 2}; unsigned during = 0, jumps = 0, waits = 0;
    for (int i = 0; i < 2; i++) { d[i].path = source; d[i].owned = i; open_deck(&d[i]); xz_oc_stream_position(d[i].s, (int32_t)at[i]); }
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    for (double t = now_s(); lead_ms(d[0].s, at[0]) < 3000 || lead_ms(d[1].s, at[1]) < 3000;) { assert(now_s() - t < 30); rest(.005); }
    int64_t to[2] = {44100 * 50, 44100 * 60}; at[0] = to[0]; int out = 0; uint32_t mark = 0; double began = now_s();
    for (uint64_t n = 0; jumps < 5 || out; n++) {
        while (now_s() - began < (double)n * 512 / 44100) rest(.001);
        assert(now_s() - began < 60);
        uint64_t lead = lead_ms(d[0].s, at[0]);
        if (!out && jumps < 5 && lead >= 2000 && lead < 9000 && lead_ms(d[1].s, at[1]) >= 700) {
            to[1] = to[1] == 44100 * 60 ? 44100 * 20 + (int64_t)jumps * 44100 * 4 : 44100 * 60; /* never where it has been */
            if (!lead_ms(d[1].s, to[1])) { at[1] = to[1]; jumps++; out = 1; waits = 0; }
        }
        if (out == 1 && __atomic_load_n(&onair_critical, __ATOMIC_RELAXED)) { out = 2; mark = built(d[0].s); }
        for (int i = 0; i < 2; i++) { if ((uint64_t)at[i] + 512 > d[i].frames) at[i] = 0; block(&d[i], at[i]); at[i] += 512; }
        if (out && ++waits > 1 && lead_ms(d[1].s, at[1])) { if (out == 2) during += built(d[0].s) - mark; out = 0; }
    }
    printf("  %u jumps; meanwhile the deck with seconds ahead built %u chunks\n", jumps, during);
    assert(during <= 13);
    for (int i = 0; i < 2; i++) { xz_oc_stream_close(d[i].s); free(d[i].pcm); }
    puts("PASS the deck that jumped builds first");
}

/* Another deck that never gets three seconds ahead (critical), or that never gets its stems at all (out), is counted
   the whole time. This one stands back for it only while it has three seconds itself, or one. The third time two decks hold
   the turns and never give them back: this one waits three seconds for its first stems, and no longer. */
static void behind(const char *source) {
    static const char *const what[3] = {"three seconds", "any stems", "its turn over"};
    for (int kind = 0; kind < 3; kind++) {
        struct deck d = {.path = source, .owned = 1}; int64_t at = 0; uint64_t least = UINT64_MAX, most = 0;
        open_deck(&d); xz_oc_stream_position(d.s, 0);
        __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
        const int critical = kind < 2, out = kind == 1, turns_held = kind == 2 ? XZ_OC_ONAIR_TURNS : 0;
        __atomic_add_fetch(&onair_critical, critical, __ATOMIC_RELAXED); __atomic_add_fetch(&onair_out, out, __ATOMIC_RELAXED);
        __atomic_add_fetch(&onair_turns, turns_held, __ATOMIC_RELAXED);
        /* Playing from the first block: at its cue point it would stand back for a deck in need (cue_short). */
        double began = 0;
        for (double t = now_s(); !__atomic_load_n(&d.s->flat, __ATOMIC_SEQ_CST) || !lead_ms(d.s, at);) { assert(now_s() - t < 30); block(&d, at); at += 64; rest(.004); }
        if (kind == 2) { /* a jump to a place that is not built */
            const double jumped_at = now_s(); at = 44100 * 70; assert(!lead_ms(d.s, at));
            for (uint64_t n = 0; !lead_ms(d.s, at); n++, at += 512) { assert(now_s() - jumped_at < 4.5); while (now_s() - jumped_at < (double)n * 512 / 44100) rest(.001); block(&d, at); }
            printf("  no turn to be had: stems after %.1f s all the same\n", now_s() - jumped_at);
        }
        began = now_s(); const uint32_t misses = __atomic_load_n(&d.s->misses, __ATOMIC_RELAXED);
        for (uint64_t n = 0; n < 44100u * 14u / 512u; n++, at += 512) {
            while (now_s() - began < (double)n * 512 / 44100) rest(.001);
            block(&d, at);
            uint64_t lead = lead_ms(d.s, at); if (n > 44100u * 4u / 512u && lead < least) least = lead;
            if (lead > most) most = lead;
        }
        assert(__atomic_load_n(&d.s->misses, __ATOMIC_RELAXED) - misses < 60 && least >= (kind ? 250 : 1500) && (kind == 2 || most < 12000));
        printf("  a deck beside one that never has %s: %.1f to %.1f s ahead, never out\n", what[kind], (double)least / 1000, (double)most / 1000);
        __atomic_sub_fetch(&onair_critical, critical, __ATOMIC_RELAXED); __atomic_sub_fetch(&onair_out, out, __ATOMIC_RELAXED);
        __atomic_sub_fetch(&onair_turns, turns_held, __ATOMIC_RELAXED);
        __atomic_store_n(&slow, 0, __ATOMIC_RELEASE);
        xz_oc_stream_close(d.s); free(d.pcm);
    }
    puts("PASS nobody waits for ever for a deck that is worse off");
}

/* ---- bench ---- */
static double length_s, skip_s, calm_s; /* SKIP_S: the bench counts from there on; CALM_S: no jump before */
static void *play(void *context) {
    struct deck *d = context; int64_t at = (int64_t)(d->frames / 3);
    double began = now_s(), jump = d->every > 0 ? calm_s + d->every : 1e9, away = -1, since = -1;
    for (uint64_t n = 0;; n++) {
        double t = (double)n * 512 / 44100; if (t >= length_s) return NULL;
        while (now_s() - began < t) rest(.001);
        if (t >= jump) {
            int64_t to; do to = (int64_t)(dice(&d->seed) % (d->frames - 44100u * 6u)); while (llabs(to - at) < 44100 * 20);
            d->never += away >= 0; d->late += since >= 0; at = to; jump += d->every; away = since = t;
        }
        if ((uint64_t)at + 512 > d->frames) at = 0;
        block(d, at); at += 512;
        struct xz_oc_status now; xz_oc_stream_status(d->s, &now);
        if (t < skip_s) { d->lost = d->played = 0; d->aways = d->thirds = d->never = d->late = 0; }
        if (now.starvation) d->lost += 512. / 44100;
        d->played += 512. / 44100;
        if (away >= 0 && !now.starvation) { d->away[d->aways++ & 1023u] = (t - away) * 1000; away = -1; }
        if (since >= 0 && lead_ms(d->s, at) >= 3000) { d->third[d->thirds++ & 1023u] = (t - since) * 1000; since = -1; }
    }
}
static int less(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void say(const char *name, double *v, unsigned n) {
    qsort(v, n, sizeof *v, less);
    printf("%s median %.0f ms, 90%% %.0f, worst %.0f", name, n ? v[n / 2] : 0., n ? v[n * 9 / 10] : 0., n ? v[n - 1] : 0.);
}
static void bench(int argc, char **argv) {
    static struct deck d[4]; pthread_t thread[4]; int n = argc - 3; assert(n > 0 && n <= 4);
    length_s = atof(argv[2]); assert(length_s > 0 && length_s <= 600);
    for (int i = 0; i < n; i++) {
        char *kind = strchr(argv[3 + i], ':'), *path = kind ? strchr(kind + 1, ':') : NULL; assert(path);
        d[i] = (struct deck){.path = path + 1, .every = atof(argv[3 + i]), .owned = !strncmp(kind, ":deck34", 7), .seed = 1234567u + (unsigned)i * 7919u};
        open_deck(&d[i]); xz_oc_stream_position(d[i].s, (int32_t)(d[i].frames / 3));
    }
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < n; i++) for (double t = now_s(); lead_ms(d[i].s, (int64_t)(d[i].frames / 3)) < 12000;) { assert(now_s() - t < 60); rest(.01); }
    for (int i = 0; i < n; i++) assert(!pthread_create(&thread[i], NULL, play, &d[i]));
    for (int i = 0; i < n; i++) pthread_join(thread[i], NULL);
    for (int i = 0; i < n; i++) {
        struct xz_oc_status now; xz_oc_stream_status(d[i].s, &now);
        printf("deck %d, %u of %u segments: ", i + 1, now.store_held, now.store_need); say("stems back after", d[i].away, d[i].aways);
        printf(" (%u not before the next jump); ", d[i].never); say("3 s ahead after", d[i].third, d[i].thirds);
        printf(" (%u not); without stems %.1f %% of the time\n", d[i].late, 100 * d[i].lost / d[i].played);
    }
    for (int i = 0; i < n; i++) { xz_oc_stream_close(d[i].s); free(d[i].pcm); }
}
/* Decks 1 and 2 play for the first time since their load and jump a moment later, again and again with a new load: the
   playing deck's check of the alignment is then under way on the deck's own worker, or about to be. */
static void first(const char *source) {
    double worst = 0; static const float cut[4] = {1, 1, 1, 0}; float pcm[1024];
    for (unsigned turn = 0; turn < 8; turn++) {
        struct deck d[2]; int64_t at[2] = {44100 * 5, 44100 * 5}; double out[2] = {0, 0};
        __atomic_store_n(&slow, 0, __ATOMIC_RELEASE);
        for (int i = 0; i < 2; i++) { d[i] = (struct deck){.path = source}; open_deck(&d[i]); xz_oc_stream_position(d[i].s, (int32_t)at[i]); }
        for (int i = 0; i < 2; i++) for (double t = now_s(); !__atomic_load_n(&d[i].s->flat, __ATOMIC_SEQ_CST) || lead_ms(d[i].s, at[i]) < 3500;) { assert(now_s() - t < 60); rest(.002); }
        __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
        if (getenv("NO_CHECK")) for (int i = 0; i < 2; i++) __atomic_store_n(&d[i].s->verify_wanted, 0, __ATOMIC_RELEASE);
        const double began = now_s(), jump = .06 + .05 * turn; int jumped_yet = 0;
        for (uint64_t n = 0; (double)n * 512 / 44100 < jump + 4; n++) {
            const double t = (double)n * 512 / 44100; while (now_s() - began < t) rest(.001);
            if (!jumped_yet && t >= jump) { jumped_yet = 1; at[0] = at[1] = 44100 * 85 + (int64_t)turn * 9000; }
            for (int i = 0; i < 2; i++) {
                memcpy(pcm, d[i].pcm + at[i] * 2, sizeof pcm); xz_oc_stream_mix4_trace(d[i].s, pcm, 512, at[i], cut, NULL); at[i] += 512;
                if (jumped_yet && d[i].s->starved) out[i] += 512. / 44100;
            }
        }
        /* Given up is not given away: once the deck plays on for a while the check is made. */
        if (turn == 7 && !getenv("NO_CHECK")) {
            const double calm = now_s(); __atomic_store_n(&slow, 0, __ATOMIC_RELEASE);
            for (uint64_t n = 0; __atomic_load_n(&d[0].s->verify_wanted, __ATOMIC_ACQUIRE) || __atomic_load_n(&d[1].s->verify_wanted, __ATOMIC_ACQUIRE); n++) {
                assert(now_s() - calm < 12); while (now_s() - calm < (double)n * 512 / 44100) rest(.001);
                for (int i = 0; i < 2; i++) { if ((uint64_t)at[i] + 512 > d[i].frames) at[i] = 0; block(&d[i], at[i]); at[i] += 512; }
            }
            for (int i = 0; i < 2; i++) assert(__atomic_load_n(&d[i].s->aligned_from, __ATOMIC_ACQUIRE) == XZ_OC_ALIGNED_FILE_CHECKED);
        }
        for (int i = 0; i < 2; i++) { if (out[i] > worst) worst = out[i]; xz_oc_stream_close(d[i].s); free(d[i].pcm); }
    }
    printf("  eight loads, each with a jump 60 to 410 ms after PLAY: at most %.2f s without stems\n", worst);
    assert(worst < .9);
    puts("PASS the check of the alignment does not keep a deck that jumps from its stems");
}

/* A deck of each kind plays with the vocals out, from a track longer than its part of the pool. Every hot cue has its first
   three seconds soon after both decks have their own twelve; then they jump to them, second after second. The page of a stem
   takes 80 ms: with a whole segment built around each cue the last one came after 64 s, now 12. */
static void cues(const char *source) {
    static struct deck d[2]; int64_t at[2] = {0, 0}; unsigned out[2] = {0, 0}, jumps = 0;
    const int32_t hot[6] = {44100 * 22 + 5, 44100 * 40 + 1000, 44100 * 58, 44100 * 75 + 44099, 44100 * 93, 0};
    for (int i = 0; i < 2; i++) { d[i] = (struct deck){.path = source, .owned = i}; open_deck(&d[i]); xz_oc_stream_anchors(d[i].s, hot, 6); xz_oc_stream_position(d[i].s, 0); }
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 2; i++) for (double t = now_s(); lead_ms(d[i].s, 0) < 3000;) { assert(now_s() - t < 30); rest(.005); }
    const double began = now_s(); double there = 0, next = 0;
    for (uint64_t n = 0; !there || (double)n * 512 / 44100 < there + 10; n++) {
        const double t = (double)n * 512 / 44100; while (now_s() - began < t) rest(.001);
        if (!there) {
            int built = 1;
            for (int i = 0; i < 2; i++) for (int k = 0; k < 5; k++) built &= lead_ms(d[i].s, hot[k]) >= 3000;
            if (built) there = next = t;
            assert(t < 60);
        }
        if (there && t >= next) { next += 1; for (int i = 0; i < 2; i++) at[i] = hot[(jumps * 3 + (unsigned)i) % 5]; jumps++; }
        for (int i = 0; i < 2; i++) { if ((uint64_t)at[i] + 512 > d[i].frames) at[i] = 0; block(&d[i], at[i]); at[i] += 512; out[i] += jumps && d[i].s->starved; }
    }
    for (int i = 0; i < 2; i++) {
        struct xz_oc_status now; xz_oc_stream_status(d[i].s, &now);
        printf("  deck of %s, %u of %u segments: %u jumps to hot cues, %u blocks without stems\n", i ? "3/4" : "1/2", now.store_grant, now.store_need, jumps, out[i]);
        assert(now.store_grant < now.store_need && !out[i]);
    }
    printf("  every cue there %.1f s after PLAY\n", there);
#if !defined(__SANITIZE_THREAD__) /* where a page takes what the model says */
    assert(there < 20);
#endif
    for (int i = 0; i < 2; i++) { xz_oc_stream_close(d[i].s); free(d[i].pcm); }
    puts("PASS every hot cue has its first seconds built");
}

/* A deck that plays with 6 to 12 s ahead is short itself and goes on beside another that is. It builds its own lead, and no cue
   until the other has its twelve seconds; the same while a track loads. */
static int loading; /* atomic */
int xz_ram_track_load_busy(void) { return __atomic_load_n(&loading, __ATOMIC_ACQUIRE); }
static void modest(const char *source) {
    static const int32_t hot[2] = {44100 * 60, 44100 * 80}; double least = 1e9, most[2] = {0, 0};
    for (int kind = 0; kind < 2; kind++) { /* another deck is short; a track loads */
        struct deck d = {.path = source, .owned = kind}; int64_t at = 0; uint64_t lead = 0; double t = 0, freed = -1, built_at = -1;
        open_deck(&d); xz_oc_stream_anchors(d.s, hot, 2); xz_oc_stream_position(d.s, 0);
        for (double w = now_s(); lead_ms(d.s, 0) < 1000;) { assert(now_s() - w < 30); __atomic_store_n(&slow, 1, __ATOMIC_RELEASE); rest(.002); }
        int *const other = kind ? &loading : &onair_short;
        __atomic_add_fetch(other, 1, __ATOMIC_ACQ_REL);
        const double began = now_s(); uint32_t cue = 1;
        for (uint64_t n = 0; built_at < 0; n++, at += 512) {
            t = (double)n * 512 / 44100; while (now_s() - began < t) rest(.001);
            block(&d, at); lead = lead_ms(d.s, at);
            if (freed < 0 && (double)lead / 1000 > most[kind]) most[kind] = (double)lead / 1000;
            cue = __atomic_load_n(&d.s->flat->ready[hot[0] / (int32_t)XZ_OC_FLAT_CHUNK], __ATOMIC_ACQUIRE);
            if (freed < 0) assert(!cue);
            if (freed < 0 && t > 9) { freed = t; __atomic_sub_fetch(other, 1, __ATOMIC_ACQ_REL); }
            if (freed >= 0 && cue) built_at = t;
            assert(t < 20);
        }
        if (built_at - freed < least) least = built_at - freed;
        __atomic_store_n(&slow, 0, __ATOMIC_RELEASE); xz_oc_stream_close(d.s); free(d.pcm);
    }
    printf("  up to %.1f and %.1f s ahead and no cue built; the first %.2f s after the way was free\n", most[0], most[1], least);
    assert(most[0] > 6.5 && most[1] > 6.5);
    puts("PASS the cues wait for every other deck");
}

static void check(const char *source) {
    static struct deck d; d = (struct deck){.path = source}; open_deck(&d); xz_oc_stream_position(d.s, 0);
    for (double t = now_s(); lead_ms(d.s, 0) < 3000;) { assert(now_s() - t < 60); rest(.005); }
    struct xz_oc_stream *s = d.s; int64_t at = 0; unsigned reads = 0;
    __atomic_store_n(&s->running, 0, __ATOMIC_RELEASE); xz_wake_set(&s->wake); pthread_join(s->worker, NULL); /* this thread is the worker now */
    while (__atomic_load_n(&s->verify_state, __ATOMIC_ACQUIRE) != 2) { block(&d, at); at += 512; }
    /* A place the store does not hold, for longer than the check is ever put off for one that is merely short. */
    uint32_t c = s->flat->chunks - 1; for (; c && s->flat->ready[c]; c--) {}
    assert(c); __atomic_store_n(&s->desired, (int64_t)c * XZ_OC_FLAT_CHUNK, __ATOMIC_RELEASE);
    s->check_wait_ms = worker_ms() - 9000u; assert(check_waits(s));
    __atomic_store_n(&s->desired, 0, __ATOMIC_RELEASE); assert(!check_waits(s));
    struct timespec from, to; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &from);
    assert(!file_check(s) && s->aligned_from == XZ_OC_ALIGNED_FILE_CHECKED && !s->verify_wanted); reads = s->diag_estimates;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &to);
    const double near_ms = (double)(to.tv_sec - from.tv_sec) * 1e3 + (double)(to.tv_nsec - from.tv_nsec) / 1e6;
    s->verify = (struct deck_capture){0}; for (at = 44100; s->verify.count < CAPTURE; at += 512) capture_add(&s->verify, d.pcm + at * 2, 512, at);
    double offset, scale, score; int missing; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &from);
    assert(align_estimate(s, &s->verify, &offset, &scale, &score, &missing) == 1 && fabs(offset) < .01);
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &to);
    const double full_ms = (double)(to.tv_sec - from.tv_sec) * 1e3 + (double)(to.tv_nsec - from.tv_nsec) / 1e6;
    printf("  the check took %.0f ms (%u estimates in all), a full search %.0f ms\n", near_ms, reads, full_ms);
    s->running = 0; xz_oc_stream_close(s); free(d.pcm);
    puts("PASS the check of the alignment waits for a deck without stems");
}

/* The unit, 2026-12-28: with MASTER TEMPO on four decks the stem workers had a fifth of a core between them. Every chunk was
   built for where the playhead was, and ready when it had left: decks were without stems for 10 to 25 s, over several jumps. */
static void chase(const char *source) {
    static struct deck d[4]; pthread_t thread[4]; unsigned never = 0; double lost = 0, played = 0;
    length_s = 24;
    for (int i = 0; i < 4; i++) {
        d[i] = (struct deck){.path = source, .every = 4.5, .owned = i > 1, .seed = 1234567u + (unsigned)i * 7919u};
        open_deck(&d[i]); xz_oc_stream_position(d[i].s, (int32_t)(d[i].frames / 3));
    }
    for (int i = 0; i < 4; i++) for (double t = now_s(); lead_ms(d[i].s, (int64_t)(d[i].frames / 3)) < 2000;) { assert(now_s() - t < 60); rest(.01); }
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 4; i++) assert(!pthread_create(&thread[i], NULL, play, &d[i]));
    for (int i = 0; i < 4; i++) { pthread_join(thread[i], NULL); never += d[i].never; lost += d[i].lost; played += d[i].played; }
    printf("  20 jumps, %u times no stems before the next one; without stems %.0f %% of the time\n", never, 100 * lost / played);
    assert(never <= 4); /* 8 before */
    for (int i = 0; i < 4; i++) { xz_oc_stream_close(d[i].s); free(d[i].pcm); }
    puts("PASS slow cores: the stems still come back");
}

/* A deck with one stem muted jumps: the pages it plays next are asked for in one go, before the first is read, and none twice. */
static void ask(const char *source) {
    static struct deck d; d = (struct deck){.path = source, .owned = 1}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    float cut[4] = {1, 1, 0, 1}, pcm[1024]; unsigned jumps = 0, far = 0;
    const double began = now_s(); double calm = 0;
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    for (uint64_t n = 0; jumps < 6; n++) {
        while (now_s() - began < (double)n * 512 / 44100) rest(.001);
        assert(now_s() - began < 60);
        memcpy(pcm, d.pcm + at * 2, sizeof pcm); xz_oc_stream_mix4_trace(d.s, pcm, 512, at, cut, NULL); at += 512;
        if (lead_ms(d.s, at) < 3500) { calm = 0; continue; }
        if (!calm) calm = now_s();
        if (now_s() - calm < .3) continue;
        pthread_mutex_lock(&gate);
        if (far) { printf("  jump %u: %u pages asked for in time, %u not, %u asks, %llu KiB\n", jumps, pages_there, pages_waited, asks, (unsigned long long)(asked_bytes >> 10));
                   assert(pages_there >= 4 && asks >= 1 && asks <= 4 && !twice); }
        for (unsigned i = 0; i < 16; i++) if (cache[i].done) memset(cache[i].ever, 0, cache[i].pages);
        asks = twice = pages_there = pages_waited = 0; asked_bytes = 0;
        pthread_mutex_unlock(&gate);
        for (int64_t to = 44100 * 90; to > 44100 * 10; to -= 44100 * 3) if (!lead_ms(d.s, to) && !lead_ms(d.s, to + 44100 * 4)) { at = to; far = 1; jumps++; break; }
        if (!far) { assert(jumps == 0); break; }
        calm = 0;
        if (jumps == 6) break;
    }
    assert(jumps >= 3);
    xz_oc_stream_close(d.s); free(d.pcm);
    puts("PASS after a jump the pages of the next seconds are asked for at once");
}

/* The muted stem of the whole track in the kernel's cache: read when nobody needs the stick, there at a jump, within its budget, and gone
   with the track. One deck; its store holds 8 of the track's 12 segments. */
/* The worker's own numbers, looked at from outside: only here, so not atomic there. */
__attribute__((no_sanitize("thread"))) static uint32_t kept_now(struct deck *d, unsigned r) { return *(volatile uint32_t *)&d->s->assets.role[r].kept_count; }
__attribute__((no_sanitize("thread"))) static void try_again(struct deck *d) { *(volatile int *)&d->s->keep_failed = 0; }
static void hold_still(struct deck *d, int64_t *at, double seconds) { /* the deck plays on */
    const double began = now_s();
    for (uint64_t n = 0; (double)n * 512 / 44100 < seconds; n++) {
        while (now_s() - began < (double)n * 512 / 44100) rest(.001);
        if ((uint64_t)*at + 512 > d->frames) *at = 0;
        block(d, *at); *at += 512;
    }
    rest(began + seconds - now_s());
}
/* What the pool's arbiter gives two and four decks, and how much of it packed stems may have: never an extent that the segments
   had before (the floor, or the playhead's and the anchors' wish when that is more), and none when the track fits decoded. */
static void room(void) {
    static const struct { const char *what; unsigned decks, minutes, anchors; unsigned grant, packed; /* of the last deck */ } row[] = {
        {"four decks, 6 minutes, the start as only cue", 4, 6, 1, 14, 6}, {"four decks, 6 minutes, 5 hot cues", 4, 6, 6, 14, 4},
        {"four decks, 6 minutes, 10 cues", 4, 6, 10, 14, 0},              {"four decks, 8 minutes", 4, 8, 1, 14, 6},
        {"four decks, 4 minutes: the first fits decoded", 4, 4, 1, 9, 1}, {"two decks, 6 minutes: the first fits decoded", 2, 6, 1, 15, 7},
        {"two decks, 8 minutes, 5 hot cues", 2, 8, 6, 28, 18},            {"two decks, 3 minutes: the tracks fit decoded", 2, 3, 1, 21, 0},
        {"one deck, 8 minutes: fits decoded", 1, 8, 1, 54, 0}};
    for (unsigned i = 0; i < sizeof row / sizeof *row; i++) {
        const unsigned segments = (row[i].minutes * 60u * 44100u + 24u * XZ_OC_FLAT_CHUNK - 1u) / (24u * XZ_OC_FLAT_CHUNK), wish = 4 + row[i].anchors;
        struct xz_stem_want want[XZ_STEM_HOLDERS] = {{0}}; uint16_t grant[XZ_STEM_HOLDERS];
        for (unsigned k = 0; k < row[i].decks; k++) want[k] = (struct xz_stem_want){XZ_STEM_ENGAGED, (uint16_t)segments, XZ_OC_FLAT_FLOOR, k + 1, (uint16_t)(wish < XZ_OC_FLAT_WISH_MOST ? wish : XZ_OC_FLAT_WISH_MOST)};
        xz_stem_arbitrate(want, XZ_STEM_POOL_EXTENTS, grant);
        unsigned total = 0; printf("  %-46s", row[i].what);
        for (unsigned k = 0; k < row[i].decks; k++) {
            const unsigned packed = keep_room_of(grant[k], want[k].wish, segments), decoded = grant[k] - packed; total += grant[k];
            printf("  %u+%u", decoded, packed);
            assert(decoded >= XZ_OC_FLAT_FLOOR && decoded >= (want[k].wish < grant[k] ? want[k].wish : grant[k]) && (grant[k] < segments || !packed));
            if (k == row[i].decks - 1) { printf("  of %u (decoded + packed; the last deck: %u s decoded, %u MiB packed)\n", segments, decoded * 24u * XZ_OC_FLAT_CHUNK / 44100u, packed * 6u); assert(grant[k] == row[i].grant && packed == row[i].packed); }
        }
        assert(total <= XZ_STEM_POOL_EXTENTS);
    }
    /* A grant that falls: a track that was refused its copy lowers the pool by eight extents. */
    assert(keep_room_of(14, 5, 41) == 6 && keep_room_of(12, 5, 41) == 4 && keep_room_of(8, 5, 41) == 0 && keep_room_of(6, 5, 41) == 0 && keep_room_of(0, 0, 41) == 0);
    puts("PASS packed stems take only what a deck is granted beyond its floor and its cues");
}
static void hold_with(struct deck *d, int64_t *at, double seconds, const float *levels) { levels_now = levels; hold_still(d, at, seconds); levels_now = NULL; }
__attribute__((no_sanitize("thread"))) static uint32_t have_now(struct deck *d, unsigned r) { const struct xz_oc_file *f = &d->s->assets.role[r]; uint32_t n = 0; void **at = *(void **volatile *)&f->held_at; if (at) for (uint32_t e = 0; e < xz_oc_hold_need(f); e++) n += at[e] != NULL; return n; }
__attribute__((no_sanitize("thread"))) static unsigned lend_now(struct deck *d) { return *(volatile unsigned *)&d->s->flat->lend; }
__attribute__((no_sanitize("thread"))) static unsigned held_now(struct deck *d) { return *(volatile uint16_t *)&d->s->flat->held; }
__attribute__((no_sanitize("thread"))) static unsigned proven_now(struct deck *d, unsigned r) { const struct xz_oc_file *f = &d->s->assets.role[r]; unsigned n = 0; const unsigned char *bits = *(unsigned char *volatile *)&f->proven; if (bits) for (uint32_t i = 0; i < f->page_count; i++) n += bits[i >> 3] >> (i & 7u) & 1u; return n; }
static unsigned pool_held(struct deck *d) { struct xz_stem_pool_status now; xz_stem_pool_status(&now); return now.holder[d->s->flat->holder].held; }
/* One deck with a track longer than its grant (10 of 12 extents), VOCAL muted. keep_least is 2 here: the deck's start cue
   wishes for 5 segments, so 5 extents may hold packed stems, and a stem file is 3. */
static void keep(const char *source) {
    static const float no_drums[4] = {0, 1, 1, 1}, all[4] = {1, 1, 1, 1};
    keep_least = 2;
    static struct deck d; d = (struct deck){.path = source, .owned = 1}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    const unsigned mute = 2, drums = 0; /* block() */
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&recording, 1, __ATOMIC_RELAXED);
    hold_still(&d, &at, 7); assert(!kept_now(&d, mute) && !lend_now(&d));      /* the recording is behind: the stick is its own */
    __atomic_store_n(&recording, 0, __ATOMIC_RELAXED);
    const struct xz_oc_file *file = &d.s->assets.role[mute]; const struct xz_oc_page *last = file->pages + file->page_count - 1;
    const uint32_t pieces = (uint32_t)((last->offset + last->compressed + XZ_OC_KEEP_PIECE - 1) / XZ_OC_KEEP_PIECE), blocks = xz_oc_hold_need(file); const double began = now_s();
    assert(blocks == 3);
    while (kept_now(&d, mute) < pieces) { hold_still(&d, &at, .25); assert(now_s() - began < 40); }
    for (unsigned r = 0; r < 4; r++) assert(r == mute || !kept_now(&d, r));
    pthread_mutex_lock(&gate); struct cached *c = cache_of(fileno(d.s->assets.role[mute].file)); const unsigned in_cache = cached_pages(c), pages = c->pages; pthread_mutex_unlock(&gate);
    hold_still(&d, &at, .5);
    printf("  %u pieces of the muted stem in memory after %.1f s, in %u extents; %u segments decoded; %u of %u pages left in the kernel's cache\n", pieces, now_s() - began, have_now(&d, mute), held_now(&d), in_cache, pages);
    /* No second copy of the stem: what may be left is what was asked for ahead (xz_oc_ask), 32 of the kernel's pages to a page. */
    assert(have_now(&d, mute) == blocks && lend_now(&d) == blocks && held_now(&d) == 10 - blocks && pool_held(&d) == 10 && in_cache < XZ_OC_ASK_PAGES * 32u);
    /* A jump to a part the store does not hold: no page of that stem is read from the file, and each is held to its hash once. */
    unsigned jumps = 0; const unsigned proven_before = proven_now(&d, mute);
    for (unsigned turn = 0; turn < 3; turn++) {
        int64_t to = 44100 * 88; while (to > 0 && (lead_ms(d.s, to) || lead_ms(d.s, to - 44100) || lead_ms(d.s, to + 44100 * 2))) to -= 44100;
        if (to <= 0) break;
        pthread_mutex_lock(&gate); c->there = c->waited = 0; pthread_mutex_unlock(&gate);
        at = to; jumps++; double away = now_s(); int back = 0;
        for (unsigned n = 0; n < 200 && !back; n++) { hold_still(&d, &at, 512. / 44100); back = lead_ms(d.s, at) > 0; }
        pthread_mutex_lock(&gate); printf("  jump %u: stems after %.0f ms, %u pages of the stem read from the file\n", jumps, (now_s() - away) * 1000, c->there + c->waited);
        assert(back && !c->there && !c->waited); pthread_mutex_unlock(&gate);
        hold_still(&d, &at, 2);
    }
    assert(jumps && kept_now(&d, mute) == pieces && proven_now(&d, mute) > proven_before);
    /* A byte goes wrong in memory, in a page that has not been decoded from there: the page is found out, read from the stick
       instead, and what is heard is right (the deck has its stems; block() would starve for a damaged page of the muted stem). */
    {
        const struct xz_oc_file *f = &d.s->assets.role[mute]; uint32_t page = UINT32_MAX;
        for (uint32_t i = f->page_count - 2; i > 0 && page == UINT32_MAX; i--) {
            const int64_t frame = (int64_t)i * (XZ_OC_PAGE / 4);
            /* Not beside a decoded page: the worker may be at it now, with the right bytes already read. */
            unsigned beside = 0; for (unsigned k = 0; k < XZ_OC_PAGE_SLOTS; k++) { const uint32_t c8 = f->cached_page[k]; beside |= c8 != UINT32_MAX && i + 3 >= c8 && i <= c8 + 3; }
            if (!beside && !(f->proven[i >> 3] >> (i & 7u) & 1u) && !lead_ms(d.s, frame + 100) && frame + 44100 * 3 < (int64_t)d.frames) page = i;
        }
        assert(page != UINT32_MAX);
        const uint64_t byte = f->pages[page].offset + f->pages[page].compressed / 2; const uint32_t piece = (uint32_t)(byte / XZ_OC_KEEP_PIECE);
        ((unsigned char *)f->held_at[piece / XZ_OC_HOLD_PIECES])[(size_t)(piece % XZ_OC_HOLD_PIECES) * XZ_OC_KEEP_PIECE + (size_t)(byte % XZ_OC_KEEP_PIECE)] ^= 0x40;
        pthread_mutex_lock(&gate); c->there = c->waited = 0; pthread_mutex_unlock(&gate);
        at = (int64_t)page * (XZ_OC_PAGE / 4) + 100; int back = 0; const uint32_t before = __atomic_load_n(&d.s->damaged_count, __ATOMIC_RELAXED);
        for (unsigned n = 0; n < 300 && !back; n++) { hold_still(&d, &at, 512. / 44100); back = lead_ms(d.s, at) > 0; }
        pthread_mutex_lock(&gate); const unsigned read = c->there + c->waited; pthread_mutex_unlock(&gate);
        printf("  a wrong byte in memory: the page was read from the stick (%u), %u pieces left of %u\n", read, kept_now(&d, mute), pieces);
        assert(back && read >= 1 && kept_now(&d, mute) < pieces && __atomic_load_n(&d.s->damaged_count, __ATOMIC_RELAXED) == before);
        __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED); /* as if ten seconds had passed */
        const double again = now_s(); while (kept_now(&d, mute) < pieces) { hold_still(&d, &at, .25); assert(now_s() - again < 20); } /* and comes back */
    }
    /* Mutes in time with the music, VOCAL and DRUMS in turn and all stems in between: nothing is read and nothing given up. */
    __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED);
    for (unsigned turn = 0; turn < 12; turn++) hold_with(&d, &at, .3, turn % 3 == 0 ? no_drums : turn % 3 == 1 ? all : NULL);
    assert(kept_now(&d, mute) == pieces && !kept_now(&d, drums) && have_now(&d, mute) == blocks);
    /* DRUMS stay muted: their file comes, and VOCAL keeps what is left of the five extents, its part nearest the playhead. */
    __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED);
    const double changed = now_s();
    while (!(have_now(&d, drums) == xz_oc_hold_need(&d.s->assets.role[drums]) && d.s->assets.role[drums].kept_count && xz_oc_hold_whole(&d.s->assets.role[drums]))) {
        hold_with(&d, &at, .25, no_drums); __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED); assert(now_s() - changed < 60);
    }
    printf("  DRUMS muted instead: %u extents for DRUMS, %u still for VOCAL, %u segments decoded, after %.1f s\n", have_now(&d, drums), have_now(&d, mute), held_now(&d), now_s() - changed);
    assert(have_now(&d, drums) == 3 && have_now(&d, mute) == 2 && lend_now(&d) == 5 && pool_held(&d) == 10 && held_now(&d) == 5);
    /* Another deck takes two extents of the pool: this one's grant falls to 8, three for packed stems. The earlier mix's go. */
    const int other = xz_stem_pool_join(); assert(other >= 0);
    struct xz_stem_want some = {XZ_STEM_PRELOAD, 2, 0, 1u << 30, 0}; xz_stem_pool_want(other, &some);
    hold_with(&d, &at, 1.5, no_drums);
    printf("  the grant falls to %u: %u extents for DRUMS, %u for VOCAL, %u segments decoded\n", xz_stem_pool_grant(d.s->flat->holder), have_now(&d, drums), have_now(&d, mute), held_now(&d));
    assert(xz_stem_pool_grant(d.s->flat->holder) == 8 && have_now(&d, drums) == 3 && !have_now(&d, mute) && held_now(&d) == 5 && pool_held(&d) == 8);
    struct xz_stem_want none = {XZ_STEM_IDLE, 0, 0, 0, 0}; xz_stem_pool_want(other, &none); xz_stem_pool_leave(other);
    /* A piece that cannot be read: tried once, and what is there stays. */
    snprintf(keep_off_file, sizeof keep_off_file, "/"); hold_with(&d, &at, 2.5, no_drums); assert(!kept_now(&d, drums) && !lend_now(&d) && pool_held(&d) == held_now(&d));
    snprintf(keep_off_file, sizeof keep_off_file, "/nonexistent"); __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED);
    { const double on = now_s(); while (kept_now(&d, drums) < 5) { hold_with(&d, &at, .25, no_drums); assert(now_s() - on < 20); } }
    pthread_mutex_lock(&gate); pread_fails = 1; preads = 0; pthread_mutex_unlock(&gate); hold_with(&d, &at, .5, no_drums);
    const uint32_t some_kept = kept_now(&d, drums); hold_with(&d, &at, 3, no_drums); assert(some_kept && kept_now(&d, drums) == some_kept);
    pthread_mutex_lock(&gate); assert(preads == 1); pread_fails = 0; pthread_mutex_unlock(&gate); try_again(&d);
    /* A deck has just jumped: nothing is read. Then calm again. */
    __atomic_store_n(&any_out_ms, worker_ms() | 1u, __ATOMIC_RELAXED);
    const uint32_t stood = kept_now(&d, drums); hold_with(&d, &at, 3, no_drums); assert(kept_now(&d, drums) == stood);
    __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED); hold_with(&d, &at, 3, no_drums); assert(kept_now(&d, drums) > stood);
    /* The track leaves: every extent is the pool's again. */
    xz_oc_stream_close(d.s); free(d.pcm);
    struct xz_stem_pool_status pool; xz_stem_pool_status(&pool);
    unsigned still = 0; for (unsigned h = 0; h < XZ_STEM_HOLDERS; h++) still += pool.holder[h].held + pool.holder[h].joined;
    assert(!pool.lost && !still);
    puts("PASS the stems a mix needs are in memory for a jump, within the deck's grant, checked once, and gone with the track");
}

/* A deck with seconds ahead jumps while its worker builds chunks of all four stems far from there: the worker leaves the chunk after
   the page it is at. Counted in pages: the one it is at, and one or two of the new place. */
static void leave(const char *source) {
    static struct deck d; d = (struct deck){.path = source, .owned = 1}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    unsigned jumps = 0, most = 0, all = 0, seed = 4711; double worst = 0; const double began = now_s();
    while (jumps < 12) {
        assert(now_s() - began < 70);
        hold_still(&d, &at, .02 + (dice(&seed) % 100) / 1000.);
        int64_t to = (int64_t)(dice(&seed) % (44100u * 85u));
        if (lead_ms(d.s, at) < 3000 || lead_ms(d.s, to) || lead_ms(d.s, to + 44100)) continue;
        pthread_mutex_lock(&gate); const unsigned before = pages_there + pages_waited; pthread_mutex_unlock(&gate);
        const double away = now_s(); at = to; int back = 0;
        for (unsigned n = 0; n < 400 && !back; n++) { hold_still(&d, &at, 512. / 44100); back = lead_ms(d.s, at) > 0; }
        assert(back); const double took = now_s() - away;
        pthread_mutex_lock(&gate); const unsigned pages = pages_there + pages_waited - before; pthread_mutex_unlock(&gate);
        jumps++; all += pages; if (pages > most) most = pages; if (took > worst) worst = took;
    }
    printf("  %u jumps: %.1f pages read until the stems are back, at most %u; at most %.0f ms\n", jumps, (double)all / jumps, most, worst * 1000);
    assert(most <= 3);
    xz_oc_stream_close(d.s); free(d.pcm);
    puts("PASS a worker that builds elsewhere notices a jump at the next stem");
}

/* ---- wait ---- */
static long field(const char *line, const char *name, int base) {
    char key[40]; snprintf(key, sizeof key, " %s=", name); const char *at = strstr(line, key);
    if (!at) { fprintf(stderr, "no %s in: %s\n", name, line); abort(); }
    return strtol(at + strlen(key), NULL, base);
}
/* A deck of 1/2, then one of 3/4, plays with VOCAL muted and jumps to a part that is not built, over a slow stick: one line, and
   its parts add up to what was heard. Then the same jump with every stem at 100 %: nothing was heard, and nothing is said. */
static void wait_line(const char *source) {
    static const float all[4] = {1, 1, 1, 1}; float pcm[1024];
    for (int owned = 0; owned < 2; owned++) for (int muted = 1; muted >= 0; muted--) {
        struct deck d = {.path = source, .owned = owned}; int64_t at = 44100 * 2; open_deck(&d); xz_oc_stream_position(d.s, (int32_t)at);
        __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
        double began = now_s(); uint64_t n = 0;
#define PLAY(until) for (; !(until); n++, at += 512) { \
            assert(now_s() - began < 120); while (now_s() - began < (double)n * 512 / 44100) rest(.001); \
            if (muted) block(&d, at); else { memcpy(pcm, d.pcm + at * 2, sizeof pcm); xz_oc_stream_mix4_trace(d.s, pcm, 512, at, all, NULL); } }
        PLAY(lead_ms(d.s, at) >= 3000 && n > 200);
        pthread_mutex_lock(&said_lock); const unsigned before = saids; pthread_mutex_unlock(&said_lock);
        struct xz_oc_status was; xz_oc_stream_status(d.s, &was);
        at = 44100 * (70 - 10 * (owned * 2 + !muted)); assert(!lead_ms(d.s, at)); /* each to a part no deck before it has read */
        const uint64_t jumped = n; uint64_t back = 0;
        PLAY(lead_ms(d.s, at) && (back = back ? back : n) && n > back + 40); /* and half a second more: the worker has seen that it is over */
        struct xz_oc_status now; xz_oc_stream_status(d.s, &now);
        pthread_mutex_lock(&said_lock); const unsigned lines = saids - before; char line[240]; snprintf(line, sizeof line, "%s", lines ? said[before & 7u] : ""); pthread_mutex_unlock(&said_lock);
        if (!muted) { assert(now.starve_runs == was.starve_runs && !lines); }
        else {
            const long heard = (long)((back - jumped) * 512 * 1000 / 44100);
            printf("  deck %s, away %ld ms: %s\n", owned ? "3/4" : "1/2", heard, line);
            assert(now.starve_runs > was.starve_runs && lines == 1);
            assert(strstr(line, owned ? " deck=3/4 " : " deck=1/2 ") && strstr(line, " cause=jump "));
            const long silent = field(line, "silent_ms", 10), seen = field(line, "seen_ms", 10), first = field(line, "first_ms", 10), stick_ms = field(line, "stick_ms", 10);
            assert(silent > 0 && labs(silent - heard) <= 40);           /* what the audio thread counted is what the deck was away */
            assert(seen >= 0 && seen <= silent && first > 0 && seen + first <= silent + 40);
            assert(stick_ms > 0 && stick_ms <= first && field(line, "stick_kib", 10) > 16); /* the page came from the stick, which is slow here */
            assert(field(line, "steps", 10) >= 1 && field(line, "total_ms", 10) >= first && field(line, "aimed_ms", 10) >= 0);
            assert(field(line, "minus", 16) == 4 && field(line, "sum", 16) == 0xb); /* the track less VOCAL */
            assert(strstr(line, " segment=new ") || strstr(line, " segment=held "));
            assert(strstr(line, " doing=") && field(line, "doing_ms", 10) >= field(line, "doing_cpu_ms", 10) && field(line, "first_cpu_ms", 10) <= field(line, "first_ms", 10) + 2);
            assert(field(line, "store_ms", 10) > 1000); /* the store was there long before: the deck played three seconds from it */
        }
        __atomic_store_n(&slow, 0, __ATOMIC_RELEASE);
        xz_oc_stream_close(d.s); free(d.pcm);
    }
#undef PLAY
    puts("PASS a wait after a jump is one line that says where it went, and a jump that is not heard is none");
}
/* ---- gone ---- */
/* A deck of 1/2 has the muted stem in memory, in extents of its grant. Then one stem page cannot be read from the stick, twice
   running: the store fails and gives its segments back, the deck plays on (its windows read the stick, which answers again),
   and the extents with the packed stem go back with the segments, not at the unload. */
static void gone(const char *source) {
    keep_least = 2;
    static struct deck d; d = (struct deck){.path = source, .owned = 0}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    const unsigned mute = 2; const double began = now_s();
    while (!d.s->flat || have_now(&d, mute) < 2) { hold_still(&d, &at, .25); __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED); assert(now_s() - began < 40); }
    const int holder = d.s->flat->holder; assert(pool_held(&d) > have_now(&d, mute));
    __atomic_store_n(&fread_fails, 2, __ATOMIC_RELEASE);
    at = 44100 * 80; /* a part that is not built: a page of the other stems has to come from the stick */
    for (double t = now_s(); !__atomic_load_n(&d.s->flat_failed, __ATOMIC_RELAXED);) { hold_still(&d, &at, .05); assert(now_s() - t < 20); }
    hold_still(&d, &at, 1.5);
    assert(__atomic_load_n(&d.s->state, __ATOMIC_ACQUIRE) != XZ_OC_ERROR); /* it plays on */
    struct xz_stem_pool_status pool; xz_stem_pool_status(&pool);
    printf("  the store failed: %u extents still hold packed stems, the deck holds %u of the pool\n", have_now(&d, mute), pool.holder[holder].held);
    assert(!have_now(&d, mute) && !pool.holder[holder].held);
    __atomic_store_n(&fread_fails, 0, __ATOMIC_RELEASE);
    xz_oc_stream_close(d.s); free(d.pcm);
    puts("PASS a store that fails gives back the extents of its packed stems too");
}
/* ---- late ---- */
/* A track is loaded while every place in the stem pool is still taken (the track before it on this deck, or the second track of a
   deck of 3/4, is not closed yet). The place comes free a moment later. The deck plays with VOCAL muted from the start: its
   store has to be there soon after the place is, not at the next look five seconds on. */
static void late(const char *source) {
    int other[XZ_STEM_HOLDERS]; for (unsigned i = 0; i < XZ_STEM_HOLDERS; i++) { other[i] = xz_stem_pool_join(); assert(other[i] >= 0); }
    static struct deck d; d = (struct deck){.path = source, .owned = 0}; open_deck(&d); int64_t at = 44100 * 5; xz_oc_stream_position(d.s, (int32_t)at);
    for (double t = now_s(); __atomic_load_n(&d.s->capture_state, __ATOMIC_ACQUIRE) != 3;) { assert(now_s() - t < 20); rest(.01); } /* lined up from the file */
    rest(.3); assert(!__atomic_load_n(&d.s->flat, __ATOMIC_SEQ_CST)); /* it has asked, and there was no place */
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    pthread_mutex_lock(&said_lock); const unsigned before = saids; pthread_mutex_unlock(&said_lock);
    const double began = now_s(); double freed = 0, back = 0; unsigned without = 0;
    for (uint64_t n = 0; now_s() - began < 8 && !back; n++, at += 512) {
        while (now_s() - began < (double)n * 512 / 44100) rest(.001);
        if (!freed && now_s() - began >= .3) { xz_stem_pool_leave(other[0]); freed = now_s(); }
        block(&d, at);
        struct xz_oc_status now; xz_oc_stream_status(d.s, &now);
        if (now.starvation) without++; else if (freed && __atomic_load_n(&d.s->flat, __ATOMIC_SEQ_CST) && lead_ms(d.s, at)) back = now_s();
    }
    hold_still(&d, &at, .5);
    pthread_mutex_lock(&said_lock); char line[240]; snprintf(line, sizeof line, "%s", saids > before ? said[before & 7u] : "(no line)"); pthread_mutex_unlock(&said_lock);
    printf("  a place in the pool came free after 0.3 s: the store had the playhead %.0f ms later; %u ms of that without stems; %s\n", back ? (back - freed) * 1000 : -1., without * 512u * 1000u / 44100u, line);
    assert(back && back - freed < .6);
    for (unsigned i = 1; i < XZ_STEM_HOLDERS; i++) xz_stem_pool_leave(other[i]);
    xz_oc_stream_close(d.s); free(d.pcm);
    puts("PASS a deck that found the pool full has its store soon after a place is free");
}
/* ---- stuck ---- */
/* A deck plays with VOCAL muted and its stem is on its way into memory, piece by piece. Another deck begins a track load, and
   the stick answers nothing for 0.8 s (the load has it). 0.1 s into that the deck jumps to a part that is not built but whose
   stem is in memory already: the worker must be free to build it. A worker that had begun one more piece for later sat in
   that read until the stick answered. */
static void stuck(const char *source) {
    keep_least = 2;
    static struct deck d; d = (struct deck){.path = source, .owned = 1}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    const unsigned mute = 2; const struct xz_oc_file *file = &d.s->assets.role[mute];
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    unsigned turns = 0; long worst = 0;
    for (const double began = now_s(); turns < 3;) {
        assert(now_s() - began < 60);
        hold_still(&d, &at, .1); __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED);
        /* a place that is in memory, not built, and has three seconds after it that are neither */
        int64_t to = -1;
        for (int64_t c = (int64_t)(d.frames / XZ_OC_FLAT_CHUNK) - 12; c > 4 && to < 0; c--) {
            const int64_t frame = c * XZ_OC_FLAT_CHUNK + 2000;
            if (!lead_ms(d.s, frame) && !lead_ms(d.s, frame + XZ_OC_FLAT_CHUNK) && xz_oc_hold_has(file, frame, 44100 * 2)) to = frame;
        }
        if (to < 0 || xz_oc_hold_whole(file)) { assert(!xz_oc_hold_whole(file) || turns); if (xz_oc_hold_whole(file)) break; continue; }
        __atomic_store_n(&loading, 1, __ATOMIC_RELEASE);
        pthread_mutex_lock(&gate); stands_until = now_s() + .8; pthread_mutex_unlock(&gate);
        hold_still(&d, &at, .1);
        pthread_mutex_lock(&said_lock); const unsigned before = saids; pthread_mutex_unlock(&said_lock);
        at = to; int back = 0; unsigned blocks = 0;
        for (; blocks < 200 && !back; blocks++) { hold_still(&d, &at, 512. / 44100); back = lead_ms(d.s, at) > 0; }
        hold_still(&d, &at, .9); __atomic_store_n(&loading, 0, __ATOMIC_RELEASE);
        pthread_mutex_lock(&said_lock); char line[400]; snprintf(line, sizeof line, "%s", saids > before ? said[before & 7u] : "(no line)"); pthread_mutex_unlock(&said_lock);
        const long away = (long)blocks * 512 * 1000 / 44100; turns++;
        printf("  the stick stands for 0.8 s, jump 0.1 s into it: stems after %ld ms: %s\n", away, line);
        if (away > worst) worst = away;
        hold_still(&d, &at, 1);
    }
    assert(turns && worst < 150);
    assert(!__atomic_load_n(&said_deaf, __ATOMIC_RELAXED)); /* a stick that stands for a while is not one that reads nothing ahead */
    xz_oc_stream_close(d.s); free(d.pcm);
    puts("PASS a deck's worker begins no read for later while another deck loads, and is free for a jump");
}
/* ---- deaf ---- */
/* A stick that reads nothing ahead when asked (a file system that takes the asking and does nothing). Two pages in a row that
   were asked for later are still not there when the deck needs them, or after two seconds; then the stream has learnt it,
   says so once, asks no more and reads and waits as it did before there was any asking: its store is built at the old pace. */
static void deaf(const char *source) {
    __atomic_store_n(&ask_brings_nothing, 1, __ATOMIC_RELEASE);
    static struct deck d; d = (struct deck){.path = source, .owned = 1}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    const double began = now_s(); double learnt = 0;
    while (!learnt) { hold_still(&d, &at, .1); assert(now_s() - began < 9); if (__atomic_load_n(&said_deaf, __ATOMIC_RELAXED)) learnt = now_s() - began; }
    pthread_mutex_lock(&gate); const unsigned asked = asks_later; pthread_mutex_unlock(&gate);
    const uint32_t before = built(d.s);
    hold_still(&d, &at, 3);
    pthread_mutex_lock(&gate); const unsigned after = asks_later; pthread_mutex_unlock(&gate);
    printf("  learnt after %.1f s and %u asks for later; in the 3 s after it %u more asks, %u chunks built, %llu ms ahead\n", learnt, asked, after - asked, built(d.s) - before, (unsigned long long)lead_ms(d.s, at));
    assert(learnt < 6 && __atomic_load_n(&said_deaf, __ATOMIC_RELAXED) == 1 && after == asked && built(d.s) - before >= 8 && lead_ms(d.s, at) >= 3000);
    __atomic_store_n(&ask_brings_nothing, 0, __ATOMIC_RELEASE);
    xz_oc_stream_close(d.s); free(d.pcm);
    puts("PASS a stick that reads nothing ahead when asked is found out after two pages, and read as before from then on");
}
/* ---- extent ---- */
/* The system is slow to give an extent: 1.5 s each (on the unit 0.4 to 2.5 s when memory is at its floor after a track load).
   A deck that plays with VOCAL muted and whose grant has just grown jumps to a segment it does not hold. Its worker must not be
   the one that waits for the system: it is told "not yet", takes the place of its own furthest segment, and the stems are
   there in the time of a page. NO_HELPER=1 is the pool as it was (the worker allocates): the jump waits out the allocation. */
static int helper_wanted, alloc_slow; /* atomic */
int xz_stem_pool_host_helper(void) { return __atomic_load_n(&helper_wanted, __ATOMIC_ACQUIRE); }
void xz_stem_pool_host_alloc(void) { if (__atomic_load_n(&alloc_slow, __ATOMIC_ACQUIRE)) rest(1.5); }
static int system_refuses; /* atomic: the reason, as xz_stem_pool_refusal gives it */
int xz_stem_pool_host_refuse(void) { return __atomic_load_n(&system_refuses, __ATOMIC_ACQUIRE); }
static void extent(const char *source) {
    __atomic_store_n(&helper_wanted, !getenv("NO_HELPER"), __ATOMIC_RELEASE);
    static struct deck d; d = (struct deck){.path = source, .owned = 1}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    for (double t = now_s(); !__atomic_load_n(&d.s->flat, __ATOMIC_SEQ_CST) || held_now(&d) < 3 || lead_ms(d.s, at) < 3000;) { hold_still(&d, &at, .1); assert(now_s() - t < 30); } /* three segments, quickly */
    __atomic_store_n(&alloc_slow, 1, __ATOMIC_RELEASE);
    unsigned jumps = 0; long worst = 0;
    for (unsigned turn = 0; turn < 4; turn++) {
        /* the pool is asked for more (the grant is ten), and the system takes its time; half a second into that, the jump */
        hold_still(&d, &at, 2.0);
        int64_t to = 0;
        for (int64_t c = (int64_t)(d.frames / XZ_OC_FLAT_CHUNK) - 12; c > 4 && !to; c--) {
            const int64_t frame = c * XZ_OC_FLAT_CHUNK + 2000;
            if (!d.s->flat->seg[xz_oc_flat_segment_of(d.s->flat, frame)] && !d.s->flat->seg[xz_oc_flat_segment_of(d.s->flat, frame + 3 * XZ_OC_FLAT_CHUNK)]) to = frame;
        }
        if (!to) break;
        pthread_mutex_lock(&said_lock); const unsigned before = saids; pthread_mutex_unlock(&said_lock);
        at = to; jumps++; int back = 0; unsigned blocks = 0;
        for (; blocks < 400 && !back; blocks++) { hold_still(&d, &at, 512. / 44100); back = lead_ms(d.s, at) > 0; }
        hold_still(&d, &at, .5);
        pthread_mutex_lock(&said_lock); char line[400]; snprintf(line, sizeof line, "%s", saids > before ? said[before & 7u] : "(no line)"); pthread_mutex_unlock(&said_lock);
        const long away = (long)blocks * 512 * 1000 / 44100;
        printf("  the system takes 1.5 s for an extent; jump %u: stems after %ld ms, %u segments held: %s\n", jumps, away, held_now(&d), line);
        if (away > worst) worst = away;
    }
    assert(jumps >= 2 && worst < 150);
    __atomic_store_n(&alloc_slow, 0, __ATOMIC_RELEASE);
    /* and the grant is filled all the same, by the helper */
    for (double t = now_s(); held_now(&d) + lend_now(&d) < 10;) { hold_still(&d, &at, .1); assert(now_s() - t < 20); }
    xz_oc_stream_close(d.s); free(d.pcm);
    /* The track has left: its extents wait some seconds for the stream that follows (there is room here), then go back. */
    struct xz_stem_pool_status pool; xz_stem_pool_status(&pool); assert(!pool.lost);
    if (!getenv("NO_HELPER")) {
        printf("  after the unload %u extents are kept as spares\n", pool.spare); assert(pool.spare >= 8 && pool.mapped == pool.spare);
        const double left = now_s();
        do { rest(.25); xz_stem_pool_status(&pool); assert(now_s() - left < 12); } while (pool.mapped);
        printf("  and are given back %.1f s later\n", now_s() - left); assert(now_s() - left >= 7);
        /* The RAM disk is full when the next track comes: the helper is refused, the stream says so once, nothing is mapped and
           the deck plays on; when there is room again the store comes without anybody asking the system but the helper. */
        __atomic_store_n(&system_refuses, 2, __ATOMIC_RELEASE);
        d = (struct deck){.path = source, .owned = 1}; open_deck(&d); at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
        hold_still(&d, &at, 3);
        xz_stem_pool_status(&pool);
        printf("  the RAM disk is full: said %u times, %u extents mapped\n", __atomic_load_n(&said_refused, __ATOMIC_RELAXED), pool.mapped);
        assert(__atomic_load_n(&said_refused, __ATOMIC_RELAXED) == 1 && !pool.mapped && __atomic_load_n(&d.s->state, __ATOMIC_ACQUIRE) != XZ_OC_ERROR);
        __atomic_store_n(&system_refuses, 0, __ATOMIC_RELEASE);
        for (double t = now_s(); !__atomic_load_n(&said_admitted, __ATOMIC_RELAXED) || lead_ms(d.s, at) < 1000;) { hold_still(&d, &at, .1); assert(now_s() - t < 12); }
        assert(__atomic_load_n(&said_refused, __ATOMIC_RELAXED) == 1);
        xz_oc_stream_close(d.s); free(d.pcm);
    }
    puts("PASS no deck's worker waits for the system to give an extent");
}
/* ---- near ---- */
/* A deck whose grant has no extent to spare for packed stems (as on the unit: 9 granted, 8 the floor; here keep_least is
   beyond any grant): the muted stem is read ahead into the kernel's cache instead, within the ledger's share, and a jump to a
   part that is not built waits for no stick. Nothing of it is in pool memory. */
static void near_cache(const char *source) {
    keep_least = 99;
    assert(!keep_share(((uint64_t)80 << 20) - 1, 1, 50) && keep_share((uint64_t)164 << 20, 1, 0) == 853 && keep_share((uint64_t)164 << 20, 4, 0) == 213);
    assert(keep_share((uint64_t)90 << 20, 1, 50) == 50 && keep_share((uint64_t)90 << 20, 4, 300) == 55); /* short: no more, or less */
    static struct deck d; d = (struct deck){.path = source, .owned = 1}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    const unsigned mute = 2;
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE); __atomic_store_n(&memory, (uint64_t)400 << 20, __ATOMIC_RELAXED);
    const struct xz_oc_file *file = &d.s->assets.role[mute]; const struct xz_oc_page *last = file->pages + file->page_count - 1;
    const uint32_t pieces = (uint32_t)((last->offset + last->compressed + XZ_OC_KEEP_PIECE - 1) / XZ_OC_KEEP_PIECE); const double began = now_s();
    while (*(volatile uint32_t *)&file->near_count < pieces) { hold_still(&d, &at, .25); __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED); assert(now_s() - began < 40); }
    pthread_mutex_lock(&gate); struct cached *c = cache_of(fileno(d.s->assets.role[mute].file)); const unsigned whole = cached_pages(c), pages = c->pages; pthread_mutex_unlock(&gate);
    printf("  no extent to spare: %u pieces, %u of %u pages of the muted stem in the kernel's cache after %.1f s; %u in pool memory\n", pieces, whole, pages, now_s() - began, kept_now(&d, mute));
    assert(whole + 2 >= pages && !kept_now(&d, mute) && !have_now(&d, mute) && !lend_now(&d));
    unsigned jumps = 0;
    for (unsigned turn = 0; turn < 3; turn++) {
        int64_t to = 44100 * 88; while (to > 0 && (lead_ms(d.s, to) || lead_ms(d.s, to - 44100) || lead_ms(d.s, to + 44100 * 2))) to -= 44100;
        if (to <= 0) break;
        pthread_mutex_lock(&gate); c->there = c->waited = 0; pthread_mutex_unlock(&gate);
        at = to; jumps++; int back = 0;
        for (unsigned n = 0; n < 200 && !back; n++) { hold_still(&d, &at, 512. / 44100); back = lead_ms(d.s, at) > 0; }
        pthread_mutex_lock(&gate); printf("  jump %u: %u of its pages there, %u waited for\n", jumps, c->there, c->waited);
        assert(back && c->there >= 1 && !c->waited); pthread_mutex_unlock(&gate);
        hold_still(&d, &at, 2);
    }
    printf("  after %u jumps %u of %u pieces are still there\n", jumps, *(volatile uint32_t *)&file->near_count, pieces);
    assert(jumps && *(volatile uint32_t *)&file->near_count == pieces);
    /* Memory gets short: all of it goes back. */
    __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&memory, (uint64_t)70 << 20, __ATOMIC_RELAXED); hold_still(&d, &at, 3.5); assert(!*(volatile uint32_t *)&file->near_count);
    pthread_mutex_lock(&gate); const unsigned left = cached_pages(c); pthread_mutex_unlock(&gate); assert(left < 40);
    xz_oc_stream_close(d.s); free(d.pcm);
    puts("PASS a stem the grant has no room for stays in the kernel's cache, and a jump still waits for no stick");
}
/* ---- quick ---- */
/* The stems of the mix are in memory, and the chunks the deck builds at leisure are slow (every stem, a page 110 ms, two
   cores): a jump to a part that is not built begins with the chunk the playhead stands in, not with one further on, and the
   stems are back in about the time of one page. Aimed by the slow chunks they came when the playhead reached the next chunk
   but one. Each jump lands 2000 frames into a chunk, 0.33 s before its end. */
static void quick(const char *source) {
    keep_least = 2;
    static struct deck d; d = (struct deck){.path = source, .owned = 1}; open_deck(&d); int64_t at = 44100 * 2; xz_oc_stream_position(d.s, (int32_t)at);
    const unsigned mute = 2;
    const struct xz_oc_file *file = &d.s->assets.role[mute]; const struct xz_oc_page *last = file->pages + file->page_count - 1;
    const uint32_t pieces = (uint32_t)((last->offset + last->compressed + XZ_OC_KEEP_PIECE - 1) / XZ_OC_KEEP_PIECE);
    const double began = now_s();
    while (kept_now(&d, mute) < pieces) { hold_still(&d, &at, .25); __atomic_store_n(&any_out_ms, 0, __ATOMIC_RELAXED); assert(now_s() - began < 40); }
    __atomic_store_n(&slow, 1, __ATOMIC_RELEASE);
    hold_still(&d, &at, 4); /* chunks at leisure, on the slow cores: that is the figure the aim went by */
    unsigned jumps = 0; long worst = 0;
    for (unsigned turn = 0; turn < 6; turn++) {
        int64_t to = 0;
        for (int64_t c = (int64_t)(d.frames / XZ_OC_FLAT_CHUNK) - 12; c > 4 && !to; c--) {
            const int64_t frame = c * XZ_OC_FLAT_CHUNK + 2000;
            if (!lead_ms(d.s, frame) && !lead_ms(d.s, frame + XZ_OC_FLAT_CHUNK) && !lead_ms(d.s, frame + 2 * XZ_OC_FLAT_CHUNK)) to = frame;
        }
        if (!to) break;
        pthread_mutex_lock(&said_lock); const unsigned before = saids; pthread_mutex_unlock(&said_lock);
        at = to; jumps++; int back = 0; unsigned blocks = 0;
        for (; blocks < 400 && !back; blocks++) { hold_still(&d, &at, 512. / 44100); back = lead_ms(d.s, at) > 0; }
        hold_still(&d, &at, 1.5);
        pthread_mutex_lock(&said_lock); char line[240]; snprintf(line, sizeof line, "%s", saids > before ? said[before & 7u] : ""); pthread_mutex_unlock(&said_lock);
        const long away = (long)blocks * 512 * 1000 / 44100;
        printf("  jump %u: stems after %ld ms: %s\n", jumps, away, line);
        assert(back && line[0] && field(line, "aimed_ms", 10) == 0 && field(line, "stick_kib", 10) == 0);
        if (away > worst) worst = away;
    }
    assert(jumps >= 3 && worst < 300);
    xz_oc_stream_close(d.s); free(d.pcm);
    puts("PASS after a jump the chunk under the playhead is built first when it can be there in time");
}
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0); assert(argc > 1);
    if (getenv("STICK_MBS")) stick_mbs = atof(getenv("STICK_MBS"));
    if (getenv("PAGE_MS")) page_ms = atof(getenv("PAGE_MS"));
    if (getenv("LOAD_MBS")) { load_mbs = atof(getenv("LOAD_MBS")); pthread_t t; if (load_mbs > 0) assert(!pthread_create(&t, NULL, other_use, NULL)); }
    if (getenv("MEMORY_MIB")) memory = (uint64_t)atoi(getenv("MEMORY_MIB")) << 20;
    if (getenv("SKIP_S")) skip_s = atof(getenv("SKIP_S"));
    if (getenv("CALM_S")) calm_s = atof(getenv("CALM_S"));
    sem_init(&cores, 0, 2);
    if (!strcmp(argv[1], "aim")) aim();
    else if (!strcmp(argv[1], "turns")) turns(argv[2]);
    else if (!strcmp(argv[1], "behind")) behind(argv[2]);
    else if (!strcmp(argv[1], "chase")) chase(argv[2]);
    else if (!strcmp(argv[1], "check")) check(argv[2]);
    else if (!strcmp(argv[1], "first")) first(argv[2]);
    else if (!strcmp(argv[1], "cues")) cues(argv[2]);
    else if (!strcmp(argv[1], "modest")) modest(argv[2]);
    else if (!strcmp(argv[1], "ask")) ask(argv[2]);
    else if (!strcmp(argv[1], "leave")) leave(argv[2]);
    else if (!strcmp(argv[1], "keep")) keep(argv[2]);
    else if (!strcmp(argv[1], "room")) room();
    else if (!strcmp(argv[1], "near")) near_cache(argv[2]);
    else if (!strcmp(argv[1], "extent")) extent(argv[2]);
    else if (!strcmp(argv[1], "deaf")) deaf(argv[2]);
    else if (!strcmp(argv[1], "stuck")) stuck(argv[2]);
    else if (!strcmp(argv[1], "late")) late(argv[2]);
    else if (!strcmp(argv[1], "gone")) gone(argv[2]);
    else if (!strcmp(argv[1], "quick")) quick(argv[2]);
    else if (!strcmp(argv[1], "wait")) wait_line(argv[2]);
    else { assert(!strcmp(argv[1], "bench")); bench(argc, argv); }
    return 0;
}
