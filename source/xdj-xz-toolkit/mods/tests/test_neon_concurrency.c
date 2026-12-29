/* SPDX-License-Identifier: MIT */
/* Regression tests for Bug 3 (concurrent xz_shlib_open qsort static count_nodes race)
 * and Bug 4 (concurrent getmntent_r across settings.c, settings_internal.c, and sdk/xz_sdk_package.c).
 * Built and run under BOTH ASan/UBSan and TSan. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error Concurrency regression tests require active assertions
#endif
#include "../shell_library.h"
#include <assert.h>
#include <mntent.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

static char synthetic_mounts_path[1024];
static char fake_usb1_dir[1024];
static char fake_usb2_dir[1024];
static char fake_settings_dir[1024];
static char fake_sdk_root[1024];
static char fake_sdk_part[1024];

static FILE *test_setmntent(const char *filename, const char *type) {
 if (filename && !strcmp(filename, "/proc/mounts"))
  return setmntent(synthetic_mounts_path, type);
 return setmntent(filename, type);
}
static int test_fstatfs(int fd, struct statfs *buf) {
 int rc = fstatfs(fd, buf);
 if (!rc && buf) buf->f_type = 0x24051905; /* UBIFS_MAGIC */
 return rc;
}

/* Pull in all 3 mount-scanning translation units with "/proc/mounts" redirected to our
 * synthetic multi-entry mounts table so all 3 getmntent_r loops run concurrently! */
#define setmntent test_setmntent
#include "../settings.c"
#define ROOT fake_settings_dir
#define fstatfs test_fstatfs
#include "../settings_internal.c"
#undef fstatfs
#undef ROOT
/* Mount scanning uses no executable fixture; keep the normal package validator. */
#include "../sdk/xz_sdk_package.c"
#undef setmntent

struct shlib_worker_arg {
 const char *pdb_a;
 const char *pdb_b;
 uint32_t expected_tracks_a;
 uint32_t expected_tracks_b;
 int id;
};

static atomic_int start_gate;

static void *shlib_race_worker(void *raw) {
 const struct shlib_worker_arg *arg = raw;
 while (!atomic_load_explicit(&start_gate, memory_order_acquire)) {}
 for (int iter = 0; iter < 30; iter++) {
  const char *path = ((iter + arg->id) & 1) ? arg->pdb_a : arg->pdb_b;
  uint32_t expect = ((iter + arg->id) & 1) ? arg->expected_tracks_a : arg->expected_tracks_b;
  struct xz_shlib *lib = NULL;
  assert(xz_shlib_open(path, (size_t)2u << 20, &lib) == 0 && lib != NULL);
  assert(xz_shlib_track_count(lib) == expect);
  struct xz_shlib_request req;
  memset(&req, 0, sizeof req);
  req.screen = XZ_SHELL_BROWSE;
  req.category = XZ_SHELL_CAT_PLAYLIST;
  struct xz_shlib_list *list = NULL;
  assert(xz_shlib_build(lib, &req, &list) == 0 && list != NULL && list->total > 0);
  xz_shlib_list_free(list);
  xz_shlib_free(lib);
 }
 return NULL;
}

static void *mntent_race_worker(void *raw) {
 int id = *(const int *)raw;
 while (!atomic_load_explicit(&start_gate, memory_order_acquire)) {}
 for (int iter = 0; iter < 150; iter++) {
  int mode = (iter + id) % 3;
  if (mode == 0) {
   /* settings.c: xz_settings_find_usb (prefix "/media/usb1/" won't match fake_usb1_dir,
    * but walks every entry in synthetic_mounts_path via getmntent_r, and we also verify
    * no crash/race while scanning 48 mount lines). */
   char out[1024];
   int rc = xz_settings_find_usb((unsigned)(iter & 1), out);
   assert(rc == 0 || rc == 1);
  } else if (mode == 1) {
   /* settings_internal.c: settings_volume() walks synthetic_mounts_path via getmntent_r
    * and matches ubi0:settings mounted at fake_settings_dir! */
   int fd = open(fake_settings_dir, O_RDONLY | O_DIRECTORY);
   assert(fd >= 0);
   assert(settings_volume(fd) == 1);
   close(fd);
  } else {
   /* sdk/xz_sdk_package.c: expand_roots() walks synthetic_mounts_path via getmntent_r
    * and discovers fake_sdk_part under fake_sdk_root! */
   struct xz_sdk_scan_spec spec;
   struct expanded_roots roots;
   memset(&spec, 0, sizeof spec);
   spec.root_count = 1;
   spec.roots[0] = fake_sdk_root;
   expand_roots(&spec, &roots);
   assert(roots.count == 1 && !strcmp(roots.paths[0], fake_sdk_part));
  }
 }
 return NULL;
}

int main(int argc, char **argv) {
 /* argv[1] = scratch dir, argv[2] = small export.pdb, argv[3] = large/different export.pdb */
 assert(argc == 4);
 const char *scratch = argv[1];
 const char *pdb_a = argv[2];
 const char *pdb_b = argv[3];

 /* Single-threaded baseline to record exact expected track counts. */
 struct xz_shlib *la = NULL, *lb = NULL;
 assert(!xz_shlib_open(pdb_a, (size_t)2u << 20, &la) && la);
 assert(!xz_shlib_open(pdb_b, (size_t)2u << 20, &lb) && lb);
 uint32_t tracks_a = xz_shlib_track_count(la), tracks_b = xz_shlib_track_count(lb);
 assert(tracks_a > 0 && tracks_b > 0 && tracks_a != tracks_b);
 xz_shlib_free(la);
 xz_shlib_free(lb);

 /* Bug 3: 4 concurrent threads hammering xz_shlib_open + playlist build on two differently sized exports. */
 atomic_store_explicit(&start_gate, 0, memory_order_release);
 pthread_t sh_threads[4];
 struct shlib_worker_arg sh_args[4];
 for (int i = 0; i < 4; i++) {
  sh_args[i] = (struct shlib_worker_arg){pdb_a, pdb_b, tracks_a, tracks_b, i};
  assert(!pthread_create(&sh_threads[i], NULL, shlib_race_worker, &sh_args[i]));
 }
 atomic_store_explicit(&start_gate, 1, memory_order_release);
 for (int i = 0; i < 4; i++) assert(!pthread_join(sh_threads[i], NULL));
 puts("PASS Bug 3: concurrent xz_shlib_open across distinct exports race-free under sanitizers");

 /* Prepare synthetic mount directories & 48-line mounts table for Bug 4. */
 snprintf(fake_usb1_dir, sizeof fake_usb1_dir, "%s/usb1", scratch);
 snprintf(fake_usb2_dir, sizeof fake_usb2_dir, "%s/usb2", scratch);
 snprintf(fake_settings_dir, sizeof fake_settings_dir, "%s/mnt_settings", scratch);
 snprintf(fake_sdk_root, sizeof fake_sdk_root, "%s/sdk_root", scratch);
 snprintf(fake_sdk_part, sizeof fake_sdk_part, "%s/sdk_root/part1", scratch);
 snprintf(synthetic_mounts_path, sizeof synthetic_mounts_path, "%s/proc_mounts", scratch);

 mkdir(fake_usb1_dir, 0755);
 mkdir(fake_usb2_dir, 0755);
 mkdir(fake_settings_dir, 0755);
 mkdir(fake_sdk_root, 0755);
 mkdir(fake_sdk_part, 0755);

 FILE *mf = fopen(synthetic_mounts_path, "w");
 assert(mf);
 for (int i = 0; i < 20; i++)
  fprintf(mf, "/dev/loop%d /mnt/noise_%d_%040d vfat rw,relatime 0 0\n", i, i, i);
 fprintf(mf, "/dev/sda1 %s vfat rw,relatime 0 0\n", fake_usb1_dir);
 fprintf(mf, "ubi0:settings %s ubifs rw,relatime 0 0\n", fake_settings_dir);
 for (int i = 20; i < 40; i++)
  fprintf(mf, "/dev/loop%d /mnt/other_noise_%d_%040d ext4 rw,relatime 0 0\n", i, i, i);
 fprintf(mf, "/dev/sdb1 %s vfat rw,relatime 0 0\n", fake_sdk_part);
 fprintf(mf, "/dev/sdc1 %s vfat rw,relatime 0 0\n", fake_usb2_dir);
 fclose(mf);
 setenv("XZ_SDK_TEST_MOUNTS", synthetic_mounts_path, 1);

 /* Bug 4: 6 concurrent threads scanning mounts across settings.c, settings_internal.c, and xz_sdk_package.c. */
 atomic_store_explicit(&start_gate, 0, memory_order_release);
 pthread_t mnt_threads[6];
 int mnt_ids[6];
 for (int i = 0; i < 6; i++) {
  mnt_ids[i] = i;
  assert(!pthread_create(&mnt_threads[i], NULL, mntent_race_worker, &mnt_ids[i]));
 }
 atomic_store_explicit(&start_gate, 1, memory_order_release);
 for (int i = 0; i < 6; i++) assert(!pthread_join(mnt_threads[i], NULL));
 puts("PASS Bug 4: concurrent getmntent_r across settings.c, settings_internal.c, and xz_sdk_package.c race-free");
 return 0;
}
