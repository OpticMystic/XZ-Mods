/* SPDX-License-Identifier: MIT */
#ifndef XZ_ATTACH_RUNTIME_H
#define XZ_ATTACH_RUNTIME_H
#include <stdint.h>
/* Loading XZ Mods into a player that is already running (docs/live-attach.md).
 *
 * attach/xz_attach.c gets this library opened inside the player, then calls xz_mods_attach_v1 on a new, ordinary
 * thread. From there the start is the constructor's own (runtime.c), with two differences: the settings the loader
 * passes in the environment come from a file, and hooks are registered (hot_hook.h) and armed afterwards, group by
 * group, instead of written on the spot. */

/* What xz_mods_attach_v1 answers. The attacher prints the number; keep them. */
enum xz_attach_answer {
    XZ_ATTACH_OK = 0,
    XZ_ATTACH_ALREADY = 1,       /* XZ Mods runs in this player: started cold, or attached before */
    XZ_ATTACH_BAD_CONFIG = 2,
    XZ_ATTACH_UNKNOWN_PLAYER = 3,/* not a verified rbp 1.26 */
    XZ_ATTACH_NO_ROOM = 4,       /* no page for the slots, or the player's memory cannot be written */
    XZ_ATTACH_START_REFUSED = 5, /* a guard differed: nothing of the player was changed */
    XZ_ATTACH_NO_DISPLAY = 6,    /* the display receiver is not loaded, or the player has no screen yet */
    XZ_ATTACH_LATE_KEY = 7       /* thread-locals would allocate memory on the audio thread (xz_emutls.c) */
};
__attribute__((visibility("default"))) int xz_mods_attach_v1(const char *config_path);

/* 1 from the moment an attach is being done: hooks are registered, not written. */
int xz_attach_hot(void);
/* 1 while this player was attached and nothing of the group (attach_plan.h) is armed: what its hooks tell is missing. */
int xz_attach_missing(unsigned group);
/* getenv for the whole library (build.py: -Dgetenv=xz_mods_getenv): the attach file first, then the environment. */
char *xz_mods_getenv(const char *name);

/* Pure parts, for the host tests. */
enum xz_attach_level { XZ_ATTACH_STAGED, XZ_ATTACH_FULL };
/* Lines NAME=VALUE; LEVEL=staged|full is required. Writes NAME=VALUE\0...\0\0 to table. 0 or -1. */
int xz_attach_parse(const char *text, char *table, unsigned size, enum xz_attach_level *level);
const char *xz_attach_lookup(const char *table, const char *name);
/* May this group be armed now? decks_stopped: both decks were read and neither plays. */
int xz_attach_allowed(unsigned group, enum xz_attach_level level, int decks_stopped);

/* runtime.c */
int xz_runtime_attach_start(void);   /* 0, or an xz_attach_answer */
int xz_runtime_player_known(void);
int xz_runtime_started(void);
#endif
