/* SPDX-License-Identifier: MIT */
#ifndef XZ_JOG_DISPLAY_RUNTIME_H
#define XZ_JOG_DISPLAY_RUNTIME_H
#include <stdint.h>
#include "extra_decks.h"
#include "jog_display.h"

int xz_jog_display_runtime_start(void);
void xz_jog_display_runtime_stop(void);
/* Existing connector only, after its snapshot. Bounded chunk/reduction budget. */
void xz_jog_display_runtime_service_assets(void);

/* The loaded track's cover for the jog displays. Any normal-priority thread; never the serializer. The bytes are
 * copied to an allocation of exactly their size and freed when replaced, cleared or stopped. bytes 0 clears.
 * 0: done; -1: refused size, no memory, or the display kept the slot busy (try again). */
struct xz_jog_art_key { uint32_t content; int source; uint64_t media_generation; };
int xz_jog_display_runtime_set_artwork(int deck_index,const struct xz_jog_art_key *key,const uint8_t *jpeg,uint32_t bytes);
/* UTILITY > JOG DISPLAY MODE as last read (enum xz_jd_setting). */
void xz_jog_display_runtime_set_mode(int setting);
/* What stock's own INFO and lamps read besides the deck: whether the software deck's mixer channel is live (with ON AIR
 * DISPLAY on), and JOG RING INDICATOR. Any thread, on every refresh; on_air counts as off two seconds after the last. */
void xz_jog_display_runtime_set_lights(const int on_air[2],int ring_indicator);

/* Lock-free publisher called when extra deck state updates. */
void xz_jog_display_runtime_publish_deck(int deck_index,const struct xz_extra_deck *deck,uint32_t now_ms);
void xz_jog_display_runtime_publish(const struct xz_extra_decks *decks,uint32_t now_ms);

/* Convert a published extra deck state to a Jog LCD snapshot at now_ms. */
int xz_jog_display_snapshot_from_deck(int deck_index,const struct xz_extra_deck *deck,uint64_t now_ms,struct xz_jd_snapshot *out);

/* Test seam for exercising the JogCpuCom::assemble hook without hardware. */
struct xz_jog_display_test_ops {
 void (*assemble)(void *jog_cpu_com);
 uint64_t (*now_ms)(void);
 uint32_t (*control_revision)(void);
};
void xz_jog_display_runtime_test_install(const struct xz_jog_display_test_ops *originals,void (**assemble_hook_out)(void *));
const struct xz_jd *xz_jog_display_runtime_state(int side_index);
#endif
