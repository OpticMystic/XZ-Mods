/* SPDX-License-Identifier: MIT */
#ifndef XZ_NATIVE_WAVE_H
#define XZ_NATIVE_WAVE_H
#include <stddef.h>
#include <stdint.h>
#include "wave_viewport.h"

#define XZ_NATIVE_WAVE_PIXELS (536u * 268u)
#define XZ_NATIVE_WAVE_ROW1_Y XZ_WAVE_LANE_HEIGHT
#define XZ_NATIVE_WAVE_ROW2_Y (XZ_WAVE_SECOND_LANE_Y + XZ_WAVE_LANE_HEIGHT)
#define XZ_NATIVE_WAVE_ROW_HEIGHT XZ_WAVE_CONTROL_HEIGHT
#define XZ_NATIVE_WAVE_ROWS_PIXELS (536u * XZ_NATIVE_WAVE_ROW_HEIGHT * 2u)

/* Values read by the hook adapter from the qualified 1.26 addresses.
   The adapter must revoke touch geometry whenever this snapshot stops passing
   the gate, even when no new waveform frame arrives. */
struct xz_native_wave_scene {
    int enabled, panel_open;
    uintptr_t window_table, control_table, control_set, control_clear;
    unsigned scene_index, visible;
    uintptr_t gr, hw;
    unsigned width, height, pixel_type, flags;
    int x, y, right, bottom;
    uint64_t lifecycle_epoch;
};
struct xz_native_wave_pair {
    int captured;
    uintptr_t thread;
    struct xz_native_wave_scene scene;
    uint16_t *pixels;
};
typedef int (*xz_native_wave_render)(void *context,uint16_t *pixels,
                                    size_t count,size_t stride,int width,int height);
typedef void (*xz_native_wave_style)(uint16_t *,uint32_t);
/* Once at start-up, before the first frame: the stem rows' buffer (xz_draw_slots.h). */
void xz_native_wave_prepare(void);
int xz_native_wave_scene_valid(const struct xz_native_wave_scene *);
void xz_native_wave_reset(struct xz_native_wave_pair *);
/* Call after stock GR lock. The adapter supplies only freshly returned outputs,
   never stale outputs from a failed lock. It must preserve stock's return. */
int xz_native_wave_capture(struct xz_native_wave_pair *,const struct xz_native_wave_scene *,
                           uintptr_t caller,uintptr_t thread,uint16_t *pixels,int pitch);
/* Call before stock Task unlock, then preserve its return. Every call consumes
   the pair. Scratch must be private to this invocation and not overlap pixels.
   Snapshot reads and pixels require the native window's still-held lock. This
   helper does not prove concurrent destroy/recreate safety on the device. */
int xz_native_wave_finish(struct xz_native_wave_pair *,const struct xz_native_wave_scene *,
                         uintptr_t thread,uintptr_t hw,uint16_t *scratch,size_t count,
                         xz_native_wave_render,void *context);
int xz_native_wave_finish_styled(struct xz_native_wave_pair *,const struct xz_native_wave_scene *,
                         uintptr_t thread,uintptr_t hw,uint16_t *scratch,size_t count,
                         xz_native_wave_render,void *context,xz_native_wave_style,int stem_layout);
/* The same, then after draws over the finished surface in its final geometry (stem rows placed). */
int xz_native_wave_finish_styled_after(struct xz_native_wave_pair *,const struct xz_native_wave_scene *,
                         uintptr_t thread,uintptr_t hw,uint16_t *scratch,size_t count,
                         xz_native_wave_render,void *context,xz_native_wave_style,int stem_layout,
                         xz_native_wave_style after);
/* Four decks (wave_viewport.h): the native lanes shrink into the four-deck layout, extra draws
   DECK 3 and DECK 4 into their lanes, then style themes the whole surface. Stem rows are not drawn;
   the saved stem layout returns on the first frame after the route goes down. Same pairing,
   identity and transactional rules as finish_styled. */
int xz_native_wave_finish_four(struct xz_native_wave_pair *,const struct xz_native_wave_scene *,
                         uintptr_t thread,uintptr_t hw,uint16_t *scratch,size_t count,int order,
                         xz_native_wave_style extra,xz_native_wave_style style);
/* 2 DECKS with a side on DECK 3 or 4 (pair as extra_lane.h xz_two_frame): halves draws the software halves over
   the stock surface, style themes it once (layer pixels kept), then the native side alone takes its stem layout
   and rows, and after draws over the finished surface (the notice banner). Same pairing, identity and
   transactional rules as finish_styled. */
int xz_native_wave_finish_pair(struct xz_native_wave_pair *,const struct xz_native_wave_scene *,
                         uintptr_t thread,uintptr_t hw,uint16_t *scratch,size_t count,
                         xz_native_wave_render,void *context,int stem_layout,unsigned pair,
                         xz_native_wave_style halves,xz_native_wave_style style,xz_native_wave_style after);
#endif
