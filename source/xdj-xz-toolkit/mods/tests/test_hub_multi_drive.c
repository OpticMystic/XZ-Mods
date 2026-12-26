/* SPDX-License-Identifier: MIT */
/* Several sticks behind USB hubs: the gate (shell_media.h) in every hub mode, the drive table (own slots per port,
   drives keep them, stale mounts stay refused), the SOURCE picker with EJECT, stems and cue saves per stick, and
   USB STOP over many partitions. The runtime around them is test_hub_runtime.c, decks 3/4 test_hub_extra_decks.c. */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../shell_media.h"
#include "../shell_runtime.h"
#include "../shell_analysis.h"
#include "../extra_decks.h"
#include "../extra_cue_store.h"
#include "../usb_release.h"
#include "../audio/overcue.h"
#include "../shell/shell.h"
#include "../shell/shell_browse.h"
#include "../shell/shell_source.h"
#include "../shell/shell_internal.h"

static char work_dir[512];

static void mkdir_p(const char *path) {
 char buf[1024];
 snprintf(buf, sizeof buf, "%s", path);
 for (char *p = buf + 1; *p; p++) {
  if (*p == '/') {
   *p = 0;
   (void)mkdir(buf, 0755);
   *p = '/';
  }
 }
 (void)mkdir(buf, 0755);
}

static void write_text(const char *path, const char *text) {
 FILE *f = fopen(path, "wb");
 assert(f);
 size_t n = strlen(text);
 if (n) assert(fwrite(text, 1, n, f) == n);
 assert(!fclose(f));
}

static void write_param(const char *dir, const char *name, const char *val) {
 char p[1024];
 snprintf(p, sizeof p, "%s/%s", dir, name);
 write_text(p, val);
}

static void make_sysblock(const char *sysblock, const char *disk, const char *part, int removable) {
 char dir[1024], rem[1024];
 snprintf(dir, sizeof dir, "%s/%s", sysblock, disk);
 mkdir_p(dir);
 snprintf(rem, sizeof rem, "%s/removable", dir);
 write_text(rem, removable ? "1\n" : "0\n");
 if (part && part[0]) {
  char pdir[1024];
  snprintf(pdir, sizeof pdir, "%s/%s", dir, part);
  mkdir_p(pdir);
 }
}

static void make_drive(const char *media, int phys, const char *name, const char *pioneer_dir,
                       int has_pdb, int has_plus, const char *extra_rel) {
 char root[1024], dbdir[1024], fpath[1024];
 snprintf(root, sizeof root, "%s/usb%d/%s", media, phys, name);
 mkdir_p(root);
 if (pioneer_dir && (has_pdb || has_plus)) {
  snprintf(dbdir, sizeof dbdir, "%s/%s/rekordbox", root, pioneer_dir);
  mkdir_p(dbdir);
  if (has_pdb) {
   snprintf(fpath, sizeof fpath, "%s/export.pdb", dbdir);
   write_text(fpath, "PDB1");
  }
  if (has_plus) {
   snprintf(fpath, sizeof fpath, "%s/exportLibrary.db", dbdir);
   write_text(fpath, "PLUS");
  }
 }
 if (extra_rel && extra_rel[0]) {
  snprintf(fpath, sizeof fpath, "%s/%s", root, extra_rel);
  char parent[1024];
  snprintf(parent, sizeof parent, "%s", fpath);
  char *slash = strrchr(parent, '/');
  if (slash) { *slash = 0; mkdir_p(parent); }
  write_text(fpath, "AUDIO");
 }
}

struct mspec { unsigned long id; const char *dev; int phys; const char *name; };

static void write_mountinfo(const char *path, const char *media, const struct mspec *specs, int count) {
 FILE *f = fopen(path, "wb");
 assert(f);
 fprintf(f, "15 1 0:13 / / rw,relatime - ubifs ubi0:rootfs rw\n");
 for (int i = 0; i < count; i++) {
  fprintf(f, "%lu 15 8:%d / %s/usb%d/%s rw,relatime - vfat %s rw\n",
          specs[i].id, i + 1, media, specs[i].phys, specs[i].name, specs[i].dev);
 }
 assert(!fclose(f));
}

/* ---- 1. The gate: which ports hold an admitted hub ---- */
static void test_hub_gate(void) {
 char hp[1024];
 snprintf(hp, sizeof hp, "%s/hub_params", work_dir);
 mkdir_p(hp);
 assert(!xz_shmedia_hub_ports(NULL) && !xz_shmedia_hub_ports("") && !xz_shmedia_hub_ports(hp)); /* no module */
 write_param(hp, "apply", "Y\n"); write_param(hp, "music_hubs", "Y\n");
 /* The cable directly in one port: the hub is in the other. A module without shared_hub has no such files. */
 write_param(hp, "loopback_port", "2\n"); write_param(hp, "music_hub_devnum", "4\n"); assert(xz_shmedia_hub_ports(hp) == 1u);
 write_param(hp, "loopback_port", "1\n"); assert(xz_shmedia_hub_ports(hp) == 2u);
 write_param(hp, "music_hub_devnum", "0\n"); assert(!xz_shmedia_hub_ports(hp)); /* no hub there */
 write_param(hp, "shared_hub", "N\n"); write_param(hp, "shared_hub_devnum", "0\n");
 write_param(hp, "music_hub_devnum", "4\n"); assert(xz_shmedia_hub_ports(hp) == 2u);
 write_param(hp, "loopback_port", "0\n"); assert(!xz_shmedia_hub_ports(hp)); /* neither mode */
 write_param(hp, "loopback_port", "3\n"); assert(!xz_shmedia_hub_ports(hp));
 /* shared_hub=1: loopback_port stays 0; USB 1's hub is shared_hub_devnum, USB 2's music_hub_devnum; one, the other, both. */
 write_param(hp, "loopback_port", "0\n"); write_param(hp, "shared_hub", "Y\n");
 for (unsigned ports = 0; ports < 4; ports++) {
  write_param(hp, "shared_hub_devnum", ports & 1u ? "7\n" : "0\n"); write_param(hp, "music_hub_devnum", ports & 2u ? "9\n" : "0\n");
  assert(xz_shmedia_hub_ports(hp) == ports);
 }
 write_param(hp, "music_hubs", "N\n"); assert(!xz_shmedia_hub_ports(hp)); write_param(hp, "music_hubs", "Y\n");
 write_param(hp, "apply", "N\n"); assert(!xz_shmedia_hub_ports(hp)); /* observing only */
 /* Slots: every one belongs to one port, and to one place on it. */
 assert(XZ_SHMEDIA_SLOTS == XZ_EXTRA_MAX_SOURCES);
 for (int s = 0; s < XZ_SHMEDIA_SLOTS; s++) assert(xz_shmedia_port_slot(xz_shmedia_slot_port(s), xz_shmedia_slot_drive(s)) == s);
 assert(xz_shmedia_slot_port(0) == 0 && xz_shmedia_slot_port(1) == 1 && xz_shmedia_slot_port(5) == 0 && xz_shmedia_slot_port(6) == 1);
 assert(xz_shmedia_slot_port(-1) == -1 && xz_shmedia_slot_port(XZ_SHMEDIA_SLOTS) == -1);
 puts("PASS 1 gate: direct cable in either port, shared hub in USB 1, in USB 2, in both, none; off when the module only observes");
}

/* ---- 2 & 3. Single-drive compat + dual hubbed drives (2x Samsung T5s + multi-partition dedup) ---- */
static void test_single_and_dual_hub_drives(void) {
 char base[1024], media[1024], sysb[1024], mi[1024], mo[1024], hp[1024];
 snprintf(base, sizeof base, "%s/dual", work_dir);
 snprintf(media, sizeof media, "%s/media", base);
 snprintf(sysb, sizeof sysb, "%s/sysblock", base);
 snprintf(mi, sizeof mi, "%s/mountinfo", base);
 snprintf(mo, sizeof mo, "%s/mounts", base);
 snprintf(hp, sizeof hp, "%s/hub_params", base);
 mkdir_p(media); mkdir_p(sysb); mkdir_p(hp);
 write_text(mo, "");

 /* Two Samsung T5 portable SSDs (removable=0): sda has loader sda1 + library sda2 + extra library sda3;
  * sdb has .PIONEER export + Device Library Plus. Also a single stick sdc1 on USB 2. */
 make_sysblock(sysb, "sda", "sda1", 0);
 make_sysblock(sysb, "sda", "sda2", 0);
 make_sysblock(sysb, "sda", "sda3", 0);
 make_sysblock(sysb, "sdb", "sdb1", 0);
 make_sysblock(sysb, "sdc", "sdc1", 1);

 make_drive(media, 1, "sda1", NULL, 0, 0, "autoexec.bin");
 make_drive(media, 1, "sda2", "PIONEER", 1, 0, NULL);
 make_drive(media, 1, "sda3", "PIONEER", 1, 0, NULL);
 make_drive(media, 1, "sdb1", ".PIONEER", 1, 1, NULL);
 make_drive(media, 2, "sdc1", "PIONEER", 1, 0, NULL);

 struct xz_shmedia_paths paths = { mi, media, sysb, mo };
 struct xz_shmedia_table tbl;
 memset(&tbl, 0, sizeof tbl);

 /* 2a. Without music_hubs=1: stock USB1/USB2 only, no hub slots even with sdb1 mounted. */
 struct mspec both_ports[] = {
  { 40, "/dev/sda1", 1, "sda1" },
  { 41, "/dev/sda2", 1, "sda2" },
  { 42, "/dev/sda3", 1, "sda3" },
  { 43, "/dev/sdb1", 1, "sdb1" },
  { 44, "/dev/sdc1", 2, "sdc1" },
 };
 write_mountinfo(mi, media, both_ports, 5);
 write_param(hp, "apply", "Y\n");
 write_param(hp, "music_hubs", "N\n");
 write_param(hp, "loopback_port", "2\n");
 write_param(hp, "music_hub_devnum", "4\n");

 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.hub_ports == 0);
 assert(tbl.slot[0].active && strstr(tbl.slot[0].media.root, "/usb1/sda2"));
 assert(tbl.slot[1].active && strstr(tbl.slot[1].media.root, "/usb2/sdc1"));
 for (int s = 2; s < XZ_SHMEDIA_SLOTS; s++) assert(!tbl.slot[s].active);

 /* 2b. With music_hubs=1 and only ONE drive on USB1: primary slot 0 only, hub slots stay empty. */
 write_param(hp, "music_hubs", "Y\n");
 struct mspec single_hub[] = {
  { 40, "/dev/sda1", 1, "sda1" },
  { 41, "/dev/sda2", 1, "sda2" },
 };
 write_mountinfo(mi, media, single_hub, 2);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.hub_ports == 1u);
 assert(tbl.slot[0].active && strstr(tbl.slot[0].media.root, "/usb1/sda2"));
 assert(!tbl.slot[1].active);
 for (int s = 2; s < XZ_SHMEDIA_SLOTS; s++) assert(!tbl.slot[s].active);

 /* 3. Dual hubbed Samsung T5s on USB1: sda1/sda2/sda3 deduplicate to sda2 in slot 0;
  * sdb1 (.PIONEER + Device Library Plus) appears in slot 2. */
 struct mspec dual_hub[] = {
  { 40, "/dev/sda1", 1, "sda1" },
  { 41, "/dev/sda2", 1, "sda2" },
  { 42, "/dev/sda3", 1, "sda3" },
  { 43, "/dev/sdb1", 1, "sdb1" },
 };
 write_mountinfo(mi, media, dual_hub, 4);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.hub_ports == 1u);
 assert(tbl.slot[0].active && strstr(tbl.slot[0].media.root, "/usb1/sda2"));
 assert(tbl.slot[2].active && strstr(tbl.slot[2].media.root, "/usb1/sdb1"));
 assert(strstr(tbl.slot[2].media.database, "/.PIONEER/rekordbox/export.pdb"));
 assert(strstr(tbl.slot[2].media.plus, "/.PIONEER/rekordbox/exportLibrary.db"));
 assert(!tbl.slot[3].active && !tbl.slot[4].active && !tbl.slot[5].active);

 /* Turning music_hubs off clears hub slots cleanly while keeping primary slot 0. */
 write_param(hp, "music_hubs", "N\n");
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.hub_ports == 0);
 assert(tbl.slot[0].active && strstr(tbl.slot[0].media.root, "/usb1/sda2"));
 for (int s = 2; s < XZ_SHMEDIA_SLOTS; s++) assert(!tbl.slot[s].active);

 puts("PASS 2-3 single-drive compat, dual Samsung T5s (removable=0), multi-partition dedup, .PIONEER + Plus");
}

/* Hubs in both ports: each port has its own slots, so neither can take the other's. */
static void test_hubs_in_both_ports(void) {
 char base[1024], media[1024], sysb[1024], mi[1024], mo[1024], hp[1024];
 snprintf(base, sizeof base, "%s/both", work_dir);
 snprintf(media, sizeof media, "%s/media", base); snprintf(sysb, sizeof sysb, "%s/sysblock", base);
 snprintf(mi, sizeof mi, "%s/mountinfo", base); snprintf(mo, sizeof mo, "%s/mounts", base); snprintf(hp, sizeof hp, "%s/hub_params", base);
 mkdir_p(media); mkdir_p(sysb); mkdir_p(hp); write_text(mo, "");
 write_param(hp, "apply", "Y\n"); write_param(hp, "music_hubs", "Y\n"); write_param(hp, "loopback_port", "0\n");
 write_param(hp, "shared_hub", "Y\n"); write_param(hp, "shared_hub_devnum", "7\n"); write_param(hp, "music_hub_devnum", "9\n");
 static char part[12][8], dev[12][16]; struct mspec all[12];
 for (int i = 0; i < 12; i++) {
  char disk[8]; snprintf(disk, sizeof disk, "sd%c", 'a' + i); snprintf(part[i], sizeof part[i], "%s1", disk); snprintf(dev[i], sizeof dev[i], "/dev/%s", part[i]);
  make_sysblock(sysb, disk, part[i], 1); make_drive(media, 1 + i % 2, part[i], "PIONEER", 1, 0, NULL);
  all[i] = (struct mspec){500ul + (unsigned long)i, dev[i], 1 + i % 2, part[i]};
 }
 struct xz_shmedia_paths paths = { mi, media, sysb, mo };
 struct xz_shmedia_table tbl; memset(&tbl, 0, sizeof tbl);
 write_mountinfo(mi, media, all, 12); /* six per port: the sixth has no slot */
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.hub_ports == 3u);
 for (int port = 0; port < 2; port++) for (int n = 0; n < XZ_SHMEDIA_PORT_DRIVES; n++) {
  const struct xz_shmedia_slot_state *s = &tbl.slot[xz_shmedia_port_slot(port, n)];
  assert(s->active && s->media.mount_id == 500ul + (unsigned long)(port + 2 * n));
 }
 /* USB 2's hub is gone: its first drive is an ordinary USB 2 stick, USB 1 is not touched. */
 write_param(hp, "music_hub_devnum", "0\n");
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.hub_ports == 1u && tbl.slot[1].active && tbl.slot[1].media.mount_id == 501ul);
 for (int n = 1; n < XZ_SHMEDIA_PORT_DRIVES; n++) assert(!tbl.slot[xz_shmedia_port_slot(1, n)].active && tbl.slot[xz_shmedia_port_slot(0, n)].active);
 /* A mount table that cannot be read: every slot that held a drive says so, an empty one does not become a drive. */
 struct xz_shmedia_paths unread = { "/nonexistent/mi", media, sysb, "/nonexistent/mo" };
 xz_shmedia_table_refresh(&unread, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 for (int s = 0; s < XZ_SHMEDIA_SLOTS; s++) assert(!tbl.slot[s].active && tbl.slot[s].media.probe_error == (s < 6));
 puts("PASS 3b hubs in both ports: five drives each in their own slots; a hub that goes changes its own port only");
}

/* ---- 4. Hot-plug, hot-unplug, pinned slot stability, and stale-mount quarantine ---- */
static void test_hotplug_unplug_and_quarantine(void) {
 char base[1024], media[1024], sysb[1024], mi[1024], mo[1024], hp[1024];
 snprintf(base, sizeof base, "%s/hotplug", work_dir);
 snprintf(media, sizeof media, "%s/media", base);
 snprintf(sysb, sizeof sysb, "%s/sysblock", base);
 snprintf(mi, sizeof mi, "%s/mountinfo", base);
 snprintf(mo, sizeof mo, "%s/mounts", base);
 snprintf(hp, sizeof hp, "%s/hub_params", base);
 mkdir_p(media); mkdir_p(sysb); mkdir_p(hp);
 write_text(mo, "");
 write_param(hp, "apply", "Y\n");
 write_param(hp, "music_hubs", "Y\n");
 write_param(hp, "loopback_port", "2\n");
 write_param(hp, "music_hub_devnum", "5\n");

 const char *disks[] = { "sda", "sdb", "sdc", "sdd", "sde", "sdf", "sdg" };
 const char *parts[] = { "sda1", "sdb1", "sdc1", "sdd1", "sde1", "sdf1", "sdg1" };
 for (int i = 0; i < 7; i++) {
  make_sysblock(sysb, disks[i], parts[i], 0);
  make_drive(media, 1, parts[i], "PIONEER", 1, 0, NULL);
 }

 struct xz_shmedia_paths paths = { mi, media, sysb, mo };
 struct xz_shmedia_table tbl;
 memset(&tbl, 0, sizeof tbl);

 /* Plug 3 drives: sda1 -> slot 0, sdb1 -> slot 2, sdc1 -> slot 3. */
 struct mspec m3[] = {
  { 101, "/dev/sda1", 1, "sda1" },
  { 102, "/dev/sdb1", 1, "sdb1" },
  { 103, "/dev/sdc1", 1, "sdc1" },
 };
 write_mountinfo(mi, media, m3, 3);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.slot[0].active && tbl.slot[0].media.mount_id == 101);
 assert(tbl.slot[2].active && tbl.slot[2].media.mount_id == 102);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);

 /* Unplug middle drive sdb1: sdc1 stays PINNED in slot 3! */
 struct mspec m2[] = {
  { 101, "/dev/sda1", 1, "sda1" },
  { 103, "/dev/sdc1", 1, "sdc1" },
 };
 write_mountinfo(mi, media, m2, 2);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.slot[0].active && tbl.slot[0].media.mount_id == 101);
 assert(!tbl.slot[2].active);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);

 /* Plug Drive D (sdd1): fills free slot 2 while slot 0 & slot 3 stay pinned. */
 struct mspec m3b[] = {
  { 101, "/dev/sda1", 1, "sda1" },
  { 103, "/dev/sdc1", 1, "sdc1" },
  { 104, "/dev/sdd1", 1, "sdd1" },
 };
 write_mountinfo(mi, media, m3b, 3);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.slot[0].active && tbl.slot[0].media.mount_id == 101);
 assert(tbl.slot[2].active && tbl.slot[2].media.mount_id == 104);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);

 /* Unplug primary Drive A (sda1): slot 2 & slot 3 stay pinned (zero slot steal!). */
 struct mspec m2b[] = {
  { 103, "/dev/sdc1", 1, "sdc1" },
  { 104, "/dev/sdd1", 1, "sdd1" },
 };
 write_mountinfo(mi, media, m2b, 2);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(!tbl.slot[0].active);
 assert(tbl.slot[2].active && tbl.slot[2].media.mount_id == 104);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);

 /* Plug Drive E (sde1) + F (sdf1) + G (sdg1): sde1 fills free slot 0, sdf1 -> slot 4, sdg1 -> slot 5. */
 struct mspec m5[] = {
  { 103, "/dev/sdc1", 1, "sdc1" },
  { 104, "/dev/sdd1", 1, "sdd1" },
  { 105, "/dev/sde1", 1, "sde1" },
  { 106, "/dev/sdf1", 1, "sdf1" },
  { 107, "/dev/sdg1", 1, "sdg1" },
 };
 write_mountinfo(mi, media, m5, 5);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.slot[0].active && tbl.slot[0].media.mount_id == 105);
 assert(tbl.slot[2].active && tbl.slot[2].media.mount_id == 104);
 assert(tbl.slot[3].active && tbl.slot[3].media.mount_id == 103);
 assert(tbl.slot[4].active && tbl.slot[4].media.mount_id == 106);
 assert(tbl.slot[5].active && tbl.slot[5].media.mount_id == 107);

 /* Stale FUSE mount quarantine on hub slot 2 (/dev/sdd1): recycle sysfs partition dir (new inode)
  * while mount_id/root stay identical -> slot 2 quarantined (probe_error=2), siblings stay active! */
 char pdir[1024], pdir_old[1024];
 snprintf(pdir, sizeof pdir, "%s/sdd/sdd1", sysb);
 snprintf(pdir_old, sizeof pdir_old, "%s/sdd/sdd1_old", sysb);
 assert(!rename(pdir, pdir_old));
 assert(!mkdir(pdir, 0755));
 struct stat st_old, st_new;
 assert(!stat(pdir_old, &st_old) && !stat(pdir, &st_new));
 assert(st_old.st_ino != st_new.st_ino);

 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(!tbl.slot[2].active && tbl.slot[2].media.probe_error == 2);
 assert(tbl.slot[0].active && tbl.slot[3].active && tbl.slot[4].active && tbl.slot[5].active);

 /* Unreadable mount table fails closed (probe_error=1) and MUST NOT clear slot 2 quarantine. */
 struct xz_shmedia_paths bad_paths = { "/nonexistent/mi", media, sysb, "/nonexistent/mo" };
 xz_shmedia_table_refresh(&bad_paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(!tbl.slot[0].active && tbl.slot[0].media.probe_error == 1);
 assert(!tbl.slot[2].active && tbl.slot[2].media.probe_error == 1);

 /* Mount table returns with the same recycled sdd1 -> slot 2 is STILL quarantined! */
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(!tbl.slot[2].active && tbl.slot[2].media.probe_error == 2);
 assert(tbl.slot[0].active && tbl.slot[3].active);

 /* Quarantine MUST also hold across hub->non-hub transition (music_hubs=N) AND export->folders fallback
  * when only the quarantined stale mount sdd1 remains on the port! Run on a copy so tbl's pinned slots
  * 0, 3, 4, 5 remain intact for the absence-and-reinsert check below. */
 struct xz_shmedia_table qtbl = tbl;
 struct mspec only_stale_sdd[] = {
  { 104, "/dev/sdd1", 1, "sdd1" },
 };
 write_mountinfo(mi, media, only_stale_sdd, 1);
 char sdd_pdb[1024], sdd_pdb_bak[1024];
 snprintf(sdd_pdb, sizeof sdd_pdb, "%s/usb1/sdd1/PIONEER/rekordbox/export.pdb", media);
 snprintf(sdd_pdb_bak, sizeof sdd_pdb_bak, "%s/usb1/sdd1/PIONEER/rekordbox/export.pdb.bak", media);
 assert(!rename(sdd_pdb, sdd_pdb_bak)); /* make recycled sdd1 folders-only (!n fallback on hub_port) */
 xz_shmedia_table_refresh(&paths, hp, &qtbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(!qtbl.slot[0].active && qtbl.slot[0].media.probe_error == 2);
 assert(!qtbl.slot[2].active);
 /* Turning music_hubs=N while quarantined must STILL refuse recycled sdd1 on primary slot 0! */
 write_param(hp, "music_hubs", "N\n");
 xz_shmedia_table_refresh(&paths, hp, &qtbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(!qtbl.slot[0].active && qtbl.slot[0].media.probe_error == 2);
 write_param(hp, "music_hubs", "Y\n");
 assert(!rename(sdd_pdb_bak, sdd_pdb));

 /* Observed absence of sdd1 clears quarantine, then re-insert succeeds cleanly. */
 struct mspec m4[] = {
  { 103, "/dev/sdc1", 1, "sdc1" },
  { 105, "/dev/sde1", 1, "sde1" },
  { 106, "/dev/sdf1", 1, "sdf1" },
  { 107, "/dev/sdg1", 1, "sdg1" },
 };
 write_mountinfo(mi, media, m4, 4);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(!tbl.slot[2].active && tbl.slot[2].media.probe_error == 0);
 write_mountinfo(mi, media, m5, 5);
 xz_shmedia_table_refresh(&paths, hp, &tbl, NULL, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.slot[0].active && tbl.slot[2].active && tbl.slot[3].active);

 puts("PASS 4 hot-plug/unplug pinned slot stability, 5-drive capacity, stale-mount quarantine");
}

/* ---- 5. Queued LOADs of one mount ---- */
static void test_queue(void) {
 struct xz_shrt_queue q; memset(&q, 0, sizeof q);
 struct xz_shrt_command a = { .kind = XZ_SHRT_CMD_LOAD, .deck = 0, .device_kind = 2, .track_id = 10u, .media_generation = 1u };
 struct xz_shrt_command b = a, time = { .kind = XZ_SHRT_CMD_TIME_MODE, .deck = -1, .value = 1 }, out;
 b.deck = 1; b.media_generation = 2u; /* the same port and track id, another stick */
 assert(xz_shrt_queue_push(&q, &a) && xz_shrt_queue_push(&q, &b) && xz_shrt_queue_push(&q, &time));
 assert(!xz_shrt_queue_drop_generation(&q, 7u) && xz_shrt_queue_drop_generation(&q, 1u) == 1 && q.dropped == 1);
 assert(xz_shrt_queue_pop(&q, &out) && out.media_generation == 2u && xz_shrt_queue_pop(&q, &out) && out.kind == XZ_SHRT_CMD_TIME_MODE && !q.count);
 puts("PASS 5 a stick that goes takes its queued LOADs, not those of the stick beside it");
}

/* ---- 6. B2B shell browsing (hub picker) + Decks 3/4 load actions ---- */
static void test_b2b_shell_and_extra_actions(void) {
 static uint16_t fb[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];
 struct xz_shell sh;
 struct xz_shell_model m;
 struct xz_shell_source_model sm;
 struct xz_shell_browse_model bm;
 memset(&m, 0, sizeof m);
 memset(&sm, 0, sizeof sm);
 memset(&bm, 0, sizeof bm);

 m.capabilities = XZ_SHELL_CAP_SOURCE | XZ_SHELL_CAP_BROWSE | XZ_SHELL_CAP_LOAD;
 m.deck_count = 4;
 m.clock_ms = 1000;
 m.source = &sm;
 m.browse = &bm;
 sm.current_known = 1;
 sm.current = XZ_SHELL_SRC_USB1;
 sm.device[0].known = (1u << XZ_SHELL_D_STATUS) | (1u << XZ_SHELL_D_NAME) | (1u << XZ_SHELL_D_TRACKS);
 sm.device[0].status = XZ_SHELL_DEVICE_READY;
 sm.device[0].name = "DJ ALICE";
 sm.device[0].tracks = 420;
 sm.device[1].known = (1u << XZ_SHELL_D_STATUS);
 sm.device[1].status = XZ_SHELL_DEVICE_LOOPBACK;

 /* 6a. Single-drive mode: USB1 key jumps directly to BROWSE (no hub picker). */
 xz_shell_init(&sh);
 struct xz_shell_action act[XZ_SHELL_ACTIONS];
 struct xz_shell_event ev = { .kind = XZ_SHELL_KEY, .key = XZ_SHELL_KEY_SOURCE_USB1, .deck = -1 };
 size_t na = xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_BROWSE);
 int saw_set = 0;
 for (size_t i = 0; i < na; i++) if (act[i].kind == XZ_SHELL_ACT_SET_SOURCE) { saw_set = 1; assert(act[i].id == XZ_SHELL_SRC_USB1 && act[i].value == 0); }
 assert(saw_set);

 /* 6b. Multi-drive hub mode: 3 drives behind USB1 hub (2 ready, 1 loading). */
 struct xz_shell_hub_drive drives[3] = {
  { .slot = 0, .ready = 1, .label = "USB 1A", .name = "DJ ALICE", .color = 0x3b82f6u, .tracks = 420, .decks = 0x1u, .stock = 1 },
  { .slot = 2, .ready = 1, .label = "USB 1B", .name = "DJ BOB",   .color = 0xf59e0bu, .tracks = 310, .decks = 0x4u },
  { .slot = 3, .ready = 0, .loading = 1, .label = "USB 1C", .name = "USB 1C", .tracks = -1, .decks = 0 },
 };
 sm.hub[0] = (struct xz_shell_hub){ drives, 3, 0 };

 xz_shell_init(&sh);
 /* Pressing USB 1 from PLAY opens SOURCE with the hub picker open! */
 na = xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE);
 assert(sh.stack[sh.depth - 1].scroll == 1); /* picker open on Drive 0 */
 xz_shell_render(&sh, &m, fb, XZ_SHELL_WIDTH); /* render with hub picker open */

 /* Pressing USB 1 again cycles the highlighted drive (0 -> 1 -> 2 -> 0). */
 na = xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 2); /* Drive 1 (DJ BOB) */
 na = xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 3); /* Drive 2 (loading) */

 /* Pushing encoder on loading Drive 2 refuses cleanly (stays in picker, no SET_SOURCE). */
 struct xz_shell_event push = { .kind = XZ_SHELL_ENCODER_PUSH, .deck = -1 };
 na = xz_shell_input(&sh, &m, &push, act);
 assert(na == 0 && xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 3);

 /* Turn encoder back -1 to DJ BOB (slot 2), push -> emits SET_SOURCE {id=USB1, value=3} + opens BROWSE! */
 struct xz_shell_event turn = { .kind = XZ_SHELL_ENCODER_TURN, .delta = -1, .deck = -1 };
 xz_shell_input(&sh, &m, &turn, act);
 assert(sh.stack[sh.depth - 1].scroll == 2);
 na = xz_shell_input(&sh, &m, &push, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_BROWSE);
 saw_set = 0;
 for (size_t i = 0; i < na; i++) {
  if (act[i].kind == XZ_SHELL_ACT_SET_SOURCE) {
   saw_set = 1;
   assert(act[i].id == XZ_SHELL_SRC_USB1 && act[i].value == 3); /* slot 2 + 1 */
  }
 }
 assert(saw_set);

 /* Touch flow: open picker, tap row 0 once to highlight, tap again to select DJ ALICE (slot 0 -> value=1). */
 sm.hub[0].current = 1; /* currently on DJ BOB */
 xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 2);
 struct xz_shell_rect r0 = xz_shell_source_link_rect(0);
 struct xz_shell_event tap = { .kind = XZ_SHELL_TOUCH_DOWN, .x = r0.x + r0.w / 2, .y = r0.y + r0.h / 2, .deck = -1 };
 na = xz_shell_input(&sh, &m, &tap, act);
 assert(sh.stack[sh.depth - 1].scroll == 1 && xz_shell_screen(&sh) == XZ_SHELL_SOURCE);
 na = xz_shell_input(&sh, &m, &tap, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_BROWSE);
 saw_set = 0;
 for (size_t i = 0; i < na; i++) {
  if (act[i].kind == XZ_SHELL_ACT_SET_SOURCE) { saw_set = 1; assert(act[i].value == 1); }
 }
 assert(saw_set);

 /* BACK closes the hub picker cleanly without leaving SOURCE. */
 xz_shell_input(&sh, &m, &ev, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll > 0);
 struct xz_shell_event back = { .kind = XZ_SHELL_KEY, .key = XZ_SHELL_KEY_BACK, .deck = -1 };
 xz_shell_input(&sh, &m, &back, act);
 assert(xz_shell_screen(&sh) == XZ_SHELL_SOURCE && sh.stack[sh.depth - 1].scroll == 0);

 /* 6b2. EJECT: two steps on the same stick, by touch or by holding and pushing the encoder; never on the stick of decks 1/2. */
 struct xz_shell_event hold = { .kind = XZ_SHELL_ENCODER_HOLD, .deck = -1 }, down = { .kind = XZ_SHELL_ENCODER_TURN, .delta = 1, .deck = -1 };
 struct xz_shell_view *v;
 sm.hub[0].current = 0;
 xz_shell_init(&sh); xz_shell_input(&sh, &m, &ev, act); v = &sh.stack[sh.depth - 1];
 xz_shell_input(&sh, &m, &down, act); assert(v->scroll == 2);
 assert(!xz_shell_input(&sh, &m, &hold, act) && v->focus == 3); xz_shell_render(&sh, &m, fb, XZ_SHELL_WIDTH);
 assert(!xz_shell_input(&sh, &m, &hold, act) && v->focus == 3); /* a second hold asks again, it does not eject */
 na = xz_shell_input(&sh, &m, &push, act);
 assert(na == 1 && act[0].kind == XZ_SHELL_ACT_EJECT && act[0].id == 3 && !v->focus && xz_shell_screen(&sh) == XZ_SHELL_SOURCE && v->scroll == 2);
 /* Turning away takes the question back: the push then opens the drive it stands on. */
 xz_shell_input(&sh, &m, &hold, act); xz_shell_input(&sh, &m, &down, act); assert(!v->focus);
 /* The list moves under the question: the push acts on the stick that was named or on none. */
 xz_shell_input(&sh, &m, &turn, act); xz_shell_input(&sh, &m, &hold, act); assert(v->focus == 3);
 struct xz_shell_hub_drive moved[3] = { drives[0], drives[2], drives[1] }; moved[1].ready = 1; moved[1].loading = 0;
 sm.hub[0].drives = moved; na = xz_shell_input(&sh, &m, &push, act);
 for (size_t i = 0; i < na; i++) assert(act[i].kind != XZ_SHELL_ACT_EJECT);
 sm.hub[0].drives = drives;
 /* By touch: the button, then the button again; the rest of the row takes the question back. */
 xz_shell_init(&sh); xz_shell_input(&sh, &m, &ev, act); v = &sh.stack[sh.depth - 1];
 struct xz_shell_rect eb = xz_shell_source_eject_rect(1), row1 = xz_shell_source_link_rect(1);
 struct xz_shell_event tap_eject = { .kind = XZ_SHELL_TOUCH_DOWN, .x = eb.x + eb.w / 2, .y = eb.y + eb.h / 2, .deck = -1 };
 struct xz_shell_event tap_row1 = { .kind = XZ_SHELL_TOUCH_DOWN, .x = row1.x + 60, .y = row1.y + 10, .deck = -1 };
 assert(!xz_shell_input(&sh, &m, &tap_eject, act) && v->focus == 3 && v->scroll == 2);
 xz_shell_input(&sh, &m, &tap_row1, act); assert(!sh.stack[sh.depth - 1].focus);
 xz_shell_init(&sh); xz_shell_input(&sh, &m, &ev, act); v = &sh.stack[sh.depth - 1];
 xz_shell_input(&sh, &m, &tap_eject, act); na = xz_shell_input(&sh, &m, &tap_eject, act);
 assert(na == 1 && act[0].kind == XZ_SHELL_ACT_EJECT && act[0].id == 3);
 /* The stick of decks 1/2 has no button (that place opens the row); held, the runtime is asked at once and says why not. */
 struct xz_shell_rect e0 = xz_shell_source_eject_rect(0);
 struct xz_shell_event tap_e0 = { .kind = XZ_SHELL_TOUCH_DOWN, .x = e0.x + e0.w / 2, .y = e0.y + e0.h / 2, .deck = -1 };
 na = xz_shell_input(&sh, &m, &tap_e0, act); assert(!na && v->scroll == 1 && !v->focus);
 na = xz_shell_input(&sh, &m, &hold, act); assert(na == 1 && act[0].kind == XZ_SHELL_ACT_EJECT && act[0].id == 1);
 /* One that is being ejected is neither ejected again nor opened. */
 drives[1].ejecting = 1; xz_shell_input(&sh, &m, &down, act);
 assert(!xz_shell_input(&sh, &m, &hold, act) && !v->focus && !xz_shell_input(&sh, &m, &push, act)); xz_shell_render(&sh, &m, fb, XZ_SHELL_WIDTH);
 drives[1].ejecting = 0;
 /* Hubs in both ports: USB 2's key opens USB 2's own list. */
 sm.device[1].status = XZ_SHELL_DEVICE_READY;
 struct xz_shell_hub_drive two[2] = { { .slot = 1, .ready = 1, .label = "USB 2A", .tracks = 5, .stock = 1 }, { .slot = 6, .ready = 1, .label = "USB 2B", .tracks = 6 } };
 sm.hub[1] = (struct xz_shell_hub){ two, 2, -1 };
 struct xz_shell_event usb2 = { .kind = XZ_SHELL_KEY, .key = XZ_SHELL_KEY_SOURCE_USB2, .deck = -1 };
 xz_shell_init(&sh); xz_shell_input(&sh, &m, &usb2, act); v = &sh.stack[sh.depth - 1]; assert(v->cursor == 2 && v->scroll == 1);
 xz_shell_input(&sh, &m, &usb2, act); assert(v->scroll == 2); xz_shell_input(&sh, &m, &usb2, act); assert(v->scroll == 1);
 xz_shell_input(&sh, &m, &usb2, act); na = xz_shell_input(&sh, &m, &push, act); saw_set = 0;
 for (size_t i = 0; i < na; i++) if (act[i].kind == XZ_SHELL_ACT_SET_SOURCE) { saw_set = 1; assert(act[i].id == XZ_SHELL_SRC_USB2 && act[i].value == 7); }
 assert(saw_set);
 /* One drive left: no list any more, the key opens the stick as without a hub. */
 sm.hub[1].count = 1; xz_shell_init(&sh); xz_shell_input(&sh, &m, &usb2, act); assert(xz_shell_screen(&sh) == XZ_SHELL_BROWSE);

 /* 6c. Decks 3/4 load action from hub drive slot 2 (source = 3) and slot 5 (source = 6). */
 struct xz_shell_action load3 = { .kind = XZ_SHELL_ACT_LOAD, .deck = 2, .id = 777u, .value = 5 };
 struct xz_extra_deck_event xa;
 assert(xz_shrt_extra_action(&m, &load3, 2, &xa) == XZ_SHRT_EXTRA_INPUT);
 assert(xa.kind == XZ_EXTRA_IN_LOAD && xa.deck == 0 && xa.load.source == 3 && xa.load.track_id == 777u);
 struct xz_shell_action load4 = { .kind = XZ_SHELL_ACT_LOAD, .deck = 3, .id = 888u, .value = 2 };
 assert(xz_shrt_extra_action(&m, &load4, 5, &xa) == XZ_SHRT_EXTRA_INPUT);
 assert(xa.kind == XZ_EXTRA_IN_LOAD && xa.deck == 1 && xa.load.source == 6 && xa.load.track_id == 888u);
 assert(xz_shrt_extra_action(&m, &load4, 9, &xa) == XZ_SHRT_EXTRA_INPUT && xa.load.source == 10);
 assert(xz_shrt_extra_action(&m, &load4, 10, &xa) == XZ_SHRT_EXTRA_REFUSE && xz_shrt_extra_action(&m, &load4, -1, &xa) == XZ_SHRT_EXTRA_REFUSE);

 /* Deck source mapping preserves physical_source for hub drives. */
 struct xz_extra_decks xv;
 memset(&xv, 0, sizeof xv);
 xv.route_up = 1;
 xv.deck[0].known = XZ_EXTRA_KNOWN(XZ_EXTRA_F_SOURCE);
 xv.deck[0].loaded = 1; xv.deck[0].source = 3; xv.deck[0].physical_source = 1;
 xv.deck[1].known = XZ_EXTRA_KNOWN(XZ_EXTRA_F_SOURCE);
 xv.deck[1].loaded = 1; xv.deck[1].source = 4; xv.deck[1].physical_source = 2;
 struct xz_shell_model pm;
 memset(&pm, 0, sizeof pm);
 struct xz_shrt_extra_parts parts[XZ_EXTRA_DECKS];
 memset(parts, 0, sizeof parts);
 xz_shrt_extra_map(&pm, &xv, parts, 2000u, 2000u);
 assert(pm.deck[2].source == XZ_SHELL_SRC_USB1);
 assert(pm.deck[3].source == XZ_SHELL_SRC_USB2);

 puts("PASS 6 SOURCE picker: key, encoder, touch, BACK, a hub in each port; EJECT in two steps on the same stick, not for decks 1/2; decks 3/4 LOAD from every slot");
}

/* ---- 7. Prepared stems and cue saves on the track's own stick ---- */
static char cue_usb1_root[512], cue_usb2_root[512], cue_track_path[1024];
static int cue_resolve_cb(int source, uint32_t id, uint64_t gen, struct xz_extra_track *out) {
 (void)gen;
 memset(out, 0, sizeof *out);
 out->source = source;
 out->physical_source = 1;
 out->track_id = id;
 snprintf(out->path, sizeof out->path, "%s", cue_track_path);
 snprintf(out->anlz_dir, sizeof out->anlz_dir, "%s/sdb1/PIONEER/USBANLZ/P001/00000001", cue_usb1_root);
 return 0;
}

static void test_stems_and_cues(void) {
 char p[1024];
 /* 7b. CDJMODS stem lookup on matching drive: two hubbed drives with identical track path
  * "/Contents/Shared/SameTrack.wav" MUST resolve their own CDJMODS/stems/<bundle> with zero collision! */
 char da[1024], db[1024];
 snprintf(da, sizeof da, "%s/stems/usb1/sda1", work_dir);
 snprintf(db, sizeof db, "%s/stems/usb1/sdb1", work_dir);
 snprintf(p, sizeof p, "%s/Contents/Shared", da); mkdir_p(p);
 snprintf(p, sizeof p, "%s/Contents/Shared/SameTrack.wav", da); write_text(p, "AUDIO_A");
 snprintf(p, sizeof p, "%s/CDJMODS/stems/aaaa1111bbbb2222", da); mkdir_p(p);
 snprintf(p, sizeof p, "%s/CDJMODS/index.json", da);
 write_text(p, "{\"schema\":\"overcue-index/1\",\"tracks\":{\"1\":{\"file_path\":\"/Contents/Shared/SameTrack.wav\",\"bundle\":\"aaaa1111bbbb2222\"}}}\n");

 snprintf(p, sizeof p, "%s/Contents/Shared", db); mkdir_p(p);
 snprintf(p, sizeof p, "%s/Contents/Shared/SameTrack.wav", db); write_text(p, "AUDIO_B");
 snprintf(p, sizeof p, "%s/CDJMODS/stems/cccc3333dddd4444", db); mkdir_p(p);
 snprintf(p, sizeof p, "%s/CDJMODS/index.json", db);
 write_text(p, "{\"schema\":\"overcue-index/1\",\"tracks\":{\"1\":{\"file_path\":\"/Contents/Shared/SameTrack.wav\",\"bundle\":\"cccc3333dddd4444\"}}}\n");

 struct xz_shana_stems *sa = NULL, *sb_stems = NULL;
 assert(xz_shana_stems_build(da, &sa) == 0 && sa);
 assert(xz_shana_stems_build(db, &sb_stems) == 0 && sb_stems);
 char folder_a[1024], folder_b[1024];
 assert(xz_shana_stems_find(sa, "/Contents/Shared/SameTrack.wav", folder_a, sizeof folder_a) == 0);
 assert(xz_shana_stems_find(sb_stems, "/Contents/Shared/SameTrack.wav", folder_b, sizeof folder_b) == 0);
 assert(strstr(folder_a, "/usb1/sda1/CDJMODS/stems/aaaa1111bbbb2222"));
 assert(strstr(folder_b, "/usb1/sdb1/CDJMODS/stems/cccc3333dddd4444"));
 xz_shana_stems_free(sa);
 xz_shana_stems_free(sb_stems);

 /* Direct xz_oc_bundle lookup resolves each drive independently. */
 char src_a[1024], src_b[1024];
 snprintf(src_a, sizeof src_a, "%s/Contents/Shared/SameTrack.wav", da);
 snprintf(src_b, sizeof src_b, "%s/Contents/Shared/SameTrack.wav", db);
 assert(xz_oc_bundle(src_a, folder_a, sizeof folder_a) == 0 && strstr(folder_a, "aaaa1111bbbb2222"));
 assert(xz_oc_bundle(src_b, folder_b, sizeof folder_b) == 0 && strstr(folder_b, "cccc3333dddd4444"));

 /* 7c. extra_cue_store allowed removable-media root check for hub drive (source=3, physical_source=1). */
 snprintf(cue_usb1_root, sizeof cue_usb1_root, "%s/cues/usb1", work_dir);
 snprintf(cue_usb2_root, sizeof cue_usb2_root, "%s/cues/usb2", work_dir);
 snprintf(p, sizeof p, "%s/sdb1/Contents", cue_usb1_root); mkdir_p(p);
 snprintf(p, sizeof p, "%s/sdb1/PIONEER/USBANLZ/P001/00000001", cue_usb1_root); mkdir_p(p);
 snprintf(p, sizeof p, "%s/sdb1/PIONEER/USBANLZ/P001/00000001/ANLZ0000.DAT", cue_usb1_root); write_text(p, "PMAI");
 snprintf(cue_track_path, sizeof cue_track_path, "%s/sdb1/Contents/Bob.wav", cue_usb1_root); write_text(cue_track_path, "WAV");
 mkdir_p(cue_usb2_root);

 assert(xz_cues_worker_start(cue_resolve_cb, NULL, cue_usb1_root, cue_usb2_root) == 0);
 struct xz_extra_track ht;
 assert(cue_resolve_cb(3, 55u, 1u, &ht) == 0);
 struct xz_saved_cues saved, loaded;
 memset(&saved, 0, sizeof saved);
 saved.hot[0].set = 1; saved.hot[0].ms = 12345;
 struct xz_cue_edit ed = { .kind = XZ_CUE_EDIT_HOT, .pad = 0, .point = saved.hot[0] };
 assert(xz_cues_enqueue(0, &ht, 1u, 180000, &saved, &ed) == 1);
 /* Wait briefly for cue worker to flush, then stop and restore. */
 usleep(50000);
 xz_cues_worker_stop();

 assert(xz_cues_worker_start(cue_resolve_cb, NULL, cue_usb1_root, cue_usb2_root) == 0);
 memset(&loaded, 0, sizeof loaded);
 assert(xz_cues_restore(&ht, 1u, 180000, &loaded) == 1);
 assert(loaded.hot[0].set && loaded.hot[0].ms == 12345);

 /* Inferred physical_source (0 -> matched against configured allowed root) also works cleanly. */
 struct xz_extra_track inferred = ht;
 inferred.physical_source = 0;
 memset(&loaded, 0, sizeof loaded);
 assert(xz_cues_restore(&inferred, 1u, 180000, &loaded) == 1 && loaded.hot[0].set && loaded.hot[0].ms == 12345);

 /* Escaped track path outside allowed USB1 root must be refused (0 = nothing read, no escape). */
 struct xz_extra_track bad = ht;
 snprintf(p, sizeof p, "%s/outside/PIONEER/USBANLZ/P001/00000001", work_dir); mkdir_p(p);
 snprintf(bad.path, sizeof bad.path, "%s/outside/Contents/Evil.wav", work_dir);
 memset(&loaded, 0, sizeof loaded);
 assert(xz_cues_restore(&bad, 1u, 180000, &loaded) <= 0 && !loaded.hot[0].set);
 xz_cues_worker_stop();

 puts("PASS 7 prepared stems are found on the own stick, deck 3/4 cues are saved to it");
}

/* ---- 8. Safe eject (USB STOP) across multi-partition hubbed drives ---- */
struct fake_ur_part { char point[96]; unsigned long id; unsigned major, minor; int mounted; int busy; };
static struct {
 struct fake_ur_part p[16];
 int n;
 uint32_t clock;
 int umount_calls;
} urf;

static int ur_k_umount2(void *c, const char *target, int flags) {
 (void)c;
 urf.umount_calls++;
 for (int i = 0; i < urf.n; i++) {
  if (!strcmp(urf.p[i].point, target)) {
   if (!urf.p[i].mounted) return -EINVAL;
   if (flags & MNT_DETACH) { urf.p[i].mounted = 0; return 0; }
   if (urf.p[i].busy) return -EBUSY;
   urf.p[i].mounted = 0;
   return 0;
  }
 }
 return -EINVAL;
}
static int ur_k_mounts(void *c, int slot, struct xz_ur_mount *out, int cap) {
 (void)c;
 int k = 0;
 for (int i = 0; i < urf.n && k < cap; i++) {
  if (!urf.p[i].mounted || xz_ur_slot_of(urf.p[i].point) != slot) continue;
  memset(&out[k], 0, sizeof out[k]);
  out[k].id = urf.p[i].id; out[k].major = urf.p[i].major; out[k].minor = urf.p[i].minor;
  snprintf(out[k].point, sizeof out[k].point, "%s", urf.p[i].point);
  k++;
 }
 return k;
}
static uint32_t ur_k_now(void *c) { (void)c; return urf.clock; }
static void ur_k_sleep(void *c, unsigned ms) { (void)c; urf.clock += ms; }
static void ur_k_sync(void *c) { (void)c; }
static int ur_k_loops(void *c, const char *p) { (void)c; (void)p; return 0; }
static void ur_k_holders(void *c, const char *p) { (void)c; (void)p; }
static void ur_k_log(void *c, const char *line) { (void)c; (void)line; }
static void ur_k_begin(void *c, int slot) { (void)c; (void)slot; }
static void ur_k_gone(void *c, const char *p) { (void)c; (void)p; }
static void ur_k_settle(void *c, int slot) { (void)c; (void)slot; }

static struct xz_ur_hidden_set test_hset;
static int test_hidden_bridge(const char *point, unsigned long id, unsigned long long dev, void *ctx) {
 (void)ctx; (void)dev;
 /* Translate fake media root prefix to /media/usb1/... for xz_ur_hidden check. */
 const char *u = strstr(point, "/usb1/");
 if (!u) return 0;
 char mapped[128];
 snprintf(mapped, sizeof mapped, "/media%s", u);
 return xz_ur_hidden(&test_hset, 1000u, mapped, id, 0, 0);
}

static void test_safe_eject_usb_stop(void) {
 /* 8a. Verify XZ_UR_MOUNTS handles 10 partitions across 4 multi-partition hubbed drives (> old cap of 8). */
 static const char many[] =
  "40 15 8:1 / /media/usb1/sda1 rw - vfat /dev/sda1 rw\n"
  "41 15 8:2 / /media/usb1/sda2 rw - vfat /dev/sda2 rw\n"
  "42 15 8:17 / /media/usb1/sdb1 rw - vfat /dev/sdb1 rw\n"
  "43 15 8:18 / /media/usb1/sdb2 rw - vfat /dev/sdb2 rw\n"
  "44 15 8:33 / /media/usb1/sdc1 rw - vfat /dev/sdc1 rw\n"
  "45 15 8:34 / /media/usb1/sdc2 rw - vfat /dev/sdc2 rw\n"
  "46 15 8:49 / /media/usb1/sdd1 rw - vfat /dev/sdd1 rw\n"
  "47 15 8:50 / /media/usb1/sdd2 rw - vfat /dev/sdd2 rw\n"
  "48 15 8:65 / /media/usb1/sde1 rw - vfat /dev/sde1 rw\n"
  "49 15 8:66 / /media/usb1/sde2 rw - vfat /dev/sde2 rw\n";
 struct xz_ur_mount parsed[XZ_UR_MOUNTS];
 assert(xz_ur_parse_mounts(many, strlen(many), 1, parsed, XZ_UR_MOUNTS) == 10);

 /* 8b. Hiding ALL 4 hubbed drives during USB STOP immediately hides slots 0, 2, 3, 4 from the drive table. */
 char base[1024], media[1024], sysb[1024], mi[1024], mo[1024], hp[1024];
 snprintf(base, sizeof base, "%s/eject", work_dir);
 snprintf(media, sizeof media, "%s/media", base);
 snprintf(sysb, sizeof sysb, "%s/sysblock", base);
 snprintf(mi, sizeof mi, "%s/mountinfo", base);
 snprintf(mo, sizeof mo, "%s/mounts", base);
 snprintf(hp, sizeof hp, "%s/hub_params", base);
 mkdir_p(media); mkdir_p(sysb); mkdir_p(hp);
 write_text(mo, "");
 write_param(hp, "apply", "Y\n");
 write_param(hp, "music_hubs", "Y\n");
 write_param(hp, "loopback_port", "2\n");
 write_param(hp, "music_hub_devnum", "4\n");

 const char *d[] = { "sda", "sdb", "sdc", "sdd" };
 const char *pt[] = { "sda1", "sdb1", "sdc1", "sdd1" };
 struct mspec ms[4];
 struct xz_ur_mount hide_list[4];
 memset(hide_list, 0, sizeof hide_list);
 memset(&test_hset, 0, sizeof test_hset);
 static char devs[4][32];
 for (int i = 0; i < 4; i++) {
  make_sysblock(sysb, d[i], pt[i], 0);
  make_drive(media, 1, pt[i], "PIONEER", 1, 0, NULL);
  ms[i].id = (unsigned long)(200 + i);
  snprintf(devs[i], sizeof devs[i], "/dev/%s", pt[i]);
  ms[i].dev = devs[i]; ms[i].phys = 1; ms[i].name = pt[i];
  hide_list[i].id = ms[i].id;
  snprintf(hide_list[i].point, sizeof hide_list[i].point, "/media/usb1/%s", pt[i]);
 }
 write_mountinfo(mi, media, ms, 4);

 struct xz_shmedia_paths paths = { mi, media, sysb, mo };
 struct xz_shmedia_table tbl;
 memset(&tbl, 0, sizeof tbl);
 xz_shmedia_table_refresh(&paths, hp, &tbl, test_hidden_bridge, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(tbl.slot[0].active && tbl.slot[2].active && tbl.slot[3].active && tbl.slot[4].active);

 /* Simulate USB STOP hiding all 4 hub mounts -> every slot immediately disappears! */
 xz_ur_hide_add(&test_hset, hide_list, 4, 1000u);
 xz_shmedia_table_refresh(&paths, hp, &tbl, test_hidden_bridge, NULL, xz_shmedia_refresh, xz_shmedia_refresh_folders);
 assert(!tbl.slot[0].active && !tbl.slot[2].active && !tbl.slot[3].active && !tbl.slot[4].active);
 for (int i = 0; i < 4; i++) xz_ur_hide_clear(&test_hset, hide_list[i].point);

 /* 8c. Full xz_ur_unmount across 5 partitions on 4 hubbed drives unmounts every partition cleanly. */
 memset(&urf, 0, sizeof urf);
 const char *pts[5] = { "/media/usb1/sda1", "/media/usb1/sdb1", "/media/usb1/sdc1", "/media/usb1/sdd1", "/media/usb1/sdd2" };
 urf.n = 5;
 for (int i = 0; i < 5; i++) {
  snprintf(urf.p[i].point, sizeof urf.p[i].point, "%s", pts[i]);
  urf.p[i].id = (unsigned long)(300 + i);
  urf.p[i].mounted = 1;
 }
 const struct xz_ur_env env = { NULL, ur_k_umount2, ur_k_mounts, ur_k_now, ur_k_sleep, ur_k_sync,
                                ur_k_loops, ur_k_holders, ur_k_log, ur_k_begin, ur_k_gone, ur_k_settle };
 struct xz_ur_wrapper wrap;
 memset(&wrap, 0, sizeof wrap);
 assert(xz_ur_unmount(&wrap, &env, "/media/usb1/sda1", 0) == 0);
 for (int i = 0; i < 5; i++) assert(!urf.p[i].mounted);

 /* 8d. Busy hub partition (sdb1 returns EBUSY) -> xz_ur_unmount refuses clean normal unmount (returns -EBUSY)
  * while unmounting all non-busy sibling partitions, and succeeds once stock sends MNT_DETACH. */
 memset(&urf, 0, sizeof urf);
 memset(&wrap, 0, sizeof wrap);
 urf.n = 3;
 for (int i = 0; i < 3; i++) {
  snprintf(urf.p[i].point, sizeof urf.p[i].point, "%s", pts[i]);
  urf.p[i].id = (unsigned long)(400 + i);
  urf.p[i].mounted = 1;
 }
 urf.p[1].busy = 1; /* sdb1 busy */
 assert(xz_ur_unmount(&wrap, &env, "/media/usb1/sda1", 0) == -EBUSY);
 assert(!urf.p[0].mounted && urf.p[1].mounted && !urf.p[2].mounted);
 assert(urf.clock >= XZ_UR_RETRY_MS); /* waited through retry window before refusing */
 assert(xz_ur_unmount(&wrap, &env, "/media/usb1/sdb1", MNT_DETACH) == 0);
 assert(!urf.p[1].mounted);

 puts("PASS 8 safe eject (USB STOP): >8 partitions, hub hide-set visibility, multi-drive unmount & busy retry");
}

int main(int argc, char **argv) {
 assert(argc == 2);
 snprintf(work_dir, sizeof work_dir, "%s", argv[1]);
 mkdir_p(work_dir);

 test_hub_gate();
 test_single_and_dual_hub_drives();
 test_hubs_in_both_ports();
 test_hotplug_unplug_and_quarantine();
 test_queue();
 test_b2b_shell_and_extra_actions();
 test_stems_and_cues();
 test_safe_eject_usb_stop();

 puts("PASS test_hub_multi_drive");
 return 0;
}
