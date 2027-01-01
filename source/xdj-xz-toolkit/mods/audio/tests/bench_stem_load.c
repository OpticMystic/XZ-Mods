/* SPDX-License-Identifier: MIT */
/* How long decks 1 and 2 wait for the stems of a prepared (OverCue) track, stage by stage, on a host.
 *
 *   python3 stem_load_fixture.py /tmp/usb 120
 *   python3 verify_stem_load.py --bench /tmp/usb [--mods <another build's mods folder>]
 *
 * The real preparation workers (runtime.c), catalog, stream, store and RAM ledger run over the model of the stick in
 * stem_load_host.h. Everything but the stick and the page decode runs at host speed: a model of the unit, not a
 * measurement on it. Deck 1 loads at 0 s, deck 2 at 1 s; both play from 2 s, which starts the RAM copies of their own
 * files, deck 1's first. XZ_BENCH_DECKS=34 puts the same tracks on decks 3 and 4 instead. The player's own load record says "loading" for XZ_BENCH_LOAD_S (3) seconds a load. */
#include "stem_load_host.h"
#include "../../extra_stems.h"

static double load_s = 3;
static int extra; /* decks 3 and 4 */
static int claimed[2];
extern void xz_ram_track_load_end(void) __attribute__((weak)); /* a --mods checkout from before it has six seconds instead */
static void put_on(int deck) {
    say("deck %d: load", deck + 1 + 2 * extra);
    if (!extra) { load(deck); return; }
    const struct xz_xp_stem_service *stems = xz_extra_stems_service();
    xz_ram_track_load_begin(); claimed[deck] = 1;
    loaded_at[deck] = now_s();
    stems->commit(stems->context, deck, stems->prepare(stems->context, deck, path[deck], 44100, frames[deck], 2));
}
static void move_to(int deck, int32_t frame) {
    if (!extra) { /* what the stream hook of a playing deck does; xz_audio_hint_position waits for that hook */
        struct publication *p = acquire(&decks[deck]);
        if (!p) return;
        if (p->prepared) xz_oc_stream_position(p->prepared, frame);
        release(&decks[deck]);
        return;
    }
    const struct xz_xp_stem_service *stems = xz_extra_stems_service();
    struct xz_xp_stem_block block;
    stems->begin(stems->context, deck, &block);
    stems->hint(stems->context, &block, frame, 1, -1, NULL, 0);
    stems->end(stems->context, deck, &block);
}
static void *copier(void *unused) {
    (void)unused;
    while (now_s() - began < 2) { struct timespec d = {0, 10000000}; nanosleep(&d, NULL); }
    for (int d = 0; d < 2; d++) if (!copy_track(d)) say("deck %d: own file in RAM", d + 1 + 2 * extra);
    return NULL;
}
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    double limit = argc > 2 ? atof(argv[2]) : 150;
    if (getenv("XZ_BENCH_KBPS")) pace((unsigned)atoi(getenv("XZ_BENCH_KBPS")));
    if (getenv("XZ_BENCH_PAGE_MS")) page_ms = atof(getenv("XZ_BENCH_PAGE_MS"));
    if (getenv("XZ_BENCH_LOAD_S")) load_s = atof(getenv("XZ_BENCH_LOAD_S"));
    extra = getenv("XZ_BENCH_DECKS") && !strcmp(getenv("XZ_BENCH_DECKS"), "34");
    open_stick(argv[1]);
    if (xz_audio_start()) return 1;
    xz_audio_set_enabled(1);
    if (extra) { if (xz_extra_stems_start()) return 1; xz_extra_stems_set_enabled(1); }
    put_on(0);
    pthread_t copies; pthread_create(&copies, NULL, copier, NULL);
    double open_at[2] = {0}, aligned_at[2] = {0}, ready_at[2] = {0}, whole_at[2] = {0};
    int second = 0;
    while (now_s() - began < limit && !(whole_at[0] && whole_at[1])) {
        double t = now_s() - began;
        if (!second && t >= 1) { put_on(1); second = 1; }
        /* The shell's model refresh reads the player's load records (shell_runtime.c refresh_locked). */
        if (extra) {
            for (int d = 0; d < 1 + second; d++) if (claimed[d] && now_s() - loaded_at[d] >= load_s && xz_ram_track_load_end) {
                claimed[d] = 0; xz_ram_track_load_end();
            }
        }
        else if (now_s() - loaded_at[second] < load_s) xz_ram_track_loading_seen();
#ifndef XZ_STEM_LOAD_BEFORE
        else xz_ram_native_loads_settled();
#endif
        for (int d = 0; d < 1 + second; d++) {
            if (t > 2) move_to(d, (int32_t)((t - 2) * 44100));
            struct xz_audio_status s; if (extra) xz_extra_stems_get_status(d, &s); else xz_audio_get_status(d, &s);
            double since = now_s() - loaded_at[d];
            if (s.prepared && !open_at[d]) { open_at[d] = since; say("deck %d: stem set open", d + 1 + 2 * extra); }
            if (s.aligned_from && !aligned_at[d]) { aligned_at[d] = since; say("deck %d: lined up", d + 1 + 2 * extra); }
            if (s.store_lead_ms >= 1000 && !ready_at[d]) { ready_at[d] = since; say("deck %d: stems usable (1 s ahead)", d + 1 + 2 * extra); }
            if (s.flat_chunks && s.flat_built == s.flat_chunks && !whole_at[d]) { whole_at[d] = since; say("deck %d: whole track built", d + 1 + 2 * extra); }
            if (s.state == XZ_AUDIO_PREPARED_ERROR) { say("deck %d: error %s", d + 1 + 2 * extra, s.error); return 1; }
        }
        struct timespec d = {0, 5000000}; nanosleep(&d, NULL);
    }
    printf("{\"open_s\":[%.2f,%.2f],\"aligned_s\":[%.2f,%.2f],\"usable_s\":[%.2f,%.2f],\"whole_s\":[%.2f,%.2f],"
           "\"track_kb\":%u,\"stem_kb\":%u,\"catalog_kb\":%u}\n", open_at[0], open_at[1], aligned_at[0], aligned_at[1], ready_at[0], ready_at[1],
           whole_at[0], whole_at[1], (unsigned)(read_bytes[0] / 1024), (unsigned)(read_bytes[1] / 1024), (unsigned)(read_bytes[2] / 1024));
    fflush(stdout);
    _exit(0);
}
