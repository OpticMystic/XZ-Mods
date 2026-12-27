/* SPDX-License-Identifier: MIT */
/* The artwork worker (shell_artwork.c) when the stick misbehaves: a read that fails for a moment, a stick swapped while
   its file is read, every drive slot of a hub, an answer nobody could take. The clock and the read are this file's.
   argv[1]: an empty folder. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error requires assertions
#endif
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../clock_compat.h"
static uint64_t clock_ms = 5000;           /* atomic */
static int fake_clock(int which, struct timespec *t) {
 (void)which;
 uint64_t now = __atomic_load_n(&clock_ms, __ATOMIC_ACQUIRE);
 t->tv_sec = (time_t)(now / 1000u); t->tv_nsec = (long)(now % 1000u) * 1000000L;
 return 0;
}
static int fail_reads, short_reads, reads, held, hold_next; /* atomics */
static ssize_t stick_read(int fd, void *to, size_t n) {
 __atomic_add_fetch(&reads, 1, __ATOMIC_ACQ_REL);
 ssize_t got = read(fd, to, n);
 if (__atomic_exchange_n(&hold_next, 0, __ATOMIC_ACQ_REL)) {
  __atomic_store_n(&held, 1, __ATOMIC_RELEASE);
  while (__atomic_load_n(&held, __ATOMIC_ACQUIRE)) usleep(200);
 }
 if (__atomic_load_n(&fail_reads, __ATOMIC_ACQUIRE) > 0) {
  __atomic_sub_fetch(&fail_reads, 1, __ATOMIC_ACQ_REL);
  if (__atomic_load_n(&short_reads, __ATOMIC_ACQUIRE)) return 0;
  errno = EIO;
  return -1;
 }
 return got;
}
#define read stick_read
#define xz_clock_gettime_compat fake_clock
#include "../shell_artwork.c"
#undef read
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#include "../vendor/stb/stb_image_write.h"
#include <assert.h>

static char base[256];
static const char *stick(int n) {
 static char r[4][300];
 static int k;
 char *o = r[k++ & 3];
 snprintf(o, 300, "%s/stick%d", base, n);
 return o;
}
static void picture(int n, const char *name, int side, const int rgb[3]) {
 char path[600];
 unsigned char *px = malloc((size_t)(side * side) * 3u);
 assert(px);
 for (int i = 0; i < side * side * 3; i++) px[i] = (unsigned char)rgb[i % 3];
 snprintf(path, sizeof path, "%s/%s", stick(n), name);
 assert(stbi_write_jpg(path, side, side, 3, px, 95));
 free(px);
}
static size_t file_size(int n, const char *name) {
 char p[600];
 struct stat st;
 snprintf(p, sizeof p, "%s/%s", stick(n), name);
 assert(!stat(p, &st));
 return (size_t)st.st_size;
}
static void later(unsigned ms) { __atomic_add_fetch(&clock_ms, ms, __ATOMIC_ACQ_REL); }
static int count(int *n) { return __atomic_load_n(n, __ATOMIC_ACQUIRE); }
static void set(int *n, int value) { __atomic_store_n(n, value, __ATOMIC_RELEASE); }
#define WAIT(what) do { int w_ = 0; while (!(what)) { usleep(1000); w_++; assert(w_ < 5000 && #what); } } while (0)
/* The worker had every chance to look again: its own wait is 250 ms at most. */
static void settle(void) { usleep(320000); }

static uint16_t px[XZ_SHART_COVER_SIDE * XZ_SHART_COVER_SIDE];
static enum xz_shart_status look(struct xz_shart *c, int slot, uint64_t generation, const char *root, const char *rel, int kind) {
 uint32_t rev = 0;
 int side;
 enum xz_shart_status s;
 memset(px, 0, sizeof px);
 while ((s = xz_shart_query(c, slot, generation, 7, root, rel, kind, px, sizeof px / 2, &rev, &side)) == XZ_SHART_BUSY) usleep(100);
 return s;
}
static enum xz_shart_status thumb(struct xz_shart *c, int slot, uint64_t generation, int n, const char *rel) {
 return look(c, slot, generation, stick(n), rel, XZ_SHART_KIND_THUMB);
}
static int is(int n) {                     /* the middle of stick n's picture: red, green or blue */
 int part[3] = { px[300] >> 11, px[300] >> 6 & 31, px[300] & 31 };
 return part[n] > 24 && part[(n + 1) % 3] < 6 && part[(n + 2) % 3] < 6;
}

static struct { int answers, refuse, lane; uint64_t tag; size_t len; } got; /* answers and refuse are atomic */
static int take(void *user, int lane, const uint64_t cookie[2], const uint8_t *bytes, size_t len) {
 (void)user;
 assert(!bytes == !len);
 if (count(&got.refuse) > 0) { __atomic_sub_fetch(&got.refuse, 1, __ATOMIC_ACQ_REL); return -1; }
 got.lane = lane; got.tag = cookie[0]; got.len = len;
 __atomic_add_fetch(&got.answers, 1, __ATOMIC_ACQ_REL);
 return 0;
}
static int ask(struct xz_shart *c, int lane, int slot, int n, const char *rel, uint64_t tag) {
 uint64_t cookie[2] = { tag, 0 };
 int rc;
 while ((rc = xz_shart_file(c, lane, slot, stick(n), rel, cookie)) == -2) usleep(100);
 return rc;
}

static void browse_reads(struct xz_shart *c) {
 /* The stick does not answer twice: the cover is late, not lost. */
 int tried = count(&reads);
 set(&fail_reads, 2);
 WAIT(thumb(c, 0, 1, 0, "a.jpg") == XZ_SHART_MISS_NEG);
 assert(count(&reads) == tried + 1);
 for (int i = 0; i < 50; i++) assert(thumb(c, 0, 1, 0, "a.jpg") == XZ_SHART_MISS_NEG);
 assert(count(&reads) == tried + 1);       /* not on every frame */
 later(300);
 (void)thumb(c, 0, 1, 0, "a.jpg");
 WAIT(count(&reads) == tried + 2);
 WAIT(thumb(c, 0, 1, 0, "a.jpg") == XZ_SHART_MISS_NEG);
 later(300);
 assert(thumb(c, 0, 1, 0, "a.jpg") == XZ_SHART_MISS_NEG); /* twice as long now */
 later(300);
 WAIT(thumb(c, 0, 1, 0, "a.jpg") == XZ_SHART_HIT);
 assert(is(0));
 /* The same for a file that ends early. */
 set(&short_reads, 1);
 set(&fail_reads, 1);
 WAIT(look(c, 0, 1, stick(0), "a.jpg", XZ_SHART_KIND_COVER) == XZ_SHART_MISS_NEG);
 set(&short_reads, 0);
 later(300);
 WAIT(look(c, 0, 1, stick(0), "a.jpg", XZ_SHART_KIND_COVER) == XZ_SHART_HIT);
 struct xz_shart_stats s;
 assert(!xz_shart_stats(c, &s) && !s.neg_entries);
 /* A missing or damaged file is asked for once, however long the list stays open. */
 char p[600];
 snprintf(p, sizeof p, "%s/bad.jpg", stick(0));
 FILE *f = fopen(p, "wb");
 assert(f && fputs("no picture", f) >= 0 && !fclose(f));
 WAIT(thumb(c, 0, 1, 0, "bad.jpg") == XZ_SHART_MISS_NEG);
 WAIT(thumb(c, 0, 1, 0, "none.jpg") == XZ_SHART_MISS_NEG);
 tried = count(&reads);
 later(3600000);
 assert(thumb(c, 0, 1, 0, "bad.jpg") == XZ_SHART_MISS_NEG && thumb(c, 0, 1, 0, "none.jpg") == XZ_SHART_MISS_NEG);
 settle();
 assert(count(&reads) == tried);
 puts("PASS browse: a stick that does not answer for a moment is asked again; a missing or damaged file is not");
}
static void slots(struct xz_shart *c) {
 /* Ten drives with the same track id, generation and file name: each slot has its own thumbnail and jog cover. */
 for (int slot = 0; slot < XZ_SHART_SLOTS; slot++) {
  WAIT(thumb(c, slot, 9, slot % 3, "a.jpg") == XZ_SHART_HIT);
  assert(is(slot % 3));
  int before = count(&got.answers);
  assert(!ask(c, slot & 1, slot, slot % 3, "a.jpg", 100u + (unsigned)slot));
  WAIT(count(&got.answers) == before + 1);
  assert(got.tag == 100u + (unsigned)slot && got.lane == (slot & 1) && got.len == file_size(slot % 3, "a_m.jpg"));
 }
 xz_shart_invalidate_slot(c, 4);
 for (int slot = 0; slot < XZ_SHART_SLOTS; slot++)
  if (slot != 4) assert(thumb(c, slot, 9, slot % 3, "a.jpg") == XZ_SHART_HIT && is(slot % 3));
 assert(ask(c, 0, -1, 0, "a.jpg", 1) == -1 && ask(c, 0, XZ_SHART_SLOTS, 0, "a.jpg", 1) == -1);
 puts("PASS slots: all ten drives of two hubs have thumbnails and jog covers of their own");
}
static void swapped(struct xz_shart *c) {
 /* Stick 0's cover is being read when the stick is ejected and another one mounted in its place. */
 int before = count(&got.answers);
 set(&hold_next, 1);
 assert(!ask(c, 0, 3, 0, "a.jpg", 500));
 WAIT(count(&held));
 xz_shart_invalidate_slot(c, 3);
 set(&held, 0);
 settle();
 assert(count(&got.answers) == before);    /* the late bytes go nowhere */
 assert(!ask(c, 0, 3, 1, "a.jpg", 501));
 WAIT(count(&got.answers) == before + 1);
 assert(got.tag == 501 && got.len == file_size(1, "a_m.jpg"));
 /* The same for a thumbnail. */
 set(&hold_next, 1);
 assert(thumb(c, 5, 20, 0, "b.jpg") == XZ_SHART_QUEUED);
 WAIT(count(&held));
 xz_shart_invalidate_slot(c, 5);
 set(&held, 0);
 WAIT(thumb(c, 5, 21, 1, "b.jpg") == XZ_SHART_HIT);
 assert(is(1));
 struct art_key old;
 assert(!make_key(5, 20, 7, "b.jpg", &old));
 pthread_mutex_lock(&c->lock);
 assert(!find_thumb(c, &old) && !find_neg(c, &old));
 pthread_mutex_unlock(&c->lock);
 puts("PASS swap: a cover still being read when its stick goes is dropped; the next stick's is its own");
}
static void jog_reads(struct xz_shart *c) {
 /* Both files (240x240 and the listed one) fail, then the stick answers. */
 int before = count(&got.answers), tried = count(&reads);
 set(&fail_reads, 2);
 assert(!ask(c, 1, 0, 0, "a.jpg", 600));
 WAIT(count(&reads) == tried + 2);
 settle();
 assert(count(&got.answers) == before);    /* not "this track has no cover" */
 later(300);
 WAIT(count(&got.answers) == before + 1);
 assert(got.tag == 600 && got.len == file_size(0, "a_m.jpg"));
 /* The display could not take it: offered again. */
 set(&got.refuse, 2);
 assert(!ask(c, 1, 0, 0, "a.jpg", 601));
 WAIT(count(&got.refuse) == 1);
 settle();
 assert(count(&got.refuse) == 1);
 later(300);
 WAIT(!count(&got.refuse));
 settle();
 later(600);
 WAIT(count(&got.answers) == before + 2);
 assert(got.tag == 601 && got.len);
 /* A newer load takes the lane from a cover that waits for its next try. */
 tried = count(&reads);
 set(&fail_reads, 2);
 assert(!ask(c, 1, 0, 0, "a.jpg", 602));
 WAIT(count(&reads) == tried + 2);
 settle();
 assert(!ask(c, 1, 0, 1, "a.jpg", 603));
 WAIT(count(&got.answers) == before + 3);
 assert(got.tag == 603);
 later(60000);
 settle();
 assert(count(&got.answers) == before + 3);
 /* Nor does a failed read put the older load back when the newer one came in during it. */
 set(&hold_next, 1);
 set(&fail_reads, 2);
 assert(!ask(c, 1, 0, 0, "a.jpg", 607));
 WAIT(count(&held));
 assert(!ask(c, 1, 0, 1, "a.jpg", 608));
 set(&held, 0);
 WAIT(count(&got.answers) == before + 4);
 assert(got.tag == 608);
 later(60000);
 settle();
 assert(count(&got.answers) == before + 4);
 before++;
 /* A cover that waits for its next try goes with its stick. */
 tried = count(&reads);
 set(&fail_reads, 2);
 assert(!ask(c, 0, 0, 0, "a.jpg", 604));
 WAIT(count(&reads) == tried + 2);
 settle();
 xz_shart_invalidate_slot(c, 0);
 later(60000);
 settle();
 assert(count(&got.answers) == before + 3);
 /* A stick that never answers is given up, with an answer; a damaged file is no reason to ask twice. */
 tried = count(&reads);
 set(&fail_reads, 1000);
 assert(!ask(c, 0, 0, 0, "a.jpg", 605));
 for (int i = 0; i < 40 && count(&got.answers) == before + 3; i++) { settle(); later(10000); }
 settle();
 assert(count(&got.answers) == before + 4 && got.tag == 605 && !got.len && count(&reads) == tried + 2 * XZ_SHART_FILE_TRIES);
 set(&fail_reads, 0);
 tried = count(&reads);
 assert(!ask(c, 0, 0, 0, "bad.jpg", 606));
 WAIT(count(&got.answers) == before + 5);
 assert(!got.len);
 later(60000);
 settle();
 assert(count(&reads) == tried + 1);
 puts("PASS jog covers: read again after an error, offered again to a busy display, never after a newer load or an eject");
}
int main(int argc, char **argv) {
 assert(argc == 2);
 snprintf(base, sizeof base, "%s", argv[1]);
 static const int rgb[3][3] = { { 250, 0, 0 }, { 0, 250, 0 }, { 0, 0, 250 } };
 for (int n = 0; n < 3; n++) {
  assert(!mkdir(stick(n), 0755));
  picture(n, "a.jpg", 80, rgb[n]);
  picture(n, "b.jpg", 80, rgb[n]);
  picture(n, "a_m.jpg", 240 - 32 * n, rgb[n]);
 }
 assert(file_size(0, "a_m.jpg") != file_size(1, "a_m.jpg") && file_size(1, "a_m.jpg") != file_size(2, "a_m.jpg"));
 struct xz_shart *c = xz_shart_create(NULL, NULL);
 assert(c);
 xz_shart_on_file(c, take, NULL);
 browse_reads(c);
 slots(c);
 swapped(c);
 jog_reads(c);
 xz_shart_destroy(c);
 return 0;
}
