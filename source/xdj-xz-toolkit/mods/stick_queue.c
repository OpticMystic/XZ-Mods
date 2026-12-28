/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "stick_queue.h"
#include "runtime.h"
#include "xz_thread.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

/* How the kernel queues the requests of a USB stick.
 *
 * Stock's /etc/udev/rules.d/usb-iosched.sh gives every stick the scheduler "noop" and pieces of 8 KiB. That is one
 * line for everybody, in the order of arrival. It does for two decks. With four decks, their stems and MASTER REC a
 * read that a sounding deck needs now stood behind a load, a RAM copy and 1.7 MB of recording, all of it in 8 KiB
 * pieces: DECK 3/4 dropped out for up to a second.
 *
 * Measured on a unit on 2026-12-29, a T5 SSD in USB 2, 16 KiB read by a real-time thread while others read and write:
 *                         four readers   and the longest wait   two readers and a recording, the longest wait
 *   noop 8 (stock)           7.8 MB/s        297 ms                  236 ms
 *   noop 64..120            17.6 MB/s         69 ms                  127 ms
 *   deadline 64             17.7 MB/s         55 ms                   80 ms
 *   cfq 64                  14.5 MB/s         17 ms                   18 ms
 * cfq knows who asks: a real-time thread's reads (the decks', the loads') go first, the rest share what is left.
 *
 * Only a stick that has exactly stock's two settings is changed, so nothing is done twice and another choice stands.
 * udev sets them when a stick is plugged in, and this looks once a second. Another scheduler can only take over when
 * the requests under way are done, and a stick may hang: the thread is this file's own.
 * Off, for sticks plugged in from then on: the file /dev/shm/xz-stick-queue.off. */
#ifndef XZ_STICK_QUEUE_SYS
#define XZ_STICK_QUEUE_SYS "/sys/block"
#endif
#ifndef XZ_STICK_QUEUE_OFF
#define XZ_STICK_QUEUE_OFF "/dev/shm/xz-stick-queue.off"
#endif
#define STICKS 16u /* sda to sdp: five sticks a port behind hubs, and to spare */

static int get(char stick, const char *name, char *text, size_t room)
{
    char path[96];
    snprintf(path, sizeof path, XZ_STICK_QUEUE_SYS "/sd%c/queue/%s", stick, name);
    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return -1;
    ssize_t n = read(file, text, room - 1);
    close(file);
    text[n > 0 ? n : 0] = 0;
    return n > 0 ? 0 : -1;
}
static int put(char stick, const char *name, const char *text)
{
    char path[96];
    snprintf(path, sizeof path, XZ_STICK_QUEUE_SYS "/sd%c/queue/%s", stick, name);
    int file = open(path, O_WRONLY | O_CLOEXEC);
    if (file < 0) return -1;
    ssize_t n = write(file, text, strlen(text));
    close(file);
    return n == (ssize_t)strlen(text) ? 0 : -1;
}
int xz_stick_queue_look(void)
{
    static unsigned refused; /* one bit a stick: said once */
    int changed = 0;
    if (!access(XZ_STICK_QUEUE_OFF, F_OK)) return 0;
    for (unsigned i = 0; i < STICKS; i++) {
        char stick = (char)('a' + i), scheduler[96], size[16], line[128];
        if (get(stick, "scheduler", scheduler, sizeof scheduler) || get(stick, "max_sectors_kb", size, sizeof size)) {
            refused &= ~(1u << i);
            continue;
        }
        if (!strstr(scheduler, "[noop]") || strcmp(size, "8\n")) continue;
        /* The pieces last: they are what tells a stick that is done from one that is not. */
        int bad = put(stick, "scheduler", "cfq") ? 1 : put(stick, "max_sectors_kb", "64") ? 2 : 0;
        if (bad && refused & 1u << i) continue;
        if (bad) refused |= 1u << i;
        else changed++;
        snprintf(line, sizeof line, bad ? "STICK sd%c keeps stock's queue: %s refused" : "STICK sd%c queue: 64 KiB a request, the most urgent reader first%s",
                 stick, bad == 1 ? "the scheduler" : bad ? "the size" : "");
        xz_log(line);
    }
    return changed;
}
#ifndef XZ_STICK_QUEUE_NO_RUNTIME
static void *watch(void *unused)
{
    prctl(PR_SET_NAME, "xz-stickqueue", 0, 0, 0);
    for (;;) {
        struct timespec second = {1, 0};
        (void)xz_stick_queue_look();
        nanosleep(&second, NULL);
    }
    return unused;
}
void xz_stick_queue_service(void)
{
    static int done;
    pthread_t thread;
    if (done) return;
    done = 1;
    if (XZ_THREAD_CREATE(&thread, watch, NULL)) { xz_log("STICK queue could not start its thread"); return; }
    pthread_detach(thread);
}
#endif
