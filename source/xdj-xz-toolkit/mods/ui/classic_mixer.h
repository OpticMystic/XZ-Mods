/* SPDX-License-Identifier: MIT */
#ifndef XZ_CLASSIC_MIXER_H
#define XZ_CLASSIC_MIXER_H
#include "../shell/shell.h"
#include "../extra_decks.h"
#include <stddef.h>
#include "deck_layout.h"
/* Parent integration: native must contain two guarded shell snapshots, including
   XZ_SHELL_F_AUTO_CUE/auto_cue. No native reads occur here. Overview inputs are
   immutable, validated 300x34 RGB565 caches, including their original markers.
   Only overview rectangles answer seeking. Software title taps open detail;
   status rows are labels. Physical controls own transport and modes. */
struct xz_classic_mixer_view {
 const struct xz_shell_deck *native;
 const struct xz_extra_decks *extra;
 uint32_t now_ms;
 int theme;
 int layout;
 const uint16_t *native_overview[2];
 /* Optional, per deck 0..3: the channel's overview already made (xz_classic_mixer_fit_native from this
    native_overview, xz_classic_mixer_fit_wave from this deck's wave). NULL makes it from its source on every draw. */
 const uint16_t *fitted[4];
 int placeholders;            /* DECK 3 and 4 are not connected: their channels say so (extra may be NULL) */
};
struct xz_classic_mixer_rect { int x,y,w,h; };
/* One channel's overview, 188x34 pixels. A paint of the band resampled all four, about a million and a half
   instructions of its 3.7 million on the player's processor, thirty times a second, from sources that change with
   the track (decks 3 and 4) or with stock's own redraw (decks 1 and 2). */
#define XZ_CLASSIC_FIT_PIXELS (188*34)
void xz_classic_mixer_fit_native(const uint16_t *overview /* 300x34 */,uint16_t *out,size_t stride);
void xz_classic_mixer_fit_wave(const struct xz_extra_wave *,uint16_t *out,size_t stride);
/* Geometry is header-only so touch routing needs no rendering closure. The channels mirror the physical
   mixer, 3 1 2 4, in both four-deck views (decision D3b); DECK VIEW orders only the upper lanes. */
static inline const unsigned char *xz_classic_mixer_order(void){return xz_deck_layout_order(XZ_LAYOUT_MIXER);}
/* Logical deck 0..3, or -1 outside x0..799/y311..479. */
static inline int xz_classic_mixer_channel_at(int layout,int x,int y){return layout!=XZ_LAYOUT_TWO&&x>=0&&x<800&&y>=311&&y<480?xz_classic_mixer_order()[x/200]:-1;}
/* Absolute screen box; invalid logical deck returns an empty box. */
static inline struct xz_classic_mixer_rect xz_classic_mixer_overview_rect(int layout,int d){int s=-1;if(layout!=XZ_LAYOUT_TWO)for(int i=0;i<4;i++)if(xz_classic_mixer_order()[i]==d)s=i;return s<0?(struct xz_classic_mixer_rect){0,0,0,0}:(struct xz_classic_mixer_rect){s*200+6,440,188,34};}
/* Clamp x to the overview endpoints. Invalid deck/duration returns -1. */
static inline int32_t xz_classic_mixer_seek_ms(int layout,int d,int x,int32_t total){struct xz_classic_mixer_rect r=xz_classic_mixer_overview_rect(layout,d);if(!r.w||total<=0)return -1;int64_t p=(int64_t)x-r.x;if(p<0)p=0;if(p>=r.w)p=r.w-1;return (int32_t)((int64_t)p*total/(r.w-1));}
/* Native decks only: local 300x34 coordinate, only for points inside the box. */
static inline int xz_classic_mixer_native_point(int layout,int d,int x,int y,int *nx,int *ny){struct xz_classic_mixer_rect r=xz_classic_mixer_overview_rect(layout,d);if(d<0||d>1||!nx||!ny||x<r.x||x>=r.x+r.w||y<r.y||y>=r.y+r.h)return 0;*nx=(x-r.x)*299/(r.w-1);*ny=y-r.y;return 1;}
/* Returns 1 only when drawn: decks 3 and 4 live (extra->route_up), or placeholders. Requires full 800x480
   capacity; no writes outside x0..799,y311..479 or to stride padding. No allocation, IO or model mutation. */
int xz_classic_mixer_draw(uint16_t *pixels,size_t stride,size_t count,const struct xz_classic_mixer_view *view);

/* 2 DECKS while a side controls DECK 3 or 4 (FOUR_DECK.md "2 DECKS follows the sides"): that side's stock deck
   panel, x 0..399 (left) or 400..799 (right) from y 309, is the mod's, in the stock look. The whole-track
   overview and the bar under it search the software deck (the NEEDLE LOCK rule of extra_detail.h). */
#define XZ_CLASSIC_HALF_PANEL_Y 309
static inline int xz_classic_half_panel_x(int side){return side?400:0;}
static inline int xz_classic_half_panel_at(int x,int y){return x>=0&&x<800&&y>=XZ_CLASSIC_HALF_PANEL_Y&&y<480?x/400:-1;}
static inline struct xz_classic_mixer_rect xz_classic_half_overview_rect(int side){return (struct xz_classic_mixer_rect){xz_classic_half_panel_x(side)+10,421,300,46};}
/* Track position under x (clamped to the overview), or -1 for a bad side or unknown length. */
static inline int32_t xz_classic_half_seek_ms(int side,int x,int32_t total){
 if(side<0||side>1||total<=0)return -1;
 struct xz_classic_mixer_rect r=xz_classic_half_overview_rect(side);int64_t p=(int64_t)x-r.x;if(p<0)p=0;if(p>=r.w)p=r.w-1;
 return (int32_t)(p*total/(r.w-1));
}
/* deck 2 (DECK 3, left) or 3 (DECK 4, right) from view->extra. Writes only that panel. 1 when drawn. */
int xz_classic_mixer_half_draw(uint16_t *pixels,size_t stride,size_t count,const struct xz_classic_mixer_view *view,int deck);
/* After a theme map over the panel: its number box again, in its own colours. Writes only the box. */
void xz_classic_mixer_half_identity(uint16_t *pixels,size_t stride,size_t count,int deck);
#endif
