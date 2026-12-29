/* SPDX-License-Identifier: MIT */
/* sound_watch.c against a model of the kernel's linked streams and of stock's audio thread, millisecond by millisecond. */
#undef NDEBUG
#define XZ_SOUND_WATCH_NO_RUNTIME
#include "../sound_watch.c"
#include <assert.h>
void xz_log(const char *line) { (void)line; }

static struct model {
    int state[3], gone;
    unsigned open, found;     /* the player has opened so many streams; the watch has been told of so many */
    unsigned late;            /* the player opens and starts the rest right after the next search */
    uint32_t pointer[3], now;
    int dead[3];              /* this DMA channel has stopped */
    enum { WAITS, WOKEN, LEFT } audio; /* in snd_pcm_readi; woken there but not run yet; out of it, calling again */
    int deaf;                 /* the audio thread misses the next drop */
    uint32_t back_at;         /* when a woken audio thread runs */
    unsigned drops, prepares;
    unsigned refusals;        /* the kernel refuses the next so many streams their parameters: they are left OPEN */
    int inside[3];            /* its DMA channel stands in the middle of a block: it goes on from there when it is started */
} m;
static void millisecond(void)
{
    m.now++;
    for (unsigned i = 0; i < 3; i++) if (m.state[i] == XZ_SOUND_RUNNING && !m.dead[i]) m.pointer[i] += 44;
    if (m.audio == WOKEN && (int32_t)(m.now - m.back_at) >= 0) m.audio = m.state[0] == XZ_SOUND_SETUP ? LEFT : WAITS; /* prepared before it ran: waits on */
    if (m.audio == LEFT) {
        if (m.state[0] == XZ_SOUND_PREPARED) { /* readi starts all linked streams, and with them their channels */
            for (unsigned i = 0; i < 3; i++) { assert(m.state[i] == XZ_SOUND_PREPARED && !m.inside[i]); m.state[i] = XZ_SOUND_RUNNING; m.dead[i] = 0; }
            m.audio = WAITS;
        }
    }
}
static int look(void *c, unsigned i, int *state, uint32_t *pointer)
{
    assert(c == &m && i < 3 && i < m.found);
    if (m.gone) return -1;
    *state = m.state[i]; *pointer = m.pointer[i];
    return 0;
}
static unsigned find(void *c)
{
    (void)c;
    m.found = m.open;
    if (m.late) { m.late = 0; m.open = 3; for (unsigned i = 0; i < 3; i++) m.state[i] = XZ_SOUND_RUNNING; }
    return m.found;
}
static int drop(void *c, unsigned i)
{
    (void)c;
    for (unsigned k = 0; k < 3; k++) if (m.state[k] == XZ_SOUND_OPEN) return (void)i, -1; /* EBADFD, as for prepare */
    m.drops++;
    for (unsigned k = 0; k < 3; k++) { if (m.state[k] == XZ_SOUND_RUNNING) m.inside[k] = 1; m.state[k] = XZ_SOUND_SETUP; m.pointer[k] = 0; } /* linked: one drops all */
    if (m.audio == WAITS && !m.deaf) { m.audio = WOKEN; m.back_at = m.now + 1; }
    return (void)i, 0;
}
static int renew(void *c, unsigned i)
{
    (void)c;
    assert(m.state[i] == XZ_SOUND_SETUP || m.state[i] == XZ_SOUND_OPEN); /* EBADFD */
    m.inside[i] = 0;
    if (m.refusals) { m.refusals--; m.state[i] = XZ_SOUND_OPEN; return -1; }
    m.state[i] = XZ_SOUND_SETUP;
    return 0;
}
static int prepare(void *c, unsigned i)
{
    (void)c;
    m.prepares++;
    if (m.state[i] == XZ_SOUND_RUNNING) return -1; /* EBUSY */
    for (unsigned k = 0; k < 3; k++) if (m.state[k] == XZ_SOUND_OPEN) return -1; /* snd_pcm_pre_prepare: EBADFD for all linked */
    if (m.state[i] == XZ_SOUND_PREPARED) {
        millisecond(); /* it takes time, without the streams' lock: the audio thread starts them meanwhile */
        for (unsigned k = 0; k < 3; k++) m.pointer[k] = 0;
    }
    for (unsigned k = 0; k < 3; k++) m.state[k] = XZ_SOUND_PREPARED;
    m.deaf = 0;
    return 0;
}
static void nap(void *c, unsigned ms) { (void)c; while (ms--) millisecond(); }
static const struct xz_sound_ops ops = {find, look, drop, renew, prepare, nap};
static struct xz_sound_watch w;
static void begin(int state)
{
    memset(&m, 0, sizeof m); memset(&w, 0, sizeof w);
    w.streams = m.open = m.found = 3; m.now = 0xfffffff0u; m.audio = WAITS; /* the clock runs over on the way */
    for (unsigned i = 0; i < 3; i++) m.state[i] = state;
}
/* Looks for so many ms; returns the restarts, *first the result of the first one and *silence its still time. */
static unsigned run(unsigned ms, int *first, uint32_t *silence)
{
    unsigned restarts = 0;
    for (uint32_t end = m.now + ms; (int32_t)(end - m.now) > 0;) {
        uint32_t still;
        int result = xz_sound_watch_look(&w, &ops, &m, m.now, &still);
        assert(result >= 0);
        if (result) { if (!restarts++) { *first = result; *silence = still; } }
        nap(&m, XZ_SOUND_LOOK_MS);
    }
    return restarts;
}
int main(void)
{
    int first = 0;
    uint32_t still = 0;
    begin(XZ_SOUND_RUNNING);
    assert(run(60000, &first, &still) == 0 && !m.drops && !m.prepares); /* playing sound is never touched */
    for (unsigned channel = 0; channel < 3; channel++) for (unsigned at = 0; at < XZ_SOUND_LOOK_MS; at++) {
        begin(XZ_SOUND_RUNNING);
        run(200, &first, &still);
        nap(&m, at);
        m.dead[channel] = 1;
        uint32_t died = m.now, moved = m.pointer[0];
        assert(run(20, &first, &still) == 1 && m.now - died < 26 && m.pointer[0] && !m.dead[channel]); /* silent for 20 ms at most */
        assert(first == 1 + (int)channel && still >= XZ_SOUND_STILL_MS && still < 16);
        for (unsigned i = 0; i < 3; i++) assert(m.state[i] == XZ_SOUND_RUNNING && !m.dead[i]);
        assert(m.now - died < 120 && m.pointer[0] != moved);
        assert(run(5000, &first, &still) == 0);                          /* one restart, then well */
        m.dead[channel] = 1;
        assert(run(300, &first, &still) == 1 && w.restarts == 2);        /* and again if it happens again */
    }
    /* The audio thread missed the drop and sleeps on: tried again until the sound runs. */
    begin(XZ_SOUND_RUNNING);
    run(200, &first, &still);
    m.dead[1] = m.deaf = 1;
    assert(run(1000, &first, &still) == 2 && m.state[0] == XZ_SOUND_RUNNING && m.state[2] == XZ_SOUND_RUNNING);
    /* The kernel refuses one or more streams their parameters: asked again until the sound runs. */
    for (unsigned refusals = 1; refusals <= 7; refusals++) {
        begin(XZ_SOUND_RUNNING);
        run(200, &first, &still);
        m.dead[0] = 1; m.refusals = refusals;
        assert(run(2000, &first, &still) >= 2 && !m.refusals);
        for (unsigned i = 0; i < 3; i++) assert(m.state[i] == XZ_SOUND_RUNNING && !m.dead[i]);
        assert(run(5000, &first, &still) == 0);
    }
    /* A ring of eight periods (block_order.c): its interrupt may be 10 ms late and the engine still goes round. Not touched then,
     * and the stream beside it that has stock's two is still judged by its own. */
    assert(xz_sound_watch_still_ms(2, 64, 44100) == XZ_SOUND_STILL_MS && xz_sound_watch_still_ms(8, 64, 44100) == 15 && xz_sound_watch_still_ms(16, 64, 44100) == 27 &&
           xz_sound_watch_still_ms(8, 64, 0) == XZ_SOUND_STILL_MS);
    for (unsigned at = 0; at < XZ_SOUND_LOOK_MS; at++) {
        begin(XZ_SOUND_RUNNING);
        w.stream[0].still_ms = w.stream[1].still_ms = xz_sound_watch_still_ms(8, 64, 44100);
        run(200, &first, &still);
        nap(&m, at);
        m.dead[0] = m.dead[1] = 1;                                       /* held up, not stopped */
        assert(run(11 - at, &first, &still) == 0 && !m.drops);
        m.dead[0] = m.dead[1] = 0;
        assert(run(500, &first, &still) == 0 && !m.drops);
        m.dead[1] = 1;                                                   /* stopped */
        uint32_t died = m.now;
        assert(run(40, &first, &still) == 1 && first == 2 && still >= 15 && still < 15 + 2 * XZ_SOUND_LOOK_MS && m.now - died < 44 && !m.dead[1]);
        run(500, &first, &still);
        m.dead[2] = 1;                                                   /* the one with two periods */
        assert(run(40, &first, &still) == 1 && first == 3 && still >= XZ_SOUND_STILL_MS && still < 15);
    }
    /* The player's own start, or streams it holds closed, are its own business. */
    begin(XZ_SOUND_OPEN);
    assert(run(5000, &first, &still) == 0 && !m.drops);
    begin(XZ_SOUND_PREPARED);
    assert(run(5000, &first, &still) == 0 && !m.drops);
    begin(XZ_SOUND_SETUP);
    assert(run(5000, &first, &still) == 0 && !m.drops);
    /* The player starts: none of its streams counts before all are open and run. */
    begin(XZ_SOUND_OPEN);
    for (m.open = 0; m.open < 3; m.open++) {
        assert(!xz_sound_watch_find(&w, &ops, &m) && !w.streams);
        m.state[m.open] = XZ_SOUND_SETUP;
    }
    assert(!xz_sound_watch_find(&w, &ops, &m));
    for (unsigned i = 0; i < 3; i++) m.state[i] = XZ_SOUND_PREPARED;
    assert(!xz_sound_watch_find(&w, &ops, &m));
    for (unsigned i = 0; i < 3; i++) m.state[i] = XZ_SOUND_RUNNING;
    assert(xz_sound_watch_find(&w, &ops, &m) == 3 && w.streams == 3);
    m.open = 2; m.late = 1; /* the last is opened, and all are started, between the search and the look */
    assert(xz_sound_watch_find(&w, &ops, &m) == 3);
    m.gone = 1;
    assert(!xz_sound_watch_find(&w, &ops, &m));
    /* A look that comes late sees a pointer that moved: no fault. */
    begin(XZ_SOUND_RUNNING);
    run(100, &first, &still);
    nap(&m, 3000);
    assert(run(1000, &first, &still) == 0 && !m.drops);
    /* A stream was closed. */
    m.gone = 1;
    assert(xz_sound_watch_look(&w, &ops, &m, m.now, &still) == -1 && !m.drops);
    puts("PASS sound watch: a stopped channel runs again within 20 ms, sound that plays is never touched");
    return 0;
}
