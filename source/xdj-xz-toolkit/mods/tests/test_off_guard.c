/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* off_guard.c: when the guard ends a switch-off (the times on a clock of the test's own), that it never does without
   the key, and what it reads of the player's objects. Built by verify_off_guard.py.
   Usage: test-off-guard WORDS (lines of "address word", hexadecimal: the instructions the check asks for). */
#undef NDEBUG
#define XZ_OFF_GUARD_NO_RUNTIME
#include "../off_guard.c"
#include <assert.h>
#include <stdlib.h>
void xz_log(const char *text) { (void)text; }
int xz_read_memory(uint32_t address, void *out, size_t length) { (void)address; (void)out; (void)length; return -1; }

/* ---- memory: words at addresses ---- */
static struct { uint32_t address, word; } memory[512];
static unsigned words, flash_words;
static void poke(uint32_t address, uint32_t value)
{
    assert(!(address & 3u));
    for (unsigned i = 0; i < words; i++) if (memory[i].address == address) { memory[i].word = value; return; }
    assert(words < 512);
    memory[words].address = address; memory[words++].word = value;
}
static void poke8(uint32_t address, unsigned value)
{
    uint32_t old = 0;
    for (unsigned i = 0; i < words; i++) if (memory[i].address == (address & ~3u)) old = memory[i].word;
    const unsigned shift = 8u * (address & 3u);
    poke(address & ~3u, (old & ~(0xffu << shift)) | (uint32_t)value << shift);
}
static int peek(void *context, uint32_t address, void *out, size_t n)
{
    assert(context == (void *)memory);
    for (size_t k = 0; k < n; k++) {
        const uint32_t at = address + (uint32_t)k;
        unsigned i = 0;
        for (; i < words; i++) if (memory[i].address == (at & ~3u)) break;
        if (i == words) return -1;
        ((unsigned char *)out)[k] = (unsigned char)(memory[i].word >> 8u * (at & 3u));
    }
    return 0;
}

/* ---- the player's objects as firmware 1.26 lays them out ---- */
enum { TABLE = 0x10000000, POWER = 0x10001000, PANEL = 0x10002000, LIST = 0x10003000, USB1 = 0x10010000, USB2 = 0x10020000,
       JOG = 0x10030000, TIMER = 0x10040000, VT_JOG = 0x20000000, VT_TIMER = 0x20000100, VT_USB = 0x20000200, VT_NEW = 0x20000300 };
static void receiver(unsigned index, uint32_t at, uint32_t vt, uint32_t fn)
{
    poke(LIST + 4u * index, at); poke(at, vt); poke(vt + 8u, fn); poke(at + 4u, POWER); poke(at + 8u, index);
}
static void usb(uint32_t at, unsigned slot, unsigned state, const char *mount)
{
    poke(at + 0x84u, slot); poke(at + 0x88u, state); poke(at + 0x8cu, 3); poke(at + 0x94u, 0); poke(at + 0x3d8u, 2);
    for (uint32_t k = 0; k < 96; k += 4) poke(at + 0xa0u + k, 0);
    for (unsigned k = 0; mount[k]; k++) poke8(at + 0xa0u + k, (unsigned char)mount[k]);
}
static void player(void)
{
    words = flash_words;
    poke(OBJECTS, TABLE); poke(TABLE + 0x88u, POWER); poke(TABLE + 0x6cu, PANEL);
    poke(POWER, VT_POWER); poke(PANEL, VT_PANEL); poke(POWER + 0x88u, PANEL);
    poke(POWER + 0x84u, 1); poke(PANEL + 0x50u, 0); poke(POWER + 0x7cu, 0); poke(POWER + 0x74u, 4); poke(POWER + 0x6cu, LIST);
    receiver(0, JOG + 0x58u, VT_JOG, 0x258aecu);
    receiver(1, USB1 + 0x40u, VT_USB, 0x2a02bcu);
    receiver(2, TIMER + 0x20u, VT_TIMER, 0x2ca680u);
    receiver(3, USB2 + 0x40u, VT_USB, 0x2a02bcu);
    usb(USB1, 1, 4, "/media/usb1/sda1"); usb(USB2, 2, 4, "/media/usb2/sdb1");
}
static void test_objects(void)
{
    struct xz_og_stock s;
    char text[2048];
    player();
    poke(POWER + 0x7cu, 0xau);          /* both ports have not answered */
    poke8(USB2 + 0x95u, 2); poke8(USB2 + 0x97u, 1); /* port 2: deck 1 has not confirmed, the database is still to be asked */
    assert(!xz_og_stock_read(peek, memory, &s));
    assert(s.power == POWER && s.panel == PANEL && s.begun == 1 && !s.asked && s.receivers == 4 && s.waiting == 0xau && s.usbs == 2 && !s.rec_closing && s.usbs_waiting == 2);
    assert(s.receiver[0].kind == XZ_OG_R_JOG && s.receiver[0].object == JOG && s.receiver[2].kind == XZ_OG_R_WAIT && s.receiver[1].object == USB1);
    assert(s.usb[1].slot == 2 && s.usb[1].state == 4 && s.usb[1].led == 3 && s.usb[1].receiver == 3 && s.usb[1].status[1] == 2 && s.usb[1].status[3] == 1);
    assert(!strcmp(s.usb[0].mount, "/media/usb1/sda1"));
    size_t n = xz_og_stock_text(text, sizeof text, XZ_OG_ACT_LATE, 110300, &s, "S in futex_wait_queue_me");
    assert(n == strlen(text) && n < sizeof text);
    assert(!strncmp(text, "XZ OFF GUARD new: the player's switch-off did not end, 110.3 s after the power switch; stock had begun, not asked for the cut; "
                          "it waited for USB 1, USB 2; main thread S in futex_wait_queue_me\n", strcspn(text, "\n") + 1));
    assert(strstr(text, "USB 2: waited for; state 4, light 3, flags 0x02; recording done, deck 1 not confirmed, deck 2 done, database asked; /media/usb2/sdb1\n"));
    assert(strstr(text, "USB 1: waited for; ") && !strstr(text, "a jog"));
    n = xz_og_stock_text(text, 60, XZ_OG_ACT_LATE, 110300, &s, "S"); /* a small buffer is filled, not overrun */
    assert(n == 59 && strlen(text) == 59);
    /* A recording that is still being closed; nobody waited for; a test's hold. */
    poke8(USB2 + 0x94u, 2); poke(POWER + 0x7cu, 0x80000001u);
    assert(!xz_og_stock_read(peek, memory, &s) && s.rec_closing && s.usbs_waiting == 0);
    xz_og_stock_text(text, sizeof text, XZ_OG_ACT_STUCK, 40000, &s, "D in sync_page");
    assert(strstr(text, "it waited for a jog, a test's hold; main thread D in sync_page\n") && strstr(text, "recording not confirmed"));
    poke(POWER + 0x7cu, 0); poke(PANEL + 0x50u, 1);
    assert(!xz_og_stock_read(peek, memory, &s) && s.asked == 1);
    xz_og_stock_text(text, sizeof text, XZ_OG_ACT_ASKED, 12000, &s, "R in nothing");
    assert(strstr(text, "asked for the cut; it waited for nothing; main thread R in nothing\n"));
    xz_og_stock_text(text, sizeof text, XZ_OG_ACT_NOT_BEGUN, 10000, NULL, "unknown");
    assert(!strcmp(text, "XZ OFF GUARD new: the player never began its switch-off, 10.0 s after the power switch; the player's objects could not be read; main thread unknown\n"));
    /* A receiver this file does not know is another part, and counts. */
    player(); poke(POWER + 0x74u, 5); receiver(4, 0x10050000u, VT_NEW, 0x123456u); poke(POWER + 0x7cu, 0x10u);
    assert(!xz_og_stock_read(peek, memory, &s) && s.receivers == 5 && s.receiver[4].kind == XZ_OG_R_OTHER);
    xz_og_stock_text(text, sizeof text, XZ_OG_NOTE, 20000, &s, "S");
    assert(strstr(text, "still on, nothing done, 20.0 s") && strstr(text, "it waited for another part;"));
    /* Before the first switch-off a receiver has no owner and number yet. */
    player(); poke(POWER + 0x84u, 0); poke(JOG + 0x58u + 4u, 0); poke(JOG + 0x58u + 8u, 0); poke(USB2 + 0x40u + 8u, 0);
    assert(!xz_og_stock_read(peek, memory, &s) && !s.begun);
    /* Anything that is not what 1.26 has there: nothing is read. */
    static const struct { uint32_t address, value; } wrong[] = {
        {OBJECTS, 0}, {TABLE + 0x88u, 0}, {TABLE + 0x6cu, 0}, {POWER, VT_PANEL}, {PANEL, VT_POWER}, {POWER + 0x88u, PANEL + 4u},
        {POWER + 0x74u, 9}, {POWER + 0x6cu, 0}, {LIST + 4u, 0}, {USB1 + 0x40u + 4u, PANEL}, {USB2 + 0x40u + 8u, 1}, {JOG + 0x58u + 8u, 2},
    };
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        player(); poke(wrong[i].address, wrong[i].value);
        assert(xz_og_stock_read(peek, memory, &s) == -1);
    }
    player(); poke(POWER + 0x74u, 9); /* more receivers than the player has, each of them a good one */
    for (unsigned i = 4; i < 9; i++) receiver(i, 0x10050000u + 0x100u * i, VT_NEW, 0x123456u);
    assert(xz_og_stock_read(peek, memory, &s) == -1);
    player(); words--; /* the last word of port 2's mount cannot be read */
    assert(xz_og_stock_read(peek, memory, &s) == -1);
}

/* ---- the times ---- */
static struct xz_og_guard guard;
static uint32_t clock_ms, moves;
struct run { int key_at_ms, begun_at_ms, asked_at_ms, still_from_ms, rec_until_ms, unknown, off_from_ms, back_at_ms, again_at_ms, done_from_ms, done_until_ms; };
#define NEVER 0x7fffffff
static const struct run healthy = {0, 0, NEVER, NEVER, 0, 0, NEVER, NEVER, NEVER, NEVER, NEVER};
/* Looks every 100 ms from 1 s before the key to until_ms after it. Returns what was answered and when (-1: nothing). */
static enum xz_og_do run(const struct run *r, int until_ms, int *at_ms, int *notes)
{
    enum xz_og_do answer = XZ_OG_WAIT;
    *at_ms = -1; *notes = 0;
    const uint32_t start = clock_ms;
    for (int t = -1000; t <= until_ms; t += 100) {
        struct xz_og_seen s;
        memset(&s, 0, sizeof s);
        clock_ms = start + 1000u + (uint32_t)t;
        s.now_ms = clock_ms;
        s.key = t == r->key_at_ms || t == r->again_at_ms ? 1 : t == r->back_at_ms ? 2 : 0;
        s.begun = t >= r->begun_at_ms; s.asked = t >= r->asked_at_ms;
        s.off = t >= r->off_from_ms; s.rec_closing = t < r->rec_until_ms;
        s.sticks_done = t >= r->done_from_ms && t < r->done_until_ms;
        if (t < r->still_from_ms) moves += 7;
        s.main_known = !r->unknown; s.main_moves = moves;
        const enum xz_og_do now = xz_og_step(&guard, &s);
        if (now == XZ_OG_NOTE) { ++*notes; continue; }
        if (now != XZ_OG_WAIT) { assert(answer == XZ_OG_WAIT); answer = now; *at_ms = t; }
    }
    return answer;
}
static void fresh(void) { uint32_t late = guard.late_ms; memset(&guard, 0, sizeof guard); guard.late_ms = late; }
static void test_times(uint32_t from)
{
    int at, notes;
    struct run r;
    clock_ms = from;
    /* Without the key: stock in its switch-off for an hour (AUTO STANDBY), its main thread still, the cut asked for. */
    fresh(); r = healthy; r.key_at_ms = NEVER; r.still_from_ms = 0; r.asked_at_ms = 60000;
    assert(run(&r, 3600000, &at, &notes) == XZ_OG_WAIT && !notes && !guard.armed);
    /* A switch-off that works: begun at once, the cut asked for after 12 s, the unit gone before 10 more. Nothing. */
    fresh(); r = healthy; r.asked_at_ms = 12000;
    assert(run(&r, 21900, &at, &notes) == XZ_OG_WAIT && !notes && guard.armed);
    /* Stock's longest way, 100 s: one note at 20 s, nothing done. The next look after 110 s ends it, once. */
    fresh(); r = healthy;
    assert(run(&r, 109900, &at, &notes) == XZ_OG_WAIT && notes == 1);
    assert(run(&r, 300000, &at, &notes) == XZ_OG_ACT_LATE && !notes);
    fresh(); r = healthy;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 110000 && notes == 1);
    assert(run(&r, 600000, &at, &notes) == XZ_OG_WAIT && !notes); /* and never again */
    /* Stock asks for the cut and the unit stays on: 10 s after that. */
    fresh(); r = healthy; r.asked_at_ms = 3000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_ASKED && at == 13000 && !notes);
    /* The key never reached stock: 10 s. Stock begins late: counted from the key all the same. */
    fresh(); r = healthy; r.begun_at_ms = NEVER;
    assert(run(&r, 9900, &at, &notes) == XZ_OG_WAIT && !notes);
    fresh();
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_NOT_BEGUN && at == 10000);
    fresh(); r.begun_at_ms = 9900;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 110000);
    /* The main thread stands still from 5 s on: not before 40 s. From 25 s on: 30 s later. */
    fresh(); r = healthy; r.still_from_ms = 5000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_STUCK && at == 40000 && notes == 1);
    fresh(); r.still_from_ms = 25000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_STUCK && at == 54900);
    fresh(); r.still_from_ms = 85000; /* too late for this rule */
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 110000);
    /* It stands still while a recording is being closed: left alone until that is over, or until stock's own limit. */
    fresh(); r = healthy; r.still_from_ms = 5000; r.rec_until_ms = 70000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_STUCK && at == 70000);
    fresh(); r.rec_until_ms = NEVER;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 110000);
    /* Whether it runs cannot be read: only the last limit counts. */
    fresh(); r = healthy; r.still_from_ms = 0; r.unknown = 1;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 110000);
    /* A second press changes nothing. */
    fresh(); r = healthy; r.again_at_ms = 60000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 110000 && notes == 1);
    /* The switch taken back: before stock began, the watch is over (and a new press begins a new one); after, not. */
    fresh(); r = healthy; r.begun_at_ms = NEVER; r.back_at_ms = 4000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_WAIT && !guard.armed && !notes);
    fresh(); r.again_at_ms = 50000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_NOT_BEGUN && at == 60000);
    fresh(); r = healthy; r.back_at_ms = 4000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 110000);
    /* The switch file: nothing, also when it comes during the watch. */
    fresh(); r = healthy; r.off_from_ms = -1000; r.begun_at_ms = NEVER;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_WAIT && !guard.armed && !notes);
    fresh(); r = healthy; r.off_from_ms = 30000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_WAIT && !guard.armed && notes == 1);
    /* The sticks are done with (both ports answered, or nothing mounted) and the unit is still on: 8 s of that, in one piece. */
    fresh(); r = healthy; r.done_from_ms = 3000;
    assert(run(&r, 10900, &at, &notes) == XZ_OG_WAIT && !notes);
    fresh();
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_DONE && at == 11000 && !notes);
    fresh(); r.done_from_ms = 0; r.done_until_ms = 7900; /* the moment stock begins, before it has asked anybody: not that */
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 110000);
    fresh(); r.done_from_ms = 2000; r.done_until_ms = 9000; /* in pieces: each piece counts from its own start */
    assert(run(&r, 30000, &at, &notes) == XZ_OG_WAIT);
    fresh(); r = healthy; r.done_from_ms = 30000; /* after the note */
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_DONE && at == 38000 && notes == 1);
    fresh(); r = healthy; r.done_from_ms = 3000; r.rec_until_ms = 20000; /* a recording still closing: from its end */
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_DONE && at == 28000);
    fresh(); r = healthy; r.done_from_ms = 0; r.begun_at_ms = NEVER; /* stock has not begun: its own rule, not this one */
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_NOT_BEGUN && at == 10000);
    fresh(); r = healthy; r.done_from_ms = 0; r.begun_at_ms = 9000; /* stock begins late: the 8 s are of its switch-off */
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_DONE && at == 17000);
    fresh(); r = healthy; r.done_from_ms = 3000; r.asked_at_ms = 5000; /* stock asks for the cut: 10 s from then */
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_ASKED && at == 15000);
    fresh(); r = healthy; r.done_from_ms = 3000; r.off_from_ms = 5000;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_WAIT && !guard.armed);
    fresh(); r = healthy; r.key_at_ms = NEVER; r.done_from_ms = 0; /* without the key */
    assert(run(&r, 600000, &at, &notes) == XZ_OG_WAIT && !guard.armed);
    /* A test build's shorter last limit. */
    fresh(); guard.late_ms = 30000; r = healthy;
    assert(run(&r, 600000, &at, &notes) == XZ_OG_ACT_LATE && at == 30000 && guard.late_ms == 30000);
    guard.late_ms = 0;
}

/* When the report is written while a stick can still take it, and the line about the decks. */
static void test_report(void)
{
    struct xz_og_report r;
    memset(&r, 0, sizeof r);
    int all[4] = {0}, alls = 0, lines = 0, last_line = -1;
    for (int t = 0; t <= 30000; t += 100) { /* a watch of 30 s, a look every 100 ms, nothing turns */
        const int due = xz_og_report_due(&r, (uint32_t)t, 0, 0);
        if (due == XZ_OG_REPORT_ALL) { assert(alls < 4); all[alls++] = t; last_line = t; }
        else if (due == XZ_OG_REPORT_LINES) { assert(t - last_line == 1000); last_line = t; lines++; } /* a second after whatever was last */
    }
    assert(alls == 3 && all[0] == 0 && all[1] == 3000 && all[2] == 8000 && lines == 28);
    /* The first look comes late (the watcher was busy): all of it then, and the others at their own times. */
    memset(&r, 0, sizeof r);
    assert(xz_og_report_due(&r, 700, 0, 0) == XZ_OG_REPORT_ALL && xz_og_report_due(&r, 800, 0, 0) == XZ_OG_REPORT_NONE);
    assert(xz_og_report_due(&r, 1700, 0, 0) == XZ_OG_REPORT_LINES && xz_og_report_due(&r, 2900, 0, 0) == XZ_OG_REPORT_LINES);
    assert(xz_og_report_due(&r, 3000, 0, 0) == XZ_OG_REPORT_ALL && xz_og_report_due(&r, 3100, 0, 0) == XZ_OG_REPORT_NONE);
    /* Stock asks for the cut, or the sticks are done with: the lines at once, once for each. */
    assert(xz_og_report_due(&r, 3200, 1, 0) == XZ_OG_REPORT_LINES && xz_og_report_due(&r, 3300, 1, 0) == XZ_OG_REPORT_NONE);
    assert(xz_og_report_due(&r, 3400, 1, 1) == XZ_OG_REPORT_LINES && xz_og_report_due(&r, 3500, 1, 1) == XZ_OG_REPORT_NONE);
    assert(xz_og_report_due(&r, 4400, 1, 1) == XZ_OG_REPORT_LINES && xz_og_report_due(&r, 8000, 1, 1) == XZ_OG_REPORT_ALL);
    assert(xz_og_report_due(&r, 600000, 1, 1) == XZ_OG_REPORT_LINES && r.fulls == 3);
    assert(!strcmp(xz_og_reason(XZ_OG_ON), "the switch-off runs, nothing done"));
    /* The decks. */
    enum { ENGINE = 0x30000000, LIST = 0x30001000, P1 = 0x30010000, P2 = 0x30020000 };
    char text[200];
    words = flash_words;
    assert(xz_og_decks_text(text, sizeof text, 0, peek, memory) == strlen("decks: not known\n") && !strcmp(text, "decks: not known\n"));
    poke(0x010e9688u, ENGINE); poke(ENGINE + 12u, LIST); poke(ENGINE + 16u, LIST + 8u); poke(LIST, P1); poke(LIST + 4u, P2);
    poke(P1 + 0xe64u, 0); poke(P1 + 0xe74u, 0); poke(P1 + 0xe78u, 441000); poke8(P1 + 0xe66u, 1); poke8(P1 + 0xe77u, 1);
    poke(P2 + 0xe64u, 0); poke(P2 + 0xe74u, 0); poke(P2 + 0xe78u, 0); poke8(P2 + 0xe66u, 1);
    size_t n = xz_og_decks_text(text, sizeof text, 3, peek, memory);
    assert(n == strlen(text + 3) + 3 && !strcmp(text + 3, "decks: 1 plays at 441000, 2 loaded, stands at 0\n"));
    poke8(P2 + 0xe66u, 0); poke(LIST, 0);
    xz_og_decks_text(text, sizeof text, 0, peek, memory);
    assert(!strcmp(text, "decks: 1 not known, 2 empty, at 0\n"));
    poke(ENGINE + 16u, LIST + 64u); /* more players than an engine has */
    xz_og_decks_text(text, sizeof text, 0, peek, memory);
    assert(!strcmp(text, "decks: not known\n"));
    poke(ENGINE + 16u, LIST);
    xz_og_decks_text(text, sizeof text, 0, peek, memory);
    assert(!strcmp(text, "decks: none\n"));
    words = flash_words;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *f = fopen(argv[1], "r");
    assert(f);
    unsigned address, value;
    while (fscanf(f, "%x %x", &address, &value) == 2) poke(address, value);
    fclose(f);
    flash_words = words;
    assert(flash_words >= 30 && !xz126_off_guard_check(peek, memory));
    for (unsigned i = 0; i < flash_words; i++) { /* every listed instruction is asked for */
        memory[i].word ^= 0x00100000u;
        assert(xz126_off_guard_check(peek, memory) == -1);
        memory[i].word ^= 0x00100000u;
    }
    words = flash_words - 1;
    assert(xz126_off_guard_check(peek, memory) == -1);
    words = flash_words;
    /* Stock's own limits, which the times stand on. */
    assert(XZ_OG_DONE_MS >= 5000u && XZ_OG_LATE_MS >= 90000u + 10000u + 10000u && XZ_OG_STUCK_FROM_MS >= XZ_OG_STUCK_STILL_MS + 10000u && XZ_OG_NOTE_MS > 15000u);
    assert(!strcmp(xz_og_reason(XZ_OG_WAIT), "nothing"));
    test_objects();
    test_report();
    test_times(5000u);
    test_times(0xffffffffu - 50000u); /* the clock goes round during the watch */
    puts("PASS off guard: nothing without the key, the six answers at their times, a second press, a press taken back, the switch file, when the report is written, what is read of the player and when it is refused");
    return 0;
}
