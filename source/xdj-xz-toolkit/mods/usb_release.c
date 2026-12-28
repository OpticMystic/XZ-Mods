/* SPDX-License-Identifier: MIT */
/* USB STOP with the mods running (usb_release.h). The core above the runtime marker runs on a PC. */
#ifdef open
#undef _FORTIFY_SOURCE
#define _FORTIFY_SOURCE 0
#endif
#define _GNU_SOURCE
#include "usb_release.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#ifndef MNT_DETACH
#define MNT_DETACH 2
#endif

int xz_ur_source_attached(const char *sysblock, const char *source) {
 if (!sysblock || !source || strncmp(source, "/dev/sd", 7)) return 1;
 const char *s = source + 7;
 while (*s >= 'a' && *s <= 'z') s++;
 if (s == source + 7) return 1;
 const char *part = s;
 while (*s >= '0' && *s <= '9') s++;
 if (*s) return 1;
 struct stat st;
 if (stat(sysblock, &st) || !S_ISDIR(st.st_mode)) return 1;
 char disk[32], node[512];
 size_t n = (size_t)(part - (source + 5));
 if (n >= sizeof disk) return 1;
 memcpy(disk, source + 5, n); disk[n] = 0;
 int len = s == part ? snprintf(node, sizeof node, "%s/%s", sysblock, disk) :
                       snprintf(node, sizeof node, "%s/%s/%s", sysblock, disk, source + 5);
 return len > 0 && (size_t)len < sizeof node && !stat(node, &st);
}
int xz_ur_all_pulled(const char *sysblock, const struct xz_ur_mount *mounts, int count) {
 for (int i = 0; i < count; i++) if (xz_ur_source_attached(sysblock, mounts[i].source)) return 0;
 return count >= 0;
}

int xz_ur_slot_of(const char *point) {
 static const char media[] = "/media/usb";
 if (!point || strncmp(point, media, sizeof media - 1)) return 0;
 const char *s = point + sizeof media - 1;
 if ((*s != '1' && *s != '2') || s[1] != '/' || !s[2]) return 0;
 int slot = *s - '0';
 for (s += 2; *s; s++) if (*s == '/') return 0;
 return slot;
}

int xz_ur_stick_of(const char *point, char stick[XZ_UR_POINT]) {
 int slot = xz_ur_slot_of(point);
 size_t n = slot ? strlen(point) : 0;
 while (n && point[n - 1] >= '0' && point[n - 1] <= '9') n--;
 if (!n || n >= XZ_UR_POINT || point[n - 1] == '/') { stick[0] = 0; return 0; }
 memcpy(stick, point, n);
 stick[n] = 0;
 return slot;
}

int xz_ur_under(const char *path, const char *mount) {
 if (!path || !mount || !*mount) return 0;
 size_t n = strlen(mount);
 while (n > 1 && mount[n - 1] == '/') n--;
 return !strncmp(path, mount, n) && (path[n] == 0 || path[n] == '/');
}

int xz_ur_loop_index(const char *source) {
 static const char loop[] = "/dev/loop";
 if (!source || strncmp(source, loop, sizeof loop - 1)) return -1;
 const char *s = source + sizeof loop - 1;
 if (!*s) return -1;
 int value = 0;
 for (; *s; s++) {
  if (*s < '0' || *s > '9' || value > 255) return -1;
  value = value * 10 + (*s - '0');
 }
 return value;
}

static void copy_field(char *out, size_t cap, const char *in) { snprintf(out, cap, "%s", in); }

int xz_ur_parse_mounts(const char *text, size_t length, int slot, struct xz_ur_mount *out, int cap) {
 if (!text || !out || cap <= 0) return 0;
 int count = 0;
 size_t at = 0;
 while (at < length && count < cap) {
  const char *end = memchr(text + at, '\n', length - at);
  if (!end) break; /* a cut-off last line is not a record */
  size_t n = (size_t)(end - (text + at));
  char line[1024];
  if (n >= sizeof line) { at += n + 1; continue; }
  memcpy(line, text + at, n);
  line[n] = 0;
  at += n + 1;
  char *field[32], *save = NULL;
  int fields = 0, sep = -1;
  for (char *t = strtok_r(line, " \t", &save); t && fields < 32; t = strtok_r(NULL, " \t", &save)) {
   if (!strcmp(t, "-") && sep < 0) sep = fields;
   field[fields++] = t;
  }
  struct xz_ur_mount m;
  memset(&m, 0, sizeof m);
  const char *point, *source;
  if (sep >= 6 && fields >= sep + 3) { /* mountinfo: id parent maj:min root point options ... - type source */
   char *e = NULL;
   m.id = strtoul(field[0], &e, 10);
   if (!e || *e) continue;
   /* maj:min by hand: sscanf binds to __isoc99_sscanf (GLIBC_2.7), above the player's GLIBC_2.4 floor. */
   char *colon = NULL;
   unsigned long major = strtoul(field[2], &colon, 10), minor = 0;
   if (colon && *colon == ':') {
    char *rest = NULL;
    minor = strtoul(colon + 1, &rest, 10);
    if (rest && !*rest) { m.major = (unsigned)major; m.minor = (unsigned)minor; }
   }
   point = field[4]; source = field[sep + 2];
  } else if (fields >= 4 && sep < 0) { /* /proc/mounts: source point type options */
   point = field[1]; source = field[0];
  } else continue;
  if (slot && xz_ur_slot_of(point) != slot) continue;
  if (strlen(point) >= sizeof m.point) continue;
  copy_field(m.point, sizeof m.point, point);
  copy_field(m.source, sizeof m.source, source);
  out[count++] = m;
 }
 return count;
}

void xz_ur_hide_add(struct xz_ur_hidden_set *set, const struct xz_ur_mount *mounts, int count, uint32_t now) {
 if (!set || !mounts) return;
 for (int i = 0; i < count; i++) {
  int slot = -1;
  for (int k = 0; k < XZ_UR_MOUNTS; k++)
   if (set->entry[k].used && !strcmp(set->entry[k].mount.point, mounts[i].point)) { slot = k; break; }
  for (int k = 0; slot < 0 && k < XZ_UR_MOUNTS; k++)
   if (!set->entry[k].used || now - set->entry[k].at_ms > XZ_UR_HIDE_MS) slot = k;
  if (slot < 0) return;
  set->entry[slot].mount = mounts[i];
  set->entry[slot].at_ms = now;
  set->entry[slot].used = 1;
 }
}

void xz_ur_hide_clear(struct xz_ur_hidden_set *set, const char *point) {
 if (!set || !point) return;
 for (int k = 0; k < XZ_UR_MOUNTS; k++)
  if (set->entry[k].used && !strcmp(set->entry[k].mount.point, point)) set->entry[k].used = 0;
}

int xz_ur_hidden(const struct xz_ur_hidden_set *set, uint32_t now, const char *point, unsigned long id,
                 unsigned major, unsigned minor) {
 if (!set || !point) return 0;
 for (int k = 0; k < XZ_UR_MOUNTS; k++) {
  const struct xz_ur_hide *h = &set->entry[k];
  if (!h->used || now - h->at_ms > XZ_UR_HIDE_MS || strcmp(h->mount.point, point)) continue;
  /* A mount id of 0 or 1 is a /proc/mounts fallback, not an identity. */
  if (h->mount.id > 1 && id > 1 && h->mount.id != id) continue;
  if ((h->mount.major || h->mount.minor) && (major || minor) && (h->mount.major != major || h->mount.minor != minor)) continue;
  return 1;
 }
 return 0;
}

/* ---- holders that let go on their own threads ---- */
int xz_ur_board_add(struct xz_ur_board *b, const char *name, xz_ur_ask ask, void *ctx) {
 if (!b || !ask) return -1;
 int cur = __atomic_load_n(&b->holders, __ATOMIC_RELAXED);
 if (cur >= XZ_UR_HOLDERS) return -1;
 b->holder[cur] = (struct xz_ur_holder){name ? name : "holder", ask, ctx};
 __atomic_store_n(&b->holders, cur + 1, __ATOMIC_RELEASE);
 return cur;
}

uint32_t xz_ur_board_ask(struct xz_ur_board *b, int slot, uint32_t now) {
 char port[XZ_UR_POINT];
 snprintf(port, sizeof port, "/media/usb%d/", slot);
 return xz_ur_board_ask_stick(b, slot, XZ_UR_PART_PORT, port, now);
}
uint32_t xz_ur_board_ask_stick(struct xz_ur_board *b, int slot, enum xz_ur_part part, const char *stick, uint32_t now) {
 if (!b || (slot != 1 && slot != 2)) return 0;
 b->part = part;
 snprintf(b->stick, sizeof b->stick, "%s", stick);
 struct xz_ur_asked *a = &b->slot[slot - 1];
 uint32_t stop = ++b->serial;
 if (!stop) stop = ++b->serial;
 /* The new stop is published before anyone is asked: an answer can come before ask() returns its count, and the
    count added afterwards nets it out. An answer to the older stop no longer matches and is dropped. */
 for (int h = 0; h < XZ_UR_HOLDERS; h++) {
  __atomic_store_n(&a->waiting[h], 0, __ATOMIC_RELAXED);
  __atomic_store_n(&a->asked[h], 0, __ATOMIC_RELAXED);
 }
 __atomic_store_n(&a->at_ms, now, __ATOMIC_RELAXED);
 __atomic_store_n(&a->stop, stop, __ATOMIC_RELEASE);
 int holders = __atomic_load_n(&b->holders, __ATOMIC_ACQUIRE);
 for (int h = 0; h < holders; h++) {
  unsigned n = b->holder[h].ask(b->holder[h].ctx, slot, stop);
  __atomic_store_n(&a->asked[h], n, __ATOMIC_RELEASE);
  __atomic_add_fetch(&a->waiting[h], (int)n, __ATOMIC_ACQ_REL);
 }
 b->pulled = 0;
 return stop;
}

void xz_ur_board_answer(struct xz_ur_board *b, int holder, int slot, uint32_t stop) {
 if (!b || holder < 0 || holder >= XZ_UR_HOLDERS || (slot != 1 && slot != 2)) return;
 struct xz_ur_asked *a = &b->slot[slot - 1];
 if (__atomic_load_n(&a->stop, __ATOMIC_ACQUIRE) != stop) return;
 __atomic_sub_fetch(&a->waiting[holder], 1, __ATOMIC_ACQ_REL);
}

int xz_ur_board_waiting(const struct xz_ur_board *b, int slot, int holder) {
 if (!b || holder < 0 || holder >= XZ_UR_HOLDERS || (slot != 1 && slot != 2)) return 0;
 int n = __atomic_load_n(&b->slot[slot - 1].waiting[holder], __ATOMIC_ACQUIRE);
 return n > 0 ? n : 0;
}

/* ---- the unmount policy ---- */
static void say(const struct xz_ur_env *e, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void say(const struct xz_ur_env *e, const char *format, ...) {
 char line[320];
 va_list args;
 va_start(args, format);
 vsnprintf(line, sizeof line, format, args);
 va_end(args);
 e->log(e->ctx, line);
}

int xz_ur_board_settle(const struct xz_ur_board *b, const struct xz_ur_env *e, int slot) {
 if (!b || !e || (slot != 1 && slot != 2) || !__atomic_load_n(&b->slot[slot - 1].stop, __ATOMIC_ACQUIRE)) return 0;
 const struct xz_ur_asked *a = &b->slot[slot - 1];
 for (;;) {
  int waiting = 0, holders = __atomic_load_n(&b->holders, __ATOMIC_ACQUIRE);
  for (int h = 0; h < holders; h++) waiting += xz_ur_board_waiting(b, slot, h) > 0;
  uint32_t spent = e->now_ms(e->ctx) - __atomic_load_n(&a->at_ms, __ATOMIC_RELAXED);
  if (!waiting || spent >= XZ_UR_ANSWER_MS) {
   for (int h = 0; h < holders; h++) {
    int left = xz_ur_board_waiting(b, slot, h);
    unsigned asked = __atomic_load_n(&a->asked[h], __ATOMIC_ACQUIRE);
    if (left)
     say(e, "USB_RELEASE: slot %d: %s: %d of %u part(s) did not let go within %u ms; the unmount goes on", slot,
         b->holder[h].name, left, asked, XZ_UR_ANSWER_MS);
    else
     say(e, "USB_RELEASE: slot %d: %s: %u part(s) answered, %lu ms after the stop began", slot, b->holder[h].name,
         asked, (unsigned long)spent);
   }
   return waiting;
  }
  e->sleep_ms(e->ctx, XZ_UR_ANSWER_STEP_MS);
 }
}
static int ours(const struct xz_ur_stop *s, const char *point) {
 for (int i = 0; i < s->count; i++) if (!strcmp(s->ours[i], point)) return 1;
 return 0;
}
/* A place this stop unmounted is mounted again: the stop is over and a stick was plugged in since. */
static int came_back(const struct xz_ur_stop *s, const struct xz_ur_env *e, int slot) {
 struct xz_ur_mount m[XZ_UR_MOUNTS];
 int n = s->count ? e->mounts(e->ctx, slot, m, XZ_UR_MOUNTS) : 0;
 for (int i = 0; i < n; i++) if (ours(s, m[i].point)) return 1;
 return 0;
}
static void mark(struct xz_ur_stop *s, const struct xz_ur_env *e, const char *point) {
 if (!ours(s, point) && s->count < XZ_UR_MOUNTS) snprintf(s->ours[s->count++], XZ_UR_POINT, "%s", point);
 e->gone(e->ctx, point);
}
/* One partition: plain unmount, retried while busy until the request's deadline. */
static int unmount_one(struct xz_ur_stop *s, const struct xz_ur_env *e, const char *point, uint32_t start, uint32_t deadline) {
 unsigned attempts = 0;
 int first = 1;
 for (;;) {
  int rc = e->umount2(e->ctx, point, 0);
  attempts++;
  if (!rc) {
   mark(s, e, point);
   say(e, "USB_RELEASE: unmounted %s attempts=%u after_ms=%lu", point, attempts, (unsigned long)(e->now_ms(e->ctx) - start));
   return 0;
  }
  if (rc == -EINVAL || rc == -ENOENT) { /* not (or no longer) a mount: nothing of it is left to write */
   mark(s, e, point);
   say(e, "USB_RELEASE: %s is not mounted (errno %d)", point, -rc);
   return 0;
  }
  if (rc != -EBUSY) {
   say(e, "USB_RELEASE: unmount of %s refused, errno %d", point, -rc);
   return rc;
  }
  if (first) {
   first = 0;
   int loops = e->release_loops(e->ctx, point);
   if (loops > 0) { say(e, "USB_RELEASE: %s: released %d loop device(s) backed by it", point, loops); continue; }
   e->holders(e->ctx, point);
  }
  if ((int32_t)(e->now_ms(e->ctx) - deadline) >= 0) {
   e->holders(e->ctx, point);
   say(e, "USB_RELEASE: %s still busy after %u attempts, %lu ms; stock decides next", point, attempts,
       (unsigned long)(e->now_ms(e->ctx) - start));
   return -EBUSY;
  }
  e->sleep_ms(e->ctx, XZ_UR_STEP_MS);
 }
}

int xz_ur_unmount(struct xz_ur_wrapper *w, const struct xz_ur_env *e, const char *target, int flags) {
 int slot = target ? xz_ur_slot_of(target) : 0;
 if (!w || !slot) return e->umount2(e->ctx, target, flags);
 struct xz_ur_stop *s = &w->stop[slot - 1];
 struct xz_ur_mount m[XZ_UR_MOUNTS];
 int n = e->mounts(e->ctx, slot, m, XZ_UR_MOUNTS);
 uint32_t now = e->now_ms(e->ctx);
 /* Requests of one stop come together (stock's lazy one after ten seconds); a plain request for a stick that came
    back under the same name or a new stick inserted after a clean stop is the next USB STOP. */
 if (!s->active || now - s->at_ms > XZ_UR_HIDE_MS ||
     (!(flags & MNT_DETACH) && (came_back(s, e, slot) || (s->clean && n > 0)))) {
  memset(s, 0, sizeof *s);
  s->active = 1; s->at_ms = now; s->clean = 1;
  e->begin(e->ctx, slot);
  n = e->mounts(e->ctx, slot, m, XZ_UR_MOUNTS);
 }
 /* DECK 3/4 and the stem streams let go on their own threads: give them up to XZ_UR_ANSWER_MS, once per stop. */
 if (!s->settled) {
  s->settled = 1;
  if (e->settle) { e->settle(e->ctx, slot); now = e->now_ms(e->ctx); n = e->mounts(e->ctx, slot, m, XZ_UR_MOUNTS); } /* the busy retry still gets its full time */
 }
 if (flags & MNT_DETACH) {
  if (ours(s, target)) return 0;
  int loops = e->release_loops(e->ctx, target);
  e->sync(e->ctx);
  int rc = e->umount2(e->ctx, target, flags);
  say(e, "USB_RELEASE: lazy unmount of %s: result %d, loops released %d", target, rc, loops);
  if (!rc) {
   mark(s, e, target);
   int left = e->mounts(e->ctx, slot, m, XZ_UR_MOUNTS);
   s->clean = left == 0;
  }
  return rc;
 }
 if (ours(s, target)) return s->clean ? 0 : -EBUSY;
 /* Every partition of the slot, the requested one last: stock reports the stick stopped on the first success. */
 if (n < 0) n = 0;
 e->sync(e->ctx);
 uint32_t deadline = now + XZ_UR_RETRY_MS;
 int failed = 0;
 for (int i = 0; i < n; i++) {
  if (!strcmp(m[i].point, target) || ours(s, m[i].point)) continue;
  if (unmount_one(s, e, m[i].point, now, deadline)) failed = 1;
 }
 int rc = unmount_one(s, e, target, now, deadline);
 int left = e->mounts(e->ctx, slot, m, XZ_UR_MOUNTS);
 s->clean = left == 0 || (left < 0 && !failed && !rc);
 if (rc) return rc;
 if (!s->clean) say(e, "USB_RELEASE: %s unmounted but %d other partition(s) of the stick are still mounted", target, left);
 return s->clean ? 0 : -EBUSY;
}

int xz_ur_eject(const struct xz_ur_env *e, int slot, const char *stick, xz_ur_notice notice) {
 struct xz_ur_stop s;
 struct xz_ur_mount m[XZ_UR_MOUNTS];
 memset(&s, 0, sizeof s);
 if (e->settle) e->settle(e->ctx, slot);
 int n = e->mounts(e->ctx, slot, m, XZ_UR_MOUNTS), found = 0, failed = 0;
 e->sync(e->ctx);
 uint32_t start = e->now_ms(e->ctx);
 for (int i = 0; i < n; i++) {
  if (!xz_usb_on_stick(m[i].point, stick)) continue;
  found++;
  if (unmount_one(&s, e, m[i].point, start, start + XZ_UR_RETRY_MS)) { failed = 1; continue; }
  /* Stock did not choose this partition, so its notice only takes it off the list (usb_stock.h). Left there, stock
     could choose it after it is gone. */
  char text[XZ_UR_POINT + 8];
  snprintf(text, sizeof text, "umount %s", m[i].point);
  if (notice(e->ctx, slot, text)) say(e, "USB_RELEASE: %s: stock's mount list was not told", m[i].point);
 }
 say(e, "USB_RELEASE: eject of %s: %d partition(s), %s", stick, found, !found ? "not mounted" : failed ? "still in use" : "safe to remove");
 return !found ? -ENOENT : failed ? -EBUSY : 0;
}

#ifndef XZ_USB_RELEASE_NO_RUNTIME
/* ---- inside the player ---- */
#include "runtime.h"
#include "xz_mutex.h"
#include "clock_compat.h"
#include "xz_thread.h"
#include <dirent.h>
#include <fcntl.h>
#include <linux/loop.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

extern void xz_shell_runtime_usb_stopping(int slot) __attribute__((weak));
extern void xz_oc_index_cache_invalidate(const char *prefix) __attribute__((weak));
extern void xz_shell_runtime_usb_pulled(int slot, int due) __attribute__((weak));

static pthread_mutex_t hide_lock = XZ_MUTEX_INITIALIZER;
static struct xz_ur_hidden_set hidden_set;
static pthread_mutex_t wrap_lock = XZ_MUTEX_INITIALIZER;
static struct xz_ur_wrapper wrapper;
static struct xz_usb_release_counts totals;

static uint32_t mono_ms(void) {
 struct timespec t;
 if (xz_clock_gettime_compat(CLOCK_MONOTONIC, &t)) return 0;
 return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static void count(uint32_t *field) { __atomic_add_fetch(field, 1, __ATOMIC_RELAXED); }
static int read_text(const char *path, char *buffer, size_t cap) {
 int fd = open(path, O_RDONLY | O_CLOEXEC);
 if (fd < 0) return -1;
 size_t used = 0;
 while (used + 1 < cap) {
  ssize_t n = read(fd, buffer + used, cap - 1 - used);
  if (n < 0 && errno == EINTR) continue;
  if (n <= 0) break;
  used += (size_t)n;
 }
 close(fd);
 buffer[used] = 0;
 return (int)used;
}
/* /proc/self/mountinfo, or /proc/mounts where a kernel shows an empty mountinfo. */
static int mounts_now(int slot, struct xz_ur_mount *out, int cap) {
 enum { TEXT_CAP = 32768 };
 char *text = malloc(TEXT_CAP);
 if (!text) return -1;
 int n = read_text("/proc/self/mountinfo", text, TEXT_CAP);
 if (n > 0 && strstr(text, " - ")) {
  int rc = xz_ur_parse_mounts(text, (size_t)n, slot, out, cap);
  free(text);
  return rc;
 }
 n = read_text("/proc/mounts", text, TEXT_CAP);
 int rc = n < 0 ? -1 : xz_ur_parse_mounts(text, (size_t)n, slot, out, cap);
 free(text);
 return rc;
}
static void log_line(void *ctx, const char *line) { (void)ctx; xz_log(line); }
static int raw_umount2(void *ctx, const char *target, int flags) {
 (void)ctx;
 return syscall(SYS_umount2, target, flags) ? -errno : 0;
}
static int env_mounts(void *ctx, int slot, struct xz_ur_mount *out, int cap) { (void)ctx; return mounts_now(slot, out, cap); }
static uint32_t env_now(void *ctx) { (void)ctx; return mono_ms(); }
static void env_sleep(void *ctx, unsigned ms) {
 (void)ctx;
 struct timespec t = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
 while (nanosleep(&t, &t) && errno == EINTR) {}
}
static void env_sync(void *ctx) { (void)ctx; sync(); }
/* The file a loop device reads, from sysfs or (a loop-AES driver without the sysfs node) its status. */
static int loop_backing(int index, char *out, size_t cap) {
 char path[64];
 snprintf(path, sizeof path, "/sys/block/loop%d/loop/backing_file", index);
 int n = read_text(path, out, cap);
 if (n > 0) { out[strcspn(out, "\n")] = 0; return 0; }
 snprintf(path, sizeof path, "/dev/loop%d", index);
 int fd = open(path, O_RDONLY | O_CLOEXEC);
 if (fd < 0) return -1;
 struct loop_info64 info;
 memset(&info, 0, sizeof info);
 int rc = ioctl(fd, LOOP_GET_STATUS64, &info);
 close(fd);
 if (rc) return -1;
 info.lo_file_name[sizeof info.lo_file_name - 1] = 0;
 snprintf(out, cap, "%s", (const char *)info.lo_file_name);
 return 0;
}
/* A loop device whose file lies on the stick cannot outlive it: unmount what is mounted from it (never by
   force) and unbind it. The stock decryptor's /mnt/iso of autoexec.bin is the one met in practice. */
static int env_release_loops(void *ctx, const char *point) {
 (void)ctx;
 int released = 0;
 for (int k = 0; k < 16; k++) {
  char backing[512];
  if (loop_backing(k, backing, sizeof backing) || !xz_ur_under(backing, point)) continue;
  struct xz_ur_mount all[32];
  int n = mounts_now(0, all, 32), stuck = 0;
  for (int i = 0; i < n; i++) {
   if (xz_ur_loop_index(all[i].source) != k) continue;
   int rc = raw_umount2(NULL, all[i].point, 0);
   char line[320];
   snprintf(line, sizeof line, "USB_RELEASE: loop%d (%.120s) mounted at %.100s: unmount %.40s", k, backing, all[i].point,
            rc ? strerror(-rc) : "ok");
   xz_log(line);
   if (rc) stuck = 1;
  }
  if (stuck) continue;
  char device[32];
  snprintf(device, sizeof device, "/dev/loop%d", k);
  int fd = open(device, O_RDONLY | O_CLOEXEC);
  int rc = fd < 0 || ioctl(fd, LOOP_CLR_FD, 0) ? -errno : 0;
  if (fd >= 0) close(fd);
  char line[320];
  snprintf(line, sizeof line, "USB_RELEASE: loop%d (%.200s) unbound: %.60s", k, backing, rc ? strerror(-rc) : "ok");
  xz_log(line);
  if (!rc) { released++; count(&totals.loops); }
 }
 return released;
}
/* What of the player still names the stick: its descriptors (never its memory map, which is large). */
static void env_holders(void *ctx, const char *point) {
 (void)ctx;
 DIR *dir = opendir("/proc/self/fd");
 if (!dir) return;
 int shown = 0, total = 0;
 struct dirent *entry;
 while ((entry = readdir(dir))) {
  char link[300], target[512];
  if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
  snprintf(link, sizeof link, "/proc/self/fd/%s", entry->d_name);
  ssize_t n = readlink(link, target, sizeof target - 1);
  if (n <= 0) continue;
  target[n] = 0;
  if (!xz_ur_under(target, point)) continue;
  total++;
  if (shown++ < 12) {
   char line[640];
   snprintf(line, sizeof line, "USB_RELEASE: held by the player: fd %.16s -> %.500s", entry->d_name, target);
   xz_log(line);
  }
 }
 closedir(dir);
 char line[320];
 snprintf(line, sizeof line, "USB_RELEASE: %s: %d player descriptor(s) on it", point, total);
 xz_log(line);
}
static void env_begin(void *ctx, int slot) { (void)ctx; xz_usb_release_begin(slot); }
static void env_gone(void *ctx, const char *point) {
 (void)ctx;
 pthread_mutex_lock(&hide_lock);
 xz_ur_hide_clear(&hidden_set, point);
 pthread_mutex_unlock(&hide_lock);
 count(&totals.unmounted);
}
/* DECK 3/4 and the stem streams (usb_release.h, holders). Registered at start-up under board_lock; a stop asks
   them under it too. Answers are atomics only: they come from the holders' worker threads. */
static pthread_mutex_t board_lock = XZ_MUTEX_INITIALIZER;
static struct xz_ur_board board;
static void env_settle(void *ctx, int slot) { xz_ur_board_settle(&board, ctx, slot); }
/* The kernel queues each write as one record; stock reads one record at a time (fs/proc/udev_usb.c). O_CREAT is never
   given: only the kernel's own node takes a notice. */
static int env_notice(void *ctx, int slot, const char *text) {
 (void)ctx;
 char path[32];
 snprintf(path, sizeof path, "/proc/udev_usb%d", slot);
 int fd = open(path, O_WRONLY | O_CLOEXEC);
 if (fd < 0) return -errno;
 size_t n = strlen(text);
 ssize_t wrote = write(fd, text, n);
 int rc = wrote == (ssize_t)n ? 0 : wrote < 0 ? -errno : -EIO;
 close(fd);
 return rc;
}
static const struct xz_ur_env player_env = {(void *)&player_env, raw_umount2, env_mounts, env_now, env_sleep, env_sync,
                                            env_release_loops, env_holders, log_line, env_begin, env_gone, env_settle};

/* Background detached-mount reaper: when a stick is pulled without USB STOP, udev's single umount fails with EBUSY
   if rbp, mount.exfat-fuse or Deck 3/4 still had a descriptor open, leaving dead VFS/FUSE mounts forever. After
   holders settle, reap only mounts whose /sys/block device is detached so newly inserted sticks are untouched. */
struct reap_job { int slot, from_stock; char stick[XZ_UR_POINT]; };
static pthread_mutex_t reap_lock = XZ_MUTEX_INITIALIZER;
static struct reap_job reap_jobs[16], reap_active;
static unsigned reap_head, reap_count;
static int reap_running, reap_active_valid;

static void reap_one_job(const struct reap_job *job) {
 xz_ur_board_settle(&board, &player_env, job->slot);
 struct xz_ur_mount m[XZ_UR_MOUNTS];
 int n = mounts_now(job->slot, m, XZ_UR_MOUNTS);
 for (int i = 0; i < n; i++) {
  if (job->stick[0] && !xz_usb_on_stick(m[i].point, job->stick)) continue;
  if (xz_ur_source_attached("/sys/block", m[i].source)) continue;
  env_release_loops(NULL, m[i].point);
  uint32_t start = mono_ms();
  int rc = -EBUSY, lazy = 0;
  for (;;) {
   if (xz_ur_source_attached("/sys/block", m[i].source)) { rc = -EBUSY; break; }
   rc = raw_umount2(NULL, m[i].point, 0);
   if (!rc || rc != -EBUSY || (int32_t)(mono_ms() - (start + 600u)) >= 0) break;
   env_sleep(NULL, XZ_UR_STEP_MS);
  }
  if (rc == -EBUSY && !xz_ur_source_attached("/sys/block", m[i].source)) {
   rc = raw_umount2(NULL, m[i].point, MNT_DETACH);
   if (!rc) { lazy = 1; count(&totals.detached); }
  }
  if (!rc) {
   env_gone(NULL, m[i].point);
   pthread_mutex_lock(&reap_lock);
   int from_stock = reap_active_valid ? reap_active.from_stock : job->from_stock;
   pthread_mutex_unlock(&reap_lock);
   if (!from_stock) {
    char text[XZ_UR_POINT + 8];
    snprintf(text, sizeof text, "umount %s", m[i].point);
    (void)env_notice(NULL, job->slot, text);
   }
   char line[256];
   snprintf(line, sizeof line, "USB_RELEASE: reaped dead mount %.160s (%s)", m[i].point, lazy ? "lazy" : "clean");
   xz_log(line);
  }
 }
}

static void *reap_worker(void *unused) {
 (void)unused;
 for (;;) {
  pthread_mutex_lock(&reap_lock);
  reap_active_valid = 0;
  if (!reap_count) {
   reap_running = 0;
   pthread_mutex_unlock(&reap_lock);
   return NULL;
  }
  struct reap_job job = reap_jobs[reap_head];
  reap_head = (reap_head + 1u) % 16u;
  reap_count--;
  reap_active = job;
  reap_active_valid = 1;
  pthread_mutex_unlock(&reap_lock);
  reap_one_job(&job);
 }
}

static void reap_enqueue(int slot, const char *stick, int from_stock) {
#ifdef open
 (void)slot; (void)stick; (void)from_stock;
 return;
#else
 const char *want = stick ? stick : "";
 pthread_mutex_lock(&reap_lock);
 if (reap_active_valid && reap_active.slot == slot && !strcmp(reap_active.stick, want)) {
  if (from_stock) reap_active.from_stock = 1;
  pthread_mutex_unlock(&reap_lock);
  return;
 }
 for (unsigned k = 0; k < reap_count; k++) {
  struct reap_job *existing = &reap_jobs[(reap_head + k) % 16u];
  if (existing->slot == slot && !strcmp(existing->stick, want)) {
   if (from_stock) existing->from_stock = 1;
   pthread_mutex_unlock(&reap_lock);
   return;
  }
 }
 if (reap_count < 16u) {
  struct reap_job *dst = &reap_jobs[(reap_head + reap_count++) % 16u];
  dst->slot = slot;
  dst->from_stock = from_stock;
  snprintf(dst->stick, sizeof dst->stick, "%s", stick ? stick : "");
 }
 int need_thread = !reap_running && reap_count > 0;
 if (need_thread) reap_running = 1;
 pthread_mutex_unlock(&reap_lock);
 if (need_thread) {
  pthread_t t;
  if (!XZ_THREAD_CREATE(&t, reap_worker, NULL)) pthread_detach(t);
  else {
   pthread_mutex_lock(&reap_lock);
   reap_running = 0;
   pthread_mutex_unlock(&reap_lock);
  }
 }
#endif
}

int xz_usb_release_holder(const char *name, xz_ur_ask ask, void *ctx) {
 pthread_mutex_lock(&board_lock);
 int id = xz_ur_board_add(&board, name, ask, ctx);
 pthread_mutex_unlock(&board_lock);
 return id;
}
void xz_usb_release_answer(int holder, int slot, uint32_t stop) { xz_ur_board_answer(&board, holder, slot, stop); }

void xz_usb_release_begin(int slot) {
 if (slot != 1 && slot != 2) return;
 struct xz_ur_mount m[XZ_UR_MOUNTS];
 int n = mounts_now(slot, m, XZ_UR_MOUNTS), pulled = xz_ur_all_pulled("/sys/block", m, n);
 if (n < 0) n = 0;
 uint32_t now = mono_ms();
 pthread_mutex_lock(&hide_lock);
 /* The same stop seen again (stock's stop and then its unmount both begin it): every mount is hidden already. */
 int seen = n > 0;
 for (int i = 0; i < n && seen; i++) seen = xz_ur_hidden(&hidden_set, now, m[i].point, m[i].id, m[i].major, m[i].minor);
 xz_ur_hide_add(&hidden_set, m, n, now);
 pthread_mutex_unlock(&hide_lock);
 count(&totals.begun);
 char line[160];
 snprintf(line, sizeof line, "USB_RELEASE: %s on slot %d: %d partition(s) hidden from the mods",
          pulled ? "every stick pulled" : "USB STOP", slot, n);
 xz_log(line);
 if (xz_shell_runtime_usb_pulled) xz_shell_runtime_usb_pulled(slot, 0); /* every stick of the port goes: none takes over */
 if (xz_shell_runtime_usb_stopping) xz_shell_runtime_usb_stopping(slot);
 if (xz_oc_index_cache_invalidate) xz_oc_index_cache_invalidate(slot == 1 ? "/media/usb1/" : "/media/usb2/");
 /* DECK 3/4 and the stem streams let go of the slot on their own threads; the unmount waits for their answers. A
    pulled stick may have no mount left to compare: it is asked again unless asked moments ago. */
 pthread_mutex_lock(&board_lock);
 int recent = !n && board.slot[slot - 1].stop && now - board.slot[slot - 1].at_ms < 2000u;
 if (!seen && !recent) { board.pulled = pulled; xz_ur_board_ask(&board, slot, now); }
 pthread_mutex_unlock(&board_lock);
 for (int i = 0; i < n; i++) {
  if (!xz_ur_source_attached("/sys/block", m[i].source)) { reap_enqueue(slot, "", 1); break; }
 }
}

enum xz_ur_part xz_usb_release_part(int slot, char out[XZ_UR_POINT]) {
 (void)slot; /* board_lock is held by the asking thread, this one */
 snprintf(out, XZ_UR_POINT, "%s", board.stick);
 return board.part;
}

int xz_usb_release_pulled(void) { return board.pulled; } /* as above */

/* The mounts of one stick now, hidden from the mods. */
static int hide_stick(int slot, const char *stick) {
 struct xz_ur_mount m[XZ_UR_MOUNTS];
 int n = mounts_now(slot, m, XZ_UR_MOUNTS), kept = 0;
 for (int i = 0; i < n; i++) if (xz_usb_on_stick(m[i].point, stick)) m[kept++] = m[i];
 uint32_t now = mono_ms();
 pthread_mutex_lock(&hide_lock);
 xz_ur_hide_add(&hidden_set, m, kept, now);
 pthread_mutex_unlock(&hide_lock);
 return kept;
}
static int stick_mounted(int slot, const char *stick) {
 struct xz_ur_mount m[XZ_UR_MOUNTS];
 int n = mounts_now(slot, m, XZ_UR_MOUNTS);
 for (int i = 0; i < n; i++) if (xz_usb_on_stick(m[i].point, stick) && xz_ur_source_attached("/sys/block", m[i].source)) return 1;
 return n < 0; /* unreadable: not seen gone */
}
static void ask_stick(int slot, enum xz_ur_part part, int pulled, const char *stick) {
 if (xz_shell_runtime_usb_stopping) xz_shell_runtime_usb_stopping(slot);
 pthread_mutex_lock(&board_lock);
 board.pulled = pulled;
 xz_ur_board_ask_stick(&board, slot, part, stick, mono_ms());
 pthread_mutex_unlock(&board_lock);
}

int xz_usb_release_mounted(const char *point) {
 struct xz_ur_mount m[XZ_UR_MOUNTS];
 int slot = xz_ur_slot_of(point), n = slot ? mounts_now(slot, m, XZ_UR_MOUNTS) : 0, found = 0;
 pthread_mutex_lock(&hide_lock);
 for (int i = 0; i < n; i++)
  if (!strcmp(m[i].point, point))
   found = xz_ur_source_attached("/sys/block", m[i].source) &&
           !xz_ur_hidden(&hidden_set, mono_ms(), point, m[i].id, m[i].major, m[i].minor);
 pthread_mutex_unlock(&hide_lock);
 return found;
}

/* Pulls reported lately, under hide_lock. Both reporters see the same pull a moment apart: the second one has nothing to
   add, except when stock upgrades an earlier non-stock report so tracklist_runtime lets go without double-writing umount.
   A stick that was mounted again since (xz_usb_release_hidden) can be pulled again: that is another pull. */
static struct { char stick[XZ_UR_POINT]; uint32_t at_ms; int from_stock; } last[4];
static unsigned next;
void xz_usb_release_stick_gone(int slot, const char *mount, int from_stock) {
 char stick[XZ_UR_POINT];
 if (xz_ur_stick_of(mount, stick) != slot) {
  if (from_stock) xz_usb_release_begin(slot); /* stock let go of a stick it cannot name: the port, as before */
  return;
 }
 if (!from_stock && stick_mounted(slot, stick)) return;
 if (from_stock && xz_shell_runtime_usb_pulled) xz_shell_runtime_usb_pulled(slot, 1);
 uint32_t now = mono_ms();
 pthread_mutex_lock(&hide_lock);
 int seen = 0, upgraded = 0;
 for (int i = 0; i < 4; i++) {
  if (!strcmp(last[i].stick, stick) && now - last[i].at_ms < 5000u) {
   seen = 1;
   if (from_stock && !last[i].from_stock) {
    last[i].from_stock = 1;
    last[i].at_ms = now;
    upgraded = 1;
   }
  }
 }
 if (!seen) {
  snprintf(last[next].stick, XZ_UR_POINT, "%s", stick);
  last[next].at_ms = now;
  last[next].from_stock = !!from_stock;
  next = (next + 1u) % 4u;
 }
 pthread_mutex_unlock(&hide_lock);
 if (seen && !upgraded) return;
 if (upgraded) {
  reap_enqueue(slot, stick, 1);
  (void)hide_stick(slot, stick);
  char line[320];
  snprintf(line, sizeof line, "USB_RELEASE: %s pull upgraded to stock owner on USB %d", stick, slot);
  xz_log(line);
  ask_stick(slot, XZ_UR_PART_STICK, 1, stick);
  return;
 }
 int hidden = hide_stick(slot, stick);
 count(&totals.begun);
 char line[320];
 snprintf(line, sizeof line, "USB_RELEASE: %s was pulled%s; %d dead mount(s) hidden; other sticks on USB %d stay", stick,
          from_stock ? " (the stock player worked from it)" : "", hidden, slot);
 xz_log(line);
 ask_stick(slot, from_stock ? XZ_UR_PART_STICK : XZ_UR_PART_OTHER, 1, stick);
 reap_enqueue(slot, stick, from_stock);
}

int xz_usb_release_eject(const char *mount) {
 char stick[XZ_UR_POINT];
 int slot = xz_ur_stick_of(mount, stick);
 if (!slot) return -EINVAL;
 if (!hide_stick(slot, stick)) return -ENOENT;
 count(&totals.begun);
 ask_stick(slot, XZ_UR_PART_OTHER, 0, stick);
 int rc = xz_ur_eject(&player_env, slot, stick, env_notice);
 if (rc) { /* what is still mounted is shown again */
  struct xz_ur_mount m[XZ_UR_MOUNTS];
  int n = mounts_now(slot, m, XZ_UR_MOUNTS);
  pthread_mutex_lock(&hide_lock);
  for (int i = 0; i < n; i++) if (xz_usb_on_stick(m[i].point, stick)) xz_ur_hide_clear(&hidden_set, m[i].point);
  pthread_mutex_unlock(&hide_lock);
 }
 return rc;
}

int xz_usb_release_mount_notice(int slot, const char *mount) {
 char text[XZ_UR_POINT + 8];
 if (xz_ur_slot_of(mount) != slot || strlen(mount) >= XZ_UR_POINT) return -EINVAL;
 snprintf(text, sizeof text, "mount %s", mount);
 return env_notice(NULL, slot, text);
}

int xz_usb_release_hidden(const char *point, unsigned long mount_id, unsigned long long dev) {
 /* glibc's dev_t layout: major bits 8..19 and 32.., minor bits 0..7 and 12..31. */
 unsigned major = (unsigned)(((dev >> 8) & 0xfffu) | ((dev >> 32) & ~0xfffu));
 unsigned minor = (unsigned)((dev & 0xffu) | ((dev >> 12) & ~0xffu));
 pthread_mutex_lock(&hide_lock);
 int hidden = xz_ur_hidden(&hidden_set, mono_ms(), point, mount_id, major, minor);
 for (int i = 0; i < 4 && !hidden; i++)
  if (last[i].stick[0] && xz_usb_on_stick(point, last[i].stick)) { last[i].stick[0] = 0; last[i].from_stock = 0; }
 pthread_mutex_unlock(&hide_lock);
 return hidden;
}

void xz_usb_release_counts(struct xz_usb_release_counts *out) {
 if (!out) return;
 out->begun = __atomic_load_n(&totals.begun, __ATOMIC_RELAXED);
 out->unmounted = __atomic_load_n(&totals.unmounted, __ATOMIC_RELAXED);
 out->busy = __atomic_load_n(&totals.busy, __ATOMIC_RELAXED);
 out->loops = __atomic_load_n(&totals.loops, __ATOMIC_RELAXED);
 out->detached = __atomic_load_n(&totals.detached, __ATOMIC_RELAXED);
}

static int enabled(void) {
 const char *value = getenv("XZ_MODS_USB_RELEASE");
 return !value || strcmp(value, "0");
}

/* rbp calls umount/umount2 through its PLT; the preloaded runtime's definitions come first. */
__attribute__((visibility("default"))) int umount2(const char *target, int flags) {
 int rc;
 if (!enabled()) rc = raw_umount2(NULL, target, flags);
 else {
  pthread_mutex_lock(&wrap_lock);
  rc = xz_ur_unmount(&wrapper, &player_env, target, flags);
  pthread_mutex_unlock(&wrap_lock);
  if (rc == -EBUSY && xz_ur_slot_of(target)) count(&totals.busy);
  if (!rc && (flags & MNT_DETACH) && xz_ur_slot_of(target)) count(&totals.detached);
 }
 if (rc) { errno = -rc; return -1; }
 return 0;
}
__attribute__((visibility("default"))) int umount(const char *target) { return umount2(target, 0); }
#endif
