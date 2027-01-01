/* SPDX-License-Identifier: MIT */
/* CLASSIC's 3-BAND / STEMS overview (layered_wave_runtime.c xz_layered_overview, inside stock's window unlock): its
   column heights are made once when a track is published. The real file, its publish() and its overview; the samples
   are unreadable while an overview is drawn, so a repaint that scans the track again stops the test. */
#define _GNU_SOURCE
#include <assert.h>
#include <signal.h>
#include <sys/mman.h>
#ifdef NDEBUG
#error overview acceptance requires active assertions
#endif
#include "layered_wave_runtime.c"
int xz_pc_stems_native_source(unsigned physical,struct xz_pc_stem_source *out){(void)physical;memset(out,0,sizeof *out);return 0;}
int xz_pc_wave_native_stamp(unsigned slot,struct xz_pc_wave_stamp *out){(void)slot;(void)out;return 0;}
int xz_pc_wave_current(unsigned a,unsigned b,uint32_t c,uint32_t d,uint32_t e){(void)a;(void)b;(void)c;(void)d;(void)e;return 0;}
int xz_pc_wave_load(unsigned a,struct xz_wave_load *b,unsigned *c,uint32_t *d,uint32_t *e){(void)a;(void)b;(void)c;(void)d;(void)e;return -1;}
void xz_pc_wave_state(void){}
/* unreadable unless a test serves it (test_layered_columns.c): the published copy stays */
static int (*fixture_memory)(uint32_t address,void *out,size_t n);
int xz_read_memory(uint32_t address,void *out,size_t n){return fixture_memory?fixture_memory(address,out,n):-1;}
int xz126_deck_source_read(xz126_read_fn r,void *c,uint32_t e,unsigned d,struct xz126_deck_source *s){(void)r;(void)c;(void)e;(void)d;(void)s;return -1;}
int xz_wave_load_three_band(const char *path,struct xz_wave_load *out){(void)path;(void)out;return -1;}
int xz_wave_load_stems_with(const char *path,struct xz_wave_load *out,int (*cancelled)(void *),void *context){(void)cancelled;(void)context;(void)path;(void)out;return -1;}
void xz_wave_load_free(struct xz_wave_load *out){memset(out,0,sizeof *out);}
uint32_t xz_wave_normalization(const uint8_t *b,uint32_t c,unsigned k){(void)b;(void)c;(void)k;return 765;}
uint32_t xz_wave_normalization_masked(const uint8_t *b,uint32_t c,unsigned k,const uint8_t *d,uint32_t n,uint32_t w){(void)b;(void)c;(void)k;(void)d;(void)n;(void)w;return 765;}
void xz_log(const char *line){(void)line;}
int xz_hook_arm(uint32_t a,const unsigned char guard[8],void *fn,void **old){(void)a;(void)guard;(void)fn;(void)old;return -1;}
static void scanned(int signal){
 (void)signal;static const char text[]="FAIL overview: a stock repaint reads the whole track's samples again on its interface thread\n";
 if(write(2,text,sizeof text-1)<0)_exit(3);
 _exit(1);
}
static uint8_t *samples(uint32_t count,unsigned seed,size_t *bytes){
 *bytes=((size_t)count*3+4095)/4096*4096;
 uint8_t *b=mmap(NULL,*bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(b!=MAP_FAILED);
 for(size_t i=0;i<(size_t)count*3;i++){seed=seed*1103515245u+12345u;b[i]=(uint8_t)(seed>>17);}
 return b;
}
/* The overview as every repaint used to make it. */
static void oracle(uint16_t *pixels,const struct prepared *p,const uint16_t colors3[3]){
 for(unsigned x=0;x<OVERVIEW_W;x++){
  if(cue_column(pixels,x)||cue_column(pixels,x+1)||(x&&cue_column(pixels,x-1)))continue;
  uint32_t first=(uint32_t)((uint64_t)x*p->data.count/OVERVIEW_W),end=(uint32_t)((uint64_t)(x+1)*p->data.count/OVERVIEW_W);
  struct xz_layered_col c;struct xz_layered_data look=p->data;
  if(block_ready(p,first,end)){if(!xz_layered_heights(&p->data,first,end,OVERVIEW_H,&c))continue;}
  else{
   if(!p->fallback.bands||!p->fallback_data.count)continue;
   first=(uint32_t)((uint64_t)x*p->fallback_data.count/OVERVIEW_W);end=(uint32_t)((uint64_t)(x+1)*p->fallback_data.count/OVERVIEW_W);
   if(!xz_layered_heights(&p->fallback_data,first,end,OVERVIEW_H,&c))continue;
   look=p->fallback_data;
  }
  if(look.kind==XZ_LAYERED_THREE_BAND)xz_layered_band_colors(look.colors);else memcpy(look.colors,colors3,sizeof look.colors);
  for(unsigned d=0;d<OVERVIEW_H;d++){int v=xz_layered_pixel(&look,&c,d);pixels[(OVERVIEW_H-1-d)*OVERVIEW_W+x]=v<0?0:(uint16_t)v;}
 }
}
int main(void){
 signal(SIGSEGV,scanned);signal(SIGBUS,scanned);
 started=1;unsigned compared=0;
 /* Shorter than the overview is wide, a usual track, a 45 minute recording; whole, partly analysed stems over a
    3-band fallback, stems without one. */
 const uint32_t counts[]={7,299,300,45000,405000};
 for(unsigned n=0;n<sizeof counts/sizeof *counts;n++)for(int kind=0;kind<3;kind++)for(unsigned deck=0;deck<2;deck++){
  uint32_t count=counts[n];struct prepared *p=calloc(1,sizeof *p);assert(p);
  size_t bytes,fallback_bytes=0;p->physical=deck;p->mode=kind?XZ_WAVE_STEMS:XZ_WAVE_THREE_BAND;
  p->load.bands=samples(count,n*7+deck+1,&bytes);p->load.count=count;p->load.normalization=400;p->load.kind=kind?XZ_LAYERED_STEMS:XZ_LAYERED_THREE_BAND;
  p->data=(struct xz_layered_data){p->load.bands,count,400,p->load.kind,{0,0,0}};
  if(kind){
   p->blocks=count/XZ_STEM_WAVE_BLOCK+1;p->block_done=calloc(p->blocks,1);assert(p->block_done);
   for(uint32_t b=0;b<p->blocks;b++)p->block_done[b]=b%3!=1;
   if(kind==1){
    p->fallback.bands=samples(count+11,n+31,&fallback_bytes);p->fallback.count=count+11;p->fallback.normalization=500;p->fallback.kind=XZ_LAYERED_THREE_BAND;
    p->fallback_data=(struct xz_layered_data){p->fallback.bands,count+11,500,XZ_LAYERED_THREE_BAND,{0,0,0}};
   }
  }
  uint16_t stock[OVERVIEW_W*OVERVIEW_H],want[OVERVIEW_W*OVERVIEW_H],got[OVERVIEW_W*OVERVIEW_H];
  for(unsigned i=0;i<OVERVIEW_W*OVERVIEW_H;i++)stock[i]=(uint16_t)(i*31u+7u);
  for(unsigned x=40;x<300;x+=97)for(unsigned y=0;y<OVERVIEW_H;y++)stock[y*OVERVIEW_W+x]=0xf800; /* stock's cue marks */
  memcpy(want,stock,sizeof want);oracle(want,p,colors);
  __atomic_store_n(&mode,p->mode,__ATOMIC_RELEASE);
  uint8_t *held=p->load.bands,*held_fallback=p->fallback.bands;
  publish(deck,p);
  assert(!mprotect(held,bytes,PROT_NONE)&&(!held_fallback||!mprotect(held_fallback,fallback_bytes,PROT_NONE)));
  for(int again=0;again<3;again++){
   memcpy(got,stock,sizeof got);xz_layered_overview(got,deck);
   if(memcmp(got,want,sizeof got)){fprintf(stderr,"FAIL overview: %u samples, kind %d, other pixels than the full scan\n",count,kind);return 1;}
   compared++;
  }
  /* A theme's map in between, then the layer pixels put back. */
  for(unsigned i=0;i<OVERVIEW_W*OVERVIEW_H;i++)got[i]^=0x0841;
  xz_layered_overview_restore(got);
  const struct layered_buffers *lb=layered_buffers_held();assert(lb);
  for(unsigned x=0;x<OVERVIEW_W;x++)if(lb->overview.col[x].valid)for(unsigned d=0;d<lb->overview.col[x].h[0];d++)assert(got[(OVERVIEW_H-1-d)*OVERVIEW_W+x]==want[(OVERVIEW_H-1-d)*OVERVIEW_W+x]);
  __atomic_store_n(&live[deck],NULL,__ATOMIC_RELEASE);munmap(held,bytes);if(held_fallback)munmap(held_fallback,fallback_bytes);free(p->block_done);free(p);
 }
 printf("PASS layered overview: %u repaints without reading a sample, the pixels of the full scan, tracks up to 405000 samples\n",compared);
 return 0;
}
