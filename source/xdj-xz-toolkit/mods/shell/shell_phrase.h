/* SPDX-License-Identifier: MIT */
#ifndef XZ_SHELL_PHRASE_H
#define XZ_SHELL_PHRASE_H
/* PLAY's phrase bar: the track's rekordbox phrases (../phrase.h) as a coloured line along the foot of the deck's
   overview, on all four decks. A track without phrases or without a beat grid has no bar, and its overview keeps
   every pixel it had. Header-only for shell_play.c. */
#include "shell_internal.h"

#define SH_PHRASE_H 4 /* the bar's height, taken from the overview's own box: its touch target stays as it was */

/* 0 (the default): rekordbox's own phrase colours, one per kind and mood, as published in Deep Symmetry's beat-link
   (https://github.com/Deep-Symmetry/beat-link, org.deepsymmetry.beatlink.Util, phraseColor).
   1: one colour per section type for every mood: intro and outro cyan / teal, verse indigo, up amber, chorus
   magenta, bridge and down violet. Build with -DXZ_PHRASE_PALETTE=1, or change the number here. */
#ifndef XZ_PHRASE_PALETTE
#define XZ_PHRASE_PALETTE 0
#endif
static const uint32_t sh_phrase_rgb[XZ_PHRASE_KINDS]={
 [XZ_PHRASE_UNKNOWN]=0xffffff,
#if XZ_PHRASE_PALETTE==0
 [XZ_PHRASE_LOW_INTRO]=0xffaab4, [XZ_PHRASE_LOW_VERSE_1]=0xa5a0ff, [XZ_PHRASE_LOW_VERSE_2]=0xbea0ff,
 [XZ_PHRASE_LOW_BRIDGE]=0xfffaa5, [XZ_PHRASE_LOW_CHORUS]=0xb9e1b9, [XZ_PHRASE_LOW_OUTRO]=0x91a0b4,
 [XZ_PHRASE_MID_INTRO]=0xe14646, [XZ_PHRASE_MID_VERSE_1]=0x506eff, [XZ_PHRASE_MID_VERSE_2]=0x5055ff,
 [XZ_PHRASE_MID_VERSE_3]=0x6450ff, [XZ_PHRASE_MID_VERSE_4]=0x7850ff, [XZ_PHRASE_MID_VERSE_5]=0x8c50ff,
 [XZ_PHRASE_MID_VERSE_6]=0xa050ff, [XZ_PHRASE_MID_BRIDGE]=0xe1d741, [XZ_PHRASE_MID_CHORUS]=0x78c37d,
 [XZ_PHRASE_MID_OUTRO]=0x738296,
 [XZ_PHRASE_HIGH_INTRO_1]=0xc80000, [XZ_PHRASE_HIGH_INTRO_2]=0xc83200, [XZ_PHRASE_HIGH_UP_1]=0x8c32ff,
 [XZ_PHRASE_HIGH_UP_2]=0x6932ff, [XZ_PHRASE_HIGH_UP_3]=0x5a32ff, [XZ_PHRASE_HIGH_DOWN]=0x9b732d,
 [XZ_PHRASE_HIGH_CHORUS_1]=0x0faa00, [XZ_PHRASE_HIGH_CHORUS_2]=0x0faa00, [XZ_PHRASE_HIGH_OUTRO_1]=0x5087c3,
 [XZ_PHRASE_HIGH_OUTRO_2]=0x5f87af,
#else
 [XZ_PHRASE_LOW_INTRO]=0x20c8d8, [XZ_PHRASE_MID_INTRO]=0x20c8d8, [XZ_PHRASE_HIGH_INTRO_1]=0x20c8d8, [XZ_PHRASE_HIGH_INTRO_2]=0x20c8d8,
 [XZ_PHRASE_LOW_OUTRO]=0x1c88a8, [XZ_PHRASE_MID_OUTRO]=0x1c88a8, [XZ_PHRASE_HIGH_OUTRO_1]=0x1c88a8, [XZ_PHRASE_HIGH_OUTRO_2]=0x1c88a8,
 [XZ_PHRASE_LOW_VERSE_1]=0x5870f0, [XZ_PHRASE_LOW_VERSE_2]=0x5870f0, [XZ_PHRASE_MID_VERSE_1]=0x5870f0, [XZ_PHRASE_MID_VERSE_2]=0x5870f0,
 [XZ_PHRASE_MID_VERSE_3]=0x5870f0, [XZ_PHRASE_MID_VERSE_4]=0x5870f0, [XZ_PHRASE_MID_VERSE_5]=0x5870f0, [XZ_PHRASE_MID_VERSE_6]=0x5870f0,
 [XZ_PHRASE_HIGH_UP_1]=0xffc020, [XZ_PHRASE_HIGH_UP_2]=0xffc020, [XZ_PHRASE_HIGH_UP_3]=0xffc020,
 [XZ_PHRASE_LOW_CHORUS]=0xff2878, [XZ_PHRASE_MID_CHORUS]=0xff2878, [XZ_PHRASE_HIGH_CHORUS_1]=0xff2878, [XZ_PHRASE_HIGH_CHORUS_2]=0xff2878,
 [XZ_PHRASE_LOW_BRIDGE]=0x9640dc, [XZ_PHRASE_MID_BRIDGE]=0x9640dc, [XZ_PHRASE_HIGH_DOWN]=0x9640dc,
#endif
};

/* The bar's height for this deck now: SH_PHRASE_H, or 0 when there is nothing to draw or place it with. */
static inline int sh_phrase_h(const struct xz_shell_deck *d) {
 return d->phrases&&d->phrase_count&&sh_has(d,XZ_SHELL_F_LOADED)&&d->loaded&&sh_has(d,XZ_SHELL_F_TOTAL)&&d->total_ms>0&&
        sh_has(d,XZ_SHELL_F_GRID)&&d->grid&&d->grid_count?SH_PHRASE_H:0;
}
/* When beat (from 1) starts in the deck's grid. Past the last beat the last interval goes on: rekordbox ends the last
   phrase up to a few beats behind the grid. */
static inline int64_t sh_phrase_ms(const struct xz_shell_deck *d, uint32_t beat) {
 uint32_t i=beat?beat-1:0,last=d->grid_count-1;
 if(i<=last)return d->grid[i].ms;
 int64_t step=last?(int64_t)d->grid[last].ms-d->grid[last-1].ms:0;
 return d->grid[last].ms+(int64_t)(i-last)*step;
}
static inline int sh_phrase_x(const struct xz_shell_deck *d, struct xz_shell_rect r, uint32_t beat) {
 int64_t ms=sh_phrase_ms(d,beat);
 return ms<=0?r.x:ms>=d->total_ms?r.x+r.w:r.x+(int)(ms*(r.w-1)/d->total_ms); /* as shell_play.c overview_x; the track's end closes the bar */
}
/* r: the bar. Phrases stand a pixel apart where they are wide enough for one. */
static inline void sh_phrase_bar(struct xz_canvas c, struct xz_shell_rect r, const struct xz_shell_deck *d) {
 xz_rect(c,r.x,r.y,r.w,r.h,SH_BLACK);
 uint32_t at=0;int x=r.x; /* where beat at is: a phrase starts where the one before it ends, one division each */
 for(uint32_t i=0;i<d->phrase_count;i++){
  const struct xz_phrase *p=&d->phrases[i];
  int x0=p->beat==at?x:sh_phrase_x(d,r,p->beat),x1=sh_phrase_x(d,r,p->end);
  at=p->end;x=x1;
  if(x1-x0>=4&&x1<r.x+r.w)x1--;
  if(x1>x0)xz_rect(c,x0,r.y,x1-x0,r.h,sh_phrase_rgb[p->kind<XZ_PHRASE_KINDS?p->kind:XZ_PHRASE_UNKNOWN]);
 }
}
#endif
