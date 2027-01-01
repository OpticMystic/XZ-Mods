/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
/* The phrase bar on PLAY (shell_phrase.h): four rows along the foot of a deck's overview, on 2 DECKS, 4 DECKS and the
   mixer order. Pinned here:
   - rekordbox's colours at the places the beat grid gives, a pixel apart, in the high, mid and low moods;
   - only that deck's overview changes: no other pixel of the frame, no touch target, no search position;
   - no phrases, no grid, no length or no track: the frame is what it was without the bar;
   - the playhead crosses the bar; it is there while the deck has no waveform;
   - grids shorter than the phrases, phrases past the track's end, 1,024 phrases, unknown kinds and wild times stay
     inside the bar. */
#include "four_deck_fixtures.h"
#include "shell_internal.h"
#include "../ui/layout_cycle.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W=XZ_SHELL_WIDTH, H=XZ_SHELL_HEIGHT, BAR=4 };
static struct fx_track track;
static uint16_t before[W*H],after[W*H];
static uint16_t rgb565(uint32_t c){return (uint16_t)(((c>>8)&0xf800)|((c>>5)&0x7e0)|((c>>3)&31));}
/* Eight kinds of each mood with the colours rekordbox gives them (beat-link, Util.phraseColor): written out here so
   that a changed table fails. */
struct look { uint8_t kind; uint32_t rgb; };
static const struct look looks[3][8]={
 {{XZ_PHRASE_HIGH_INTRO_1,0xc80000},{XZ_PHRASE_HIGH_UP_1,0x8c32ff},{XZ_PHRASE_HIGH_UP_2,0x6932ff},{XZ_PHRASE_HIGH_UP_3,0x5a32ff},
  {XZ_PHRASE_HIGH_CHORUS_1,0x0faa00},{XZ_PHRASE_HIGH_DOWN,0x9b732d},{XZ_PHRASE_HIGH_OUTRO_1,0x5087c3},{XZ_PHRASE_HIGH_OUTRO_2,0x5f87af}},
 {{XZ_PHRASE_MID_INTRO,0xe14646},{XZ_PHRASE_MID_VERSE_1,0x506eff},{XZ_PHRASE_MID_VERSE_2,0x5055ff},{XZ_PHRASE_MID_VERSE_4,0x7850ff},
  {XZ_PHRASE_MID_VERSE_6,0xa050ff},{XZ_PHRASE_MID_BRIDGE,0xe1d741},{XZ_PHRASE_MID_CHORUS,0x78c37d},{XZ_PHRASE_MID_OUTRO,0x738296}},
 {{XZ_PHRASE_LOW_INTRO,0xffaab4},{XZ_PHRASE_LOW_VERSE_1,0xa5a0ff},{XZ_PHRASE_LOW_VERSE_2,0xbea0ff},{XZ_PHRASE_LOW_BRIDGE,0xfffaa5},
  {XZ_PHRASE_LOW_CHORUS,0xb9e1b9},{XZ_PHRASE_LOW_OUTRO,0x91a0b4},{XZ_PHRASE_UNKNOWN,0xffffff},{250,0xffffff}}};
/* Beats 1, 97, 193...: eight phrases of 96 beats, 768 of the fixture's 794. */
static struct xz_phrase eight[3][8];
static struct xz_shell_model model;
static struct xz_shell shell;
static int decks_of(int layout){return layout==XZ_LAYOUT_TWO?2:4;}
static void start(int layout){
 xz_shell_init(&shell);
 if(layout==XZ_LAYOUT_TWO)fx_model_full(&model,&track);else fx_model_four(&model,&track);
 model.layout_preference=layout+1;model.play_view_count=decks_of(layout);model.wave_order=layout==XZ_LAYOUT_MIXER;
 for(int d=0;d<4;d++)model.deck[d].elapsed_ms=0;
}
static void render(uint16_t *out){memset(out,0x5a,sizeof before);assert(xz_shell_render(&shell,&model,out,W));}
static struct xz_shell_rect overview(int d){return xz_shell_play_rect(&model,XZ_SHELL_R_OVERVIEW,d);}
static struct xz_shell_rect bar(int d){struct xz_shell_rect r=overview(d);return (struct xz_shell_rect){r.x,r.y+r.h-BAR,r.w,BAR};}
static int in(struct xz_shell_rect r,int x,int y){return x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h;}
static void only_the_overview(int d){
 struct xz_shell_rect r=overview(d);
 for(int y=0;y<H;y++)for(int x=0;x<W;x++)if(before[y*W+x]!=after[y*W+x]&&!in(r,x,y)){
  fprintf(stderr,"RED deck %d: pixel %d,%d outside the overview changed\n",d+1,x,y);exit(1);
 }
}
static void set(int d,const struct xz_phrase *p,uint32_t n){model.deck[d].phrases=p;model.deck[d].phrase_count=n;}
static void colours(int layout){
 for(int d=0;d<decks_of(layout);d++)for(int mood=0;mood<3;mood++){
  start(layout);render(before);set(d,eight[mood],8);render(after);only_the_overview(d);
  struct xz_shell_rect r=bar(d);
  for(int i=0;i<8;i++){
   int x0=r.x+(int)((int64_t)fx_beat_ms(i*96)*(r.w-1)/FX_TOTAL_MS),x1=r.x+(int)((int64_t)fx_beat_ms((i+1)*96)*(r.w-1)/FX_TOTAL_MS)-1;
   for(int y=r.y;y<r.y+r.h;y++){
    for(int x=x0+(i?0:1);x<x1;x++)if(after[y*W+x]!=rgb565(looks[mood][i].rgb)){ /* x0 of the first is the playhead */
     fprintf(stderr,"RED layout %d deck %d mood %d phrase %d: %04x at %d,%d, not %04x\n",layout,d+1,mood+1,i,after[y*W+x],x,y,rgb565(looks[mood][i].rgb));exit(1);
    }
    assert(after[y*W+x1]==0); /* the gap, and after the last phrase the empty rest */
   }
  }
  for(int x=r.x+(int)((int64_t)fx_beat_ms(768)*(r.w-1)/FX_TOTAL_MS);x<r.x+r.w;x++)assert(after[(r.y+1)*W+x]==0);
  /* The waveform keeps the rest of the box, drawn to its new height. */
  struct xz_shell_rect box=overview(d);box.h-=BAR;int wave=0;
  static uint16_t alone[W*H];memset(alone,0,sizeof alone);
  sh_deck_overview_box((struct xz_canvas){alone,W,W,H,0},box,1,0,&shell,&model,d,1,box.x);
  for(int y=box.y;y<r.y;y++)for(int x=r.x+1;x<r.x+r.w/2;x++){assert(after[y*W+x]==alone[y*W+x]);wave+=alone[y*W+x]!=0;} /* right of it NEEDLE LOCK may show */
  assert(wave>r.w*2);
 }
}
static void nothing_to_draw(int layout){
 static const int fields[]={XZ_SHELL_F_GRID,XZ_SHELL_F_TOTAL,XZ_SHELL_F_LOADED};
 for(int d=0;d<decks_of(layout);d++){
  for(int k=0;k<3;k++){
   start(layout);model.deck[d].known&=~XZ_SHELL_KNOWN(fields[k]);render(before);set(d,eight[0],8);render(after);
   assert(!memcmp(before,after,sizeof before));
  }
  start(layout);render(before);set(d,NULL,8);render(after);assert(!memcmp(before,after,sizeof before));
  set(d,eight[0],0);render(after);assert(!memcmp(before,after,sizeof before));
  model.deck[d].grid=NULL;render(before);set(d,eight[0],8);render(after);assert(!memcmp(before,after,sizeof before));
 }
}
static void over_the_bar(int layout){
 for(int d=0;d<decks_of(layout);d++){
  start(layout);set(d,eight[0],8);model.deck[d].elapsed_ms=fx_beat_ms(400);model.deck[d].playing=0;
  model.deck[d].elapsed_at_ms=0;render(after);
  struct xz_shell_rect r=bar(d);int x=r.x+(int)((int64_t)fx_beat_ms(400)*(r.w-1)/FX_TOTAL_MS);
  for(int y=r.y;y<r.y+r.h;y++)assert(after[y*W+x]==rgb565(SH_PLAYHEAD));
  /* No waveform yet, or none left (the USB out): the phrases stay as long as the runtime has them. */
  model.deck[d].known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_OVERVIEW)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE));render(after);
  assert(after[(r.y+1)*W+r.x+2]==rgb565(looks[0][0].rgb));
  /* A finger still searches the same place, over the bar too. */
  for(int px=r.x;px<r.x+r.w;px+=17)assert(xz_shell_overview_ms(&model,FX_TOTAL_MS,px,d)==(int32_t)((int64_t)(px-r.x)*FX_TOTAL_MS/(r.w-1)));
 }
}
/* The same model without and with its phrases. */
static void drawn(int d){
 const struct xz_phrase *p=model.deck[d].phrases;uint32_t n=model.deck[d].phrase_count;
 set(d,NULL,0);render(before);set(d,p,n);render(after);only_the_overview(d);
}
static void bounds(int layout){
 static struct xz_phrase many[XZ_PHRASE_CAP];
 for(unsigned i=0;i<XZ_PHRASE_CAP;i++)many[i]=(struct xz_phrase){(uint16_t)(1+i*3),(uint16_t)(4+i*3),(uint8_t)i};
 static const struct xz_phrase late[2]={{700,790,XZ_PHRASE_HIGH_CHORUS_1},{790,65535,XZ_PHRASE_HIGH_OUTRO_1}};
 static const struct xz_phrase wild[4]={{0,1,XZ_PHRASE_HIGH_DOWN},{65535,1,XZ_PHRASE_HIGH_DOWN},{9,9,XZ_PHRASE_HIGH_DOWN},{1,65535,XZ_PHRASE_HIGH_DOWN}};
 static struct xz_shell_beat odd[3]={{-900000,1},{2147483647,2},{2147483647,3}};
 for(int d=0;d<decks_of(layout);d++){
  start(layout);struct xz_shell_rect r=bar(d);
  set(d,many,XZ_PHRASE_CAP);drawn(d);
  /* The last phrase runs to the track's end and closes the bar. */
  set(d,late,2);drawn(d);assert(after[(r.y+1)*W+r.x+r.w-1]==rgb565(0x5087c3));
  /* A grid of one beat places nothing past it; of two it goes on at their distance. */
  model.deck[d].grid_count=1;drawn(d);
  model.deck[d].grid_count=2;set(d,eight[0],8);drawn(d);
  assert(after[(r.y+1)*W+r.x+(int)((int64_t)fx_beat_ms(100)*(r.w-1)/FX_TOTAL_MS)]==rgb565(looks[0][1].rgb));
  set(d,wild,4);drawn(d);
  model.deck[d].grid=odd;model.deck[d].grid_count=3;set(d,many,XZ_PHRASE_CAP);drawn(d);
  model.deck[d].total_ms=1;drawn(d);
 }
}
int main(void){
 fx_track_build(&track,7);
 for(int mood=0;mood<3;mood++)for(int i=0;i<8;i++)eight[mood][i]=(struct xz_phrase){(uint16_t)(1+i*96),(uint16_t)(97+i*96),looks[mood][i].kind};
 static const int layouts[]={XZ_LAYOUT_TWO,XZ_LAYOUT_FOUR,XZ_LAYOUT_MIXER};
 for(unsigned i=0;i<3;i++){colours(layouts[i]);nothing_to_draw(layouts[i]);over_the_bar(layouts[i]);bounds(layouts[i]);}
 puts("PASS phrase bar: rekordbox colours on the beat grid, decks 1-4, the overview only, absent without phrases, bounded");
 return 0;
}
