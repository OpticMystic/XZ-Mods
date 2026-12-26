/* SPDX-License-Identifier: MIT */
/* A DECK 3/4 lane's columns are stepped, not divided (extra_lane.c draw_lane), and its mirrored rows are copied: the
   real renderer against the divided form of every column and pixel, over random tracks, zooms and positions. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#error lane acceptance requires active assertions
#endif
#include "extra_lane.c"
static uint16_t pixels[WIDTH*XZ_WAVE_HEIGHT];
static struct xz_extra_lane_marks marks;
int main(void){
 srand(7);unsigned columns=0,rows_checked=0;
 static struct xz_extra_column wave[500000];for(unsigned i=0;i<500000;i++)wave[i]=(struct xz_extra_column){(uint8_t)rand(),(uint8_t)rand(),(uint8_t)rand()};
 for(int round=0;round<3000;round++){
  struct xz_extra_deck d={0};d.loaded=1;d.known=K(ELAPSED)|K(WAVE);
  uint32_t count=round%5==0?1u+(uint32_t)rand()%600u:1u+(uint32_t)rand()%500000u;
  uint32_t span=round%7==0?1u+(uint32_t)rand()%5000u:1000u+(uint32_t)rand()%3600000u;
  if(round%3==0)span=(uint32_t)((uint64_t)count*1000u/150u)+1u; /* the usual 150 samples a second */
  d.wave=(struct xz_extra_wave){wave,count,span,381};d.elapsed_ms=(int32_t)((uint64_t)(unsigned)rand()%((uint64_t)span+4000u));
  if(round%11==0)d.elapsed_ms=0;
  if(round%4==0){d.known|=K(LOOP);d.loop.active=1;d.loop.in_ms=d.elapsed_ms;d.loop.out_ms=d.elapsed_ms+1+rand()%3000;}
  uint32_t zoom=round%6==0?1u+(uint32_t)rand()%200000u:round%2?6667u:3333u*(1u+(uint32_t)rand()%8u);
  struct xz_extra_lane_view view={1000,zoom,(unsigned)(round&1),1};int full=round%3==1;unsigned height=full?FULL:LANE,y=full?XZ_TWO_LANE_Y(1):68u*(unsigned)(round%3);
  assert((full?xz_extra_lane_draw_full:xz_extra_lane_draw_wave)(pixels,WIDTH,WIDTH*XZ_WAVE_HEIGHT,y,3u+(unsigned)(round&1),&d,&view,&marks));
  int32_t pos;assert(xz_extra_lane_position_ms(&d,1000,&pos));
  struct xz_layered_data look={(const uint8_t *)wave,count,381,XZ_LAYERED_THREE_BAND,{0,0,0}};int64_t span_us=(int64_t)span*1000;
  uint16_t layer[3];xz_layered_band_colors(look.colors);three_band(layer,&look);
  struct xz_layered_col want[WIDTH];
  for(unsigned x=0;x<WIDTH;x++){
   memset(&want[x],0,sizeof want[x]);int64_t t0=(int64_t)pos*1000+((int64_t)x-PLAYHEAD)*zoom;
   if(t0>=0&&t0<span_us){
    uint32_t first=(uint32_t)(t0*count/span_us),end=(uint32_t)((t0+zoom)*count/span_us);
    if(end>count)end=count;
    if(end<=first)end=first+1;
    xz_layered_heights(&look,first,end,EXTENT,&want[x]);
   }
   if(want[x].valid!=marks.col[x].valid||(want[x].valid&&memcmp(want[x].h,marks.col[x].h,3))){
    fprintf(stderr,"FAIL lane column %u: count %u span %u pos %d zoom %u\n",x,count,span,pos,zoom);return 1;
   }
   columns+=want[x].valid;
  }
  /* The body away from the playhead, loop edges and the tag: each pixel from the rule, both halves. */
  int64_t in=(int64_t)d.loop.in_ms*1000,out=(int64_t)d.loop.out_ms*1000;
  for(unsigned r=0;r<height;r++){
   int k=body_d(xz_wave_lane_row(r,height));if(k<0||r<20)continue;
   rows_checked++;
   for(unsigned x=0;x<WIDTH;x++){
    int64_t t0=(int64_t)pos*1000+((int64_t)x-PLAYHEAD)*zoom;
    if(x==PLAYHEAD||x==PLAYHEAD+1)continue;
    if(d.loop.active&&((int)x==x_of(d.loop.in_ms,pos,zoom)||(int)x==x_of(d.loop.out_ms,pos,zoom)-1))continue;
    unsigned v=EXTENT-(unsigned)k;uint16_t grade=view.background==1?rgb(v,v,v):rgb(0,v,2*v);
    uint16_t expect=want[x].valid&&(unsigned)k<want[x].h[0]?three_band_pixel(layer,&want[x],(unsigned)k):d.loop.active&&t0>=in&&t0<out?LOOP_TINT:grade;
    if(pixels[(y+r)*WIDTH+x]!=expect){fprintf(stderr,"FAIL lane pixel %u,%u round %d\n",x,r,round);return 1;}
   }
  }
 }
 printf("PASS lane steps: %u wave columns and %u body rows as the divided form draws them\n",columns,rows_checked);
 return 0;
}
