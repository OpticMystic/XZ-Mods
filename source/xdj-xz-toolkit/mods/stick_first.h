/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_STICK_FIRST_H
#define XZ_STICK_FIRST_H
#include <stdint.h>
/* The search for room for a recording on a stick is done after its mount, not by the first recording. See stick_first.c.
 * Call about once a second from one normal-priority thread; the first call starts a thread of its own. */
void xz_stick_first_service(void);
/* One look at the mount table: how many sticks were finished with. Host tests call it on a table of their own. */
int xz_stick_first_look(void);

/* ---- Host-testable parts ---- */
struct xz_first_fat {
    uint32_t sector, reserved, fat_sectors, max_cluster, cluster_bytes; /* bytes; sectors before the table; of one table; clusters + 2 */
    uint32_t data;                                                        /* the sector cluster 2 begins at */
    int has_info;                                                         /* FSINFO has its signatures */
    uint32_t free_count, hint;                                            /* FSINFO's, as written there */
};
/* The boot sector and FSINFO of the partition open at fd. 0, or -1: not FAT32, or not readable. */
int xz_first_fat_read(int fd, struct xz_first_fat *out);
/* The entry Linux 3.0 begins its search for a free cluster at (fat_fill_super, fat_alloc_clusters). */
uint32_t xz_first_begins(const struct xz_first_fat *fat);

/* Where a recording has room. The free runs are given in the order the kernel's search meets them: `walk` entries after
 * where it begins. A place is a chain of runs with no used stretch of more than `gap` entries between them; the first
 * place with `need` free clusters is the one, reached by taking the `cost` free clusters before it. Places that would
 * cost more than `most` are not for us: then the best one that does not is taken, and `enough` is 0. */
struct xz_first_plan {
    uint32_t need, gap, most;
    int have, enough, over;                      /* a place was chosen; it has `need`; places beyond `most` were left */
    uint32_t walk, cluster, room, cost, places;  /* the chosen place: where, its free clusters (counted to need), what lies before */
    uint32_t first_walk;                         /* the first free cluster of all: the kernel's first stretch */
    uint32_t free_walk[512], free_walks;         /* the first free clusters in the kernel's order: the ones that can be taken */
    /* the place being followed */
    int open;
    uint32_t seg_walk, seg_cluster, seg_room, seg_cost, seg_places, last_end, free_seen, places_seen;
};
void xz_first_plan_begin(struct xz_first_plan *plan, uint32_t need, uint32_t gap, uint32_t most);
int xz_first_plan_run(struct xz_first_plan *plan, uint32_t walk, uint32_t cluster, uint32_t length); /* 1: decided, no more is needed */
void xz_first_plan_end(struct xz_first_plan *plan);                                                   /* the table has no more */

enum { XZ_FIRST_PLANNED, XZ_FIRST_STOPPED, XZ_FIRST_ERROR };
/* The table at fd from where the kernel begins, once round at most, in reads of 128 KiB, into the plan; which leaves
 * what the kernel will walk in its cache. stop is asked before every read; not 0 ends it. *entries: how far it went. */
int xz_first_scan(int fd, const struct xz_first_fat *fat, struct xz_first_plan *plan, int (*stop)(void *), void *context, uint32_t *entries);
/* The table's bytes on the partition that hold the entries `from` to `to` after the kernel's start (to not included), as one
 * or two pieces (round the table's end): {first byte, bytes}. Returns how many pieces. */
int xz_first_bytes(const struct xz_first_fat *fat, uint32_t from, uint32_t to, uint64_t pieces[2][2]);
/* Table sectors from the kernel's start to the entry `walk` after it. */
uint32_t xz_first_sectors(const struct xz_first_fat *fat, uint32_t walk);
/* 1 when the folder has room for one more short name for certain, 0 when not or not known. */
int xz_first_room(const char *folder);
/* `clusters` clusters taken and given back in the folder: a file made, written a cluster at a time, synced, deleted. After
 * each cluster `each` is asked with how many are written; not 0 ends it. Returns how many were written, or -1 with errno;
 * the file is gone either way. */
int xz_first_take(const char *folder, uint32_t clusters, uint32_t cluster_bytes, int (*each)(void *, uint32_t), void *context);
#endif
