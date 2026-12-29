/* SPDX-License-Identifier: MIT */
/* block_order.c against a model of the card's ring of two blocks: DMA plays, the interrupt counts and silences, the audio thread is
 * woken by the input's block and writes after its work. Time in microseconds. */
#undef NDEBUG
#define XZ_BLOCK_ORDER_NO_RUNTIME
#include "../block_order.c"
#include <assert.h>
#include <stdlib.h>
#define T 1451
static struct {
    int64_t now, behind, irq; /* outputs' blocks end so long after the input's; the interrupt comes so long after that */
    int ring[2], next_end, next_count, runs;
    uint32_t played, written, base;
    int *heard, blocks;
} m;
static void until(int64_t t)
{
    while (m.runs) {
        const int64_t end = (int64_t)(m.next_end + 1) * T + m.behind, count = (int64_t)(m.next_count + 1) * T + m.behind + m.irq;
        if (count <= end - T + T && count <= t && m.next_count < m.next_end) { m.ring[m.next_count & 1] = 0; m.next_count++; m.played += 64; continue; }
        if (end > t) break;
        if (m.next_end < m.blocks) m.heard[m.next_end] = m.ring[m.next_end & 1]; /* as it was when it ended; what came in the middle is checked in put() */
        m.next_end++;
    }
    m.now = t;
}
static int spoiled;
static void put(int block)
{
    until(m.now);
    const int half = (int)((m.written - m.base) / 64) & 1;
    if ((m.next_end & 1) == half && m.ring[half]) spoiled++; /* over a block that is being played */
    m.ring[half] = block; m.written += 64;
}
static int look(void *c, uint32_t *played, uint32_t *written)
{
    assert(c == &m); until(m.now + 1);
    if (!m.runs) return -1;
    *played = m.played; *written = m.written;
    return 0;
}
static void nap(void *c, unsigned us) { (void)c; until(m.now + us + 30 + rand() % 20); }
static const struct xz_block_ops ops = {look, nap};
/* Blocks lost of so many, with work of least..most us. */
static int play(int blocks, int behind, int irq, int least, int most, int ours, unsigned *naps)
{
    memset(&m, 0, sizeof m); m.runs = 1; m.behind = behind; m.irq = irq; m.blocks = blocks; m.heard = calloc((size_t)blocks, sizeof(int));
    m.base = m.played = m.written = 0x7fffff80u - 64u * 100u; /* the counters pass 2^31 on the way */
    assert(m.heard); spoiled = 0;
    for (int n = 1; n <= blocks; n++) {
        const int64_t wake = (int64_t)n * T + 20;
        if (m.now < wake) until(wake);
        until(m.now + least + rand() % (most - least + 1));
        if (ours) *naps += xz_block_order_wait(&ops, &m);
        put(n);
    }
    int lost = 0, last = 0;
    for (int i = 2; i < blocks; i++) { if (m.heard[i] <= last) lost++; else last = m.heard[i]; }
    free(m.heard);
    return lost + spoiled;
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
    FILE *f = c; const uint32_t at = address - 0x8000u; /* the player's first segment */
    return address >= 0x4b5000u ? (memset(out, 0, n), 0) : fseek(f, (long)at, SEEK_SET) || fread(out, 1, n, f) != n ? -1 : 0;
}
int main(int argc, char **argv)
{
    unsigned naps = 0; int holes = 0;
    srand(1);
    for (int behind = 0; behind <= 600; behind += 25) for (int irq = 2; irq <= 60; irq += 29) {
        holes += play(3000, behind, irq, 80, 700, 0, &naps);                                  /* stock */
        assert(!naps); unsigned mine = 0;
        const int lost = play(3000, behind, irq, 80, 700, 1, &mine);
        if (lost) { fprintf(stderr, "%d blocks lost at %d us behind\n", lost, behind); return 1; }
        assert(behind < 100 || mine);
        mine = 0; assert(!play(3000, behind, irq, 800, 1300, 1, &mine) && !mine);              /* a thread with much to do never waits */
    }
    assert(holes > 1000);
    /* A stream that does not run: written at once. One whose DMA has stopped: after a millisecond or so. */
    memset(&m, 0, sizeof m); assert(!xz_block_order_wait(&ops, &m));
    m.runs = 1; m.behind = 1 << 30; assert(xz_block_order_wait(&ops, &m) == XZ_BLOCK_NAPS && m.now < 1400);
    /* The counters start again at ALSA's boundary, the played one first. */
    m.runs = 1; m.played = 0; m.written = 0x40000000u - 64u; assert(!xz_block_order_wait(&ops, &m));
    /* The player's import. */
    static const uint32_t known[6][2] = {{0xf1ac, 0xe28fc604}, {0xf1b0, 0xe28ccaa6}, {0xf1b4, 0xe5bcf758}, {0x35c934, 0xebf2ca1c}, {0x35ca2c, 0xebf2c9de}, {0x4b590c, 0x40123456}};
    uint32_t original = 0;
    memcpy(words, known, sizeof known); have = 6;
    assert(xz126_block_order_check(fake_read, NULL, &original) == 1 && original == 0x40123456u);
    words[5][1] = 0xeb18; assert(xz126_block_order_check(fake_read, NULL, &original) == 0);
    for (unsigned i = 0; i < 5; i++) { memcpy(words, known, sizeof known); words[i][1] ^= 1; assert(xz126_block_order_check(fake_read, NULL, &original) == -1); }
    if (argc > 1) { FILE *f = fopen(argv[1], "rb"); assert(f && xz126_block_order_check(file_read, f, &original) == 0); fclose(f); puts("PASS the words of the player's own program"); }
    printf("PASS block order: no block lost where stock loses %d of %d\n", holes, 25 * 3 * 3000);
    return 0;
}
