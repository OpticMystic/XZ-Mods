/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "drive_watch.h"
#include "kernel_lines.h"
#include "runtime.h"
#include "xz_thread.h"
#include "clock_compat.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>

/* A drive that turns read-only while the player runs.
 *
 * Seen on a unit on 2027-01-01 (kernel_lines.c has the story): the drive in USB 2 was writable when the player
 * started and read-only when REC was pressed hours later, and no line said when it changed. Reading went on as before,
 * so nothing else noticed either.
 *
 * The kernel shows it in /proc/mounts: "rw" becomes "ro" for the same device at the same place when the file system
 * found a fault in itself and stopped writing (FAT: errors=remount-ro, the default, which stock's mount keeps), and
 * a drive that came back after a pull is another device at another place (sda1 becomes sdc1), read-only from its
 * start if its mount was refused for writing. The two are told apart here by that: "went from writable to read-only"
 * or "was mounted read-only".
 *
 * Once a second the mounts under /media are read (stick_first.c reads the same file as often), and each change is one
 * line with the time: since the system's start, which the other lines of this log count in, and by the unit's clock.
 * With it the kernel's last lines are asked for (kernel_lines.c), which this thread writes too: every two seconds what
 * is new, and within half a second what somebody asked for.
 *
 * The DJ is told as well (drive_watch.h has the words): in the moment a drive in USB 1 or USB 2 turns read-only, or
 * comes read-only while the player runs, and each time MASTER REC is refused while the drive in USB 2 is read-only.
 * The player's own windows for that are REC ERROR and USB FULL, which name neither the drive nor the reason; where
 * XZ Mods show the player's window text (MODERN, the MODS dock), they show ours instead (stock_dialog.c).
 * Nothing is written to any drive and no drive is opened. */
/* shell_runtime.c and ui_runtime.c: each takes its own lock, so only this thread calls them from here. */
extern void xz_shell_runtime_notice(const char *text) __attribute__((weak));
extern void xz_ui_runtime_notice(const char *text) __attribute__((weak));
_Static_assert(sizeof XZ_DRIVE_READ_ONLY_REC <= 64 && sizeof XZ_DRIVE_READ_ONLY_SAVE <= 64, "a notice is 64 bytes with its end");
static unsigned read_only_ports;
unsigned xz_drive_watch_read_only(void) { return __atomic_load_n(&read_only_ports, __ATOMIC_ACQUIRE); }
static void tell(const char *text)
{
    char line[160];
    if (!text) return;
    snprintf(line, sizeof line, "DRIVE notice: %s", text);
    xz_log(line);
    if (xz_shell_runtime_notice) xz_shell_runtime_notice(text);
    if (xz_ui_runtime_notice) xz_ui_runtime_notice(text);
}
void xz_drive_watch_rec_refused(void) { if (xz_drive_watch_read_only() & XZ_DRIVE_USB2) tell(XZ_DRIVE_READ_ONLY_REC); }
#ifndef XZ_DRIVE_WATCH_MOUNTS
#define XZ_DRIVE_WATCH_MOUNTS "/proc/mounts"
#endif
#ifndef XZ_DRIVE_WATCH_MEDIA
#define XZ_DRIVE_WATCH_MEDIA "/media/"
#endif
#define DRIVES 16u
#define SAID_MOST 40u /* lines in ten minutes: a stick with a loose plug comes and goes without end */

/* 1 when the line was written: the DJ is told no more often than the log. */
static int say(unsigned long seconds, const char *what, const char *mount, const char *device, const char *type, const char *how)
{
    static unsigned long window_from;
    static unsigned said;
    char line[400], clock[40] = "";
    if (seconds - window_from >= 600ul) { window_from = seconds; said = 0; }
    if (said++ >= SAID_MOST) return 0;
    const time_t now = time(NULL);
    struct tm utc;
    if (gmtime_r(&now, &utc)) strftime(clock, sizeof clock, "%Y-%m-%d %H:%M:%S", &utc);
    snprintf(line, sizeof line, "DRIVE %s (%s, %s) %s %s%lu s after the system's start (%s UTC by the unit's clock)%s", mount, device, type, what, how,
             seconds, clock, said == SAID_MOST ? "; no more such lines for ten minutes" : "");
    xz_log(line);
    return 1;
}
int xz_drive_watch_look(unsigned long seconds, unsigned *why)
{
    static struct { char mount[128], device[40], type[16]; int read_only, seen; } known[DRIVES]; /* the thread's alone */
    static unsigned long looked_at;
    static int looked;
    char line[512], how[96];
    int changed = 0;
    unsigned ports = 0, turned = 0;
    FILE *table = fopen(XZ_DRIVE_WATCH_MOUNTS, "re");
    if (!table) return 0;
    for (unsigned i = 0; i < DRIVES; i++) known[i].seen = 0;
    while (fgets(line, sizeof line, table)) {
        /* "device mount type options ...": cut by hand (sscanf of this C standard is newer than the unit's library). */
        char *device = line, *mount = strchr(line, ' '), *type = mount ? strchr(mount + 1, ' ') : NULL, *options = type ? strchr(type + 1, ' ') : NULL;
        char *end = options ? strchr(options + 1, ' ') : NULL;
        if (!end) continue;
        *mount++ = 0; *type++ = 0; *options++ = 0; *end = 0;
        if (strncmp(mount, XZ_DRIVE_WATCH_MEDIA, strlen(XZ_DRIVE_WATCH_MEDIA)) || strlen(mount) >= sizeof known[0].mount) continue;
        const int read_only = !strncmp(options, "ro", 2) && (!options[2] || options[2] == ',');
        const char *name = strrchr(device, '/');
        name = name ? name + 1 : device;
        if (strlen(name) >= sizeof known[0].device) continue;
        unsigned at = DRIVES, room = DRIVES;
        for (unsigned i = 0; i < DRIVES; i++) {
            if (known[i].mount[0] && !strcmp(known[i].mount, mount) && !strcmp(known[i].device, name)) at = i;
            else if (!known[i].mount[0] && room == DRIVES) room = i;
        }
        if (at == DRIVES) {
            if (room == DRIVES) continue;
            at = room;
            snprintf(known[at].mount, sizeof known[at].mount, "%s", mount);
            snprintf(known[at].device, sizeof known[at].device, "%.39s", name);
            snprintf(known[at].type, sizeof known[at].type, "%.15s", type);
            known[at].read_only = read_only;
            /* Writable drives that are there when the player starts, or come later, are the ordinary case: no line. */
            if (read_only) {
                const int written = say(seconds, looked ? "was mounted read-only" : "is read-only", mount, name, type, looked ? "when it came, at " : "at this player's start, at ");
                if (why) *why |= XZ_KERNEL_LINES_READ_ONLY;
                if (looked && written) turned |= xz_drive_port(mount);
                changed++;
            } else if (looked) {
                if (why) *why |= XZ_KERNEL_LINES_DRIVE;
                changed++;
            }
        } else if (known[at].read_only != read_only) {
            snprintf(how, sizeof how, "between %lu and ", looked_at);
            const int written = say(seconds, read_only ? "went from writable to read-only" : "went from read-only to writable", mount, name, type, how);
            known[at].read_only = read_only;
            if (why) *why |= XZ_KERNEL_LINES_READ_ONLY;
            if (read_only && written) turned |= xz_drive_port(mount);
            changed++;
        }
        known[at].seen = 1;
        if (read_only) ports |= xz_drive_port(mount);
    }
    fclose(table);
    for (unsigned i = 0; i < DRIVES; i++) {
        if (known[i].seen || !known[i].mount[0]) continue;
        snprintf(how, sizeof how, "it went between %lu and ", looked_at);
        (void)say(seconds, known[i].read_only ? "(read-only) is no longer mounted:" : "is no longer mounted:", known[i].mount, known[i].device, known[i].type, how);
        known[i].mount[0] = 0;
        if (why) *why |= XZ_KERNEL_LINES_DRIVE;
        changed++;
    }
    looked = 1;
    looked_at = seconds;
    __atomic_store_n(&read_only_ports, ports, __ATOMIC_RELEASE);
    /* One notice a look: the recorder's drive first, and a port once. */
    tell(xz_drive_read_only_notice(turned));
    return changed;
}
#ifndef XZ_DRIVE_WATCH_NO_RUNTIME
static void *watch(void *unused)
{
    prctl(PR_SET_NAME, "xz-drivewatch", 0, 0, 0);
    for (unsigned turn = 0;; turn++) {
        struct timespec half = {0, 500000000L}, now = {0, 0};
        (void)xz_clock_gettime_compat(CLOCK_MONOTONIC, &now);
        unsigned why = xz_kernel_lines_asked();
        if (why & XZ_KERNEL_LINES_REC) xz_drive_watch_rec_refused(); /* CLASSIC shows the player's own window: the reason beside it */
        if (!(turn & 1u)) (void)xz_drive_watch_look((unsigned long)now.tv_sec, &why);
        if (why || !(turn & 3u)) (void)xz_kernel_lines_look(why, (unsigned long)now.tv_sec);
        nanosleep(&half, NULL);
    }
    return unused;
}
void xz_drive_watch_service(void)
{
    static int done;
    pthread_t thread;
    if (done) return;
    done = 1;
    if (XZ_THREAD_CREATE(&thread, watch, NULL)) { xz_log("DRIVE watch: the thread could not start"); return; }
    pthread_detach(thread);
}
#endif
