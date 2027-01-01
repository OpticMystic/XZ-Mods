/* SPDX-License-Identifier: MIT */
/* The coloured CLASSIC waveform and overview (ui/layered_wave_runtime.c) through whole frames: begin, every column,
   the theme pass between protect and restore, and an overview fill. Two threads whose frames interleave paint exactly
   what each paints alone; a thread that never drew, or found no buffer (xz_draw_slots.h), changes nothing. */
#define _GNU_SOURCE
#include "../ui/layered_wave_runtime.c"
#include <assert.h>
#ifdef NDEBUG
#error Layered thread acceptance requires active assertions
#endif
#define FLAGS 0x700000u
#define COUNT 4000u
#define PIXELS (536u*268u)
int xz_read_memory(uint32_t at,void *out,size_t n){
 uint32_t v;
 if(n==1){if(at==FLAGS+(COUNT-1)*16+12)return -1;*(uint8_t*)out=(uint8_t)((at-FLAGS)/16%5==0?0x80:0);return 0;}
 if(n!=4)return -1;
 if(at==0x1b31ed0u+4||at==0x1b31ed0u+36)v=0x600000u;
 else if(at==0x600000u)v=0x610000u;
 else if(at==0x610000u+0x2ee10u)v=FLAGS;
 else return -1;
 memcpy(out,&v,4);return 0;
}
int xz126_deck_source_read(xz126_read_fn r,void *c,uint32_t e,unsigned d,struct xz126_deck_source *s){(void)r;(void)c;(void)e;(void)d;(void)s;return -1;}
int xz_pc_stems_native_source(unsigned d,struct xz_pc_stem_source *out){(void)d;memset(out,0,sizeof *out);return 0;}
void xz_pc_wave_state(void){}
int xz_pc_wave_native_stamp(unsigned s,struct xz_pc_wave_stamp *out){(void)s;(void)out;return 0;}
int xz_pc_wave_load(unsigned a,struct xz_wave_load *b,unsigned *c,uint32_t *d,uint32_t *e){(void)a;(void)b;(void)c;(void)d;(void)e;return -1;}
int xz_pc_wave_current(unsigned a,unsigned b,uint32_t c,uint32_t d,uint32_t e){(void)a;(void)b;(void)c;(void)d;(void)e;return 0;}
int xz_wave_load_stems_with(const char *p,struct xz_wave_load *out,int (*cancelled)(void *),void *context){(void)cancelled;(void)context;(void)p;(void)out;return -1;}
int xz_wave_load_three_band(const char *p,struct xz_wave_load *out){(void)p;(void)out;return -1;}
uint32_t xz_wave_normalization(const uint8_t *b,uint32_t n,unsigned k){(void)b;(void)n;(void)k;return 1;}
uint32_t xz_wave_normalization_masked(const uint8_t *b,uint32_t n,unsigned k,const uint8_t *d,uint32_t c,uint32_t s){
 (void)b;(void)n;(void)k;(void)d;(void)c;(void)s;return 1;
}
void xz_wave_load_free(struct xz_wave_load *out){(void)out;}
void xz_log(const char *s){(void)s;}
int xz_hook_arm(uint32_t a,const unsigned char g[8],void *f,void **o){(void)a;(void)g;(void)f;(void)o;return -1;}
static void stock(unsigned d,unsigned x,unsigned f,unsigned e,unsigned bg,float zoom){(void)d;(void)x;(void)f;(void)e;(void)bg;(void)zoom;}

struct picture { uint16_t wave[PIXELS],overview[300*34]; int filled; unsigned first; };
static uint8_t bands[COUNT*3];static struct prepared decks[2];static uint8_t blocks[64];
static void begin(struct picture *p,unsigned first){
 p->first=first;
 for(unsigned i=0;i<PIXELS;i++)p->wave[i]=(uint16_t)(i*31u);
 for(unsigned i=0;i<300*34;i++)p->overview[i]=i%300==77?0xf800:(uint16_t)(i*13u);
 xz_layered_wave_begin(p->wave);
}
static void columns(struct picture *p){
 for(unsigned d=0;d<2;d++)for(unsigned x=0;x<WIDTH;x++)column(d,x,p->first+x*2,p->first+x*2+2,1,1.0f);
}
static void finish(struct picture *p){
 xz_layered_wave_end();
 xz_layered_wave_protect(p->wave);
 for(unsigned i=0;i<PIXELS;i++)p->wave[i]^=0x0841;
 xz_layered_wave_restore(p->wave);
 p->filled=xz_layered_overview(p->overview,p->first&1);
 for(unsigned i=0;i<300*34;i++)p->overview[i]^=0x0841;
 xz_layered_overview_restore(p->overview);
}
static uint64_t sum(const struct picture *p){
 uint64_t h=1469598103934665603ull;
 for(unsigned i=0;i<PIXELS;i++)h=(h^p->wave[i])*1099511628211ull;
 for(unsigned i=0;i<300*34;i++)h=(h^p->overview[i])*1099511628211ull;
 return h;
}
static pthread_barrier_t step;
static void *interleaved(void *argument){
 struct picture *p=argument;
 for(int round=0;round<3;round++){
  begin(p,p->first);pthread_barrier_wait(&step);
  columns(p);pthread_barrier_wait(&step);
  finish(p);pthread_barrier_wait(&step);
 }
 return NULL;
}
#ifdef XZ_DRAW_SLOTS
static void *outsider(void *argument){
 struct picture *p=argument,*before=malloc(sizeof *p);assert(before);
 for(unsigned i=0;i<PIXELS;i++)p->wave[i]=(uint16_t)i;
 for(unsigned i=0;i<300*34;i++)p->overview[i]=(uint16_t)i;
 memcpy(before,p,sizeof *p);
 xz_layered_wave_protect(p->wave);xz_layered_wave_restore(p->wave);xz_layered_overview_restore(p->overview);
 assert(!xz_layered_wave_drawn(0,NULL)&&!layered_buffers_held()&&!memcmp(before,p,sizeof *p));
 if(p->first){ /* draws, but every buffer is taken */
  begin(before,2);begin(p,2);columns(p);xz_layered_wave_end();
  assert(!xz_layered_wave_drawn(0,NULL)&&!xz_layered_overview(p->overview,0)&&!layered_buffers_held());
  assert(!memcmp(before->wave,p->wave,sizeof p->wave)&&!memcmp(before->overview,p->overview,sizeof p->overview));
 }
 free(before);return NULL;
}
#endif
int main(void){
 for(unsigned i=0;i<sizeof bands;i++)bands[i]=(uint8_t)(i*2654435761u>>24);
 for(unsigned d=0;d<2;d++){
  decks[d].physical=d;decks[d].mode=XZ_WAVE_THREE_BAND;strcpy(decks[d].path,"/media/usb1/a.wav");
  decks[d].data=(struct xz_layered_data){bands,COUNT,400,d?XZ_LAYERED_STEMS:XZ_LAYERED_THREE_BAND,{0,0,0}};
  live[d]=&decks[d];
 }
 /* DECK 2: only some blocks analysed, the rest from its three-band copy. */
 for(unsigned i=0;i<sizeof blocks;i++)blocks[i]=i%2==0;
 decks[1].block_done=blocks;decks[1].blocks=sizeof blocks;decks[1].fallback.bands=bands;
 decks[1].fallback_data=(struct xz_layered_data){bands,COUNT,300,XZ_LAYERED_THREE_BAND,{0,0,0}};
 for(unsigned d=0;d<2;d++)overview_prepare(&decks[d]);
 stock_column=stock;started=1;mode=XZ_WAVE_THREE_BAND;
 struct picture *p=calloc(3,sizeof *p);assert(p);uint64_t alone[2];
 for(unsigned i=0;i<2;i++){begin(&p[i],100+i*777);columns(&p[i]);finish(&p[i]);alone[i]=sum(&p[i]);assert(p[i].filled);}
 assert(alone[0]!=alone[1]&&xz_layered_wave_drawn(0,NULL));
 printf("frames %016llx %016llx columns=%u rejected=%u\n",(unsigned long long)alone[0],(unsigned long long)alone[1],
  xz_layered_wave_proof_v1[2],xz_layered_wave_proof_v1[3]);
 pthread_t t[2];assert(!pthread_barrier_init(&step,NULL,2));
 for(unsigned i=0;i<2;i++)assert(!pthread_create(&t[i],NULL,interleaved,&p[i]));
 for(unsigned i=0;i<2;i++)pthread_join(t[i],NULL);
 for(unsigned i=0;i<2;i++)assert(sum(&p[i])==alone[i]);
 puts("PASS two threads' interleaved layered frames and overviews equal the ones each draws alone");
#ifdef XZ_DRAW_SLOTS
 p[2].first=0;assert(!pthread_create(&t[0],NULL,outsider,&p[2])&&!pthread_join(t[0],NULL));
 uint32_t kept[XZ_DRAW_SLOTS];memcpy(kept,layered_buffers_taken,sizeof kept);
 for(unsigned i=0;i<XZ_DRAW_SLOTS;i++)layered_buffers_taken[i]=1;
 p[2].first=1;assert(!pthread_create(&t[0],NULL,outsider,&p[2])&&!pthread_join(t[0],NULL));
 memcpy(layered_buffers_taken,kept,sizeof kept);
 begin(&p[0],100);columns(&p[0]);finish(&p[0]);assert(sum(&p[0])==alone[0]);
 puts("PASS a thread that never drew, or found no buffer, leaves the player's pixels alone");
#endif
 free(p);return 0;
}
