/* SPDX-License-Identifier: MIT */
/* Fail-on-revert regression test for [H3] (usb_release.c half):
 *  When a non-stock reporter calls xz_usb_release_stick_gone(slot, mount, 0) first and Stock's
 *  removal hook calls xz_usb_release_stick_gone(slot, mount, 1) moments later (inside the 5 s
 *  last[4] dedup window):
 *   1. from_stock is upgraded from 0 -> 1 instead of being suppressed by last[4].
 *   2. xz_shell_runtime_usb_pulled(slot, 1) is notified.
 *   3. Holders that ignore XZ_UR_PART_OTHER (tracklist_runtime) are re-asked with XZ_UR_PART_STICK
 *      and release their open FDs.
 *   4. The background detached-mount reaper (reap_worker) upgrades its active/queued job to
 *      from_stock = 1 so it does NOT write a duplicate "umount ..." notice to /proc/udev_usbN!
 */
#define _GNU_SOURCE
#ifdef NDEBUG
#error H3 regression test requires active assertions
#endif
#include "../usb_release.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t fake_fs_lock = PTHREAD_MUTEX_INITIALIZER;
static int sdzx1_mounted, sdzy1_mounted;
static unsigned udev_notices_usb1;
static char last_udev_notice[256];
static atomic_int shell_pulled_calls, shell_pulled_last_due;
static atomic_int hold_holder_answer;
static atomic_int tracklist_released;
static int tracklist_holder_id = -1;
static int slow_holder_id = -1;
static atomic_uint slow_pending_stop;

void xz_log(const char *msg) { (void)msg; }
void xz_shell_runtime_usb_pulled(int slot, int due) {
 if (slot == 1) {
  atomic_fetch_add(&shell_pulled_calls, 1);
  atomic_store(&shell_pulled_last_due, due);
 }
}

int __real_open(const char *, int, ...);
int __real_open64(const char *, int, ...);
long __real_syscall(long, ...);

static int make_mountinfo_fd(void) {
 char buf[1024];
 int len = 0;
 pthread_mutex_lock(&fake_fs_lock);
 len += snprintf(buf + len, sizeof buf - (size_t)len, "15 1 0:13 / / rw - ubifs ubi0:rootfs rw\n");
 if (sdzx1_mounted)
  len += snprintf(buf + len, sizeof buf - (size_t)len,
                  "61 15 8:241 / /media/usb1/sdzx1 rw - vfat /dev/sdzx1 rw\n");
 if (sdzy1_mounted)
  len += snprintf(buf + len, sizeof buf - (size_t)len,
                  "62 15 8:242 / /media/usb1/sdzy1 rw - vfat /dev/sdzy1 rw\n");
 pthread_mutex_unlock(&fake_fs_lock);
 int pfd[2];
 assert(pipe(pfd) == 0);
 assert(write(pfd[1], buf, (size_t)len) == len);
 close(pfd[1]);
 return pfd[0];
}

static void *drain_udev_pipe(void *arg) {
 int rfd = (int)(intptr_t)arg;
 char text[256];
 ssize_t n = read(rfd, text, sizeof text - 1);
 close(rfd);
 if (n > 0) {
  text[n] = 0;
  pthread_mutex_lock(&fake_fs_lock);
  udev_notices_usb1++;
  snprintf(last_udev_notice, sizeof last_udev_notice, "%s", text);
  pthread_mutex_unlock(&fake_fs_lock);
 }
 return NULL;
}

static int intercept_open(const char *path, int flags, mode_t mode, int is64) {
 if (!strcmp(path, "/proc/self/mountinfo")) return make_mountinfo_fd();
 if (!strcmp(path, "/proc/udev_usb1")) {
  int pfd[2];
  assert(pipe(pfd) == 0);
  pthread_t t;
  assert(pthread_create(&t, NULL, drain_udev_pipe, (void *)(intptr_t)pfd[0]) == 0);
  pthread_detach(t);
  return pfd[1];
 }
 return is64 ? __real_open64(path, flags, mode) : __real_open(path, flags, mode);
}

int __wrap_open(const char *path, int flags, ...) {
 mode_t mode = 0;
 if (flags & O_CREAT) {
  va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap);
 }
 return intercept_open(path, flags, mode, 0);
}
int __wrap_open64(const char *path, int flags, ...) {
 mode_t mode = 0;
 if (flags & O_CREAT) {
  va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap);
 }
 return intercept_open(path, flags, mode, 1);
}

long __wrap_syscall(long number, ...) {
 va_list ap;
 va_start(ap, number);
 long a1 = va_arg(ap, long), a2 = va_arg(ap, long), a3 = va_arg(ap, long);
 long a4 = va_arg(ap, long), a5 = va_arg(ap, long), a6 = va_arg(ap, long);
 va_end(ap);
 if (number == SYS_umount2) {
  const char *target = (const char *)(intptr_t)a1;
  int rc = -EINVAL;
  pthread_mutex_lock(&fake_fs_lock);
  if (target && !strcmp(target, "/media/usb1/sdzx1") && sdzx1_mounted) { sdzx1_mounted = 0; rc = 0; }
  else if (target && !strcmp(target, "/media/usb1/sdzy1") && sdzy1_mounted) { sdzy1_mounted = 0; rc = 0; }
  pthread_mutex_unlock(&fake_fs_lock);
  if (rc < 0) { errno = -rc; return -1; }
  return 0;
 }
 return __real_syscall(number, a1, a2, a3, a4, a5, a6);
}

/* Matches tracklist_runtime.c:436: ignores XZ_UR_PART_OTHER, releases on XZ_UR_PART_STICK / XZ_UR_PART_PORT! */
static unsigned mock_tracklist_ask(void *unused, int slot, uint32_t stop) {
 (void)unused;
 char stick[XZ_UR_POINT];
 if (xz_usb_release_part(slot, stick) == XZ_UR_PART_OTHER) return 0;
 atomic_fetch_add(&tracklist_released, 1);
 xz_usb_release_answer(tracklist_holder_id, slot, stop);
 return 1;
}

/* Keeps reap_worker inside xz_ur_board_settle while the from_stock=0 -> from_stock=1 upgrade arrives! */
static void *slow_answer_thread(void *arg) {
 uint32_t stop = (uint32_t)(uintptr_t)arg;
 while (atomic_load(&hold_holder_answer)) {
  struct timespec t = {0, 2000000L};
  nanosleep(&t, NULL);
 }
 xz_usb_release_answer(slow_holder_id, 1, stop);
 return NULL;
}
static unsigned mock_slow_ask(void *unused, int slot, uint32_t stop) {
 (void)unused;
 assert(slot == 1);
 atomic_store(&slow_pending_stop, stop);
 pthread_t t;
 assert(pthread_create(&t, NULL, slow_answer_thread, (void *)(uintptr_t)stop) == 0);
 pthread_detach(t);
 return 1;
}

static void sleep_ms(unsigned ms) {
 struct timespec t = {ms / 1000u, (long)(ms % 1000u) * 1000000L};
 nanosleep(&t, NULL);
}

int main(void) {
 struct stat st;
 assert(!stat("/sys/block", &st) && stat("/sys/block/sdzx", &st) && stat("/sys/block/sdzy", &st));

 tracklist_holder_id = xz_usb_release_holder("tracklist", mock_tracklist_ask, NULL);
 slow_holder_id = xz_usb_release_holder("slow-holder", mock_slow_ask, NULL);
 assert(tracklist_holder_id >= 0 && slow_holder_id >= 0);

 /* 1. Upgrade race: from_stock=0 arrives first while reap_worker is settling, then from_stock=1 arrives 30ms later. */
 pthread_mutex_lock(&fake_fs_lock);
 sdzx1_mounted = 1;
 sdzy1_mounted = 0;
 udev_notices_usb1 = 0;
 last_udev_notice[0] = 0;
 pthread_mutex_unlock(&fake_fs_lock);
 atomic_store(&tracklist_released, 0);
 atomic_store(&shell_pulled_calls, 0);
 atomic_store(&hold_holder_answer, 1);

 xz_usb_release_stick_gone(1, "/media/usb1/sdzx1", 0);
 sleep_ms(30);
 /* Under from_stock=0 alone, tracklist ignored XZ_UR_PART_OTHER! */
 assert(atomic_load(&tracklist_released) == 0);
 assert(atomic_load(&shell_pulled_calls) == 0);

 /* Now Stock's removal hook reports from_stock=1 within the 5s window! */
 xz_usb_release_stick_gone(1, "/media/usb1/sdzx1", 1);
 assert(atomic_load(&tracklist_released) == 1);
 assert(atomic_load(&shell_pulled_calls) == 1 && atomic_load(&shell_pulled_last_due) == 1);

 /* Let holders settle and reap_worker unmount sdzx1: must reap sdzx1 WITHOUT writing "umount" to /proc/udev_usb1! */
 atomic_store(&hold_holder_answer, 0);
 for (int i = 0; i < 400; i++) {
  pthread_mutex_lock(&fake_fs_lock);
  int done = !sdzx1_mounted;
  pthread_mutex_unlock(&fake_fs_lock);
  if (done) break;
  sleep_ms(5);
 }
 sleep_ms(30);
 pthread_mutex_lock(&fake_fs_lock);
 assert(!sdzx1_mounted);
 assert(udev_notices_usb1 == 0); /* 0 duplicate umount notices written for upgraded stock pull! */
 pthread_mutex_unlock(&fake_fs_lock);
 struct xz_usb_release_counts counts;
 xz_usb_release_counts(&counts);
 assert(counts.begun == 1); /* upgrade did not double-count begun! */

 /* 2. Genuine non-stock hub drive pull (sdzy1, from_stock=0, no upgrade) DOES write "umount /media/usb1/sdzy1" once! */
 pthread_mutex_lock(&fake_fs_lock);
 sdzy1_mounted = 1;
 pthread_mutex_unlock(&fake_fs_lock);
 xz_usb_release_stick_gone(1, "/media/usb1/sdzy1", 0);
 for (int i = 0; i < 400; i++) {
  pthread_mutex_lock(&fake_fs_lock);
  int done = !sdzy1_mounted && udev_notices_usb1 == 1;
  pthread_mutex_unlock(&fake_fs_lock);
  if (done) break;
  sleep_ms(5);
 }
 pthread_mutex_lock(&fake_fs_lock);
 assert(!sdzy1_mounted && udev_notices_usb1 == 1 && !strcmp(last_udev_notice, "umount /media/usb1/sdzy1"));
 pthread_mutex_unlock(&fake_fs_lock);

 puts("PASS [H3]: usb_release upgrades from_stock 0->1 within 5s window, releases tracklist_runtime, and writes 0 duplicate umount notices");
 return 0;
}
