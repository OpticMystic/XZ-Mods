/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* recorder_ring.c and stock_gap.c. The ring part uses real page faults: memory laid out as the player's malloc lays
   it out (8 bytes, or 16 here, into its first page), a real fork, and a thread that copies 64-frame blocks as stock's
   audio thread does and counts its own faults. Exit 1 with a FAIL line when the audio thread still faults. */
#define _GNU_SOURCE
#define XZ_RECORDER_RING_NO_RUNTIME
#define XZ_STOCK_GAP_ROOT "asound"
#include "../recorder_ring.c"
#include "../stock_gap.c"
#include <assert.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>

static char logged[8][200];
static unsigned logs;
void xz_log(const char *message) { snprintf(logged[logs++ % 8u], sizeof logged[0], "%s", message); }
static struct xz_recorder_state recorder = {.known = 1, .recording = 1, .elapsed_ms = 3400};
int xz_recorder_state(struct xz_recorder_state *out) { *out = recorder; return recorder.known ? 0 : -1; }

#define FRAMES 1000000u
static unsigned char *map_ring(void)
{
    unsigned char *base = mmap(NULL, 1954u * PAGE + PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(base != MAP_FAILED);
    (void)madvise(base, 1955u * PAGE, MADV_NOHUGEPAGE); /* the unit has 4 KiB pages only */
    memset(base, 0, 1954u * PAGE);
    return base + 2 * sizeof(size_t);
}
static void fork_once(void)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) _exit(0);
    assert(waitpid(child, NULL, 0) == child);
}
struct pass { unsigned char *ring; unsigned blocks; long faults; unsigned at[8]; };
/* One pass of stockData over the ring, a frame counter as the samples. */
static void *audio(void *argument)
{
    struct pass *p = argument;
    uint32_t block[128];
    volatile unsigned char stack[16384];
    for (size_t i = 0; i < sizeof stack; i += 512) stack[i] = 0;
    memset(block, 0, sizeof block);
    long last = faults();
    for (unsigned i = 0; i < 4096; i++) last = faults();
    for (unsigned b = 0; b < p->blocks; b++) {
        for (unsigned i = 0; i < 128; i++) block[i] = b * 128u + i + 1u;
        memcpy(p->ring + (size_t)b * 512u, block, sizeof block);
        long now = faults();
        if (now > last) { p->faults += now - last; p->at[b % 8u]++; }
        last = now;
    }
    return NULL;
}
static struct pass record(unsigned char *ring)
{
    struct pass p = {.ring = ring, .blocks = FRAMES / 64u};
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, audio, &p) && !pthread_join(thread, NULL));
    for (unsigned w = 0; w < p.blocks * 128u; w++) { uint32_t v; memcpy(&v, ring + (size_t)w * 4u, 4); assert(v == w + 1u); }
    return p;
}
static struct { unsigned char *ring; int stop; } sweep;
static void *sweeper(void *unused) { (void)unused; while (!__atomic_load_n(&sweep.stop, __ATOMIC_RELAXED)) xz_recorder_ring_ready(sweep.ring, RING_BYTES); return NULL; }

/* While the audio thread records: no sample may change (record() compares every word). */
static void together_test(void)
{
    pthread_t thread;
    sweep.ring = map_ring();
    assert(!pthread_create(&thread, NULL, sweeper, NULL));
    for (unsigned i = 0; i < 20; i++) record(sweep.ring);
    __atomic_store_n(&sweep.stop, 1, __ATOMIC_RELAXED);
    pthread_join(thread, NULL);
}
/* Under qemu: the kernel below backs the ring with larger pages (fewer faults), and qemu does not pass MADV_DONTFORK on. */
static void ring_test(int emulated)
{
    unsigned many = emulated ? 200 : 1900;
    /* What the unit did: a fork, then REC. The faults come where a block enters a new page, the last of every eight. */
    unsigned char *ring = map_ring();
    fork_once();
    struct pass p = record(ring);
    printf("after a fork, as it was: %ld faults of the audio thread; by block of 512 frames %u %u %u %u %u %u %u %u\n", p.faults,
           p.at[0], p.at[1], p.at[2], p.at[3], p.at[4], p.at[5], p.at[6], p.at[7]);
    /* malloc's header puts the page edge into the last frames of the eighth block, where the unit's stalls were. */
    assert(p.faults > (long)many && p.at[7] > many && p.at[0] + p.at[1] + p.at[2] + p.at[3] + p.at[4] + p.at[5] + p.at[6] < 20);
    /* The same with the ring made ready before REC, and with another fork after that. */
    ring = map_ring();
    memset(ring, 0x5a, RING_BYTES);
    fork_once();
    long taken = xz_recorder_ring_ready(ring, RING_BYTES);
    for (unsigned i = 0; i < RING_BYTES; i++) assert(ring[i] == 0x5a);
    p = record(ring);
    printf("ready before REC: %ld faults taken by the worker, %ld by the audio thread\n", taken, p.faults);
    if (p.faults > 4) { puts("FAIL the audio thread still takes page faults"); exit(1); }
    assert(taken > (long)many);
    if (!emulated) fork_once();
    p = record(ring);
    printf("%s: %ld by the audio thread\n", emulated ? "a second pass" : "another fork after that", p.faults);
    if (p.faults > (emulated ? 4 : 0)) { puts("FAIL a later fork brings the page faults back"); exit(1); }
}
/* The player's memory as the reader sees it. */
static struct { uint32_t at; unsigned char bytes[16]; unsigned length; } cell[12];
static unsigned cells;
static void put(uint32_t at, const void *bytes, unsigned length) { cell[cells].at = at; cell[cells].length = length; memcpy(cell[cells++].bytes, bytes, length); }
static void put32(uint32_t at, uint32_t value) { put(at, &value, 4); }
static int fake_read(void *context, uint32_t at, void *out, size_t n)
{
    (void)context;
    for (unsigned i = 0; i < cells; i++) if (cell[i].at == at && cell[i].length >= n) { memcpy(out, cell[i].bytes, n); return 0; }
    return -1;
}
static void chain_test(void)
{
    uint32_t ring = 0;
    assert(xz126_recorder_ring(fake_read, NULL, &ring) == -1); /* nothing readable */
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++) put(guards[i].address, guards[i].bytes, guards[i].length);
    assert(xz126_recorder_ring(fake_read, NULL, &ring) == -1); /* no engine yet */
    put32(XZ126_REC_PLAY_ENGINE_CELL, 0x1200000u);
    put32(0x1200000u + XZ126_REC_ENGINE_INPUT, 0x1200100u);
    put32(0x1200100u + XZ126_REC_INPUT_WRITER, 0x1201000u);
    put32(0x1201000u, XZ126_REC_WRITER_VTABLE);
    unsigned vtable = cells - 1;
    put32(0x1201084u, 0x1202000u);
    put32(0x1202004u, 0x40000008u);
    assert(!xz126_recorder_ring(fake_read, NULL, &ring) && ring == 0x40000008u);
    cell[vtable].bytes[0] ^= 4;
    assert(xz126_recorder_ring(fake_read, NULL, &ring) == -1); /* not the recorder */
    cell[vtable].bytes[0] ^= 4;
    cell[1].bytes[0] ^= 1;
    assert(xz126_recorder_ring(fake_read, NULL, &ring) == -1); /* another firmware: another size */
    cell[1].bytes[0] ^= 1;
    uint32_t end = 0xffff0000u;
    memcpy(cell[cells - 1].bytes, &end, 4);
    assert(xz126_recorder_ring(fake_read, NULL, &ring) == -1);
}

static void put_file(const char *name, const char *text) { FILE *f = fopen(name, "w"); assert(f && fputs(text, f) >= 0 && !fclose(f)); }
static unsigned written = 768;
static void status_of(const char *stream, unsigned most, unsigned moves);
static void status(unsigned most) { status_of("card1/pcm0p", most, 44100); }
static void status_of(const char *stream, unsigned most, unsigned moves)
{
    char text[400], name[64]; /* Linux 3.0, snd_pcm_substream_proc_status_read */
    snprintf(text, sizeof text, "state: RUNNING\nowner_pid   : 3334\ntrigger_time: 12.000000000\ntstamp      : 90.000000000\n"
             "delay       : 64\navail       : 64\navail_max   : %u\n-----\nhw_ptr      : 640\nappl_ptr    : %u\n", most, written += moves);
    snprintf(name, sizeof name, "asound/%s/sub0/status", stream);
    put_file(name, text);
}
static void gap_test(void)
{
    assert(xz_stock_gap_late("state: RUNNING\navail       : 900\navail_max   : 128\n", 128) == 0);
    assert(xz_stock_gap_late("state: RUNNING\navail       : 64\navail_max   : 2774\n", 128) == 2646);
    assert(xz_stock_gap_late("state: PREPARED\navail_max   : 2774\n", 128) == 0 && xz_stock_gap_late("closed\n", 128) == 0);
    xz_stock_gap_service(); /* no sound card yet */
    assert(!logs);
    mkdir("asound", 0700); mkdir("asound/card1", 0700); mkdir("asound/card1/pcm0p", 0700); mkdir("asound/card1/pcm0p/sub0", 0700);
    put_file("asound/card1/pcm0p/sub0/hw_params", "access: RW_INTERLEAVED\nformat: S24_LE\nsubformat: STD\nchannels: 2\nrate: 44100 (44100/1)\nperiod_size: 64\nbuffer_size: 128\n");
    status(9000); /* the start of the player: not a dropout */
    for (unsigned i = 0; i < 5; i++) xz_stock_gap_service();
    assert(!logs);
    status(128); xz_stock_gap_service(); assert(!logs);
    status(1451); xz_stock_gap_service();
    assert(logs == 1 && !strcmp(logged[0], "DECK 1/2 AUDIO GAP: stock's audio thread was 1323 frames (30.0 ms) late on card1/pcm0p, REC on for 3.4 s"));
    recorder.recording = 0; status(1451); xz_stock_gap_service();
    assert(logs == 2 && strstr(logged[1], "REC off") && !strstr(logged[1], " for "));
    recorder.known = 0; status(1451); xz_stock_gap_service(); assert(logs == 3 && strstr(logged[2], "REC unknown"));
    for (unsigned i = 0; i < 40; i++) { status(1451); xz_stock_gap_service(); }
    assert(logs == 20); /* a line a second at most, 20 a minute */
    /* As the unit: playback always shows one period too many, capture never moves its pointer. Neither is a dropout; the
       one that comes is, after minutes of both. */
    mkdir("asound/card0", 0700);
    static const char *const unit[] = {"card0/pcm0p", "card0/pcm0c"};
    for (unsigned i = 0; i < 2; i++) {
        char name[64];
        snprintf(name, sizeof name, "asound/%s", unit[i]); mkdir(name, 0700);
        snprintf(name, sizeof name, "asound/%s/sub0", unit[i]); mkdir(name, 0700);
        snprintf(name, sizeof name, "asound/%s/sub0/hw_params", unit[i]); put_file(name, "period_size: 64\nbuffer_size: 128\n");
    }
    status(128); status_of(unit[0], 192, 44100); status_of(unit[1], 5000, 0);
    streams = 0; looks = 0; logs = 0;
    for (unsigned i = 0; i < 200; i++) {
        status(128); status_of(unit[0], 192, 44100);
        unsigned was = written;
        written = 1; status_of(unit[1], 5000 + i * 44100, 0); written = was;
        xz_stock_gap_service();
        assert(!logs);
    }
    status(128); status_of(unit[0], 128 + 375, 44100); xz_stock_gap_service();
    assert(logs == 1 && strstr(logged[0], "375 frames (8.5 ms) late on card0/pcm0p"));
}
int main(int argc, char **argv)
{
    chain_test();
    gap_test();
    if (argc < 2 || strcmp(argv[1], "together")) /* ThreadSanitizer's own memory faults too: only the last part for it */
        ring_test(argc > 1 && !strcmp(argv[1], "emulated"));
    together_test();
    puts("PASS recorder ring and deck 1/2 gap log");
    return 0;
}
