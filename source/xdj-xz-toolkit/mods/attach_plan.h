/* SPDX-License-Identifier: MIT */
#ifndef XZ_ATTACH_PLAN_H
#define XZ_ATTACH_PLAN_H
#include <stdint.h>
/* Which hooks may be armed in a running player, and with which others. The words of one group are written in
 * order of the rows, while one thread of ours holds each core. A hook without a row is refused.
 * The groups are armed in this order. */
enum xz_attach_group {
    XZ_ATTACH_FILES,    /* Link file service, jog display */
    XZ_ATTACH_DATABASE, /* Device Library Plus, classic LOAD and its menu */
    XZ_ATTACH_TRACKS,   /* track in RAM and what the screen shows of it */
    XZ_ATTACH_USB,      /* USB STOP, removal, recorder end, umount */
    XZ_ATTACH_SCREEN,   /* windows, skin, waveforms; the display receiver starts right after it */
    XZ_ATTACH_KEYS,     /* touch, keys, encoder, lights, PC control */
    XZ_ATTACH_AUDIO,    /* everything the audio callback runs, and the load that feeds it */
    XZ_ATTACH_GROUPS
};
struct xz_attach_row { uint32_t address; unsigned char group; const char *symbol; };
extern const struct xz_attach_row xz_attach_rows[];
extern const unsigned xz_attach_row_count;
int xz_attach_place_of(uint32_t address); /* xz_hot_group_of (hot_hook.h) */
const char *xz_attach_group_name(unsigned group);
#endif
