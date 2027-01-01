/* SPDX-License-Identifier: MIT */
/* The long ring of block_order.c against a model of the unit's sound path, in steps of 10 us:
 *   the DMA engine of each of the four linked streams goes round its descriptors and stops for good at one that was not given back;
 *   the interrupt (mxc_sdma_handle_channel) gives back every one that is done and calls the period callback for each;
 *   ALSA as in Linux 3.0.101: snd_pcm_update_hw_ptr0, snd_pcm_playback_silence, snd_pcm_lib_write1, snd_pcm_playback_forward,
 *   with the pointer that snd_imx_pcm_pointer counts in the callback;
 *   stock's audio thread (read a block, work, write it to both outputs) on the core that serves the interrupt, so that a core held
 *   up holds both; and the sound watch on another core.
 * What is checked is when each block is heard: how long after it was recorded, and that is to be the same with 2 and with 8 periods. */
#undef NDEBUG
#define XZ_BLOCK_ORDER_NO_RUNTIME
#include "../block_order.c"
#include <assert.h>
#include <stdlib.h>
#define T 1451 /* us a block */
#define F 64u
#define MOST 16
#define STREAMS_OF_CARD 4
enum { STOCK, OURS };
struct stream {
    int playback, periods, phase;
    uint32_t ring, boundary;
    /* ALSA's runtime */
    int running;
    uint32_t hw_ptr, hw_base, hw_interrupt, appl, silence_start, pos;
    int32_t silence_filled;
    int64_t hw_jiffies;
    /* the engine */
    int slot[MOST], done[MOST], head, tail, dead, pending, at_start;
    int64_t next_end, raised;
    struct xz_block_ring turn;
};
static struct {
    int64_t now, hold_from[4], hold_to[4];
    struct stream s[STREAMS_OF_CARD]; /* in 0, in 1, out 0, out 1 */
    int mode, state, block, restarts, to_start, forced;
    int64_t ready, watch_at, moved_at[STREAMS_OF_CARD], restart_done;
    uint32_t seen[STREAMS_OF_CARD];
    int captured;                 /* blocks recorded so far: their numbers from 1 */
    int64_t recorded_at[200000];  /* when block n ended */
    int heard, holes, wrong, aheads;
    int64_t quiet_from, quiet_to; /* holes are counted outside */
    int lead_blocks;
} m;
static int held(int64_t t)
{
    for (int i = 0; i < 4; i++) if (t >= m.hold_from[i] && t < m.hold_to[i]) return 1;
    return 0;
}
/* ---- ALSA, Linux 3.0.101 ---- */
static void silence(struct stream *s, uint32_t new_hw_ptr) /* snd_pcm_playback_silence with silence_size = boundary */
{
    uint32_t frames, ofs;
    if (new_hw_ptr == UINT32_MAX) {
        int32_t avail = (int32_t)(s->appl - s->hw_ptr);
        if (avail < 0) avail += (int32_t)s->boundary;
        if ((uint32_t)avail >= s->boundary / 2u) avail -= (int32_t)s->boundary; /* snd_pcm_playback_hw_avail is signed */
        if (avail > (int32_t)s->ring) avail = (int32_t)s->ring;
        s->silence_filled = avail > 0 ? avail : 0;
        s->silence_start = (s->hw_ptr + (uint32_t)s->silence_filled) % s->boundary;
    } else {
        int32_t moved = (int32_t)(new_hw_ptr - s->hw_ptr);
        if (moved < 0) moved += (int32_t)s->boundary;
        s->silence_filled -= moved;
        if (s->silence_filled < 0) { s->silence_filled = 0; s->silence_start = new_hw_ptr; }
        else s->silence_start = s->hw_ptr;
    }
    frames = s->ring - (uint32_t)s->silence_filled;
    assert(frames <= s->ring && frames % F == 0);
    ofs = s->silence_start % s->ring;
    while (frames > 0) {
        const uint32_t transfer = ofs + frames > s->ring ? s->ring - ofs : frames;
        for (uint32_t at = ofs; at < ofs + transfer; at += F) s->slot[at / F] = 0;
        s->silence_filled += (int32_t)transfer;
        frames -= transfer;
        ofs = 0;
    }
}
static void period_elapsed(struct stream *s) /* snd_pcm_update_hw_ptr0(substream, 1) */
{
    const int64_t jiffies = m.now / 1000; /* HZ = 1000 */
    const uint32_t old = s->hw_ptr;
    uint32_t base = s->hw_base, new = base + s->pos;
    int wrapped = 0;
    if (s->hw_interrupt + F > new && jiffies - s->hw_jiffies > (int64_t)(s->ring * 1000u / 44100u) / 2) {
        base += s->ring;
        if (base >= s->boundary) base = 0;
        new = base + s->pos;
        wrapped = 1;
    }
    if (!wrapped && new < old) {
        base += s->ring;
        if (base >= s->boundary) base = 0;
        new = base + s->pos;
    }
    int32_t delta = (int32_t)(new - old);
    if (delta < 0) delta += (int32_t)s->boundary;
    assert((uint32_t)delta < s->ring + F); /* "Unexpected hw_pointer value": the kernel would drop the update */
    if (old == new) return;
    if (s->playback) silence(s, new);
    delta = (int32_t)(new - s->hw_interrupt);
    if (delta < 0) delta += (int32_t)s->boundary;
    delta -= delta % (int32_t)F;
    s->hw_interrupt += (uint32_t)delta;
    if (s->hw_interrupt >= s->boundary) s->hw_interrupt -= s->boundary;
    s->hw_base = base;
    s->hw_ptr = new;
    s->hw_jiffies = jiffies;
}
static uint32_t playback_avail(const struct stream *s)
{
    int32_t avail = (int32_t)(s->hw_ptr + s->ring - s->appl);
    if (avail < 0) avail += (int32_t)s->boundary;
    else if ((uint32_t)avail >= s->boundary) avail -= (int32_t)s->boundary;
    return (uint32_t)avail;
}
static long write_block(struct stream *s, int block) /* snd_pcm_lib_write1, one block */
{
    if (!s->running) return -77;
    assert(playback_avail(s) >= F);         /* stock never waits here, and must not with us */
    s->slot[s->appl % s->ring / F] = block; /* a place that is being played takes it too: the engine reads as it goes */
    s->appl += F;
    if (s->appl >= s->boundary) s->appl -= s->boundary;
    return (long)F;
}
static long forward(struct stream *s, uint32_t frames) /* snd_pcm_playback_forward */
{
    const uint32_t avail = playback_avail(s);
    if (!s->running) return -77;
    if (frames > avail) frames = avail;
    s->appl += frames;
    if (s->appl >= s->boundary) s->appl -= s->boundary;
    return (long)frames;
}
/* ---- the engine and its interrupt ---- */
static void block_ends(struct stream *s)
{
    if (s->playback) {
        const int was = s->at_start, is = s->slot[s->head];
        const int64_t began = s->next_end - T;
        const int quiet = began >= m.quiet_from && began < m.quiet_to;
        if (was && was == is) {
            /* Stock: recorded in one block, written in the next, played in the one after: one block and the outputs' delay. */
            if (began - m.recorded_at[was] != T + s->phase - m.s[0].phase) m.wrong++;
            m.heard++;
        } else if (!quiet) m.holes++;
    } else {
        s->slot[s->head] = s == &m.s[0] ? ++m.captured : -1;
        if (s == &m.s[0]) m.recorded_at[m.captured] = s->next_end;
    }
    s->done[s->head] = 0;
    if (!s->pending) { s->pending = 1; s->raised = s->next_end; }
    s->head = (s->head + 1) % s->periods;
    if (!s->done[s->head]) { s->dead = 1; return; } /* nothing of its own: stopped, for good */
    s->at_start = s->slot[s->head];
    s->next_end += T;
}
static void interrupt(struct stream *s)
{
    s->pending = 0;
    while (!s->done[s->tail]) {
        s->done[s->tail] = 1;
        s->tail = (s->tail + 1) % s->periods;
        s->pos = (s->pos + F) % s->ring;
        if (s->running) period_elapsed(s);
    }
}
static void set_up(struct stream *s) /* hw_params (sdma_prep_dma_cyclic) and prepare */
{
    for (int i = 0; i < s->periods; i++) s->done[i] = 1;
    s->head = s->tail = s->dead = s->pending = s->running = 0;
    s->pos = s->hw_ptr = s->hw_base = s->hw_interrupt = s->appl = s->silence_start = 0;
    s->silence_filled = 0;
}
static void start_all(void) /* the streams are linked: the first read starts all four */
{
    for (int i = 0; i < STREAMS_OF_CARD; i++) {
        struct stream *s = &m.s[i];
        s->running = 1;
        s->hw_jiffies = m.now / 1000;
        if (s->playback) silence(s, UINT32_MAX);
        s->at_start = s->slot[0];
        s->next_end = m.now + s->phase + T;
        m.moved_at[i] = m.now; m.seen[i] = 0;
    }
}
static void restart(void) /* sound_watch.c: drop, set up again, prepare; the audio thread's next read starts them */
{
    for (int i = 0; i < STREAMS_OF_CARD; i++) set_up(&m.s[i]);
    m.restarts++;
    m.state = 0;
    m.to_start = 1;
    m.ready = m.now + 1300;
    m.restart_done = m.now;
}
/* ---- stock's audio thread, with the write of block_order.c ---- */
static void write_in_turn(struct stream *s, int block)
{
    if (m.mode == OURS && s->periods > (int)XZ_BLOCK_STOCK_PERIODS) {
        s->turn.periods = (uint32_t)s->periods;
        switch (xz_block_ring_turn(&s->turn, F, s->hw_ptr, s->appl)) {
        case XZ_BLOCK_AHEAD: m.aheads++; assert(forward(s, (uint32_t)m.lead_blocks * F) == (long)((uint32_t)m.lead_blocks * F)); break;
        case XZ_BLOCK_PAST: assert(forward(s, F) == (long)F); return;
        default: break;
        }
    }
    (void)write_block(s, block);
}
static void thread(void)
{
    struct stream *in = &m.s[0];
    if (m.now < m.ready) return;
    switch (m.state) {
    case 0: /* snd_pcm_readi */
        if (m.to_start) { m.to_start = 0; start_all(); return; }
        if (!in->running) return;
        if (in->hw_ptr == in->appl) return; /* wait_for_avail */
        m.block = in->slot[in->appl % in->ring / F];
        in->appl += F;
        if (in->appl >= in->boundary) in->appl -= in->boundary;
        m.state = 1;
        m.ready = m.now + 80 + rand() % 620; /* the engine's work */
        return;
    case 1: write_in_turn(&m.s[2], m.block); m.state = 2; m.ready = m.now + 20; return;
    default: write_in_turn(&m.s[3], m.block); m.state = 0; m.ready = m.now + 20; return;
    }
}
static void watch(void)
{
    if (m.now < m.watch_at) return;
    m.watch_at = m.now + 4000;
    int stopped = m.forced;
    m.forced = 0;
    for (int i = 0; i < STREAMS_OF_CARD; i++) {
        const struct stream *s = &m.s[i];
        const int64_t still = s->periods > 2 ? 15000 : 8000; /* xz_sound_watch_still_ms; test_sound_watch.c has it */
        if (!s->running) { m.moved_at[i] = m.now; continue; }
        if (s->hw_ptr != m.seen[i]) { m.seen[i] = s->hw_ptr; m.moved_at[i] = m.now; }
        else if (m.now - m.moved_at[i] >= still) stopped = 1;
    }
    if (stopped) restart();
}
static void run(int64_t us)
{
    for (const int64_t end = m.now + us; m.now < end; m.now += 10) {
        for (int i = 0; i < STREAMS_OF_CARD; i++) if (m.s[i].running && !m.s[i].dead && m.now >= m.s[i].next_end) block_ends(&m.s[i]);
        watch();
        if (held(m.now)) continue;
        for (int i = 0; i < STREAMS_OF_CARD; i++) if (m.s[i].pending) interrupt(&m.s[i]);
        thread();
    }
}
static void power_on(int mode, int periods, int behind)
{
    memset(&m, 0, sizeof m);
    m.mode = mode; m.lead_blocks = (int)XZ_BLOCK_LEAD;
    for (int i = 0; i < STREAMS_OF_CARD; i++) {
        struct stream *s = &m.s[i];
        s->playback = i >= 2; s->periods = periods; s->ring = (uint32_t)periods * F; s->boundary = xz_block_ring_boundary(s->ring);
        s->phase = i == 0 ? 0 : i == 1 ? 30 : behind + (i - 2) * 30;
        for (int k = 0; k < MOST; k++) s->slot[k] = -5; /* what an earlier use left in the buffer */
        set_up(s);
    }
    m.to_start = 1;
    m.quiet_from = 0; m.quiet_to = 4 * T + 2000; /* the ring starts empty */
}
/* Hold core 3 from 100 us before an interrupt of the input for so many tenths of a block. */
static void hold(int which, int tenths)
{
    m.hold_from[which] = m.s[0].next_end - 100;
    m.hold_to[which] = m.hold_from[which] + 100 + (int64_t)tenths * T / 10;
}
static uint32_t late_of(int least)
{
    uint32_t n = 0;
    for (int i = 2; i < STREAMS_OF_CARD; i++) for (unsigned k = (unsigned)least; k <= XZ_BLOCK_LATE_MOST; k++) n += m.s[i].turn.late[k];
    return n;
}
static uint32_t words[8][2]; static unsigned have;
static int fake_read(void *c, uint32_t address, void *out, size_t n)
{
    (void)c; assert(n == 4);
    for (unsigned i = 0; i < have; i++) if (words[i][0] == address) { memcpy(out, &words[i][1], 4); return 0; }
    return -1;
}
static int file_read(void *c, uint32_t address, void *out, size_t n)
{
    FILE *f = c;
    return fseek(f, (long)(address - 0x8000u), SEEK_SET) || fread(out, 1, n, f) != n ? -1 : 0;
}
int main(int argc, char **argv)
{
    srand(2);
    /* 1. Nothing held up: every block is heard, one block and the outputs' delay after it was recorded, with 2 periods and with 8.
     *    Stock loses blocks to ALSA's silence where the outputs end late (block_order.c's first half); the long ring loses none. */
    int stock_heard = 0, stock_holes = 0;
    for (int behind = 0; behind <= 600; behind += 50) {
        power_on(STOCK, 2, behind); run(2000 * T);
        assert(!m.wrong && !m.restarts && m.heard > 100); stock_heard += m.heard; stock_holes += m.holes;
        power_on(OURS, 8, behind); run(2000 * T);
        if (m.wrong || m.holes || m.restarts || m.aheads != 2 || m.heard < 2 * 1990) { fprintf(stderr, "8 periods, %d us behind: %d at a wrong time, %d holes, %d heard\n", behind, m.wrong, m.holes, m.heard); return 1; }
        assert(!late_of(3));
        /* Switched off, or refused: a ring of two is written as before, and nothing is moved. */
        power_on(OURS, 2, behind); run(500 * T); assert(!m.wrong && !m.aheads && m.heard + m.holes > 900);
    }
    assert(stock_holes > 100);
    /* 2. The interrupt comes late, by tenths of a block. Two periods: dead after one block, and the watch starts it again.
     *    Eight: goes on up to seven, with silence for as long as the core was held, and in step afterwards. */
    static const int late[] = {9, 11, 20, 30, 69, 71, 90};
    for (unsigned i = 0; i < sizeof late / sizeof late[0]; i++) for (int behind = 50; behind <= 450; behind += 200) for (int at = 300; at < 320; at++) {
        power_on(STOCK, 2, behind); run((int64_t)at * T); hold(0, late[i]); run(100 * T);
        assert(m.restarts == (late[i] > 10) && !m.wrong);
        power_on(OURS, 8, behind); run((int64_t)at * T); hold(0, late[i]);
        m.quiet_from = m.hold_from[0] - T; m.quiet_to = m.hold_to[0] + (late[i] > 70 ? 40 * T : (3 + late[i] / 10) * T); /* held, and the thread works off what was recorded meanwhile (at most as long again); or stopped and started again */
        run(400 * T);
        if (m.restarts != (late[i] > 70) || m.wrong || m.holes) { fprintf(stderr, "8 periods, %d tenths late: %d restarts, %d wrong, %d holes after it\n", late[i], m.restarts, m.wrong, m.holes); return 1; }
        assert(m.aheads == 2 + 2 * m.restarts);
        assert(late[i] < 30 || late[i] > 70 || late_of(3)); /* and it is counted */
        assert(late[i] > 10 || !late_of(4)); /* under a block late, it can still look like three: the thread may have looked early */
        assert(late[i] != 69 || late_of(4));
    }
    /* 3. Held twice, the second time just when the write comes round to the places of the first: nothing old is heard. */
    for (int first = 15; first <= 55; first += 10) for (int gap = 4; gap <= 12; gap++) for (int second = 12; second <= 32; second += 10) {
        if (gap * 10 < first + 10 && gap * 10 + second > 65) continue; /* one hold of over seven blocks: that stops it, see 2 */
        power_on(OURS, 8, 100); run(200 * T); hold(0, first);
        m.quiet_from = m.hold_from[0] - T; m.quiet_to = m.now + 100 * T;
        run((int64_t)gap * T); hold(1, second);
        m.quiet_to = m.hold_to[1] + 12 * T;
        run(200 * T);
        if (m.wrong || m.holes || m.restarts) { fprintf(stderr, "held %d then %d tenths, %d blocks apart: %d wrong, %d holes\n", first, second, gap, m.wrong, m.holes); return 1; }
    }
    /* 4. Started again by the watch at any moment (and so: by stock, which closes and opens them): two blocks ahead again. */
    for (int at = 100; at < 130; at++) {
        power_on(OURS, 8, 75); run((int64_t)at * T + at * 37); m.forced = 1;
        m.quiet_from = m.now - T; m.quiet_to = m.now + 12 * T;
        run(300 * T);
        assert(m.restarts == 1 && !m.wrong && !m.holes && m.aheads == 4);
    }
    /* 5. After 6.8 hours ALSA's counters start again at 2^30. The write pointer is 0 once more, and that is no start. */
    for (int periods = 2; periods <= 8; periods += 6) {
        power_on(periods == 2 ? STOCK : OURS, periods, 100); run(100 * T);
        for (int i = 0; i < STREAMS_OF_CARD; i++) {
            struct stream *s = &m.s[i];
            const uint32_t shift = s->boundary - s->ring * 20u; /* whole rings: every place stays where it is */
            s->hw_ptr = (s->hw_ptr + shift) % s->boundary; s->hw_base = (s->hw_base + shift) % s->boundary; s->appl = (s->appl + shift) % s->boundary;
            s->hw_interrupt = (s->hw_interrupt + shift) % s->boundary; s->silence_start = (s->silence_start + shift) % s->boundary;
            s->turn.last = (s->turn.last + shift) % s->boundary;
        }
        const int before = m.heard;
        run(400 * T);
        assert(m.s[2].hw_ptr < 1000u * F && !m.wrong && (periods == 2 || !m.holes) && m.heard - before > 600 && m.aheads == (periods == 2 ? 0 : 2) && !late_of(3));
    }
    /* The parts by themselves. */
    assert(xz_block_ring_periods(2, 0) == 8 && xz_block_ring_periods(2, 1) == 2 && xz_block_ring_periods(4, 0) == 4 && xz_block_ring_periods(8, 0) == 8);
    assert(xz_block_ring_boundary(128) == 0x40000000u && xz_block_ring_boundary(512) == 0x40000000u && xz_block_ring_boundary(192) == 0x60000000u && !xz_block_ring_boundary(0));
    struct xz_block_ring r = {.periods = 8};
    assert(xz_block_ring_turn(&r, F, 64, 0) == XZ_BLOCK_AHEAD && r.led);
    assert(xz_block_ring_turn(&r, F, 64, 128) == XZ_BLOCK_WRITE && xz_block_ring_turn(&r, F, 64, 192) == XZ_BLOCK_WRITE);
    assert(xz_block_ring_turn(&r, F, 192, 256) == XZ_BLOCK_WRITE && r.late[2] == 1 && !r.late[3]);          /* two at once: it may only have looked early */
    assert(xz_block_ring_turn(&r, F, 448, 320) == XZ_BLOCK_PAST && r.late[4] == 1 && r.silent == 1);          /* four at once, and this block's place is over */
    assert(xz_block_ring_turn(&r, F, 448, 384) == XZ_BLOCK_PAST && xz_block_ring_turn(&r, F, 448, 448) == XZ_BLOCK_WRITE); /* being played: its rest is heard */
    assert(xz_block_ring_turn(&r, F, 448 + 64 * 40, 512) == XZ_BLOCK_PAST && !r.late[XZ_BLOCK_LATE_MOST]);   /* a jump of 40 is no interrupt's */
    assert(xz_block_ring_turn(&r, F, 448 + 64 * 49, 448 + 64 * 50) == XZ_BLOCK_WRITE && r.late[XZ_BLOCK_LATE_MOST] == 1);
    struct xz_block_ring loaded_later = {.periods = 8}; /* the library came into a running player: it does not know what was done before */
    assert(xz_block_ring_turn(&loaded_later, F, 6400, 6272) == XZ_BLOCK_WRITE);
    struct xz_block_ring other = {.periods = 8};        /* another block size: two of those */
    assert(xz_block_ring_turn(&other, 256, 256, 0) == XZ_BLOCK_AHEAD && xz_block_ring_turn(&other, 256, 1024, 512) == XZ_BLOCK_PAST);
    /* Which streams have which ring. */
    assert(xz_block_ring_place(7) < 0 && !xz_block_ring_known(7, 8) && !xz_block_ring_known(9, 2) && xz_block_ring_known(-1, 8) < 0);
    assert(xz_block_ring_place(7) >= 0 && xz_block_ring_place(9) >= 0 && xz_block_ring_place(7) != xz_block_ring_place(9) && xz_block_ring_place(8) < 0);
    assert(known[xz_block_ring_place(7)].periods == 8 && !xz_block_ring_known(7, 2) && known[xz_block_ring_place(7)].periods == 2);
    for (int file = 20; file < 26; file++) assert(!xz_block_ring_known(file, 8));
    assert(xz_block_ring_known(30, 8) < 0 && !xz_block_ring_known(25, 4));
    /* The player's call. */
    static const uint32_t call[6][2] = {{0xf374, 0xe28fc604}, {0xf378, 0xe28ccaa6}, {0xf37c, 0xe5bcf628}, {0x35da50, 0xe3a0c002}, {0x35da5c, 0xe50bc030}, {0x35daa0, 0xebf2c633}};
    memcpy(words, call, sizeof call); have = 6;
    assert(!xz126_block_ring_check(fake_read, NULL));
    for (unsigned i = 0; i < 6; i++) { memcpy(words, call, sizeof call); words[i][1] ^= 4; assert(xz126_block_ring_check(fake_read, NULL) == -1); }
    assert(IMPORT_PERIODS == 0xf37cu + 0x400000u + 0xa6000u + 0x628u && IMPORT == 0xf1b4u + 0x400000u + 0xa6000u + 0x758u);
    if (argc > 1) { FILE *f = fopen(argv[1], "rb"); assert(f && !xz126_block_ring_check(file_read, f)); fclose(f); puts("PASS the words of the player's own program"); }
    printf("PASS long ring: heard at stock's time with 8 periods; late by 2 to 6.9 blocks goes on where 2 periods stop (stock lost %d of %d blocks to silence, the long ring none)\n",
           stock_holes, stock_holes + stock_heard);
    return 0;
}
