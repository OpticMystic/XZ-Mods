/* SPDX-License-Identifier: MIT */
/* Finding a track's stems (overcue_file.c, foreign_stems.c, extra_stems.c) on a stick with thousands of sets: what is
   read from the track, and how soon a lookup nobody waits for ends. verify_stem_lookup.py makes the stick and wraps
   fread, so every byte the engine reads is counted. */
#ifdef NDEBUG
#error The stem lookup acceptance requires active assertions
#endif
#define _POSIX_C_SOURCE 200809L
#include "../../extra_stems.h"
#include "../foreign_stems.h"
#include "../overcue.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BLOCK 32768u
static unsigned long long bytes_read; /* atomic */
size_t __real_fread(void *, size_t, size_t, FILE *);
size_t __wrap_fread(void *p, size_t size, size_t n, FILE *f) {
    size_t got = __real_fread(p, size, n, f);
    __atomic_add_fetch(&bytes_read, (unsigned long long)got * size, __ATOMIC_RELAXED);
    return got;
}
static unsigned long long taken(void) { return __atomic_exchange_n(&bytes_read, 0, __ATOMIC_RELAXED); }
static unsigned long long seen(void) { return __atomic_load_n(&bytes_read, __ATOMIC_RELAXED); }
static void nap(unsigned ms) { struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L}; nanosleep(&t, NULL); }

/* The deck moves on at the limit-th question. */
struct load { unsigned asked, limit; };
static int superseded(void *context) { struct load *l = context; return ++l->asked >= l->limit; }

static char path[4][1200];
static const char *at(unsigned slot, const char *root, const char *name) {
    assert(snprintf(path[slot], sizeof path[slot], "%s/Contents/%s", root, name) < (int)sizeof path[slot]);
    return path[slot];
}
/* A lookup that ends at the 4th question has read three or four blocks of the track, never all of it. */
#define ENDS_EARLY(call) do { \
    struct load l = {0, 4}; const struct xz_oc_open_options o = {superseded, &l, 0, 0}; (void)o; \
    taken(); call; unsigned long long n = taken(); \
    if (l.asked < 4 || l.asked > 8 || n < BLOCK || n > 8u * BLOCK) { \
        fprintf(stderr, "FAIL %s: asked %u times, read %llu bytes\n", #call, l.asked, n); exit(1); } } while (0)

static void quiet(const char *what, unsigned long long most) {
    unsigned long long n = taken();
    if (n > most) { fprintf(stderr, "FAIL %s: read %llu bytes, at most %llu expected\n", what, n, most); exit(1); }
}
/* Decks 3 and 4: the deck takes another track while its first one, large and without stems, is hashed. */
static void extra_decks(const char *huge, const char *next) {
    const struct xz_xp_stem_service *s = xz_extra_stems_service();
    struct xz_audio_status status;
    assert(!xz_extra_stems_start());
    xz_extra_stems_set_enabled(1);
    taken();
    s->commit(NULL, 0, s->prepare(NULL, 0, huge, 44100, 1000000, 0));
    for (unsigned i = 0; seen() < 4 * BLOCK && i < 5000; i++) nap(1);
    assert(seen() >= 4 * BLOCK);
    s->commit(NULL, 0, s->prepare(NULL, 0, next, 44100, 1000000, 0));
    for (unsigned i = 0; i < 5000; i++) {
        assert(!xz_extra_stems_get_status(0, &status));
        if (status.state == XZ_AUDIO_CACHE_MISSING) break;
        nap(1);
    }
    unsigned long long n = taken();
    xz_extra_stems_stop();
    if (status.state != XZ_AUDIO_CACHE_MISSING || n > 128u << 20) {
        fprintf(stderr, "FAIL decks 3/4: state %d after %llu bytes\n", (int)status.state, n); exit(1);
    }
}

int main(int argc, char **argv) {
    char folder[1200], error[160]; struct xz_oc_assets assets;
    assert(argc == 4);
    const char *sized = argv[1], *old = argv[2], *foreign = argv[3];

    /* 3,764 stems in an index past 4 MiB, each with the size of its track: a track without stems is not read at all. */
    assert(xz_oc_bundle(at(0, sized, "listed.mp3"), folder, sizeof folder) == 0);
    struct xz_oc_index_cache_stats stats; xz_oc_index_cache_stats(&stats);
    assert(stats.entries == 3764);
    taken();
    assert(xz_oc_bundle(at(0, sized, "plain.mp3"), folder, sizeof folder) == -1);
    assert(xz_oc_open(at(0, sized, "plain.mp3"), &assets, error, sizeof error) == -1);
    quiet("a track without stems", 0);
    /* The size only rules out: the same bytes under another name are found, other bytes of that size are not. */
    assert(!xz_oc_bundle(at(0, sized, "copy.mp3"), folder, sizeof folder) && strstr(folder, "/00000000000000aa"));
    assert(xz_oc_bundle(at(0, sized, "same-size.mp3"), folder, sizeof folder) == -1);

    /* One entry of an earlier version, without a size: it could name any track, so the content decides. */
    assert(!xz_oc_bundle(at(0, old, "copy.mp3"), folder, sizeof folder) && strstr(folder, "/00000000000000aa"));
    taken();
    assert(xz_oc_bundle(at(0, old, "plain.mp3"), folder, sizeof folder) == -1);
    assert(taken() >= 3u << 20);
    assert(xz_oc_bundle(at(0, old, "plain.mp3"), folder, sizeof folder) == -1);
    quiet("the second lookup of a track", 0);

    /* The deck moves on while the track is hashed. */
    const char *huge = at(1, old, "huge.wav");
    ENDS_EARLY(assert(xz_oc_bundle_with(huge, folder, sizeof folder, &o) == -1));
    ENDS_EARLY(assert(xz_oc_open_with(huge, &assets, error, sizeof error, &o) == -1));
    ENDS_EARLY(assert(!xz_oc_stream_open_owned(huge, 44100, 1000000, 0, error, sizeof error, superseded, &l)));
    /* An ended lookup leaves no verdict behind: the same track, loaded again, finds its stems. */
    ENDS_EARLY(assert(xz_oc_bundle_with(at(0, old, "copy2.mp3"), folder, sizeof folder, &o) == -1));
    assert(!xz_oc_bundle(at(0, old, "copy2.mp3"), folder, sizeof folder) && strstr(folder, "/00000000000000aa"));

    /* A stick with an RX3 set too: the track is read once for both lookups, and not at all when there is no set. */
    taken();
    assert(xz_oc_bundle(at(0, foreign, "plain.mp3"), folder, sizeof folder) == -1);
    assert(taken() >= 3u << 20);
    assert(!xz_foreign_open(at(0, foreign, "plain.mp3"), error, sizeof error));
    quiet("the RX3 lookup after the OverCue one", 65536);
    ENDS_EARLY(assert(!xz_foreign_open_with(at(0, foreign, "huge.wav"), error, sizeof error, &o)));
    assert(!xz_foreign_open(at(0, old, "huge.wav"), error, sizeof error));
    quiet("an RX3 folder without sets", 65536);
    /* The set itself, its track's hash known: every question asked while the package is checked can be the last one,
       and the set opens when none is. */
    const char *track = at(0, foreign, "Artist/Track.wav"); unsigned char sum[32];
    assert(xz_oc_file_hash(track, sum, NULL));
    for (unsigned limit = 1;; limit++) {
        struct load l = {0, limit}; const struct xz_oc_open_options o = {superseded, &l, 0, 0};
        struct xz_foreign_stems *set = xz_foreign_open_with(track, error, sizeof error, &o);
        if (set) { assert(l.asked < limit && limit > 20 && xz_foreign_stem_count(set) == 4); xz_foreign_close(set); break; }
        assert(l.asked == limit && limit < 10000);
    }

    extra_decks(huge, at(2, sized, "plain.mp3"));
    puts("PASS stem lookup: sizes spare the read, a superseded lookup ends, one read serves both catalogs");
    return 0;
}
