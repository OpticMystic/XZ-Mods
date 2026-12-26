/* SPDX-License-Identifier: MIT */
/* The waveform's columns (layered_wave_runtime.c column, the hook on ui_PlayMode_Wave_SetUpData): stock draws a column
   only where the layered waveform does not cover it. Stock's function writes the 52 pixels above the centre line and
   nothing else (firmware 1.26, every write observed in an emulator), so the surface is the same as when stock drew
   first and was drawn over. The real begin(), hook and end over a model of stock's memory. */
#define main overview_main
#include "test_layered_overview.c"
#undef main
#define COUNT 6000u
#define OWNER(d) (0x20000000u+(d)*0x100000u)
#define FLAGS(d) (0x30000000u+(d)*0x1000000u)
static uint8_t loop_flags[COUNT];
static int probing; /* begin()'s probe for plain loads fails: the model's addresses are not mapped on a host */
static int stock_memory(uint32_t address,void *out,size_t n){
 for(uint32_t d=0;d<2;d++){
  uint32_t v=0;
  if(address==0x1b31ed0u+d*32u+4u)v=0x10000000u+d*16u;
  else if(address==0x10000000u+d*16u)v=OWNER(d);
  else if(address==OWNER(d)+0x2ee10u)v=FLAGS(d);
  if(v&&n==4){memcpy(out,&v,4);return 0;}
  uint32_t at=address-FLAGS(d);
  if(address>=FLAGS(d)&&at<COUNT*16u&&at%16u==12u&&n==1&&!probing){*(uint8_t *)out=loop_flags[at/16u];return 0;}
 }
 return -1;
}
static uint16_t surface[WIDTH*268],oracle_surface[WIDTH*268];
static unsigned stock_calls;
static uint16_t stock_pixel(unsigned deck,unsigned x,unsigned d){return (uint16_t)(0x8000u|((deck*7u+x*3u+d)&0x7fffu));}
static void draw_stock(uint16_t *to,unsigned deck,unsigned x){
 for(unsigned d=0;d<EXTENT;d++)to[(CENTER(deck)-d)*WIDTH+x]=stock_pixel(deck,x,d);
}
static void XZ_WAVE_ABI fake_stock(unsigned deck,unsigned x,unsigned first,unsigned end,unsigned bg,float scale){
 (void)first;(void)end;(void)bg;(void)scale;stock_calls++;draw_stock(surface,deck,x);
}
/* A whole frame the way it was drawn until 2026-12-26: stock's column, then the layered one over it. */
static unsigned draw_oracle(const struct prepared *const p[2],unsigned first_of,unsigned step,unsigned bg){
 unsigned uncovered=0;
 for(unsigned deck=0;deck<2;deck++)for(unsigned x=0;x<WIDTH;x++){
  unsigned first=first_of+x*step,end=first+step;draw_stock(oracle_surface,deck,x);
  int covered=0;struct xz_layered_col col;
  if(p[deck]&&first<p[deck]->data.count){
   int ready=block_ready(p[deck],first,end);
   if(ready||(p[deck]->fallback.bands&&first<p[deck]->fallback_data.count)){
    struct xz_layered_data look=ready?p[deck]->data:p[deck]->fallback_data;
    if(look.kind==XZ_LAYERED_THREE_BAND)xz_layered_band_colors(look.colors);else memcpy(look.colors,colors,sizeof look.colors);
    covered=xz_layered_column(oracle_surface,WIDTH,WIDTH,268,x,CENTER(deck),EXTENT,&look,first,end,loop_flags[first],bg==1,&col);
   }
  }
  uncovered+=!covered;
 }
 return uncovered;
}
int main(void){
 stock_column=fake_stock;started=1;fixture_memory=stock_memory;
 for(unsigned i=0;i<COUNT;i++)loop_flags[i]=i%97<9?(uint8_t)(2u<<(i%3)):0;
 unsigned drawn_by_stock=0,frames=0;
 /* 3-BAND on both decks; a track that ends inside the window; STEMS partly analysed with and without a 3-BAND
    fallback; one deck without a waveform yet; stock's own waveform mode. */
 for(int kind=0;kind<6;kind++)for(unsigned bg=1;bg<=2;bg++)for(unsigned step=1;step<=3;step+=2){
  int stems=kind==2||kind==3;const struct prepared *shown[2]={NULL,NULL};
  __atomic_store_n(&mode,kind==5?XZ_WAVE_STOCK:stems?XZ_WAVE_STEMS:XZ_WAVE_THREE_BAND,__ATOMIC_RELEASE);
  for(unsigned deck=0;deck<2;deck++){
   if(kind==5||(kind==4&&deck)){publish(deck,NULL);continue;}
   struct prepared *p=calloc(1,sizeof *p);assert(p);
   uint32_t count=kind==1?1000u:COUNT;size_t bytes;
   p->physical=deck;p->mode=__atomic_load_n(&mode,__ATOMIC_ACQUIRE);
   p->load.bands=samples(count,deck+3u,&bytes);p->load.count=count;p->load.normalization=400;p->load.kind=stems?XZ_LAYERED_STEMS:XZ_LAYERED_THREE_BAND;
   p->data=(struct xz_layered_data){p->load.bands,count,400,p->load.kind,{0,0,0}};
   if(stems){
    p->blocks=count/XZ_STEM_WAVE_BLOCK+1;p->block_done=calloc(p->blocks,1);assert(p->block_done);
    for(uint32_t b=0;b<p->blocks;b++)p->block_done[b]=b%2==0;
    if(kind==2){
     p->fallback.bands=samples(count,deck+9u,&bytes);p->fallback.count=count;p->fallback.normalization=500;p->fallback.kind=XZ_LAYERED_THREE_BAND;
     p->fallback_data=(struct xz_layered_data){p->fallback.bands,count,500,XZ_LAYERED_THREE_BAND,{0,0,0}};
    }
   }
   publish(deck,p);shown[deck]=p;
  }
  unsigned from=700;memset(surface,0,sizeof surface);memset(oracle_surface,0,sizeof oracle_surface);
  stock_calls=0;xz_layered_stock_columns_v1=0;
  probing=1;xz_layered_wave_begin(surface);probing=0;
  for(unsigned deck=0;deck<2;deck++)for(unsigned x=0;x<WIDTH;x++)column(deck,x,from+x*step,from+(x+1)*step,bg,(float)step);
  assert(xz_layered_wave_native_columns(0)==WIDTH&&xz_layered_wave_native_columns(1)==WIDTH);
  xz_layered_wave_end();
  unsigned uncovered=draw_oracle(shown,from,step,bg);
  assert(!memcmp(surface,oracle_surface,sizeof surface));
  if(stock_calls!=uncovered){fprintf(stderr,"FAIL stock drew %u columns of a frame, %u of them show\n",stock_calls,uncovered);return 1;}
  assert(xz_layered_stock_columns_v1==stock_calls);
  if(kind==0)assert(!stock_calls);
  if(kind==1||kind==3||kind==4)assert(stock_calls&&stock_calls<2*WIDTH);
  if(kind==5)assert(stock_calls==2*WIDTH);
  drawn_by_stock+=stock_calls;frames++;
 }
 printf("PASS waveform columns: %u frames pixel-identical to stock's column drawn over, stock drew %u of %u columns, none under 3-BAND\n",frames,drawn_by_stock,frames*2*WIDTH);
 return 0;
}
