/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_OFF_GUARD_H
#define XZ_OFF_GUARD_H
#include <stddef.h>
#include <stdint.h>
/* The unit goes off after its power switch even when the player does not get to the end of its own switch-off, and
 * says in a file on the stick what the player was waiting for. See off_guard.c.
 * Call from the runtime's constructor. 0, or -1 when this is not firmware 1.26 or no thread could be started: then
 * nothing of it runs. */
int xz_off_guard_start(void) __attribute__((weak)); /* some host tests link runtime.c alone */
/* From the hook of IKeyManager::onKey (the player's main thread), for every key, before anything else: the code and
 * the operation (low nibble of the key's byte 11). Stores two words; takes no lock. */
void xz_off_guard_key(unsigned code, unsigned operation) __attribute__((weak));

/* ---- Host-testable parts ---- */
typedef int (*xz126_off_read_fn)(void *context, uint32_t address, void *out, size_t n);
int xz126_off_guard_check(xz126_off_read_fn read, void *context); /* 0 firmware 1.26 */

#define XZ_OG_KEY 0x8001u         /* ui::KeyInput::isPowerOff (0x2ee744): this code ... */
#define XZ_OG_KEY_OFF 1u          /* ... with this operation */
/* The times, from the key. Stock's own (UsbStorageManager): 90 s for a recording to close, the decks to unload and the
 * database to let go (goStandbyMode, 0x2a02d0), then 10 s for the unmount (0x29c260); a switch-off that works is
 * over 100 s after the key at the latest, and the player's main thread runs a timer every 20 ms all the while. */
#define XZ_OG_NOT_BEGUN_MS 10000u  /* stock begins in the call that brings the key: not begun by now, it never will */
#define XZ_OG_NOTE_MS 20000u       /* still on: what stock waits for is written down, nothing is done */
#define XZ_OG_STUCK_FROM_MS 40000u /* from here a main thread that ... */
#define XZ_OG_STUCK_STILL_MS 30000u /* ... has not run once for this long is stuck */
#define XZ_OG_LATE_MS 110000u      /* past every limit of stock's */
#define XZ_OG_ASKED_MS 10000u      /* stock told the panel's controller, 500 times by now, and the unit is still on */
enum xz_og_do { XZ_OG_WAIT, XZ_OG_NOTE, XZ_OG_ACT_NOT_BEGUN, XZ_OG_ACT_STUCK, XZ_OG_ACT_LATE, XZ_OG_ACT_ASKED };
/* What one look sees. key: 0 none since the last look, 1 the switch went off, 2 any other operation of that key. */
struct xz_og_seen {
    uint32_t now_ms;
    int key, off;           /* off: a switch file is there */
    int begun, asked;       /* IPowerManager +0x84; PanelComController +0x50 */
    int rec_closing;        /* a UsbStorageManager still waits for the recording to close (+0x94) */
    int main_known;         /* main_moves is valid */
    uint32_t main_moves;    /* how often the main thread was switched out so far */
};
struct xz_og_guard {
    int armed, begun, asked, noted, acted, moves_known;
    uint32_t key_ms, asked_ms, moved_ms, moves, late_ms; /* late_ms 0: XZ_OG_LATE_MS */
};
/* One look. An XZ_OG_ACT_ answer comes once; without the key none ever comes. */
enum xz_og_do xz_og_step(struct xz_og_guard *, const struct xz_og_seen *);
const char *xz_og_reason(enum xz_og_do);

/* What stock is waiting for, read from the player's objects (each pointer checked against what it must point to). */
enum { XZ_OG_R_OTHER, XZ_OG_R_USB, XZ_OG_R_JOG, XZ_OG_R_MIXER, XZ_OG_R_SETTINGS, XZ_OG_R_WAIT };
struct xz_og_stock {
    uint32_t power, panel;   /* ui::PowerManager, ui::PanelComController */
    int begun, asked, receivers, usbs, rec_closing;
    uint32_t waiting;        /* bit i: receiver i has not said it is ready (IPowerManager +0x7c) */
    struct { int kind; uint32_t object; } receiver[8];
    struct { int receiver, slot, state, led, flags; unsigned char status[4]; char mount[96]; } usb[2]; /* status: recording, deck A, deck B, database */
};
/* 0, or -1 when an object is not what firmware 1.26 has there (then out is not to be used). */
int xz_og_stock_read(xz126_off_read_fn read, void *context, struct xz_og_stock *out);
/* The report's first lines: one line that says it all, then one a receiver and one a USB port. Returns the length. */
size_t xz_og_stock_text(char *out, size_t cap, enum xz_og_do why, uint32_t since_ms, const struct xz_og_stock *stock,
                        const char *main_state);
#endif
