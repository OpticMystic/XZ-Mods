/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "kernel_lines.h"
#include "runtime.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

/* The kernel says why, and nobody read it.
 *
 * On a unit on 2027-01-01 a hub with a stick and the DECK 3/4 cable was pulled out of USB 1 while the player ran. Hours
 * later MASTER REC answered REC ERROR, then USB FULL: the drive in USB 2 had become read-only (creating a file gave
 * EROFS), and nothing in the player's log said when or why. Linux 3.0 makes a FAT stick read-only in one place only
 * (__fat_fs_error, fs/fat/misc.c, under the default errors=remount-ro), after it has printed what it found wrong:
 * "FAT-fs (sda1): error, ..." and "Filesystem has been set read-only", and before those, where a write was lost,
 * "lost page write due to I/O error". The unit's kernel keeps 16 KiB of its lines (log_buf_len 0x4000) and prints no
 * time with them, so by the REC press the lines were gone, and would have had no time if they had not been.
 *
 * So the lines are copied when they are printed. The thread of drive_watch.c reads the kernel's buffer every two
 * seconds, and at once when somebody asks (a refused REC, a DECK 3/4 route that ended, a drive that went or turned
 * read-only), with syslog(3) "read all": it takes nothing from the buffer, so the unit's own klogd and dmesg see what
 * they saw before. What is new since the look before, and is about USB, a hub, a disk, FAT or an I/O error, goes into
 * the player's log with the time since the system's start. Somebody who asks gets the last such lines again, new or
 * not, under a line that says who asked: the player's log is limited too, and the first copy may have left it.
 *
 * What is new: the kernel numbers nothing in 3.0, so the end of the look before (its last 512 bytes) is looked for in
 * this one, the last place it is found. Not found means the buffer went round in between, which is said.
 *
 * Bounds: one buffer of this file's own, no allocation; at most XZ_KERNEL_LINES_MOST lines a look, the newest, and
 * XZ_KERNEL_LINES_BUDGET lines in ten minutes (a stick that fails prints without end); what is left out is counted
 * and said. A line is cut at 160 characters.
 * Real-time threads only ask (kernel_lines.h): the read, the search and the writing are this thread's. */
#ifndef XZ_KERNEL_LINES_READ
#define XZ_KERNEL_LINES_READ(buffer, room) ((long)syscall(SYS_syslog, 3, (buffer), (int)(room)))
#endif
#define XZ_KERNEL_LINES_MOST 24u
#define XZ_KERNEL_LINES_AGAIN 12u /* for somebody who asks, new or not */
#define XZ_KERNEL_LINES_BUDGET 120u
#define XZ_KERNEL_LINES_WINDOW 600ul
#define TAIL 512u
#define CUT 160u

static unsigned asked;
void xz_kernel_lines_ask(unsigned why) { __atomic_fetch_or(&asked, why, __ATOMIC_RELEASE); }
unsigned xz_kernel_lines_asked(void) { return __atomic_exchange_n(&asked, 0u, __ATOMIC_ACQ_REL); }

static int has(const char *line, size_t n, const char *word)
{
    const size_t w = strlen(word);
    for (size_t i = 0; i + w <= n; i++)
        if (!memcmp(line + i, word, w)) return 1;
    return 0;
}
static int lower(char c) { return c >= 'a' && c <= 'z'; }
static int digit(char c) { return c >= '0' && c <= '9'; }
/* "sda", "sdb1", "[sdc]", "sd 0:0:0:0:": a disk's name as a word of its own, not the letters inside another word. */
static int disk(const char *line, size_t n)
{
    for (size_t i = 0; i + 3 <= n; i++) {
        if (line[i] != 's' || line[i + 1] != 'd' || (i && (lower(line[i - 1]) || digit(line[i - 1]) || line[i - 1] == '_'))) continue;
        if (line[i + 2] == ' ' && i + 3 < n && digit(line[i + 3])) return 1;
        if (!lower(line[i + 2])) continue;
        size_t at = i + 3;
        while (at < n && digit(line[at])) at++;
        if (at == n || !(lower(line[at]) || line[at] == '_')) return 1;
    }
    return 0;
}
int xz_kernel_line_wanted(const char *line, size_t n)
{
    static const char *const words[] = {"usb", "USB", "hub ", "scsi", "SCSI", "FAT", "I/O error", "lost page write", "read-only",
                                        "Write Protect", "offline", "dead device", "ehci", "over-current"};
    if (!line || !n) return 0;
    for (size_t i = 0; i < sizeof words / sizeof *words; i++)
        if (has(line, n, words[i])) return 1;
    return disk(line, n);
}
size_t xz_kernel_lines_new(const char *now, size_t n, const char *tail, size_t tail_n, int *round)
{
    if (round) *round = 0;
    if (!tail_n) return 0;
    if (tail_n <= n)
        for (size_t at = n - tail_n + 1; at-- > 0;)
            if (!memcmp(now + at, tail, tail_n)) return at + tail_n;
    if (round) *round = 1;
    return 0;
}

static void write_line(unsigned long seconds, const char *text, size_t n)
{
    char line[CUT + 48];
    size_t at = (size_t)snprintf(line, sizeof line, "KERNEL %lu s: ", seconds);
    if (n > CUT) n = CUT;
    for (size_t i = 0; i < n; i++) line[at++] = text[i] >= 0x20 && text[i] < 0x7f ? text[i] : '?';
    line[at] = 0;
    xz_log(line);
}
int xz_kernel_lines_look(unsigned why, unsigned long seconds)
{
    static char now[32768], tail[TAIL]; /* the thread's alone */
    static size_t tail_n;
    static int looked, refused;
    static unsigned long window_from;
    static unsigned window_lines, window_left;
    char line[256];
    long got = XZ_KERNEL_LINES_READ(now, sizeof now);
    if (got < 0) {
        if (!refused) { snprintf(line, sizeof line, "KERNEL lines cannot be read (error %d): what the kernel says is not in this log", errno); xz_log(line); }
        refused = 1;
        return 0;
    }
    refused = 0;
    size_t n = (size_t)got;
    while (n && now[n - 1] != '\n') n--; /* a line the kernel is in the middle of is for the next look */
    int round = 0;
    size_t from = xz_kernel_lines_new(now, n, tail, tail_n, &round);
    const int first = !looked;
    looked = 1;
    /* The lines wanted: the newest XZ_KERNEL_LINES_MOST of the new ones, and for somebody who asks the newest
       XZ_KERNEL_LINES_AGAIN of all, whichever reaches further back. */
    struct { size_t at, n; } keep[XZ_KERNEL_LINES_MOST];
    unsigned kept = 0, fresh = 0, total = 0;
    for (size_t at = 0; at < n;) {
        size_t end = at;
        while (end < n && now[end] != '\n') end++;
        size_t text = at;
        if (end - text >= 3 && now[text] == '<' && digit(now[text + 1]) && now[text + 2] == '>') text += 3;
        if (xz_kernel_line_wanted(now + text, end - text)) {
            const unsigned slot = total++ % XZ_KERNEL_LINES_MOST;
            keep[slot].at = text; keep[slot].n = end - text;
            if (kept < XZ_KERNEL_LINES_MOST) kept++;
            if (at >= from) fresh++;
        }
        at = end + 1;
    }
    /* Where the next look begins. */
    tail_n = n < TAIL ? n : TAIL;
    memcpy(tail, now + n - tail_n, tail_n);
    /* The first look of a player finds what was printed before it: the last few are worth their lines (what ended the
       player before, what was plugged in at the start). */
    unsigned give = fresh;
    if (first && give > XZ_KERNEL_LINES_AGAIN) give = XZ_KERNEL_LINES_AGAIN;
    if (give > kept) give = kept;
    unsigned again = 0;
    if (why && give < XZ_KERNEL_LINES_AGAIN) { again = (kept < XZ_KERNEL_LINES_AGAIN ? kept : XZ_KERNEL_LINES_AGAIN) - give; give += again; }
    if (seconds - window_from >= XZ_KERNEL_LINES_WINDOW) {
        if (window_left) { snprintf(line, sizeof line, "KERNEL %lu s: %u more lines were not written in the ten minutes before", seconds, window_left); xz_log(line); }
        window_from = seconds; window_lines = window_left = 0;
    }
    if (why) {
        snprintf(line, sizeof line, "KERNEL %lu s: asked for after%s%s%s%s: the kernel's last lines about USB, disks, FAT and I/O errors%s", seconds,
                 why & XZ_KERNEL_LINES_REC ? " a refused MASTER REC" : "", why & XZ_KERNEL_LINES_LOOPBACK ? " the end of the DECK 3/4 route" : "",
                 why & XZ_KERNEL_LINES_DRIVE ? " a drive that went or came" : "", why & XZ_KERNEL_LINES_READ_ONLY ? " a drive that is read-only" : "",
                 !kept ? ": none in what it keeps" : again ? " (said before, or from before this player)" : "");
        xz_log(line);
    } else if (round && !first) {
        snprintf(line, sizeof line, "KERNEL %lu s: the kernel printed more than it keeps since the last look: lines are missing here", seconds);
        xz_log(line);
    }
    if (!first && fresh > give) { snprintf(line, sizeof line, "KERNEL %lu s: %u earlier lines not written", seconds, fresh - give); xz_log(line); }
    int written = 0;
    for (unsigned i = 0; i < give; i++) {
        const unsigned slot = (total - give + i) % XZ_KERNEL_LINES_MOST;
        if (window_lines >= XZ_KERNEL_LINES_BUDGET) { window_left++; continue; }
        window_lines++;
        write_line(seconds, now + keep[slot].at, keep[slot].n);
        written++;
    }
    return written;
}
