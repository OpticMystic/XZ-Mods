/* SPDX-License-Identifier: MIT */
/* What a deck's stems may wait for, and what they may not (stem_load_host.h): each case fails when its rule is gone.
 *
 *   test_stem_load <case> <stick made by stem_load_fixture.py>      run by verify_stem_load.py, on a fresh copy each */
#ifdef NDEBUG
#error assertions required
#endif
#include "stem_load_host.h"
#include "../../extra_stems.h"
#include <assert.h>
#include <dirent.h>

static void nap_ms(unsigned ms) { struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L}; nanosleep(&t, NULL); }
static struct xz_audio_status status(int deck) { struct xz_audio_status s; assert(!xz_audio_get_status(deck, &s)); return s; }
static int usable(int deck) { return status(deck).store_lead_ms >= 1000; }
static int whole(int deck) { struct xz_audio_status s = status(deck); return s.flat_chunks && s.flat_built == s.flat_chunks; }
static int failed(int deck) { return status(deck).state == XZ_AUDIO_PREPARED_ERROR; }
static int until(int (*is)(int), int deck, double seconds) {
    for (double end = now_s() + seconds; now_s() < end; nap_ms(5)) if (is(deck)) return 1;
    return is(deck);
}
static int logged(const char *text) { pthread_mutex_lock(&memory_lock); int found = strstr(log_text, text) != NULL; pthread_mutex_unlock(&memory_lock); return found; }
/* The player's load record shows the load beginning and ending, so its quiet window ends too. */
static void load_done(int deck) { load(deck); xz_ram_track_loading_seen(); xz_ram_native_loads_settled(); assert(!xz_ram_track_load_window()); }
static long size_of(const char *file) { struct stat st; assert(!stat(file, &st)); return (long)st.st_size; }
static uint64_t looked(void) { return __atomic_load_n(&looked_bytes, __ATOMIC_RELAXED); }

static int copied; /* atomic */
static void *copies(void *unused) { (void)unused; for (int d = 0; d < 2; d++) if (!copy_track(d)) __atomic_store_n(&copied, 1, __ATOMIC_RELEASE); return NULL; }
/* A stock copy that never gets on (its read hangs): the ledger says the stick is busy, and nobody pauses it. */
static void stuck_copy(void) { xz_ram_copy_lock(0); assert(xz_ram_track_load_busy()); }

/* Both decks have stems while the RAM copies of their own files still run, and no track was read whole for it. The
 * hash that was put off is made afterwards, and proves the files. */
static void test_copies(void) {
    pace(1500);
    pthread_t t; assert(!pthread_create(&t, NULL, copies, NULL));
    while (!xz_ram_track_load_busy()) nap_ms(1);
    nap_ms(100);
    load_done(0); load_done(1);
    assert(status(0).state == XZ_AUDIO_LOADING_TRACK && status(1).state == XZ_AUDIO_LOADING_TRACK);
    assert(until(usable, 0, 30) && until(usable, 1, 30));
    assert(!__atomic_load_n(&copied, __ATOMIC_ACQUIRE));
    assert(looked() < (uint64_t)size_of(path[0]) / 2);
    assert(!logged("SHA-256"));
    pace(200000);
    assert(until(whole, 0, 60) && until(whole, 1, 60));
    pthread_join(t, NULL);
    for (double end = now_s() + 30; now_s() < end && looked() < (uint64_t)(size_of(path[0]) + size_of(path[1])); ) nap_ms(5);
    nap_ms(200);
    assert(logged("is the one the stems were made from") && !failed(0) && !failed(1) && whole(0) && whole(1));
    puts("PASS stems of both decks come before the RAM copies of their tracks; the tracks are hashed afterwards");
}
/* A track the catalog does not name must be hashed, behind the copies. That deck does not hold the other's stems. */
static void test_other_deck(void) {
    char renamed[1100]; snprintf(renamed, sizeof renamed, "%s", path[0]); strcpy(strrchr(renamed, '/'), "/unlisted.flac");
    assert(!rename(path[0], renamed)); strcpy(path[0], renamed);
    stuck_copy();
    load_done(0); nap_ms(100);
    load_done(1);
    xz_ram_copy_pause(1); nap_ms(20); xz_ram_copy_pause(0); /* the other deck's worker is in its wait by now */
    /* The stream itself also stands back for a copy that ignores it, until it plays: only the open counts here. */
    for (double end = now_s() + 10; now_s() < end && !status(1).prepared; ) nap_ms(5);
    assert(status(1).prepared && !status(0).prepared && status(0).state == XZ_AUDIO_LOADING_TRACK);
    xz_ram_copy_unlock();
    assert(until(usable, 1, 20) && until(usable, 0, 20)); /* found by its content, hashed first */
    puts("PASS a deck whose track must be hashed does not hold the other deck's stems");
}
/* A deck that has moved on does not finish hashing the track it left. */
static void test_moved_on(void) {
    char listed[1024], renamed[1100]; strcpy(listed, path[1]);
    snprintf(renamed, sizeof renamed, "%s", path[0]); strcpy(strrchr(renamed, '/'), "/unlisted.flac");
    assert(!rename(path[0], renamed)); strcpy(path[0], renamed);
    pace(400);
    load_done(0);
    for (double end = now_s() + 10; now_s() < end && looked() < 300000; ) nap_ms(2);
    assert(looked() >= 300000 && !status(0).prepared);
    strcpy(path[0], listed); frames[0] = frames[1];
    pace(20000);
    uint64_t before = looked();
    load_done(0);
    assert(until(usable, 0, 20));
    assert(looked() - before < (uint64_t)size_of(renamed) / 2);
    puts("PASS a new load ends the hash of the track before it");
}
/* A file of the same size and sound that is not the one the stems were made from: the stems end when its hash is
 * known, and a second load is refused without reading it again. Another size is refused at once. */
static void test_wrong_file(void) {
    FILE *f = fopen(path[0], "r+b"); assert(f && !fseek(f, -2, SEEK_END)); int c = fgetc(f);
    assert(!fseek(f, -2, SEEK_END)); fputc(c ^ 0x55, f); fclose(f);
    pace(200000);
    load_done(0);
    assert(until(usable, 0, 20));
    assert(until(failed, 0, 60) && logged("is not the one the stems were made from"));
    uint64_t before = looked();
    load_done(0);
    assert(until(failed, 0, 20));
    if (looked() != before || !strstr(status(0).error, "do not match")) fprintf(stderr, "second load: %s, %llu bytes looked at\n", status(0).error, (unsigned long long)(looked() - before));
    assert(looked() == before && strstr(status(0).error, "do not match"));
    f = fopen(path[1], "ab"); assert(f); fputc(0, f); fclose(f);
    load_done(1);
    assert(until(failed, 1, 20) && strstr(status(1).error, "do not match") && looked() == before);
    puts("PASS a track that is not the one the stems were made from loses them; another size is refused unread");
}
/* USB STOP while the hash is being made: its file is closed with the stem files, and the whole store plays on. */
static unsigned open_on_stick(void) {
    unsigned n = 0; struct dirent *e; DIR *d = opendir("/proc/self/fd"); assert(d);
    while ((e = readdir(d))) {
        char link[300], to[1024]; snprintf(link, sizeof link, "/proc/self/fd/%s", e->d_name);
        ssize_t got = readlink(link, to, sizeof to - 1);
        if (got > 0) { to[got] = 0; n += strstr(to, "/Contents/") != NULL || strstr(to, "/CDJMODS/") != NULL; }
    }
    closedir(d); return n;
}
static int gone_outcome = -1; /* atomic */
static void gone_done(uint32_t token, int outcome, const char *why) { (void)token; (void)why; __atomic_store_n(&gone_outcome, outcome, __ATOMIC_RELEASE); }
static void test_stop(void) {
    pace(200000);
    load_done(0);
    for (double end = now_s() + 60; now_s() < end && !whole(0); ) nap_ms(1);
    pace(300); /* the hash takes seconds from here */
    for (double end = now_s() + 20; now_s() < end && looked() < 300000; ) nap_ms(1);
    assert(whole(0) && !logged("SHA-256") && open_on_stick() >= 5);
    struct publication *p = acquire(&decks[0]); assert(p);
    xz_oc_stream_source_gone(p->prepared, "/", gone_done, 1);
    release(&decks[0]);
    for (double end = now_s() + 10; now_s() < end && __atomic_load_n(&gone_outcome, __ATOMIC_ACQUIRE) < 0; ) nap_ms(1);
    assert(__atomic_load_n(&gone_outcome, __ATOMIC_ACQUIRE) == XZ_OC_GONE_KEPT && !open_on_stick() && whole(0));
    puts("PASS a stick that goes takes the unfinished hash with it; the whole store plays on");
}
/* Both decks ask for the catalog at once: it is read and parsed once. */
static void test_catalog(void) {
    pace(300);
    load(0); load(1); xz_ram_track_loading_seen(); xz_ram_native_loads_settled();
    assert(until(usable, 0, 60) && until(usable, 1, 60));
    struct xz_oc_index_cache_stats s; xz_oc_index_cache_stats(&s);
    assert(s.slots_used == 1 && s.hits >= 3);
    char catalog[1100]; snprintf(catalog, sizeof catalog, "%s", path[0]); strcpy(strstr(catalog, "/Contents/"), "/CDJMODS/index.json");
    long bytes = size_of(catalog);
    assert(read_bytes[2] < (uint64_t)bytes + 8192);
    puts("PASS one catalog read serves both decks");
}
/* DECK 3/4: the same rule for the copies. */
static void test_extra(void) {
    pace(1500);
    pthread_t t; assert(!pthread_create(&t, NULL, copies, NULL));
    while (!xz_ram_track_load_busy()) nap_ms(1);
    const struct xz_xp_stem_service *stems = xz_extra_stems_service();
    assert(!xz_extra_stems_start());
    xz_extra_stems_set_enabled(1);
    stems->commit(stems->context, 0, stems->prepare(stems->context, 0, path[0], 44100, frames[0], 2));
    struct xz_audio_status s = {0};
    for (double end = now_s() + 30; now_s() < end && s.store_lead_ms < 1000; nap_ms(5)) xz_extra_stems_get_status(0, &s);
    assert(s.store_lead_ms >= 1000 && !__atomic_load_n(&copied, __ATOMIC_ACQUIRE));
    pace(200000);
    pthread_join(t, NULL);
    xz_extra_stems_stop();
    puts("PASS stems of deck 3 come before the RAM copies");
}

/* Deck 1 plays with its store still short of 12 s ahead when deck 2 loads. Deck 2 gets its first seconds at once,
 * playing or at its cue point, not when deck 1 has its 12 s. */
static unsigned moving; /* atomic: a bit per deck that plays */
static void *plays(void *unused) {
    (void)unused;
    double from[2] = {0, 0};
    while (!__atomic_load_n(&over, __ATOMIC_ACQUIRE)) {
        for (int d = 0; d < 2; d++) {
            if (!(__atomic_load_n(&moving, __ATOMIC_ACQUIRE) >> d & 1u)) continue;
            if (from[d] == 0) from[d] = now_s();
            struct publication *p = acquire(&decks[d]);
            if (!p) continue;
            if (p->prepared) xz_oc_stream_position(p->prepared, (int32_t)((now_s() - from[d]) * 44100));
            release(&decks[d]);
        }
        nap_ms(3);
    }
    return NULL;
}
static void second(int playing) {
    pthread_t t; assert(!pthread_create(&t, NULL, plays, NULL));
    pace(1800);
    __atomic_store_n(&moving, 1u, __ATOMIC_RELEASE);
    load_done(0);
    assert(until(usable, 0, 20));
    if (playing) __atomic_store_n(&moving, 3u, __ATOMIC_RELEASE);
    load_done(1);
    assert(until(usable, 1, 40));
    uint32_t lead = status(0).store_lead_ms;
    printf("  deck 1 was %u ms ahead when deck 2 had its stems, %.2f s after it loaded\n", lead, now_s() - loaded_at[1]);
    assert(lead >= 1000 && lead < 9000);
    __atomic_store_n(&over, 1, __ATOMIC_RELEASE);
    pthread_join(t, NULL);
    printf("PASS a second deck %s has its stems long before the first is 12 s ahead\n", playing ? "that plays" : "at its cue point");
}
static void test_second_playing(void) { second(1); }
static void test_second_cued(void) { second(0); }

int main(int argc, char **argv) {
    static const struct { const char *name; void (*run)(void); } cases[] = {
        {"copies", test_copies}, {"other-deck", test_other_deck}, {"moved-on", test_moved_on},
        {"wrong-file", test_wrong_file}, {"stop", test_stop}, {"catalog", test_catalog}, {"extra", test_extra},
        {"second-playing", test_second_playing}, {"second-cued", test_second_cued}};
    if (argc != 3) return 2;
    page_ms = 0;
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) if (!strcmp(argv[1], cases[i].name)) {
        open_stick(argv[2]);
        assert(!xz_audio_start());
        xz_audio_set_enabled(1);
        cases[i].run();
        __atomic_store_n(&over, 1, __ATOMIC_RELEASE);
        xz_audio_stop();
        return 0;
    }
    return 2;
}
