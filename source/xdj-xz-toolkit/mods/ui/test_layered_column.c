/* SPDX-License-Identifier: MIT */
/* xz_layered_column draws a waveform column as one run per layer. Its pixels are those of the per-pixel form it
   replaced (kept below, as it was), for every stack of heights, both kinds, every flag, both backgrounds and custom
   colours. The per-pixel form asked xz_layered_pixel for each of a column's rows: a call, a layer search and, for
   stems, a division, 1072 columns a frame inside the player's own waveform draw. */
#include "layered_wave.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef NDEBUG
#error "Layered column acceptance requires active assertions"
#endif
static uint16_t rgb(unsigned r,unsigned g,unsigned b){return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));}
/* The column as layered_wave.c drew it before the runs. */
static int reference_column(uint16_t *pixels,size_t stride,unsigned width,unsigned height,
 unsigned x,unsigned center,unsigned extent,const struct xz_layered_data *data,
 uint32_t first,uint32_t end,unsigned flags,unsigned mono,struct xz_layered_col *out){
 if(out)out->valid=0;
 if(!pixels||!data||!data->bands||!data->normalization||data->normalization>1020||
    !width||stride<width||x>=width||center>=height||!extent||extent>center+1||extent>52||
    first>=data->count||end>data->count||end<first||end-first>4096)return 0;
 if(end==first)end=first+1;
 struct xz_layered_col col;
 if(!xz_layered_heights(data,first,end,extent,&col))return 0;
 for(unsigned d=0;d<extent;d++){
  unsigned v=extent-d;uint16_t c=mono?rgb(v,v,v):rgb(0,v,2*v);
  if(flags&4)c=0x3186;if(flags&10)c=0xb300;
  int layer=xz_layered_pixel(data,&col,d);if(layer>=0)c=(uint16_t)layer;
  pixels[(center-d)*stride+x]=c;
 }
 if(out)*out=col;
 return 1;
}
enum { STRIDE=24,WIDTH=20,HEIGHT=60,PIXELS=STRIDE*HEIGHT,GUARD=STRIDE };
static uint16_t got[PIXELS+2*GUARD],want[PIXELS+2*GUARD];
static uint32_t seed=0x1234567u;
static uint32_t next(void){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}
static unsigned long compared;
static void same(const struct xz_layered_data *data,unsigned x,unsigned center,unsigned extent,uint32_t first,uint32_t end,
                 unsigned flags,unsigned mono,unsigned width,size_t stride,unsigned height){
 for(unsigned i=0;i<PIXELS+2*GUARD;i++)got[i]=want[i]=(uint16_t)(0x5a5a^i);
 struct xz_layered_col a={{9,9,9},9},b={{9,9,9},9};
 int r1=xz_layered_column(got+GUARD,stride,width,height,x,center,extent,data,first,end,flags,mono,&a);
 int r2=reference_column(want+GUARD,stride,width,height,x,center,extent,data,first,end,flags,mono,&b);
 assert(r1==r2&&!memcmp(got,want,sizeof got)&&!memcmp(&a,&b,sizeof a));
 /* Without the heights asked for: the same pixels. */
 for(unsigned i=0;i<PIXELS+2*GUARD;i++)got[i]=(uint16_t)(0x5a5a^i);
 assert(xz_layered_column(got+GUARD,stride,width,height,x,center,extent,data,first,end,flags,mono,NULL)==r2);
 assert(!memcmp(got,want,sizeof got));
 compared++;
}
int main(void){
 static const unsigned flag_set[]={0,1,2,4,6,8,10,12,14,15,255};
 static const uint16_t colour_set[][3]={{0,0,0},{0xf800,0x07e0,0x001f},{0xffff,0x0001,0x8410},{0x2cbf,0xf9c6,0x368b},{0,0x07e0,0}};
 /* Every stack of three heights a 52-row column can have, in both kinds: one sample whose bands are the layers. */
 for(unsigned kind=0;kind<2;kind++)for(unsigned total=0;total<=52;total++)for(unsigned inner=0;inner<=total;inner++)for(unsigned core=0;core<=inner;core++){
  uint8_t bands[3]={(uint8_t)(total-inner),(uint8_t)(inner-core),(uint8_t)core};
  struct xz_layered_data data={bands,1,52,kind,{0x2cbf,0xf9c6,0x368b}};
  struct xz_layered_col col;assert(xz_layered_heights(&data,0,1,52,&col)&&col.h[0]==total&&col.h[1]==inner&&col.h[2]==core);
  same(&data,7,55,52,0,1,(total+inner)&1?0:4*(core&1),(total^core)&1,WIDTH,STRIDE,HEIGHT);
 }
 /* Every flag, both backgrounds, standard and custom colours, every extent, over taller and clipped stacks. */
 for(unsigned kind=0;kind<2;kind++)for(unsigned f=0;f<sizeof flag_set/sizeof *flag_set;f++)for(unsigned mono=0;mono<2;mono++)
  for(unsigned c=0;c<sizeof colour_set/sizeof *colour_set;c++)for(unsigned extent=1;extent<=52;extent++){
   uint8_t bands[3]={(uint8_t)(next()%200),(uint8_t)(next()%120),(uint8_t)(next()%90)};
   struct xz_layered_data data={bands,1,1+next()%1020,kind,{colour_set[c][0],colour_set[c][1],colour_set[c][2]}};
   same(&data,next()%WIDTH,extent-1+next()%(HEIGHT-extent+1),extent,0,1,flag_set[f],mono,WIDTH,STRIDE,HEIGHT);
  }
 /* Many samples to a column (zoomed out), ranges and rejected arguments. */
 {
  static uint8_t track[600*3];for(unsigned i=0;i<sizeof track;i++)track[i]=(uint8_t)(next()%86);
  for(unsigned n=0;n<40000;n++){
   struct xz_layered_data data={track,600,1+next()%1020,next()&1,{(uint16_t)next(),(uint16_t)next(),(uint16_t)(next()&1?next():0)}};
   uint32_t first=next()%620,end=first+next()%40;
   unsigned extent=next()%56,center=next()%64,x=next()%26;
   if(next()%16==0)end=first; /* an empty range draws its first sample */
   if(next()%64==0)data.normalization=next()&1?0:1021;
   if(next()%64==0)data.bands=NULL;
   same(&data,x,center,extent,first,end,next()&15,next()&1,WIDTH,STRIDE,HEIGHT);
  }
  struct xz_layered_data data={track,600,300,XZ_LAYERED_STEMS,{0xf800,0x07e0,0x001f}};
  same(&data,0,51,52,0,4096,0,0,WIDTH,STRIDE,HEIGHT);same(&data,0,51,52,0,4097,0,0,WIDTH,STRIDE,HEIGHT);
  same(&data,0,51,52,10,5,0,0,WIDTH,STRIDE,HEIGHT);same(&data,0,51,52,0,1,0,0,WIDTH,WIDTH-1,HEIGHT);
  same(&data,0,51,52,0,1,0,0,0,STRIDE,HEIGHT);
  assert(!xz_layered_column(NULL,STRIDE,WIDTH,HEIGHT,0,51,52,&data,0,1,0,0,NULL));
  assert(!xz_layered_column(got+GUARD,STRIDE,WIDTH,HEIGHT,0,51,52,NULL,0,1,0,0,NULL));
 }
 /* The CLASSIC frame: 1072 columns of 52 rows. Informative only (the host is not the player). */
 {
  static uint16_t surface[536*268],other[536*268];static uint8_t track[4096*3];
  for(unsigned i=0;i<sizeof track;i++)track[i]=(uint8_t)(20+next()%60);
  double took[2][2];
  for(unsigned kind=0;kind<2;kind++){
   struct xz_layered_data data={track,4096,240,kind,{0x2cbf,0xf9c6,0x368b}};
   for(int which=0;which<2;which++){
    struct timespec a,b;clock_gettime(CLOCK_MONOTONIC,&a);
    for(unsigned frame=0;frame<200;frame++)for(unsigned deck=0;deck<2;deck++)for(unsigned x=0;x<536;x++){
     uint32_t first=(frame*3+x*2)%4090;
     if(which)assert(xz_layered_column(surface,536,536,268,x,65+deck*136,52,&data,first,first+2,0,0,NULL));
     else assert(reference_column(other,536,536,268,x,65+deck*136,52,&data,first,first+2,0,0,NULL));
    }
    clock_gettime(CLOCK_MONOTONIC,&b);
    took[kind][which]=((double)(b.tv_sec-a.tv_sec)*1e6+(double)(b.tv_nsec-a.tv_nsec)/1e3)/200.0;
   }
   assert(!memcmp(surface,other,sizeof surface));
  }
  printf("host microseconds per 1072-column frame: 3-band %.0f -> %.0f, stems %.0f -> %.0f\n",
   took[0][0],took[0][1],took[1][0],took[1][1]);
 }
 printf("PASS layered column runs: %lu columns pixel-identical to the per-pixel form (all 52-row height stacks, both kinds, flags, backgrounds, colours, extents, ranges, rejections)\n",compared);
 return 0;
}
