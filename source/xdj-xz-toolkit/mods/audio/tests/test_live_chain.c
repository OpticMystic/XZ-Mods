/* SPDX-License-Identifier: MIT */
/* The whole live stems chain on one machine, loopback only:
 *
 *   a provider (builder/live_stems_server.py, run by live_chain.py)  <- UDP ->  the real xz-livestems helper
 *   <- the shared file ->  the player half (mods/live_stems.c)  ->  the stem engine's live stream and store.
 *
 *   chain <source> <helper binary> <helper control port> <bundle>
 *
 * This file plays what the player does around the feature: the stem preparation worker (a track without prepared
 * stems is offered, asked for, opened when listed), the deck's audio (mixing), the bench operation and the status
 * document. The provider publishes pages when this test says so, through marker files in the feature's folder:
 * go-mix, go-first, go-rest; the provider answers with seen-resident and seen-cancel.
 *
 * Checked: off means nothing exists; a missing helper is reported; the helper is started, watched, replaced when
 * it dies and stopped; ask, cancel, track change and the automatic mode; and the store a deck gets through the
 * whole chain equals, bit for bit, the store the same stream code builds from the stem files. */
#include "live_common.h"
#include "live_player_host.h"
#include "../stem_wave.h"
static void live_wave(struct xz_oc_stream *s);

#define FIRST_PAGES 14u
#include "../../live_progress.h"
#include <pthread.h>

/* ---- PLAY's view of the job, sampled every 20 ms by a thread of its own, as the screen reads it ----
   Logged (XZ_LIVE_PROGRESS_LOG, default /dev/shm/xz-live-progress.log): ms, stage, fill, moving, eta, whole,
   server. Checked on every sample: the bar never goes down within a job (a job ends with stage NONE or a failure),
   1000 only when usable or complete. */
static struct {
    pthread_t thread; int run; uint64_t t0;
    int64_t first_full_ms, connected_ms, lost_ms; unsigned samples, violations, moving_samples, eta_samples;
    FILE *log;
} watch;
static uint64_t mono_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }
static void *watcher(void *unused) {
    (void)unused;
    struct xz_live_progress last = {0}; int last_server = -1;
    while (__atomic_load_n(&watch.run, __ATOMIC_ACQUIRE)) {
        struct xz_live_progress p; struct xz_live_server server;
        xz_live_stems_progress(0, &p);
        int state = xz_live_stems_server(&server);
        int64_t ms = (int64_t)(mono_ms() - watch.t0);
        int same_job = last.stage != XZ_LIVE_STAGE_NONE && !XZ_LIVE_STAGE_FAILED(last.stage) && p.stage != XZ_LIVE_STAGE_NONE &&
                       !XZ_LIVE_STAGE_FAILED(p.stage);
        if (same_job && p.fill < last.fill) { watch.violations++; fprintf(stderr, "progress went down: %u -> %u at %lld ms\n", last.fill, p.fill, (long long)ms); }
        if ((p.fill == 1000) != (p.stage == XZ_LIVE_STAGE_USABLE || p.stage == XZ_LIVE_STAGE_COMPLETE) && p.stage != XZ_LIVE_STAGE_NONE) watch.violations++;
        if (p.fill == 1000 && __atomic_load_n(&watch.first_full_ms, __ATOMIC_ACQUIRE) < 0) __atomic_store_n(&watch.first_full_ms, ms, __ATOMIC_RELEASE);
        if (state == XZ_LIVE_SERVER_CONNECTED && __atomic_load_n(&watch.connected_ms, __ATOMIC_ACQUIRE) < 0) __atomic_store_n(&watch.connected_ms, ms, __ATOMIC_RELEASE);
        if (state == XZ_LIVE_SERVER_LOST && __atomic_load_n(&watch.lost_ms, __ATOMIC_ACQUIRE) < 0) __atomic_store_n(&watch.lost_ms, ms, __ATOMIC_RELEASE);
        watch.moving_samples += p.indeterminate;
        watch.eta_samples += p.eta_s >= 0;
        if (watch.log && (p.stage != last.stage || p.fill != last.fill || p.indeterminate != last.indeterminate || p.eta_s != last.eta_s ||
                          p.whole != last.whole || state != last_server))
            fprintf(watch.log, "%lld stage=%u fill=%u moving=%u eta=%d whole=%u server=%d\n", (long long)ms, p.stage, p.fill, p.indeterminate,
                    (int)p.eta_s, p.whole, state);
        last = p; last_server = state; watch.samples++;
        struct timespec nap = {0, 20000000}; nanosleep(&nap, NULL);
    }
    return NULL;
}
static void watch_start(void) {
    const char *path = getenv("XZ_LIVE_PROGRESS_LOG");
    watch.log = fopen(path && *path ? path : "/dev/shm/xz-live-progress.log", "w");
    watch.t0 = mono_ms(); watch.first_full_ms = watch.connected_ms = watch.lost_ms = -1;
    __atomic_store_n(&watch.run, 1, __ATOMIC_RELEASE);
    assert(!pthread_create(&watch.thread, NULL, watcher, NULL));
}
static void watch_stop(void) {
    __atomic_store_n(&watch.run, 0, __ATOMIC_RELEASE);
    pthread_join(watch.thread, NULL);
    if (watch.log) fclose(watch.log);
    printf("PLAY's view sampled %u times every 20 ms: bar never down within a job, full only when usable (%u violations); moving %u samples, time left %u samples\n",
           watch.samples, watch.violations, watch.moving_samples, watch.eta_samples);
    assert(!watch.violations && watch.samples > 100);
}
static struct xz_live_progress progress_of(int deck) { struct xz_live_progress p; xz_live_stems_progress(deck, &p); return p; }

/* The player's clock as it looks when its value was read a little before the helper stamped its heartbeat: every
   heartbeat is then "in the future". A healthy helper must still count as alive (it once did not, and was
   replaced every restart interval). */
static uint64_t clock_read_earlier(void) {
    struct timespec t; assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)(t.tv_nsec / 1000) - 30000u;
}

/* ---- small tools ---- */
static void mark(const char *name) {
    char path[512]; snprintf(path, sizeof(path), XZ_LIVE_DIR "/%s", name);
    int fd = open(path, O_CREAT | O_WRONLY, 0600); assert(fd >= 0); close(fd);
}
static int marked(const char *name) { char path[512]; snprintf(path, sizeof(path), XZ_LIVE_DIR "/%s", name); return !access(path, F_OK); }

/* Off: no thread, no descriptor, no file, no helper, no log line; every call answers "off". */
static void off(const char *value) {
    if (value) setenv("XZ_MODS_LIVE_STEMS", value, 1); else unsetenv("XZ_MODS_LIVE_STEMS");
    unsigned threads = entries("/proc/self/task"), files = entries("/proc/self/fd"), lines = said_count;
    uint32_t started = __atomic_load_n(&spawns, __ATOMIC_ACQUIRE);
    struct stat before, after; int had = !stat(XZ_LIVE_DIR, &before);
    assert(!xz_live_stems_start() && !xz_live_stems_on());
    xz_live_stems_track(0, 1, 1);
    struct xz_oc_live live; int32_t out[4];
    assert(xz_live_stems_ask(0) == -EOPNOTSUPP && xz_live_stems_cancel(0) == -EOPNOTSUPP && !xz_live_stems_listed(0, 1, &live));
    assert(xz_live_stems_bench(0, 1, out) == -EOPNOTSUPP && out[0] == LS_OFF && !out[1] && !out[2]);
    assert(!xz_live_stems_bench(4, 0, out) && !out[0]);
    assert(status_has("\"on\":false") && status_has("\"auto\":false") && status_has("\"helper\":\"off\"") && status_has("\"status\":\"OFF\""));
    assert(!status_has("\"present\":true"));
    char line[64];
    assert(!xz_live_stems_note(0, line, sizeof line, NULL, 0) && !line[0]); /* PLAY shows nothing while off */
    for (unsigned i = 0; i < 15; i++) nap(); /* three ticks of a service thread, had there been one */
    assert(entries("/proc/self/task") == threads && entries("/proc/self/fd") == files && said_count == lines);
    assert(__atomic_load_n(&spawns, __ATOMIC_ACQUIRE) == started && access(XZ_LIVE_BUS, F_OK));
    assert(had == !stat(XZ_LIVE_DIR, &after));
    if (had) assert(before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec);
    xz_live_stems_stop();
}

static void chain(const char *source, const char *helper, const char *bundle) {
    struct xz_oc_assets assets; char error[256], text[128];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    /* The reference: the store the stream builds from the stem files. */
    struct xz_oc_stream *filed = xz_oc_stream_open(source, 44100, error, sizeof(error)); assert(filed && !filed->live);
    play(filed, &assets, complete, 600);
    size_t samples = 0, live_samples = 0; double offset = filed->offset;
    int16_t *expected = snapshot(filed, &samples);
    xz_oc_stream_close(filed); pool_empty();
    unsigned threads = entries("/proc/self/task");
    int32_t out[4]; struct xz_oc_live live; struct xz_oc_status stream_status;
    float pcm[4096], before[4096]; const float mute[3] = {0, 0, 0}, drums[3] = {1, 0, 0};

    /* ---- on, but no helper is installed: said once, shown in the status, nothing started ---- */
    struct xz_live_test_ops ops = {.loaded = loaded, .now_us = clock_read_earlier};
    xz_live_stems_test_install(&ops);
    xz_live_stems_set_wake(on_wake);
    setenv("XZ_MODS_LIVE_STEMS", "1", 1);
    assert(access(XZ_LIVE_HELPER, F_OK));
    assert(!xz_live_stems_start() && xz_live_stems_on() && !xz_live_stems_start());
    WAIT(status_has("\"helper\":\"missing\""), 2000);
    for (unsigned i = 0; i < 20; i++) nap();
    assert(said_times("helper missing") == 1 && said_times("LIVE STEMS: on (a deck asks when told to)") == 1);
    assert(bits() == 1 && state_of(0) == LS_NO_PROVIDER && !access(XZ_LIVE_BUS, F_OK));
    assert(xz_live_stems_server(NULL) == XZ_LIVE_SERVER_SEARCHING); /* on, nothing found: MODS says SEARCHING THE LINK */
    /* LIVE STEMS is on by default: with no stems server ever heard, the play screens show nothing (no ring, no
       "NO STEMS SERVER FOUND"), while the status port keeps the deck's own stage. */
    assert(xz_live_stems_sign() == XZ_LIVE_SERVER_OFF);
    load(0, 4, 1, 3, 1, 4242);
    xz_live_stems_track(0, 9, 1);
    assert(!xz_live_stems_ask(0));
    WAIT(status_has("\"stage\":1,"), 3000);
    {
        struct xz_live_progress quiet; char words[64];
        assert(!xz_live_stems_progress(0, &quiet) && quiet.stage == XZ_LIVE_STAGE_NONE && quiet.eta_s == -1);
        assert(!xz_live_stems_note(0, words, sizeof words, NULL, 0) && !words[0]);
    }
    assert(status_has("\"on\":true") && status_has("\"auto\":false") && status_has("\"helper_starts\":0"));
    assert(entries("/proc/self/task") == threads + 1); /* the service thread and nothing else */
    xz_live_stems_stop();
    assert(!xz_live_stems_on() && access(XZ_LIVE_BUS, F_OK) && entries("/proc/self/task") == threads);
    assert(xz_live_stems_server(NULL) == XZ_LIVE_SERVER_OFF && !xz_live_stems_progress(0, &(struct xz_live_progress){0})); /* off: nothing */

    /* ---- the helper is there: started, heard, the provider found ---- */
    copy_file(helper, XZ_LIVE_HELPER);
    ops.spawn = spawn_helper;
    xz_live_stems_test_install(&ops);
    watch_start();
    assert(!xz_live_stems_start());
    WAIT((bits() & 7) == 7, 8000);
    WAIT(xz_live_stems_server(NULL) == XZ_LIVE_SERVER_CONNECTED, 1000);
    assert(xz_live_stems_sign() == XZ_LIVE_SERVER_CONNECTED); /* heard: the play screens show the sign */
    WAIT(__atomic_load_n(&watch.connected_ms, __ATOMIC_ACQUIRE) >= 0, 1000);
    printf("connected sign: server found %lld ms after LIVE STEMS was turned on\n", (long long)__atomic_load_n(&watch.connected_ms, __ATOMIC_ACQUIRE));
    assert(!xz_live_stems_bench(4, 0, out) && out[0] == 7 && out[1] == 0x7f000001 && out[3] == 1);
    assert(status_has("\"helper\":\"running\"") && status_has("\"present\":true") && status_has("\"ip\":\"127.0.0.1\""));
    WAIT(status_has("\"name\":\"XZ Mods Stems\",\"device\":40"), 4000); /* the name comes with the provider's keep-alive */
    assert(said_times("helper started") == 1 && __atomic_load_n(&spawns, __ATOMIC_ACQUIRE) == 1);
    /* A healthy helper is left alone, well past the interval after which a silent one would be replaced. */
    for (unsigned i = 0; i < (unsigned)(XZ_LIVE_RESTART_US / 20000u) + 50; i++) nap();
    assert((bits() & 7) == 7 && __atomic_load_n(&spawns, __ATOMIC_ACQUIRE) == 1 && status_has("\"helper_starts\":1"));

    /* ---- nothing to ask for ---- */
    assert(state_of(0) == LS_IDLE && state_of(1) == LS_IDLE);
    assert(xz_live_stems_ask(0) == -ENOENT && xz_live_stems_ask(2) == -EINVAL && xz_live_stems_cancel(-1) == -EINVAL);
    assert(xz_live_stems_bench(2, 0, out) == -EINVAL && xz_live_stems_bench(0, 3, out) == -EINVAL && xz_live_stems_bench(4, 1, out) == -EINVAL);
    load(0, 4, 1, 3, 1, 4242);
    xz_live_stems_track(0, 10, 0); /* a track with a prepared set on its stick: not a candidate */
    assert(state_of(0) == LS_UNSUPPORTED && xz_live_stems_ask(0) == -ENOENT);
    assert(xz_live_stems_bench(0, 1, out) == -ENOENT && out[0] == LS_UNSUPPORTED);
    /* A track without prepared stems: a candidate, and nothing is asked until someone asks. */
    xz_live_stems_track(0, 11, 1);
    WAIT(state_of(0) == LS_IDLE && status_has("\"generation\":11,\"key\":4242,\"source\":1,\"slot\":3,\"kind\":1"), 3000);
    for (unsigned i = 0; i < 40; i++) nap();
    assert(state_of(0) == LS_IDLE && !xz_live_stems_listed(0, 11, &live) && !__atomic_load_n(&woken, __ATOMIC_ACQUIRE));
    char line[64];
    assert(!xz_live_stems_note(0, line, sizeof line, NULL, 0)); /* nothing asked: no line on PLAY */
    /* A deck whose record says nothing is loaded cannot ask, whatever the stem engine believes. */
    load(0, 7, 1, 3, 1, 4242);
    WAIT(state_of(0) == LS_UNSUPPORTED, 2000);
    load(0, 4, 1, 3, 1, 4242);
    WAIT(state_of(0) == LS_IDLE, 3000);

    /* ---- ask: the provider lists the track, the worker is woken, the stream opens ---- */
    assert(!xz_live_stems_bench(0, 1, out)); /* the bench operation's "ask" */
    WAIT(state_of(0) == LS_LISTED, 6000);
    WAIT(__atomic_load_n(&woken, __ATOMIC_ACQUIRE) > 0, 2000);
    assert(!xz_live_stems_listed(0, 12, &live) && !xz_live_stems_listed(1, 11, &live));
    assert(xz_live_stems_listed(0, 11, &live) == 1 && live.source && live.context);
    assert(!xz_live_stems_listed(0, 11, &live)); /* once per track */
    snprintf(text, sizeof(text), "\"bundle\":\"%s\"", bundle);
    assert(status_has(text) && status_has("\"status\":\"LISTED\""));
    /* PLAY's line in the place of the stem buttons (shell.h live_note) */
    assert(xz_live_stems_note(0, line, sizeof line, NULL, 0) == 1 && !strncmp(line, "LIVE STEMS ", 11) &&
           (strstr(line, "SEPARATING") || strstr(line, "ARRIVING")));
    { struct xz_live_progress p = progress_of(0); assert(p.stage == XZ_LIVE_STAGE_ARRIVING && p.fill < 1000); }
    assert(!xz_live_stems_note(1, line, sizeof line, NULL, 0) && !xz_live_stems_note(5, line, sizeof line, NULL, 0));
    char brief[24];
    assert(xz_live_stems_note(0, line, sizeof line, brief, sizeof brief) == 1 && (!strcmp(brief, "SPLITTING") || !strcmp(brief, "ARRIVING")));
    assert(live.frames == assets.frames && live.codec == assets.reference.codec && live.page_count == assets.reference.page_count);
    struct xz_oc_stream *s = xz_oc_stream_open_live(&live, 44100, source, error, sizeof(error));
    if (!s) fprintf(stderr, "live open failed: %s\n", error);
    assert(s && s->live);
    assert(!xz_live_stems_ask(0)); /* asking again while the stream is open changes nothing */
    /* Nothing has arrived: stems muted, and the deck still plays its own audio, bit for bit. */
    for (unsigned i = 0; i < 5; i++) {
        native(&assets, 20000 + i * 2048, pcm); memcpy(before, pcm, sizeof(pcm));
        assert(!xz_oc_stream_mix(s, pcm, 2048, 20000 + i * 2048, mute) && !memcmp(pcm, before, sizeof(pcm)));
        nap();
    }
    /* The full mix arrives: the timeline aligns exactly as from the file. No single yet: still the full mix. */
    mark("go-mix");
    play(s, &assets, aligned, 800);
    assert(fabs(s->offset - offset) < 1e-9);
    WAIT(flat_of(s) != NULL, 3000);
    uint32_t chunks = flat_of(s)->chunks, early = 0;
    assert(!built_of(s) && full_mix(s, &assets, 30000));
    /* The full mix is in, no single: nothing usable, the bar is short of full and the buttons stay away. */
    for (unsigned i = 0; i < 10; i++) nap();
    { struct xz_live_progress p = progress_of(0); assert(p.stage == XZ_LIVE_STAGE_ARRIVING && p.fill < 1000 && __atomic_load_n(&watch.first_full_ms, __ATOMIC_ACQUIRE) < 0); }
    assert(xz_live_stems_note(0, line, sizeof line, NULL, 0) == 1);
    /* The first pages of the singles arrive, the vocal last and backwards. */
    mark("go-first");
    for (uint32_t c = 0; c < chunks; c++) {
        int64_t low; size_t count; xz_oc_flat_chunk_span(flat_of(s), c, &low, &count);
        early += low + (int64_t)count <= (int64_t)FIRST_PAGES * (XZ_OC_PAGE / 4);
    }
    assert(early >= 12 && early < chunks);
    WAIT(built_of(s) == early, 10000);
    for (unsigned i = 0; i < 15; i++) nap();
    assert(built_of(s) == early);
    native(&assets, 2000, pcm); xz_oc_stream_mix(s, pcm, 2048, 2000, mute);
    native(&assets, 4048, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, 4048, mute) == 2048);
    for (unsigned i = 0; i < 4096; i++) assert(pcm[i] == 0); /* all three stems muted: silence, from the store */
    uint64_t played = mono_ms();
    /* The store covers the playhead: usable now. The bar is full (and gives way to the buttons) within a tick. */
    WAIT(progress_of(0).fill == 1000, 1000);
    { struct xz_live_progress p = progress_of(0); assert(p.stage == XZ_LIVE_STAGE_USABLE && p.whole > 0 && p.whole < 1000); }
    assert(!xz_live_stems_note(0, line, sizeof line, NULL, 0)); /* no words: the stem buttons say it */
    /* The bar turned full at most one service tick after the store first covered the playhead (it may already have
       when the captured position lay inside the first pages). */
    printf("usable: the bar full %lld ms relative to the deck's first stems from the store; the track %u per mille built\n",
           (long long)(watch.t0 + (uint64_t)__atomic_load_n(&watch.first_full_ms, __ATOMIC_ACQUIRE)) - (long long)played, progress_of(0).whole);
    assert(!xz_live_stems_bench(0, 0, out) && out[0] == LS_RECEIVING && out[1] == (int32_t)FIRST_PAGES);
    assert(out[2] == (int32_t)live.page_count && out[3] >= (int32_t)(3 * FIRST_PAGES));
    /* A part that has not arrived plays as the full mix. */
    int64_t far = (int64_t)(early + 2) * XZ_OC_FLAT_CHUNK + 1000;
    assert(full_mix(s, &assets, far));
    /* The rest arrives last page first. */
    mark("go-rest");
    play(s, &assets, complete, 1500);
    int16_t *built = snapshot(s, &live_samples);
    assert(live_samples == samples && fabs(s->offset - offset) < 1e-9);
    size_t differing = 0;
    for (size_t i = 0; i < samples; i++) differing += built[i] != expected[i];
    printf("store through the whole chain against the store from files: %zu samples, %zu differ\n", samples, differing);
    assert(!differing);
    live_wave(s);
    WAIT(state_of(0) == LS_COMPLETE, 5000);
    WAIT(progress_of(0).stage == XZ_LIVE_STAGE_COMPLETE && progress_of(0).whole == 1000, 2000);
    assert(!xz_live_stems_bench(0, 0, out) && out[1] == (int32_t)live.page_count && out[2] == out[1] && out[3] >= 3 * out[1]);
    snprintf(text, sizeof(text), "\"pages\":%u,\"published\":%u", live.page_count, live.page_count);
    assert(status_has(text) && status_has("\"status\":\"COMPLETE\"") && status_has("\"rpc_timeouts\":0") && status_has("\"error\":\"\""));
    snprintf(text, sizeof(text), "\"sample_rate\":%u", assets.sample_rate);
    assert(status_has(text));
    /* The provider is told the stream is bound and whole (its confirmation carries both). */
    WAIT(marked("seen-resident"), 8000);
    xz_oc_stream_status(s, &stream_status);
    assert(stream_status.state == XZ_OC_READY && stream_status.stems_whole);
    unsigned longest = 0;
    assert(sscanf(strstr(status(), "\"wait_ms_max\":"), "\"wait_ms_max\":%u", &longest) == 1);
    printf("pages fetched %d (%u pages in each of four files), longest wait for one %u ms\n", out[3], live.page_count, longest);

    /* ---- a helper that is descheduled inside a write is not a dead helper ----
       It runs at nice 10 and can lose the processor between the two halves of a sequence-locked write. The
       sections then cannot be read for a while. That once counted as "no helper" and replaced a healthy one. */
    int32_t first_helper = __atomic_load_n(&helper_pid, __ATOMIC_ACQUIRE);
    int shared_fd = open(XZ_LIVE_BUS, O_RDWR); assert(shared_fd >= 0);
    struct ls_bus *shared = mmap(NULL, sizeof(struct ls_bus), PROT_READ | PROT_WRITE, MAP_SHARED, shared_fd, 0);
    close(shared_fd); assert(shared != MAP_FAILED);
    assert(first_helper > 0 && !kill(first_helper, SIGSTOP));
    for (unsigned i = 0; i < 5; i++) nap();
    __atomic_store_n(&shared->helper.seq, __atomic_load_n(&shared->helper.seq, __ATOMIC_SEQ_CST) | 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&shared->session[0].seq, __atomic_load_n(&shared->session[0].seq, __ATOMIC_SEQ_CST) | 1u, __ATOMIC_SEQ_CST);
    for (unsigned i = 0; i < 75; i++) nap(); /* 1.5 s, inside the heartbeat's allowance */
    snprintf(text, sizeof(text), "\"bundle\":\"%s\"", bundle);
    assert(__atomic_load_n(&spawns, __ATOMIC_ACQUIRE) == 1 && (bits() & 7) == 7 && status_has("\"helper\":\"running\""));
    assert(state_of(0) == LS_COMPLETE && status_has(text) && status_has("\"name\":\"XZ Mods Stems\""));

    /* ---- the helper dies, and dies inside that write: the deck keeps its stems, a new helper is started, takes
       the sections over as they were left and finds everything again ---- */
    assert(!kill(first_helper, SIGKILL));
    uint64_t killed = mono_ms();
    WAIT(!(bits() & 2), 6000);
    /* No helper, no server: the red dot; the deck keeps its stems (complete stays complete). */
    WAIT(xz_live_stems_server(NULL) == XZ_LIVE_SERVER_LOST, 1000);
    assert(xz_live_stems_sign() == XZ_LIVE_SERVER_LOST); /* one answered before: the red dot stays */
    printf("connected sign: gone %lld ms after the helper died (its heartbeat allowance)\n", (long long)(mono_ms() - killed));
    assert(progress_of(0).stage == XZ_LIVE_STAGE_COMPLETE);
    assert(status_has("\"helper\":\"starting\"") && !status_has("\"present\":true"));
    native(&assets, far, pcm); xz_oc_stream_mix(s, pcm, 2048, far, drums);
    native(&assets, far + 2048, pcm);
    assert(xz_oc_stream_mix(s, pcm, 2048, far + 2048, drums) == 2048 && distance(&assets, far + 2048, pcm, 1) < 0.006);
    WAIT(__atomic_load_n(&spawns, __ATOMIC_ACQUIRE) == 2, 8000);
    WAIT((bits() & 7) == 7 && state_of(0) == LS_COMPLETE, 10000);
    WAIT(xz_live_stems_server(NULL) == XZ_LIVE_SERVER_CONNECTED, 1000);
    assert(__atomic_load_n(&helper_pid, __ATOMIC_ACQUIRE) != first_helper && said_times("helper started") == 2);
    assert(status_has("\"helper_starts\":2"));
    snprintf(text, sizeof(text), "\"bundle\":\"%s\"", bundle);
    assert(status_has(text));
    native(&assets, far + 4096, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, far + 4096, drums) == 2048);
    munmap(shared, sizeof(struct ls_bus)); /* COMPLETE above was read from sections the dead helper left half written */

    /* ---- the other deck: a track the provider does not take, then cancel ---- */
    load(1, 4, 2, 2, 1, 777);
    xz_live_stems_track(1, 5, 1);
    WAIT(state_of(1) == LS_IDLE, 3000);
    assert(!xz_live_stems_ask(1));
    WAIT(state_of(1) == LS_ASKED, 4000);
    assert(state_of(0) == LS_COMPLETE);
    assert(!xz_live_stems_bench(1, 2, out)); /* the bench operation's "cancel" */
    WAIT(state_of(1) == LS_IDLE, 4000);
    assert(!xz_live_stems_listed(1, 5, &live));

    /* ---- another track on deck 1: the request ends at the provider, the old stream is closed ---- */
    load(0, 4, 1, 3, 1, 5000);
    xz_live_stems_track(0, 12, 0);
    WAIT(marked("seen-cancel"), 6000);
    assert(state_of(0) == LS_UNSUPPORTED);
    xz_oc_stream_close(s);
    pool_empty();

    /* ---- stop: the helper is ended and reaped, the shared file removed, the thread gone ---- */
    int32_t second_helper = __atomic_load_n(&helper_pid, __ATOMIC_ACQUIRE);
    watch_stop();
    xz_live_stems_stop();
    assert(xz_live_stems_server(NULL) == XZ_LIVE_SERVER_OFF); /* LIVE STEMS off: no dot */
    int reaped; errno = 0;
    assert(waitpid(second_helper, &reaped, WNOHANG) == -1 && errno == ECHILD && kill(second_helper, 0) == -1);
    assert(!xz_live_stems_on() && access(XZ_LIVE_BUS, F_OK) && entries("/proc/self/task") == threads);

    /* ---- automatic: a track without prepared stems asks by itself ---- */
    setenv("XZ_MODS_LIVE_STEMS", "auto", 1);
    assert(!xz_live_stems_start());
    WAIT((bits() & 15) == 15, 8000);
    assert(said_times("LIVE STEMS: on (every track without prepared stems asks)") == 1 && status_has("\"auto\":true"));
    load(0, 4, 1, 3, 1, 4243);
    xz_live_stems_track(0, 21, 1);
    WAIT(state_of(0) == LS_COMPLETE, 8000); /* the provider has this track whole */
    assert(xz_live_stems_listed(0, 21, &live) == 1);
    live.source->release(live.context); /* as the stem engine does when it cannot open the stream */
    xz_live_stems_track(0, 21, 0);
    WAIT(state_of(0) == LS_UNSUPPORTED, 2000);
    xz_live_stems_stop();
    assert(entries("/proc/self/task") == threads && access(XZ_LIVE_BUS, F_OK));

    /* ---- the MODS setting: on (automatic), off at once without a join, on again; the environment wins ---- */
    unsetenv("XZ_MODS_LIVE_STEMS");
    assert(!xz_live_stems_start() && !xz_live_stems_on());
    assert(!xz_live_stems_set_enabled(1) && xz_live_stems_on() && !xz_live_stems_set_enabled(1));
    WAIT((bits() & 15) == 15, 8000);
    int32_t setting_helper = __atomic_load_n(&helper_pid, __ATOMIC_ACQUIRE);
    assert(!xz_live_stems_set_enabled(0) && !xz_live_stems_on()); /* returns at once: the thread is told to leave */
    assert(!xz_live_stems_bench(4, 0, out) && !(out[0] & 1) && xz_live_stems_ask(0) == -EOPNOTSUPP); /* switch off */
    WAIT(entries("/proc/self/task") == threads, 5000);            /* it leaves by itself, the helper with it */
    WAIT(kill(setting_helper, 0) == -1, 5000);
    WAIT(access(XZ_LIVE_BUS, F_OK) != 0, 2000);
    uint32_t before_again = __atomic_load_n(&spawns, __ATOMIC_ACQUIRE);
    assert(!xz_live_stems_set_enabled(1) && xz_live_stems_on());  /* joins the old thread, starts a new one */
    WAIT((bits() & 15) == 15, 8000);
    assert(__atomic_load_n(&spawns, __ATOMIC_ACQUIRE) == before_again + 1);
    assert(!xz_live_stems_set_enabled(0));
    xz_live_stems_stop();                                          /* the final stop joins */
    assert(entries("/proc/self/task") == threads && !xz_live_stems_on());
    setenv("XZ_MODS_LIVE_STEMS", "0", 1);
    assert(!xz_live_stems_start() && !xz_live_stems_set_enabled(1) && !xz_live_stems_on());
    assert(said_times("the MODS setting is not applied") == 1);
    xz_live_stems_stop();
    unsetenv("XZ_MODS_LIVE_STEMS");
    xz_live_stems_set_wake(NULL);

    free(built); free(expected); xz_oc_close(&assets);
    pool_empty();
}

/* The live STEMS waveform the unit's worker draws from this store (audio/runtime.c wave_block), written to
   $XZ_LIVE_WAVE_OUT as columns x 3 heights for live_chain.py, which compares it with the app's prepared waveform. */
static void live_wave(struct xz_oc_stream *s)
{
    const char *path = getenv("XZ_LIVE_WAVE_OUT");
    uint32_t rate;
    uint64_t frames;
    int live;
    if (!path) return;
    assert(!xz_oc_stream_store_info(s, &rate, &frames, &live) && live);
    struct xz_stem_wave_live l;
    memset(&l, 0, sizeof l);
    assert(!xz_stem_wave_live_reset(&l, 1, rate, frames, "/chain"));
    struct xz_stem_wave_work *w = xz_stem_wave_work_new(rate);
    size_t most = (size_t)XZ_STEM_WAVE_BLOCK * l.step + 2u * xz_stem_wave_context(rate);
    int16_t *pcm[3];
    for (int r = 0; r < 3; r++) pcm[r] = malloc(most * 4);
    float *mono = malloc(most * sizeof *mono);
    assert(w && mono && pcm[0] && pcm[1] && pcm[2]);
    uint64_t t0 = mono_ms();
    for (uint32_t b = 0; b < l.blocks; b++) {
        int64_t first;
        size_t n;
        xz_stem_wave_live_span(&l, b, &first, &n);
        for (int r = 0; r < 3; r++) assert(xz_oc_stream_store_copy(s, (unsigned)r, first, n, pcm[r]) == 1);
        xz_stem_wave_live_add(&l, w, b, (const int16_t *const *)pcm, mono);
    }
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(l.bands, 3, l.columns, f) == l.columns && !fclose(f));
    printf("live stem waveform from the store: %u columns at %u Hz, %u blocks, %llu ms, offset %.3f frames\n", l.columns, rate, l.blocks,
           (unsigned long long)(mono_ms() - t0), s->offset);
    for (int r = 0; r < 3; r++) free(pcm[r]);
    free(mono);
    xz_stem_wave_work_free(w);
    xz_stem_wave_live_free(&l);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 6 || strcmp(argv[1], "chain")) return 2;
    static char unit[] = "127.0.0.1";
    /* Where the provider listens the helper learns from the provider's own packets. */
    char *arguments[] = {(char *)XZ_LIVE_HELPER, (char *)"--bus", (char *)XZ_LIVE_BUS, (char *)"--log", (char *)XZ_LIVE_LOG,
                         (char *)"--unit-ip", unit, (char *)"--control-port", argv[4], NULL};
    memcpy(helper_argv, arguments, sizeof(arguments));
    off(NULL); off("0"); off("yes"); off("");
    chain(argv[2], argv[3], argv[5]);
    off(NULL); off("2");
    puts("PASS live stems chain: off is nothing at all; helper started, replaced and stopped; ask, cancel, track change, automatic; the store bit for bit");
    return 0;
}
