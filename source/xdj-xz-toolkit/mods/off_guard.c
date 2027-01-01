/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "off_guard.h"
#include "runtime.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The power switch of the unit cuts nothing. It is a key.
 *
 * Firmware 1.26: the panel's controller sends key 0x8001; with operation 1 it is "off" (ui::KeyInput::isPowerOff,
 * 0x2ee744). uif::IPowerManager::onKey (0x253268) then calls prepareToStandy (0x2522a0): the screen goes dark, +0x84
 * is set (from then on onKey returns at once: every later key, a second press too, is ignored), and every "standby
 * receiver" is told (+0x6c the list, +0x74 how many, +0x7c one bit for each that has not answered): the two jog
 * controllers, the mixer's, the settings writer, a 1.5 s timer, and the UsbStorageManager of each port. A port's
 * manager (goStandbyMode, 0x2a02c4) runs a USB STOP: a recording is closed, decks 1 and 2 are unloaded, the database
 * lets go, the stick is unmounted; its own timer ends the wait for the first three after 90 s and the wait for the
 * unmount after 10 s. When the last bit is gone, PowerManager::goStandby (0x2c9d7c) sets PanelComController +0x50, and
 * that object's 20 ms timer (0x26b840) sends the panel's controller a frame with 'S' in place of the lights. The
 * controller cuts the power. The player itself never ends and syncs nothing.
 *
 * All of it runs on the player's main thread, and nothing limits the whole: a receiver that never answers, a main
 * thread that waits for something, or a key that never reaches onKey, and the unit stays on with some lights lit for
 * as long as it has power. An owner saw that on 2026-12-31 (cause not known when this was written).
 *
 * So this file, with two threads of its own that take no lock of the player or of the mods:
 *  - the hook of IKeyManager::onKey, which sees every key first, says when the switch went off (xz_off_guard_key);
 *  - from then one thread looks ten times a second at +0x84, +0x7c, +0x50 and at whether the main thread runs at all
 *    (how often it was switched out, /proc/self/task/<it>/status);
 *  - xz_og_step decides. Not begun 10 s after the key; begun and the main thread has not run for 30 s (never before
 *    40 s, and not while a recording is being closed); begun and 110 s gone, 10 s more than the longest way through
 *    stock's own limits; begun, and for 8 s both ports' managers have answered or no stick is mounted any more and
 *    nothing is recording (what the DJ could lose is safe then, and stock's own end is a 1.5 s timer and two
 *    controllers away: the mixer's and the jogs' answers carry nothing that is kept); or 10 s after stock itself asked
 *    for the cut. Then what stock was waiting for is written down, everything is synced, every stick is unmounted or,
 *    where something still holds it, made read-only, and +0x50 is set as goStandby does. If the unit is still on two
 *    seconds later the main thread is not sending, and the frame goes out from here (the same bytes through the same
 *    call, PanelComPeerLinux::write 0x2b7d94, an ioctl without a lock).
 *  - The report is early, because the sticks are mounted for some seconds after the key only (stock unmounts the loader's
 *    stick within seconds): all of it at the key, again 3, 8 and 20 s after it and when the guard acts, and its first
 *    lines every second in between and the moment stock asks for the cut or the sticks are done with. It goes to
 *    xz-off-guard.txt beside autoexec.bin, a file laid out beforehand (32 KiB, once; not on a read-only stick or one with
 *    under 64 MiB of room) and only ever written over in place through the file system: no new room is needed (a first
 *    write to a large FAT stick can search its table for 20 s), no file of ours is open between two writes, and a stick
 *    whose write fails or takes over 200 ms, or that is not mounted any more, is not written to again in that watch,
 *    also not when it is mounted again. A second copy goes to another stick only where such a file already lies in the
 *    diary's folder. Nothing is ever written to a partition itself, and nothing to the unit's own flash. What comes
 *    after the last unmount (what our unmounts answered) is in the log and in /dev/shm only.
 *    The report has: what stock waited for; which of decks 1 and 2 play; where the main thread is (its registers by a
 *    signal, the code addresses on its stack) and its kernel wait channel; every thread's state; who holds a stick.
 *    Its first line carries the time since the key, so the last one written says how long the unit was on at least: a
 *    switch-off that ended by itself leaves that line too.
 *  - The next start says a new report's first line in the log and marks it in place ("new" becomes "old").
 * Without the key nothing is ever done: AUTO STANDBY comes through the same prepareToStandy (from the power manager's
 * timer, 0x25356c) and is left to stock. A second press changes nothing, as in stock. Another operation of the key
 * before stock has begun (the switch taken back) ends the watch; once stock has begun it cannot be taken back there
 * either.
 *
 * A recording: stock closes it first and gives that 90 s itself (a slow stick has at most what the kernel had not
 * written yet, 35 s of audio, and the 22.7 s ring to take: about 10 MB). The rule for a stuck main thread waits while a
 * manager says the recording is still closing; the 110 s rule is later than stock's own end of that wait.
 *
 * Nothing runs unless the instructions and objects are firmware 1.26's. Off: the file /dev/shm/xz-off-guard.off, or
 * a file xz-off-guard.off beside autoexec.bin. A player that has died runs none of this. */
#define OBJECTS 0x1c8a308u   /* ui::IUiObjManager's table (getPowerManager 0x296494: +0x88; getPanelComController: +0x6c) */
#define VT_POWER 0x47d9e8u   /* ui::PowerManager */
#define VT_PANEL 0x477578u   /* ui::PanelComController */
#define VT_EUP 0x477648u     /* panel_protocol::EupMiconTx: +12 getCrcAdress (this + 0x84), 116 bytes from this + 20 */
#define FN_WRITE 0x2b7d94u   /* ui::PanelComPeerLinux::write, slot 2 of the peer */
#define FN_CRC 0x2b8d44u     /* panel_protocol::PanelCommData::calulateCheckCrc */
#define MUTE_BYTE 0x1c8a018u /* what the timer copies into the frame beside the 'S' */
static const struct { uint32_t fn; int kind; uint32_t back; } RECEIVERS[] = { /* slot 2 of a receiver: goStandbyMode */
    {0x2a02bcu, XZ_OG_R_USB, 0x40u}, {0x258aecu, XZ_OG_R_JOG, 0x58u}, {0x25c7b0u, XZ_OG_R_MIXER, 0x58u},
    {0x2e339cu, XZ_OG_R_SETTINGS, 0x6cu}, {0x2ca680u, XZ_OG_R_WAIT, 0x20u},
};
int xz126_off_guard_check(xz126_off_read_fn read, void *context)
{
    static const struct { uint32_t address, word; } guards[] = {
        {0x2ee748u, 0xe3083001u}, {0x2ee75cu, 0xe5d0000bu}, {0x2ee764u, 0xe2403001u}, /* isPowerOff: 0x8001, operation 1 */
        {0x253290u, 0xe593302cu}, {0x25329cu, 0x1a000010u}, {0x2532e8u, 0xebfffbecu}, /* onKey: asks it, calls prepareToStandy */
        {0x2522dcu, 0xe5c54084u}, {0x2522e4u, 0xe585207cu}, {0x252310u, 0x3595306cu}, {0x252334u, 0xe5953074u}, /* +0x84, +0x7c, +0x6c, +0x74 */
        {0x251f14u, 0xe595307cu}, {0x251f1cu, 0xe1c36612u}, {0x251f34u, 0xe593302cu}, /* an answer clears its bit; none left: slot 11 */
        {0x2c9d7cu, 0xe5903088u}, {0x2c9d84u, 0xe5c32050u}, {0x2c9d88u, 0xe12fff1eu}, /* goStandby: panel +0x50 = 1, nothing else */
        {0x26b85cu, 0xe5d43050u}, {0x26b87cu, 0xe3a02053u}, {0x26b880u, 0xe5c42114u}, {0x26b894u, 0xe5c42116u}, /* the timer: 'S' */
        {0x26b8d4u, 0xe5943054u}, {0x26b8dcu, 0xe59420a0u}, {0x26b8fcu, 0xe3a03074u}, {0x26b90cu, 0xe59cc008u}, /* peer, bytes, 116, slot 2 */
        {0x29649cu, 0xe5933118u}, {0x2964a0u, 0xe5930088u}, {0x296464u, 0xe593006cu}, /* where the two objects are */
        {0x2b7d94u, 0xe92d4010u}, {0x2b7dc0u, 0xe3a01a07u}, {0x2b7dc8u, 0xe3441010u}, /* write: one ioctl, 0x40107000 */
        {0x2b8d44u, 0xe5903000u}, {0x26ca30u, 0xe2800084u}, {0x26ca28u, 0xe3a00074u}, /* the checksum, where it goes, 116 bytes */
        {0x2a02d0u, 0xe3051f90u}, {0x2a02dcu, 0xe3833002u}, {0x29d748u, 0xe5c48094u}, {0x29d758u, 0xe5841088u}, /* a port: 90 s, its state */
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    return 0;
}

enum xz_og_do xz_og_step(struct xz_og_guard *g, const struct xz_og_seen *s)
{
    if (g->acted) return XZ_OG_WAIT;
    if (s->off) { memset(g, 0, sizeof *g); return XZ_OG_WAIT; }
    if (!g->armed) { /* without the key nothing: stock in its switch-off by itself is AUTO STANDBY */
        if (s->key != 1) return XZ_OG_WAIT;
        const uint32_t late = g->late_ms;
        memset(g, 0, sizeof *g);
        g->armed = 1; g->key_ms = g->moved_ms = s->now_ms; g->late_ms = late;
    }
    if (s->begun) g->begun = 1;
    if (s->key == 2 && !g->begun) { const uint32_t late = g->late_ms; memset(g, 0, sizeof *g); g->late_ms = late; return XZ_OG_WAIT; }
    if (s->asked && !g->asked) { g->asked = 1; g->asked_ms = s->now_ms; }
    if (!s->main_known) { g->moves_known = 0; g->moved_ms = s->now_ms; }
    else if (!g->moves_known || g->moves != s->main_moves) { g->moves_known = 1; g->moves = s->main_moves; g->moved_ms = s->now_ms; }
    const int done = g->begun && s->sticks_done && !s->rec_closing; /* nothing of the DJ's can be lost any more */
    if (done && !g->done) g->done_ms = s->now_ms;
    g->done = done;
    const uint32_t since = s->now_ms - g->key_ms;
    enum xz_og_do answer = XZ_OG_WAIT;
    if (g->asked) { if ((uint32_t)(s->now_ms - g->asked_ms) >= XZ_OG_ASKED_MS) answer = XZ_OG_ACT_ASKED; }
    else if (!g->begun) { if (since >= XZ_OG_NOT_BEGUN_MS) answer = XZ_OG_ACT_NOT_BEGUN; }
    else if (since >= (g->late_ms ? g->late_ms : XZ_OG_LATE_MS)) answer = XZ_OG_ACT_LATE;
    else if (g->done && (uint32_t)(s->now_ms - g->done_ms) >= XZ_OG_DONE_MS) answer = XZ_OG_ACT_DONE;
    else if (since >= XZ_OG_STUCK_FROM_MS && g->moves_known && (uint32_t)(s->now_ms - g->moved_ms) >= XZ_OG_STUCK_STILL_MS && !s->rec_closing)
        answer = XZ_OG_ACT_STUCK;
    else if (since >= XZ_OG_NOTE_MS && !g->noted) { g->noted = 1; return XZ_OG_NOTE; }
    if (answer != XZ_OG_WAIT) g->acted = 1;
    return answer;
}
const char *xz_og_reason(enum xz_og_do why)
{
    switch (why) {
    case XZ_OG_NOTE: return "still on, nothing done";
    case XZ_OG_ACT_NOT_BEGUN: return "the player never began its switch-off";
    case XZ_OG_ACT_STUCK: return "the player's main thread stood still";
    case XZ_OG_ACT_LATE: return "the player's switch-off did not end";
    case XZ_OG_ACT_ASKED: return "the player asked for the cut and the unit stayed on";
    case XZ_OG_ACT_DONE: return "the sticks were done with and the player did not end";
    case XZ_OG_ON: return "the switch-off runs, nothing done";
    default: return "nothing";
    }
}

int xz_og_report_due(struct xz_og_report *r, uint32_t since_ms, int asked, int done)
{
    const int all = r->fulls == 0 || (r->fulls == 1 && since_ms >= XZ_OG_REPORT_AGAIN_MS) || (r->fulls == 2 && since_ms >= XZ_OG_REPORT_THIRD_MS);
    const int turned = (asked && !r->asked) || (done && !r->done);
    r->asked = asked; r->done = done;
    if (all) { r->fulls++; r->last_ms = since_ms; return XZ_OG_REPORT_ALL; }
    if (!turned && (uint32_t)(since_ms - r->last_ms) < XZ_OG_REPORT_LINE_MS) return XZ_OG_REPORT_NONE;
    r->last_ms = since_ms;
    return XZ_OG_REPORT_LINES;
}

static int word(xz126_off_read_fn read, void *context, uint32_t address, uint32_t *out) { return read(context, address, out, 4); }
static int byte(xz126_off_read_fn read, void *context, uint32_t address, int *out)
{
    unsigned char b;
    if (read(context, address, &b, 1)) return -1;
    *out = b;
    return 0;
}
int xz_og_stock_read(xz126_off_read_fn read, void *context, struct xz_og_stock *out)
{
    uint32_t table, vt, list, count, panel_of_power;
    memset(out, 0, sizeof *out);
    if (word(read, context, OBJECTS, &table) || !table || word(read, context, table + 0x88u, &out->power) || !out->power ||
        word(read, context, table + 0x6cu, &out->panel) || !out->panel ||
        word(read, context, out->power, &vt) || vt != VT_POWER || word(read, context, out->panel, &vt) || vt != VT_PANEL ||
        word(read, context, out->power + 0x88u, &panel_of_power) || panel_of_power != out->panel ||
        byte(read, context, out->power + 0x84u, &out->begun) || byte(read, context, out->panel + 0x50u, &out->asked) ||
        word(read, context, out->power + 0x7cu, &out->waiting) || word(read, context, out->power + 0x74u, &count) ||
        word(read, context, out->power + 0x6cu, &list) || count > 8u || (count && !list)) return -1;
    out->receivers = (int)count;
    for (unsigned i = 0; i < count; i++) {
        uint32_t receiver, fn, owner, index;
        if (word(read, context, list + 4u * i, &receiver) || !receiver || word(read, context, receiver, &vt) ||
            word(read, context, vt + 8u, &fn) || word(read, context, receiver + 4u, &owner) || word(read, context, receiver + 8u, &index)) return -1;
        out->receiver[i].kind = XZ_OG_R_OTHER;
        /* +4 and +8 are written by prepareToStandy: before the first switch-off they are not this list's yet. */
        if (out->begun && (owner != out->power || index != i)) return -1;
        for (unsigned k = 0; k < sizeof RECEIVERS / sizeof RECEIVERS[0]; k++)
            if (RECEIVERS[k].fn == fn) { out->receiver[i].kind = RECEIVERS[k].kind; out->receiver[i].object = receiver - RECEIVERS[k].back; }
        if (out->receiver[i].kind != XZ_OG_R_USB || out->usbs >= 2) continue;
        if (out->waiting >> i & 1u) out->usbs_waiting++;
        const uint32_t usb = out->receiver[i].object;
        int at = out->usbs, status;
        uint32_t slot, state, led;
        if (word(read, context, usb + 0x84u, &slot) || word(read, context, usb + 0x88u, &state) || word(read, context, usb + 0x8cu, &led) ||
            byte(read, context, usb + 0x3d8u, &out->usb[at].flags) || read(context, usb + 0xa0u, out->usb[at].mount, sizeof out->usb[at].mount - 1)) return -1;
        for (unsigned k = 0; k < 4; k++) { if (byte(read, context, usb + 0x94u + k, &status)) return -1; out->usb[at].status[k] = (unsigned char)status; }
        out->usb[at].receiver = (int)i; out->usb[at].slot = (int)slot; out->usb[at].state = (int)state; out->usb[at].led = (int)led;
        for (char *c = out->usb[at].mount; *c; c++) if (*c < 0x20 || *c > 0x7e) *c = '?';
        if (out->usb[at].status[0]) out->rec_closing = 1;
        out->usbs++;
    }
    return 0;
}
static size_t put(char *out, size_t cap, size_t used, const char *format, ...)
{
    va_list arguments;
    if (used + 1 >= cap) return used;
    va_start(arguments, format);
    int n = vsnprintf(out + used, cap - used, format, arguments);
    va_end(arguments);
    if (n < 0) return used;
    return (size_t)n >= cap - used ? cap - 1 : used + (size_t)n;
}
size_t xz_og_stock_text(char *out, size_t cap, enum xz_og_do why, uint32_t since_ms, const struct xz_og_stock *s, const char *main_state)
{
    static const char *const kind[] = {"another part", "USB", "a jog", "the mixer", "the settings writer", "the 1.5 s timer"};
    static const char *const step[] = {"done", "asked", "not confirmed"};
    size_t n = put(out, cap, 0, "XZ OFF GUARD new: %s, %u.%u s after the power switch; ", xz_og_reason(why), (unsigned)(since_ms / 1000u), (unsigned)(since_ms % 1000u / 100u));
    if (!s) return put(out, cap, n, "the player's objects could not be read; main thread %s\n", main_state);
    n = put(out, cap, n, "stock had %s, %s; it waited for", s->begun ? "begun" : "not begun", s->asked ? "asked for the cut" : "not asked for the cut");
    int some = 0;
    for (int i = 0; i < s->receivers; i++) {
        if (!(s->waiting >> i & 1u)) continue;
        int port = 0;
        for (int u = 0; u < s->usbs; u++) if (s->usb[u].receiver == i) port = s->usb[u].slot;
        n = port ? put(out, cap, n, "%s USB %d", some ? "," : "", port) : put(out, cap, n, "%s %s", some ? "," : "", kind[s->receiver[i].kind]);
        some = 1;
    }
    if (s->waiting >> s->receivers) { n = put(out, cap, n, "%s a test's hold", some ? "," : ""); some = 1; }
    n = put(out, cap, n, "%s; main thread %s\n", some ? "" : " nothing", main_state);
    for (int u = 0; u < s->usbs; u++) {
        const unsigned char *st = s->usb[u].status;
        n = put(out, cap, n, "USB %d: %s; state %d, light %d, flags 0x%02x; recording %s, deck 1 %s, deck 2 %s, database %s; %s\n", s->usb[u].slot,
                s->waiting >> s->usb[u].receiver & 1u ? "waited for" : "ready", s->usb[u].state, s->usb[u].led, (unsigned)s->usb[u].flags,
                step[st[0] > 2 ? 2 : st[0]], step[st[1] > 2 ? 2 : st[1]], step[st[2] > 2 ? 2 : st[2]], step[st[3] > 2 ? 2 : st[3]],
                s->usb[u].mount[0] ? s->usb[u].mount : "no stick");
    }
    return n;
}
/* The engine's players (DjEngine at *0x10e9688: +12 the list's begin and end; a player's +0xe66 loaded, +0xe77 playing,
 * +0xe78 the frame it is at), as ui/native_wave_runtime.c reads them. For the report only: nothing is decided by it. */
size_t xz_og_decks_text(char *out, size_t cap, size_t used, xz126_off_read_fn read, void *context)
{
    uint32_t engine, range[2], player, frame;
    unsigned char state[2];
    used = put(out, cap, used, "decks:");
    if (word(read, context, 0x010e9688u, &engine) || engine < 0x10000u || (engine & 3u) || read(context, engine + 12u, range, 8) ||
        range[0] < 0x10000u || (range[0] & 3u) || range[1] < range[0] || range[1] - range[0] > 16u || ((range[1] - range[0]) & 3u))
        return put(out, cap, used, " not known\n");
    const unsigned count = (range[1] - range[0]) / 4u;
    for (unsigned d = 0; d < count && d < 2u; d++) {
        if (word(read, context, range[0] + 4u * d, &player) || player < 0x10000u || (player & 3u) || read(context, player + 0xe66u, &state[0], 1) ||
            read(context, player + 0xe77u, &state[1], 1) || word(read, context, player + 0xe78u, &frame)) { used = put(out, cap, used, "%s %u not known", d ? "," : "", d + 1u); continue; }
        used = put(out, cap, used, "%s %u %s at %u", d ? "," : "", d + 1u, !state[0] ? "empty," : state[1] ? "plays" : "loaded, stands", (unsigned)frame);
    }
    return put(out, cap, used, "%s\n", count ? "" : " none");
}
#ifndef XZ_OFF_GUARD_NO_RUNTIME
#include "off_guard_runtime.h"
#endif
