/* SPDX-License-Identifier: MIT */
/* The kernel's side of the gig soak: see gig.h. A stick's folder waits in the store and is renamed onto its mount
   point when it is plugged in, so no path of it exists while it is away. A pulled stick is renamed to a dead place:
   its open files follow it there (as /proc/self/fd says), and every read or write of one answers EIO. It can only be
   plugged in again when the mods have closed all of them. */
#define _GNU_SOURCE
#include "gig.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

struct gig_stick gig_stick[GIG_STICKS];
char gig_mountinfo[300], gig_mounts[300], gig_block[300], gig_params[300];
static char dead_root[300];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct { int in, dead; unsigned long id; char dead_path[340]; } state[GIG_STICKS]; /* under lock */
static unsigned long next_id = 40;
static int dead_sticks;                          /* atomic: files may answer EIO */
static int notice[2] = {-1, -1};                 /* [0] stock's end, [1] the writers' */
static struct gig_kernel_counts counts;          /* atomics */
#define COUNT(f) __atomic_add_fetch(&counts.f, 1u, __ATOMIC_RELAXED)

static void text_at(const char *path, const char *text) {
 FILE *f = fopen(path, "w");
 if (!f) FAIL("%s: %s", path, strerror(errno));
 fputs(text, f);
 CHECK(!fclose(f));
}
/* Written whole and renamed: a reader sees one table or the other, as in /proc. */
static void mounts_write(void) {
 char next[340]; snprintf(next, sizeof next, "%s.next", gig_mountinfo);
 FILE *f = fopen(next, "w"); CHECK(f);
 fputs("15 1 0:13 / / rw - ubifs ubi0:rootfs rw\n", f);
 for (unsigned long id = 0; id <= next_id; id++) for (int i = 0; i < GIG_STICKS; i++)
  if (state[i].in && state[i].id == id)
   fprintf(f, "%lu 15 8:%d / %s rw,relatime - vfat /dev/sd%c1 rw\n", id, 16 * i + 1, gig_stick[i].mount, gig_stick[i].letter);
 CHECK(!fclose(f) && !rename(next, gig_mountinfo));
}
static void block_node(int i, int present) {
 char disk[320], part[340];
 snprintf(disk, sizeof disk, "%s/sd%c", gig_block, gig_stick[i].letter);
 snprintf(part, sizeof part, "%s/sd%c1", disk, gig_stick[i].letter);
 if (present) CHECK(!mkdir(disk, 0755) && !mkdir(part, 0755)); else CHECK(!rmdir(part) && !rmdir(disk));
}
/* As the kernel queues them for stock: one record a write. */
static void tell_stock(const char *what, const char *mount) {
 char text[128]; int n = snprintf(text, sizeof text, "%s %s", what, mount);
 CHECK(send(notice[1], text, (size_t)n, MSG_NOSIGNAL) == n);
}
int gig_notice_fd(void) { return notice[0]; }
void gig_hub(int on) {
 char path[340];
 snprintf(path, sizeof path, "%s/shared_hub_devnum", gig_params); text_at(path, on ? "7\n" : "0\n");
}
void gig_kernel_start(const char *base) {
 char path[340], line[1200];
 snprintf(gig_mountinfo, sizeof gig_mountinfo, "%s/mountinfo", base); snprintf(gig_mounts, sizeof gig_mounts, "%s/mounts", base);
 snprintf(gig_block, sizeof gig_block, "%s/block", base); snprintf(gig_params, sizeof gig_params, "%s/params", base);
 snprintf(dead_root, sizeof dead_root, "%s/dead", base);
 CHECK(!mkdir(gig_block, 0755) && !mkdir(gig_params, 0755) && !mkdir(dead_root, 0755));
 text_at(gig_mounts, "");
 static const char *const param[][2] = {{"apply", "Y\n"}, {"music_hubs", "Y\n"}, {"loopback_port", "0\n"}, {"shared_hub", "Y\n"},
                                        {"music_hub_devnum", "0\n"}, {"shared_hub_devnum", "0\n"}};
 for (unsigned i = 0; i < sizeof param / sizeof *param; i++) { snprintf(path, sizeof path, "%s/%s", gig_params, param[i][0]); text_at(path, param[i][1]); }
 snprintf(path, sizeof path, "%s/sticks.txt", base);
 FILE *f = fopen(path, "r"); CHECK(f);
 for (int i = 0; i < GIG_STICKS; i++) {
  struct gig_stick *s = &gig_stick[i];
  CHECK(fscanf(f, " %c %d %c %u", &s->name, &s->port, &s->letter, &s->tracks) == 4);
  snprintf(s->store, sizeof s->store, "%s/store/%c", base, s->name);
  snprintf(s->mount, sizeof s->mount, "/media/usb%d/sd%c1", s->port + 1, s->letter);
  snprintf(path, sizeof path, "%s/%c.tracks", base, s->name);
  FILE *t = fopen(path, "r"); CHECK(t);
  s->track = calloc(s->tracks + 1u, sizeof *s->track); CHECK(s->track);
  for (unsigned k = 0; k < s->tracks; k++) {
   CHECK(fgets(line, sizeof line, t)); line[strcspn(line, "\n")] = 0;
   int at = 0; CHECK(sscanf(line, "%u %d %n", &s->track[k].id, &s->track[k].stems, &at) == 2 && at);
   s->track[k].path = strdup(line + at); CHECK(s->track[k].path);
  }
  fclose(t);
 }
 fclose(f);
 CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, notice));
 pthread_mutex_lock(&lock); mounts_write(); pthread_mutex_unlock(&lock);
}
void gig_kernel_stop(void) {
 close(notice[0]); close(notice[1]);
 for (int i = 0; i < GIG_STICKS; i++) {
  for (unsigned k = 0; k < gig_stick[i].tracks; k++) free(gig_stick[i].track[k].path);
  free(gig_stick[i].track);
 }
}
int gig_fds_under(const char *prefix, char *first, size_t cap) {
 DIR *dir = opendir("/proc/self/fd"); CHECK(dir);
 int n = 0; size_t length = strlen(prefix);
 for (struct dirent *e; (e = readdir(dir));) {
  char link[300], target[1100];
  if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
  snprintf(link, sizeof link, "/proc/self/fd/%s", e->d_name);
  ssize_t got = readlink(link, target, sizeof target - 1);
  if (got <= 0) continue;
  target[got] = 0;
  if (strncmp(target, prefix, length) || (target[length] && target[length] != '/')) continue;
  if (!n++ && first) snprintf(first, cap, "%s", target);
 }
 closedir(dir);
 return n;
}
/* Under lock. A dead stick nobody holds goes back to the store. */
static int bury(int i, char *first, size_t cap) {
 if (!state[i].dead) return 0;
 int held = gig_fds_under(state[i].dead_path, first, cap);
 if (held) return held;
 CHECK(!rename(state[i].dead_path, gig_stick[i].store));
 state[i].dead = 0; __atomic_sub_fetch(&dead_sticks, 1, __ATOMIC_ACQ_REL);
 return 0;
}
int gig_files_left(void) {
 int left = 0;
 pthread_mutex_lock(&lock);
 for (int i = 0; i < GIG_STICKS; i++) left += bury(i, NULL, 0) != 0;
 pthread_mutex_unlock(&lock);
 return left;
}
static void take_away(int i, int dead) {
 static unsigned serial;
 if (dead) {
  snprintf(state[i].dead_path, sizeof state[i].dead_path, "%s/%u", dead_root, ++serial);
  __atomic_add_fetch(&dead_sticks, 1, __ATOMIC_ACQ_REL); state[i].dead = 1;
 }
 CHECK(!rename(gig_stick[i].mount, dead ? state[i].dead_path : gig_stick[i].store));
 state[i].in = 0; mounts_write();
}
int gig_mounted(int i) { pthread_mutex_lock(&lock); int in = state[i].in; pthread_mutex_unlock(&lock); return in; }
int gig_stick_of(const char *mount) {
 for (int i = 0; i < GIG_STICKS; i++) if (!strcmp(gig_stick[i].mount, mount)) return i;
 return -1;
}
#define LET_GO_MS 20000u
void gig_plug(int i) {
 struct gig_stick *s = &gig_stick[i]; char held[1100] = ""; struct stat st;
 for (uint32_t from = gig_ms();; gig_nap(20)) {
  pthread_mutex_lock(&lock);
  int left = bury(i, held, sizeof held);
  if (!left) break;
  pthread_mutex_unlock(&lock);
  if (gig_ms() - from > LET_GO_MS) FAIL("stick %c went %u ms ago and %d of its files are still open, e.g. %s", s->name, gig_ms() - from, left, held);
 }
 CHECK(!state[i].in);
 if (!lstat(s->mount, &st)) FAIL("the mods made %s while no stick was mounted there", s->mount);
 block_node(i, 1);
 CHECK(!rename(s->store, s->mount));
 state[i].in = 1; state[i].id = ++next_id; mounts_write();
 pthread_mutex_unlock(&lock);
 COUNT(plugs);
 tell_stock("mount", s->mount);
}
void gig_pull(int i) {
 pthread_mutex_lock(&lock);
 int was = state[i].in;
 if (was) { take_away(i, 1); block_node(i, 0); }
 pthread_mutex_unlock(&lock);
 if (!was) return;
 COUNT(pulls);
 tell_stock("umount", gig_stick[i].mount);
}

/* ---- usb_release.c's seams ---- */
static const char *moved(const char *path, char *out, size_t cap) {
 if (!strncmp(path, "/sys/block", 10)) { snprintf(out, cap, "%s%s", gig_block, path + 10); return out; }
 return path;
}
int gig_stat(const char *path, struct stat *out) { char p[600]; return stat(moved(path, p, sizeof p), out); }
int gig_open(const char *path, int flags, ...) {
 if (!strcmp(path, "/proc/self/mountinfo")) path = gig_mountinfo;
 else if (!strcmp(path, "/proc/mounts")) path = gig_mounts;
 else if (!strncmp(path, "/proc/udev_usb", 14)) {
  return fcntl(notice[1], F_DUPFD_CLOEXEC, 3); /* one queue for both nodes: the path in the record names the port */
 } else if (!strncmp(path, "/sys/block/loop", 15) || !strncmp(path, "/dev/loop", 9)) { errno = ENOENT; return -1; }
 char p[600];
 return open(moved(path, p, sizeof p), flags);
}
long gig_syscall(long number, const char *target, int flags) {
 CHECK(number == SYS_umount2);
 int i = gig_stick_of(target), detach = (flags & MNT_DETACH) != 0, rc = 0;
 pthread_mutex_lock(&lock);
 if (i < 0 || !state[i].in) rc = EINVAL;
 else if (detach) { take_away(i, 1); block_node(i, 0); }
 else if (gig_fds_under(target, NULL, 0)) rc = EBUSY;
 else {
  /* The kernel refuses and unmounts in one step; here a file opened in between shows after the rename. */
  CHECK(!rename(target, gig_stick[i].store));
  if (gig_fds_under(gig_stick[i].store, NULL, 0)) { CHECK(!rename(gig_stick[i].store, target)); rc = EBUSY; }
  else { state[i].in = 0; mounts_write(); block_node(i, 0); }
 }
 pthread_mutex_unlock(&lock);
 if (rc == EBUSY) COUNT(busy); else if (!rc && detach) COUNT(forced); else if (!rc) COUNT(clean);
 if (rc) { errno = rc; return -1; }
 return 0;
}
void gig_kernel_counts(struct gig_kernel_counts *out) {
 out->plugs = __atomic_load_n(&counts.plugs, __ATOMIC_RELAXED); out->pulls = __atomic_load_n(&counts.pulls, __ATOMIC_RELAXED);
 out->clean = __atomic_load_n(&counts.clean, __ATOMIC_RELAXED); out->busy = __atomic_load_n(&counts.busy, __ATOMIC_RELAXED);
 out->forced = __atomic_load_n(&counts.forced, __ATOMIC_RELAXED); out->eio = __atomic_load_n(&counts.eio, __ATOMIC_RELAXED);
 out->freads = __atomic_load_n(&counts.freads, __ATOMIC_RELAXED);
}

/* ---- file calls of the mods, wrapped at link time (--wrap) ---- */
static int is_dead(int fd) {
 if (!__atomic_load_n(&dead_sticks, __ATOMIC_ACQUIRE)) return 0;
 int saved = errno; char link[40], target[1100]; size_t n = strlen(dead_root);
 snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
 ssize_t got = readlink(link, target, sizeof target - 1);
 errno = saved;
 if (got <= (ssize_t)n || memcmp(target, dead_root, n)) return 0;
 COUNT(eio);
 return 1;
}
/* A stick answers late now and then, which is what lets the other threads in. */
static void latency(void) { if (!(gig_random() & 127u)) { int saved = errno; gig_nap(1); errno = saved; } }
ssize_t __real_read(int, void *, size_t); ssize_t __wrap_read(int, void *, size_t);
ssize_t __real_pread(int, void *, size_t, off_t); ssize_t __wrap_pread(int, void *, size_t, off_t);
ssize_t __real_pread64(int, void *, size_t, off64_t); ssize_t __wrap_pread64(int, void *, size_t, off64_t);
ssize_t __real_write(int, const void *, size_t); ssize_t __wrap_write(int, const void *, size_t);
size_t __real_fread(void *, size_t, size_t, FILE *); size_t __wrap_fread(void *, size_t, size_t, FILE *);
size_t __real_fwrite(const void *, size_t, size_t, FILE *); size_t __wrap_fwrite(const void *, size_t, size_t, FILE *);
int __wrap_fsync(int); int __wrap_fdatasync(int); void __wrap_sync(void);
ssize_t __wrap_read(int fd, void *p, size_t n) { if (is_dead(fd)) { errno = EIO; return -1; } return __real_read(fd, p, n); }
ssize_t __wrap_pread(int fd, void *p, size_t n, off_t at) { if (is_dead(fd)) { errno = EIO; return -1; } latency(); return __real_pread(fd, p, n, at); }
ssize_t __wrap_pread64(int fd, void *p, size_t n, off64_t at) { if (is_dead(fd)) { errno = EIO; return -1; } latency(); return __real_pread64(fd, p, n, at); }
ssize_t __wrap_write(int fd, const void *p, size_t n) { if (is_dead(fd)) { errno = EIO; return -1; } return __real_write(fd, p, n); }
static int stream_dead(FILE *f) {
 if (!is_dead(fileno(f))) return 0;
 f->_flags |= 0x20; /* glibc's error mark, which ferror() reads */
 errno = EIO; return 1;
}
size_t __wrap_fread(void *p, size_t a, size_t b, FILE *f) { COUNT(freads); if (stream_dead(f)) return 0; latency(); return __real_fread(p, a, b, f); }
size_t __wrap_fwrite(const void *p, size_t a, size_t b, FILE *f) { return stream_dead(f) ? 0 : __real_fwrite(p, a, b, f); }
/* The host's disk is not the stick: flushing it proves nothing and would hold up the whole machine. */
int __wrap_fsync(int fd) { if (is_dead(fd)) { errno = EIO; return -1; } gig_nap(1); return 0; }
int __wrap_fdatasync(int fd) { return __wrap_fsync(fd); }
void __wrap_sync(void) { gig_nap(1); }
