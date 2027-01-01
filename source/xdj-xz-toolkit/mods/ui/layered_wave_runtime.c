/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include "layered_wave_runtime.h"
#include "layered_wave.h"
#include "layered_wave_source.h"
#include "../runtime.h"
#include "../xz_draw_slots.h"
#include "../audio/native_reader.h"
#include "../audio/stem_wave.h"
#include "../ram/runtime.h"
extern int xz_ram_retained_source(unsigned,struct xz126_deck_source *) __attribute__((weak));
#ifndef _WIN32
extern int xz_mods_is_off(void) __attribute__((weak));
static inline int mods_is_off(void){return xz_mods_is_off&&xz_mods_is_off();}
#else
static inline int mods_is_off(void){return 0;}
#endif
#include "../pc_control/stems.h"
#include "../pc_control/wave.h"
#include <pthread.h>
#include "../xz_thread.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#if defined(__arm__)
#define XZ_WAVE_ABI __attribute__((pcs("aapcs-vfp")))
#else
#define XZ_WAVE_ABI
#endif
#define WIDTH 536
#define EXTENT 52
#define CENTER(deck) (65u+(deck)*136u)
#define OVERVIEW_W 300
#define OVERVIEW_H 34
typedef void (XZ_WAVE_ABI *native_column_fn)(unsigned,unsigned,unsigned,unsigned,unsigned,float);
static native_column_fn stock_column;
/* Columns the player drew with waveform data for each native deck this frame (xz_layered_wave_native_columns). */
static _Thread_local unsigned native_columns[2];
struct prepared {uint32_t player,file_frames;int mode,pc;unsigned physical,slot;uint32_t epoch,serial;char path[XZ126_READER_PATH_MAX];struct xz_wave_load load,fallback;struct xz_layered_data data,fallback_data;uint8_t *block_done;uint32_t blocks,live_version;int live_complete;
 /* The whole track in the overview's 300 columns (overview_prepare): over from data, over_fb from fallback_data where a
    column's stems are not analysed yet. */
 struct xz_layered_col over[OVERVIEW_W],over_fb[OVERVIEW_W];};
/* Published read-only to the draw thread; the worker is the only writer. A replaced copy
 * is freed only after RETIRE_MS, so a frame that picked it up always finishes with it.
 * No lock on the draw path: a missed lock used to cost a whole stock frame (a flicker). */
static struct prepared *live[2];
#define RETIRE_SLOTS 16
#define RETIRE_MS 1500
static struct {struct prepared *p;long at;} retired[RETIRE_SLOTS];
/* Worker-only bookkeeping per deck. */
static struct {long last_valid,retry_at;char failed[XZ126_READER_PATH_MAX];} track[2];
static struct {unsigned slot;uint32_t epoch,serial,count;int mode;long retry_at;} pc_track[2];
static int started,mode;
extern int xz_shell_runtime_owns(void) __attribute__((weak));
/* audio/runtime.h: the stem waveform of a deck whose stems come live (audio/stem_wave.h). */
extern int xz_audio_live_stem_wave(int deck, const char *path, uint8_t **bands, uint32_t *count) __attribute__((weak));
extern int xz_audio_live_stem_wave_snapshot(int deck, const char *path, uint32_t *version, uint8_t **bands, uint32_t *count,
                                            uint8_t **block_done, uint32_t *blocks, uint32_t *done_blocks, int *complete) __attribute__((weak));
static int live_pending[2]; /* worker: the deck's live stems are on their way, their waveform not all in yet */
extern int xz_ui_runtime_native_wave_visible(void) __attribute__((weak));
static int native_visible(void){
 return xz_ui_runtime_native_wave_visible?xz_ui_runtime_native_wave_visible():!(xz_shell_runtime_owns&&xz_shell_runtime_owns());
}
static uint16_t colors[3]={0x2cbf,0xf9c6,0x368b};
/* Per drawing thread (xz_draw_slots.h). drawn: what it drew in the current frame, which outlives the lock for the
   theme pass, and keep, its pixels the theme must leave alone; overview: the same for one overview fill. */
struct layered_buffers {
 struct {struct xz_layered_data look[2],fallback_look[2];struct xz_layered_col col[2][WIDTH],fb_col[2][WIDTH];int any;} drawn;
 uint8_t keep[2][WIDTH][(2*EXTENT+7)/8];
 struct {int any;struct xz_layered_data look,fallback_look;struct xz_layered_col col[OVERVIEW_W],fb_col[OVERVIEW_W];} overview;
};
XZ_DRAW_SLOT_POOL(struct layered_buffers,layered_buffers)
/* own: set for the whole frame while active, so column() reads no other thread-local. */
static _Thread_local struct {int active;struct layered_buffers *own;uint16_t *pixels;const struct prepared *deck[2];uint32_t flags[2];int direct[2];} frame;
/* [0] version, [1] loads, [2] columns drawn, [3] columns rejected, [4] failed loads, [5] mode, [6] last load ms,
 * [7] frames timed, [8] summed lock-to-unlock us, [9] worst us (stock drawing included, any mode),
 * [10] overview fills seen, [11] overview fills drawn */
__attribute__((visibility("default"))) uint32_t xz_layered_wave_proof_v1[12]={2};
/* Columns stock drew itself, any waveform mode (column below); 0 a second while both decks show 3-BAND or STEMS. */
__attribute__((visibility("default"),used)) uint32_t xz_layered_stock_columns_v1;
static _Thread_local long frame_began;
/* Native zoom: the first sample a frame drew at columns 0, 268 (the playhead) and 535, per deck.
   Near a track's start or end the stock clamps one side, which only shortens that side's span, so
   the zoom is the longer side. Background mode 1 (grey) until a frame is seen. */
static const unsigned zoom_x[3]={0,268,WIDTH-1};
static _Thread_local struct {uint32_t first[2][3];float scale[2];uint8_t seen[2];} zoom;
static uint32_t zoom_column_us,zoom_background=1,zoom_deck_ns[2],zoom_playhead_sample[2];
static unsigned zoom_seen_mask,zoom_playhead_mask;
static void zoom_fold(void){
 unsigned seen_mask=0,ph_mask=0;
 for(unsigned d=0;d<2;d++){
  const uint32_t *f=zoom.first[d];
  if(zoom.seen[d]&2u){
   __atomic_store_n(&zoom_playhead_sample[d],f[1],__ATOMIC_RELAXED);
   ph_mask|=1u<<d;
  }
  if(zoom.seen[d]!=7||f[1]<f[0]||f[2]<f[1]||f[2]-f[0]>150u*600u)continue;
  uint32_t a=(uint32_t)((uint64_t)(f[1]-f[0])*1000000u/150u/(zoom_x[1]-zoom_x[0]));
  uint32_t b=(uint32_t)((uint64_t)(f[2]-f[1])*1000000u/150u/(zoom_x[2]-zoom_x[1]));
  if(a<b)a=b;
  if(a)__atomic_store_n(&zoom_column_us,a,__ATOMIC_RELAXED);
  uint64_t sa=(uint64_t)(f[1]-f[0])*(zoom_x[2]-zoom_x[1]);
  uint64_t sb=(uint64_t)(f[2]-f[1])*(zoom_x[1]-zoom_x[0]);
  double spc=sa>=sb?(double)(f[1]-f[0])/(double)(zoom_x[1]-zoom_x[0]):(double)(f[2]-f[1])/(double)(zoom_x[2]-zoom_x[1]);
  if(zoom.scale[d]>=0.25f&&zoom.scale[d]<=64.0f){
   double diff=(double)zoom.scale[d]-spc;if(diff<0)diff=-diff;
   if(diff<=0.02)spc=(double)zoom.scale[d];
  }
  uint32_t ns=spc>0.0?(uint32_t)(spc*(1000000000.0/150.0)+0.5):0;
  if(ns){
   __atomic_store_n(&zoom_deck_ns[d],ns,__ATOMIC_RELAXED);
   seen_mask|=1u<<d;
  }
 }
 if(seen_mask)__atomic_store_n(&zoom_seen_mask,seen_mask,__ATOMIC_RELAXED);
 __atomic_store_n(&zoom_playhead_mask,ph_mask,__ATOMIC_RELAXED);
 memset(&zoom,0,sizeof(zoom));
}
static long now_us(void){struct timeval t;gettimeofday(&t,NULL);return t.tv_sec*1000000L+t.tv_usec;}

static int read_mem(void *c,uint32_t a,void *b,size_t n){(void)c;return xz_read_memory(a,b,n);}
static int word(uint32_t a,uint32_t *v){return xz_read_memory(a,v,4);}
static int current_source(unsigned deck,struct xz126_deck_source *s){
 uint32_t engine;int result=word(XZ126_PLAY_ENGINE_CELL,&engine)||xz126_deck_source_read(read_mem,NULL,engine,deck,s);
 return result&&xz_ram_retained_source&&xz_ram_retained_source(deck,s)?0:result;
}
/* 1 while the deck still holds p's file. The XZ rebinds its reader objects mid-track
 * (loops, scratching), so only a readable, different path counts as a change. */
static int still_current(const struct prepared *p){
 if(p->pc)return xz_pc_wave_current(p->physical,p->slot,p->epoch,p->serial,p->data.count);
 struct xz_pc_stem_source source;
 if(xz_pc_stems_native_source(p->physical,&source)&&source.pc)return 0;
 uint32_t reader,impl;char path[XZ126_READER_PATH_MAX];size_t n=strlen(p->path)+1;
 if(word(p->player+0xc8,&reader)||!reader||word(reader+4,&impl)||!impl||xz_read_memory(impl,path,n))return 1;
 if(path[0]!='/')return 1;
 return !memcmp(path,p->path,n);
}
static long now_ms(void){struct timeval t;gettimeofday(&t,NULL);return t.tv_sec*1000L+t.tv_usec/1000;}
static void prepared_free(struct prepared *p){if(p){xz_wave_load_free(&p->load);xz_wave_load_free(&p->fallback);free(p->block_done);free(p);}}
static void sweep(long now){
 for(unsigned i=0;i<RETIRE_SLOTS;i++)if(retired[i].p&&now-retired[i].at>=RETIRE_MS){prepared_free(retired[i].p);retired[i].p=NULL;}
}
/* The overview's column heights, once per published copy on this worker. Stock repaints an overview while its deck
   plays, and until 2026-12-26 every repaint read every sample of the track again, inside stock's window unlock on its
   interface thread: 4.5 million instructions a deck for a 45 minute recording (405000 samples, 1.2 MB, most of it
   not in the processor's cache). A published copy never changes, so its heights do not either. */
static int block_ready(const struct prepared *p,uint32_t first,uint32_t end);
static void overview_prepare(struct prepared *p){
 for(unsigned x=0;x<OVERVIEW_W;x++){
  p->over[x].valid=p->over_fb[x].valid=0;
  uint32_t first=(uint32_t)((uint64_t)x*p->data.count/OVERVIEW_W),end=(uint32_t)((uint64_t)(x+1)*p->data.count/OVERVIEW_W);
  if(block_ready(p,first,end))xz_layered_heights(&p->data,first,end,OVERVIEW_H,&p->over[x]);
  else if(p->fallback.bands&&p->fallback_data.count){
   first=(uint32_t)((uint64_t)x*p->fallback_data.count/OVERVIEW_W);end=(uint32_t)((uint64_t)(x+1)*p->fallback_data.count/OVERVIEW_W);
   xz_layered_heights(&p->fallback_data,first,end,OVERVIEW_H,&p->over_fb[x]);
  }
 }
}
static void publish(unsigned deck,struct prepared *next){
 if(next)overview_prepare(next);
 struct prepared *old=__atomic_exchange_n(&live[deck],next,__ATOMIC_ACQ_REL);
 if(!old)return;
 for(;;){
  long now=now_ms();sweep(now);
  for(unsigned i=0;i<RETIRE_SLOTS;i++)if(!retired[i].p){retired[i].p=old;retired[i].at=now;return;}
  struct timespec wait={0,100000000};nanosleep(&wait,NULL);
 }
}
static int clone_fallback(struct prepared *dst,const struct xz_wave_load *src){
 if(!src||!src->bands||!src->count)return -1;
 size_t bytes=(size_t)src->count*3;
 uint8_t *copy=malloc(bytes);if(!copy)return -1;
 memcpy(copy,src->bands,bytes);
 dst->fallback=(struct xz_wave_load){copy,src->count,src->normalization,src->kind};
 dst->fallback_data=(struct xz_layered_data){copy,src->count,src->normalization,src->kind,{0,0,0}};
 return 0;
}
/* A deck whose reader has not been readable for this long holds no track any more; for less, it is being rebound. */
#define SOURCE_LOST_MS 5000
/* Asked while a load hashes its whole track (5-30 s on a stick): nobody waits for p any more. This worker serves both
   decks, so a load that goes on for a track that left keeps the next track, and the other deck, without a waveform. */
struct load_watch {const struct prepared *p;long lost_at;};
static int load_superseded(void *context){
 struct load_watch *w=context;struct xz126_deck_source s;
 if(__atomic_load_n(&mode,__ATOMIC_ACQUIRE)!=w->p->mode)return 1;
 if(current_source(w->p->physical,&s)){
  long now=now_ms();if(!w->lost_at)w->lost_at=now;
  return now-w->lost_at>SOURCE_LOST_MS;
 }
 w->lost_at=0;
 return s.file_frames!=w->p->file_frames||strcmp(s.path,w->p->path);
}
/* 0 loaded, 1 the live waveform has not changed, -1 nothing to draw, -2 superseded: nothing was found out about the track. */
static int load(struct prepared *p,unsigned deck,int stems,const struct prepared *cur,int same){
 long begun=now_ms();
 int rc=-1;
 live_pending[deck]=0;
 if(stems&&!(same&&cur&&cur->live_version)){
  struct load_watch watch={p,0};
  rc=xz_wave_load_stems_with(p->path,&p->load,load_superseded,&watch);
  if(rc&&load_superseded(&watch))return -2;
 }
 /* No prepared stems: progressive live stems waveform (analysed blocks draw STEMS, rest 3-band). */
 if(rc&&stems&&xz_audio_live_stem_wave_snapshot){
  uint8_t *bands=NULL,*block_done=NULL;uint32_t count=0,blocks=0,done_blocks=0;
  uint32_t version=(same&&cur&&cur->load.kind==XZ_LAYERED_STEMS)?cur->live_version:0;
  int complete=0;
  int live_rc=xz_audio_live_stem_wave_snapshot((int)deck,p->path,&version,&bands,&count,&block_done,&blocks,&done_blocks,&complete);
  if(live_rc==1){
   p->load.bands=bands;p->load.count=count;p->load.kind=XZ_LAYERED_STEMS;
   p->load.normalization=complete?xz_wave_normalization(bands,count,XZ_LAYERED_STEMS)
    :xz_wave_normalization_masked(bands,count,XZ_LAYERED_STEMS,block_done,blocks,XZ_STEM_WAVE_BLOCK);
   p->live_version=version;p->live_complete=complete;
   if(!complete){
    p->block_done=block_done;p->blocks=blocks;live_pending[deck]=1;
    if(same&&cur&&cur->fallback.bands)clone_fallback(p,&cur->fallback);
    else if(same&&cur&&cur->load.kind==XZ_LAYERED_THREE_BAND&&cur->load.bands)clone_fallback(p,&cur->load);
    else if(!xz_wave_load_three_band(p->path,&p->fallback))
     p->fallback_data=(struct xz_layered_data){p->fallback.bands,p->fallback.count,p->fallback.normalization,p->fallback.kind,{0,0,0}};
   }else{
    free(block_done);
   }
   rc=0;
  }else if(live_rc==2){
   live_pending[deck]=!complete;
   return 1; /* unchanged version */
  }else live_pending[deck]=live_rc==0;
 }else if(rc&&stems&&xz_audio_live_stem_wave){
  uint8_t *bands=NULL;uint32_t count=0;
  int live_rc=xz_audio_live_stem_wave((int)deck,p->path,&bands,&count);
  if(live_rc==1){
   p->load.bands=bands;p->load.count=count;p->load.kind=XZ_LAYERED_STEMS;
   p->load.normalization=xz_wave_normalization(bands,count,XZ_LAYERED_STEMS);p->live_complete=1;rc=0;
  }else live_pending[deck]=live_rc==0;
 }
 if(rc)rc=xz_wave_load_three_band(p->path,&p->load);
 if(rc){__atomic_fetch_add(&xz_layered_wave_proof_v1[4],1,__ATOMIC_RELAXED);return -1;}
 p->data=(struct xz_layered_data){p->load.bands,p->load.count,p->load.normalization,p->load.kind,{0,0,0}};
 long took=now_ms()-begun;__atomic_store_n(&xz_layered_wave_proof_v1[6],(uint32_t)took,__ATOMIC_RELAXED);
 if(!same||!cur||cur->load.kind!=p->load.kind||p->live_complete){
  char line[160];
  snprintf(line,sizeof(line),"LAYERED_WAVE: deck=%u %s samples=%u norm=%u load_ms=%ld%s",deck+1,
   p->load.kind==XZ_LAYERED_STEMS?"stems":"3-band",p->load.count,p->load.normalization,took,
   p->block_done?" partial":"");
  xz_log(line);
 }
 __atomic_fetch_add(&xz_layered_wave_proof_v1[1],1,__ATOMIC_RELAXED);
 return 0;
}
static void pc_deck_tick(unsigned i,int wanted,long now,const struct xz_pc_stem_source *source){
 struct prepared *cur=__atomic_load_n(&live[i],__ATOMIC_ACQUIRE);
 /* A PC source must never reuse an exported-USB reader, including during setup. */
 if(cur&&(!cur->pc||!still_current(cur))){publish(i,NULL);cur=NULL;}
 if(!source->linked||!source->rekordbox||!source->loaded||source->slot<0||source->slot>=4){
  if(cur)publish(i,NULL);
  return;
 }
 if(cur&&cur->mode==wanted)return;
 unsigned slot=(unsigned)source->slot;struct xz_pc_wave_stamp stamp;
 if(!xz_pc_wave_native_stamp(slot,&stamp)||stamp.busy||!stamp.complete||!stamp.count||stamp.count>540000)return;
 if(pc_track[i].slot==slot&&pc_track[i].epoch==stamp.epoch&&pc_track[i].serial==stamp.serial&&
    pc_track[i].count==stamp.count&&pc_track[i].mode==wanted&&now<pc_track[i].retry_at)return;
 pc_track[i].slot=slot;pc_track[i].epoch=stamp.epoch;pc_track[i].serial=stamp.serial;
 pc_track[i].count=stamp.count;pc_track[i].mode=wanted;pc_track[i].retry_at=now+1000;
 struct prepared *next=calloc(1,sizeof(*next));if(!next)return;
 next->pc=1;next->physical=i;next->mode=wanted;
 long begun=now_ms();
 if(xz_pc_wave_load(i,&next->load,&next->slot,&next->epoch,&next->serial)){
  prepared_free(next);return;
 }
 next->data=(struct xz_layered_data){next->load.bands,next->load.count,next->load.normalization,next->load.kind,{0,0,0}};
 if(!still_current(next)){prepared_free(next);return;}
 /* STEMS keeps its documented real-PWV7 fallback for PERFORMANCE mode. */
 pc_track[i].retry_at=0;publish(i,next);
 __atomic_store_n(&xz_layered_wave_proof_v1[6],(uint32_t)(now_ms()-begun),__ATOMIC_RELAXED);
 __atomic_fetch_add(&xz_layered_wave_proof_v1[1],1,__ATOMIC_RELAXED);
 char line[160];snprintf(line,sizeof(line),"LAYERED_WAVE: deck=%u PC slot=%u real-PWV7 samples=%u epoch=%u serial=%u",i+1,next->slot,next->load.count,next->epoch,next->serial);xz_log(line);
}
static void deck_tick(unsigned i,int wanted,long now){
 struct prepared *cur=__atomic_load_n(&live[i],__ATOMIC_ACQUIRE);
 if(!wanted){if(cur)publish(i,NULL);return;}
 struct xz_pc_stem_source pc_source;
 if(xz_pc_stems_native_source(i,&pc_source)&&pc_source.pc){pc_deck_tick(i,wanted,now,&pc_source);return;}
 if(cur&&cur->pc){publish(i,NULL);cur=NULL;}
 struct xz126_deck_source s;
 /* A failed snapshot is usually the player rebinding; keep drawing for a while. */
 if(current_source(i,&s)){if(cur&&now-track[i].last_valid>SOURCE_LOST_MS)publish(i,NULL);return;}
 track[i].last_valid=now;
 int same=cur&&cur->file_frames==s.file_frames&&!strcmp(cur->path,s.path);
 int retry=wanted==XZ_WAVE_STEMS&&same&&cur->mode==wanted&&(cur->load.kind!=XZ_LAYERED_STEMS||(cur->block_done&&!cur->live_complete));
 if(same&&cur->mode==wanted&&!retry)return;
 if(now<track[i].retry_at&&!strcmp(track[i].failed,s.path))return;
 /* Retrying STEMS on an already-loaded track: check only the in-RAM live stem waveform snapshot so we never
  * re-hash 50-100 MB track files via xz_wave_load_stems() or re-read ANLZ0000.2EX from USB every 500 ms. */
 if(retry){
  if(xz_audio_live_stem_wave_snapshot){
   uint8_t *bands=NULL,*block_done=NULL;uint32_t count=0,blocks=0,done_blocks=0;
   uint32_t version=cur->load.kind==XZ_LAYERED_STEMS?cur->live_version:0;
   int complete=0;
   int live_rc=xz_audio_live_stem_wave_snapshot((int)i,s.path,&version,&bands,&count,&block_done,&blocks,&done_blocks,&complete);
   if(live_rc!=1){
    free(bands);free(block_done);
    live_pending[i]=live_rc==0||(live_rc==2&&!complete);
    track[i].retry_at=now+(live_pending[i]?500:1000);
    memcpy(track[i].failed,s.path,sizeof(track[i].failed));
    return;
   }
   struct prepared *next=calloc(1,sizeof(*next));
   if(!next){free(bands);free(block_done);return;}
   long begun=now_ms();
   next->physical=i;next->player=s.player;next->file_frames=s.file_frames;next->mode=wanted;memcpy(next->path,s.path,sizeof(next->path));
   next->load.bands=bands;next->load.count=count;next->load.kind=XZ_LAYERED_STEMS;
   next->load.normalization=complete?xz_wave_normalization(bands,count,XZ_LAYERED_STEMS)
    :xz_wave_normalization_masked(bands,count,XZ_LAYERED_STEMS,block_done,blocks,XZ_STEM_WAVE_BLOCK);
   next->live_version=version;next->live_complete=complete;
   if(!complete){
    next->block_done=block_done;next->blocks=blocks;live_pending[i]=1;
    if(cur->fallback.bands)clone_fallback(next,&cur->fallback);
    else if(cur->load.kind==XZ_LAYERED_THREE_BAND&&cur->load.bands)clone_fallback(next,&cur->load);
   }else{
    free(block_done);live_pending[i]=0;
   }
   next->data=(struct xz_layered_data){next->load.bands,next->load.count,next->load.normalization,next->load.kind,{0,0,0}};
   struct xz126_deck_source after;
   if(!current_source(i,&after)&&(after.file_frames!=s.file_frames||strcmp(after.path,s.path))){prepared_free(next);return;}
   long took=now_ms()-begun;__atomic_store_n(&xz_layered_wave_proof_v1[6],(uint32_t)took,__ATOMIC_RELAXED);
   if(cur->load.kind!=XZ_LAYERED_STEMS||next->live_complete){
    char line[160];
    snprintf(line,sizeof(line),"LAYERED_WAVE: deck=%u stems samples=%u norm=%u load_ms=%ld%s",i+1,
     next->load.count,next->load.normalization,took,next->block_done?" partial":"");
    xz_log(line);
   }
   __atomic_fetch_add(&xz_layered_wave_proof_v1[1],1,__ATOMIC_RELAXED);
   track[i].retry_at=live_pending[i]?now+500:0;
   if(live_pending[i])memcpy(track[i].failed,s.path,sizeof(track[i].failed));
   publish(i,next);
   return;
  }
  if(live_pending[i]&&xz_audio_live_stem_wave){
   uint8_t *bands=NULL;uint32_t count=0;int live_rc=xz_audio_live_stem_wave((int)i,s.path,&bands,&count);free(bands);
   if(live_rc==0){track[i].retry_at=now+1000;memcpy(track[i].failed,s.path,sizeof(track[i].failed));return;}
   if(live_rc<0)live_pending[i]=0;
  }
 }
 struct prepared *next=calloc(1,sizeof(*next));if(!next)return;
 next->physical=i;next->player=s.player;next->file_frames=s.file_frames;next->mode=wanted;memcpy(next->path,s.path,sizeof(next->path));
 /* The current copy stays on screen while the next one loads, so a mode switch or a
  * stems retry never blanks the waveform. */
 int lrc=load(next,i,wanted==XZ_WAVE_STEMS,cur,same);
 /* The next pass sees what the deck holds now; no wait is set against this path, which may come back. */
 if(lrc==-2){prepared_free(next);return;}
 if(lrc!=0||(retry&&next->load.kind!=XZ_LAYERED_STEMS)){
  prepared_free(next);
  track[i].retry_at=now+(live_pending[i]?500:retry?10000:3000);memcpy(track[i].failed,s.path,sizeof(track[i].failed));
  if(!same&&cur)publish(i,NULL);
  return;
 }
 struct xz126_deck_source after;
 if(!current_source(i,&after)&&(after.file_frames!=s.file_frames||strcmp(after.path,s.path))){prepared_free(next);return;}
 int wait_more=wanted==XZ_WAVE_STEMS&&(live_pending[i]||next->load.kind!=XZ_LAYERED_STEMS);
 track[i].retry_at=wait_more?now+(live_pending[i]?500:1000):0;
 if(wait_more)memcpy(track[i].failed,s.path,sizeof(track[i].failed));
 publish(i,next);
}
static void worker_step(long now){
 int wanted=__atomic_load_n(&mode,__ATOMIC_ACQUIRE);
 sweep(now);xz_pc_wave_state();
 if(native_visible())for(unsigned i=0;i<2;i++)deck_tick(i,wanted,now);
}
static void *worker(void *unused){
 (void)unused;
 for(;;){
  worker_step(now_ms());
  struct timespec delay={0,250000000};nanosleep(&delay,NULL);
 }
 return NULL;
}
int xz_layered_wave_enabled(void){return __atomic_load_n(&started,__ATOMIC_ACQUIRE);}
int xz_layered_wave_active(void){return xz_layered_wave_enabled()&&!mods_is_off()&&native_visible()&&__atomic_load_n(&mode,__ATOMIC_ACQUIRE)!=XZ_WAVE_STOCK;}
static uint16_t rgb565(uint32_t rgb){return (uint16_t)(((rgb>>19)&31)<<11|((rgb>>10)&63)<<5|((rgb>>3)&31));}
void xz_layered_wave_configure(int requested,const uint32_t stem_rgb[3]){
 if(requested<0||requested>=XZ_WAVE_MODE_COUNT)requested=XZ_WAVE_STOCK;
 if(stem_rgb)for(unsigned i=0;i<3;i++)__atomic_store_n(&colors[i],rgb565(stem_rgb[i]),__ATOMIC_RELAXED);
 __atomic_store_n(&mode,requested,__ATOMIC_RELEASE);
 __atomic_store_n(&xz_layered_wave_proof_v1[5],(uint32_t)requested,__ATOMIC_RELAXED);
}
void xz_layered_wave_end(void){
 zoom_fold();
 if(frame_began){
  long took=now_us()-frame_began;frame_began=0;
  if(took>=0&&took<1000000){
   __atomic_fetch_add(&xz_layered_wave_proof_v1[7],1,__ATOMIC_RELAXED);
   __atomic_fetch_add(&xz_layered_wave_proof_v1[8],(uint32_t)took,__ATOMIC_RELAXED);
   if((uint32_t)took>__atomic_load_n(&xz_layered_wave_proof_v1[9],__ATOMIC_RELAXED))
    __atomic_store_n(&xz_layered_wave_proof_v1[9],(uint32_t)took,__ATOMIC_RELAXED);
  }
 }
 memset(&frame,0,sizeof(frame));
}
void xz_layered_wave_view(uint32_t *column_us,unsigned *background){
 if(column_us)*column_us=__atomic_load_n(&zoom_column_us,__ATOMIC_RELAXED);
 if(background)*background=__atomic_load_n(&zoom_background,__ATOMIC_RELAXED);
}
void xz_layered_wave_deck_view(struct xz_layered_wave_deck_zoom *out){
 if(!out)return;
 for(unsigned d=0;d<2;d++){
  out->column_ns[d]=__atomic_load_n(&zoom_deck_ns[d],__ATOMIC_RELAXED);
  out->playhead_sample[d]=__atomic_load_n(&zoom_playhead_sample[d],__ATOMIC_RELAXED);
 }
 out->seen_mask=__atomic_load_n(&zoom_seen_mask,__ATOMIC_RELAXED);
 out->playhead_mask=__atomic_load_n(&zoom_playhead_mask,__ATOMIC_RELAXED);
 out->background=__atomic_load_n(&zoom_background,__ATOMIC_RELAXED);
}
const struct xz_layered_col *xz_layered_wave_drawn(unsigned deck,struct xz_layered_data *look){
 const struct layered_buffers *b=layered_buffers_held();
 if(deck>=2||!b||!b->drawn.any)return NULL;
 if(look)*look=b->drawn.look[deck];
 return b->drawn.col[deck];
}
static int block_ready(const struct prepared *p,uint32_t first,uint32_t end){
 if(!p->block_done||!p->blocks)return 1;
 uint32_t b0=first/XZ_STEM_WAVE_BLOCK;
 uint32_t last=end>first?end-1:first;
 uint32_t b1=last/XZ_STEM_WAVE_BLOCK;
 if(b0>=p->blocks)return 0;
 if(b1>=p->blocks)b1=p->blocks-1;
 for(uint32_t b=b0;b<=b1;b++)if(!p->block_done[b])return 0;
 return 1;
}
void xz_layered_wave_begin(uint16_t *pixels){
 xz_layered_wave_end();
 native_columns[0]=native_columns[1]=0;
 if(xz_layered_wave_enabled())frame_began=now_us();
 struct layered_buffers *b=layered_buffers_held();
 if(b)b->drawn.any=0;
 if(!xz_layered_wave_active()||!pixels||!(b=layered_buffers()))return;
 memset(b->drawn.col,0,sizeof(b->drawn.col));memset(b->drawn.fb_col,0,sizeof(b->drawn.fb_col));
 frame.active=1;frame.own=b;frame.pixels=pixels;
 int wanted=__atomic_load_n(&mode,__ATOMIC_ACQUIRE);
 for(unsigned i=0;i<2;i++){
  uint32_t ref,owner,flags;
  const struct prepared *p=__atomic_load_n(&live[i],__ATOMIC_ACQUIRE);
  if(p&&p->mode==wanted&&still_current(p)&&
    !word(0x1b31ed0+i*32+4,&ref)&&ref&&!word(ref,&owner)&&owner&&owner<UINT32_MAX-0x2ee14&&
    !word(owner+0x2ee10,&flags)&&flags){
   frame.deck[i]=p;frame.flags[i]=flags;
   /* One syscall-checked probe of both ends per frame, then plain loads per column. */
   uint8_t probe;uint32_t last=p->data.count-1;
   frame.direct[i]=last<UINT32_MAX/16&&flags<=UINT32_MAX-last*16-12&&
    !xz_read_memory(flags+12,&probe,1)&&!xz_read_memory(flags+last*16+12,&probe,1);
   b->drawn.look[i]=p->data;b->drawn.look[i].bands=NULL;
   if(p->data.kind==XZ_LAYERED_THREE_BAND)xz_layered_band_colors(b->drawn.look[i].colors);
   else for(unsigned k=0;k<3;k++)b->drawn.look[i].colors[k]=__atomic_load_n(&colors[k],__ATOMIC_RELAXED);
   b->drawn.fallback_look[i]=p->fallback_data;b->drawn.fallback_look[i].bands=NULL;
   xz_layered_band_colors(b->drawn.fallback_look[i].colors);
  }
 }
}
int xz_layered_wave_native_columns(unsigned deck){
 if(deck>=2||!stock_column)return -1;
 return (int)native_columns[deck];
}
/* The 3-BAND or STEMS column over the EXTENT rows above the centre line. 1 when every one of them was written, 0 with
   none touched. */
static int layered_column(unsigned deck,unsigned x,unsigned first,unsigned end,unsigned bg){
 if(!frame.active||!frame.own||deck>=2||!frame.deck[deck]||x>=WIDTH)return 0;
 const struct prepared *p=frame.deck[deck];struct layered_buffers *b=frame.own;
 if(first>=p->data.count||first>UINT32_MAX/16||frame.flags[deck]>UINT32_MAX-first*16-12)return 0;
 uint8_t flags;
 if(frame.direct[deck])flags=((const volatile uint8_t *)(uintptr_t)frame.flags[deck])[first*16+12];
 else if(xz_read_memory(frame.flags[deck]+first*16+12,&flags,1))return 0;
 int ready=block_ready(p,first,end);
 if(!ready&&!(p->fallback.bands&&first<p->fallback_data.count))return 0;
 struct xz_layered_data look=ready?p->data:p->fallback_data;
 memcpy(look.colors,ready?b->drawn.look[deck].colors:b->drawn.fallback_look[deck].colors,sizeof(look.colors));
 int done=xz_layered_column(frame.pixels,WIDTH,WIDTH,268,x,CENTER(deck),EXTENT,&look,first,end,flags,bg==1,
  ready?&b->drawn.col[deck][x]:&b->drawn.fb_col[deck][x]);
 if(done)b->drawn.any=1;
 __atomic_fetch_add(&xz_layered_wave_proof_v1[done?2:3],1,__ATOMIC_RELAXED);
 return done;
}
/* Stock's ui_PlayMode_Wave_SetUpData, once per column: it writes the EXTENT pixels above the centre line and nothing
   else (every write of the function in firmware 1.26, observed in an emulator), a call for each background pixel:
   1.6 to 1.8 million instructions a frame for both decks. A layered column writes the same pixels again, all of them,
   so until 2026-12-26 a 3-BAND or STEMS frame paid for a waveform nobody saw, with two decks as with four. Stock
   draws only the columns the layered waveform does not. */
static void XZ_WAVE_ABI column(unsigned deck,unsigned x,unsigned first,unsigned end,unsigned bg,float scale){
 if(!layered_column(deck,x,first,end,bg)){
  stock_column(deck,x,first,end,bg,scale);
  __atomic_fetch_add(&xz_layered_stock_columns_v1,1,__ATOMIC_RELAXED);
 }
 if(deck<2&&end>first&&native_columns[deck]<WIDTH)native_columns[deck]++;
 if(deck<2)for(unsigned k=0;k<3;k++)if(x==zoom_x[k]){
  zoom.first[deck][k]=first;zoom.scale[deck]=scale;zoom.seen[deck]|=(uint8_t)(1u<<k);
  __atomic_store_n(&zoom_background,bg,__ATOMIC_RELAXED);
 }
}
void xz_layered_wave_protect(const uint16_t *pixels){xz_layered_wave_protect_decks(pixels,3u);}
void xz_layered_wave_protect_decks(const uint16_t *pixels,unsigned decks){
 struct layered_buffers *b=layered_buffers_held();
 if(!b)return;
 memset(b->keep,0,sizeof(b->keep));
 if(!b->drawn.any||!pixels)return;
 for(unsigned deck=0;deck<2;deck++)if(decks&(1u<<deck)){
  unsigned cy=CENTER(deck);
  for(unsigned x=0;x<WIDTH;x++){
   int pri=b->drawn.col[deck][x].valid;
   const struct xz_layered_col *c=pri?&b->drawn.col[deck][x]:&b->drawn.fb_col[deck][x];
   if(!c->valid)continue;
   const struct xz_layered_data *look=pri?&b->drawn.look[deck]:&b->drawn.fallback_look[deck];
   uint16_t want[EXTENT];
   unsigned n=xz_layered_span_pixels(look,c,want,EXTENT);
   uint8_t *kp=b->keep[deck][x];
   for(unsigned d=0;d<n;d++){
    uint16_t w=want[d];
    if(pixels[(cy-d)*WIDTH+x]==w)kp[d>>3]|=(uint8_t)(1u<<(d&7u));
    unsigned r2=EXTENT+d;
    if(pixels[(cy+1u+d)*WIDTH+x]==w)kp[r2>>3]|=(uint8_t)(1u<<(r2&7u));
   }
  }
 }
}
void xz_layered_wave_restore(uint16_t *pixels){
 const struct layered_buffers *b=layered_buffers_held();
 if(!b||!b->drawn.any||!pixels)return;
 for(unsigned deck=0;deck<2;deck++){
  unsigned cy=CENTER(deck);
  for(unsigned x=0;x<WIDTH;x++){
   int pri=b->drawn.col[deck][x].valid;
   const struct xz_layered_col *c=pri?&b->drawn.col[deck][x]:&b->drawn.fb_col[deck][x];
   if(!c->valid)continue;
   const struct xz_layered_data *look=pri?&b->drawn.look[deck]:&b->drawn.fallback_look[deck];
   uint16_t want[EXTENT];
   unsigned n=xz_layered_span_pixels(look,c,want,EXTENT);
   const uint8_t *kp=b->keep[deck][x];
   for(unsigned d=0;d<n;d++){
    uint16_t w=want[d];
    if(kp[d>>3]&(1u<<(d&7u)))pixels[(cy-d)*WIDTH+x]=w;
    unsigned r2=EXTENT+d;
    if(kp[r2>>3]&(1u<<(r2&7u)))pixels[(cy+1u+d)*WIDTH+x]=w;
   }
  }
 }
}
/* Stock cue marks are full-height 0xf800 columns with black borders; keep them and their borders. */
static int cue_column(const uint16_t *p,unsigned x){
 if(x>=OVERVIEW_W)return 0;
 for(unsigned y=0;y<OVERVIEW_H;y++)if(p[y*OVERVIEW_W+x]!=0xf800)return 0;
 return 1;
}
int xz_layered_overview(uint16_t *pixels,unsigned deck){
 struct layered_buffers *b=layered_buffers_held();
 if(b)b->overview.any=0;
 if(!pixels||deck>=2||!xz_layered_wave_active()||!(b=layered_buffers()))return 0;
 __atomic_fetch_add(&xz_layered_wave_proof_v1[10],1,__ATOMIC_RELAXED);
 const struct prepared *p=__atomic_load_n(&live[deck],__ATOMIC_ACQUIRE);
 if(p&&p->mode==__atomic_load_n(&mode,__ATOMIC_ACQUIRE)&&still_current(p)){
  b->overview.look=p->data;
  if(p->data.kind==XZ_LAYERED_THREE_BAND)xz_layered_band_colors(b->overview.look.colors);
  else for(unsigned k=0;k<3;k++)b->overview.look.colors[k]=__atomic_load_n(&colors[k],__ATOMIC_RELAXED);
  b->overview.fallback_look=p->fallback_data;b->overview.fallback_look.bands=NULL;
  xz_layered_band_colors(b->overview.fallback_look.colors);
  uint8_t is_cue[OVERVIEW_W];
  for(unsigned x=0;x<OVERVIEW_W;x++)is_cue[x]=(uint8_t)cue_column(pixels,x);
  for(unsigned x=0;x<OVERVIEW_W;x++){
   struct xz_layered_col *c=&b->overview.col[x],*fc=&b->overview.fb_col[x];c->valid=0;fc->valid=0;
   if(is_cue[x]||(x+1<OVERVIEW_W&&is_cue[x+1])||(x&&is_cue[x-1]))continue;
   if(p->over[x].valid){
    *c=p->over[x];
    uint16_t want[OVERVIEW_H];
    unsigned n=xz_layered_span_pixels(&b->overview.look,c,want,OVERVIEW_H);
    for(unsigned d=0;d<n;d++)pixels[(OVERVIEW_H-1-d)*OVERVIEW_W+x]=want[d];
    for(unsigned d=n;d<OVERVIEW_H;d++)pixels[(OVERVIEW_H-1-d)*OVERVIEW_W+x]=0;
    b->overview.any=1;
   }else if(p->over_fb[x].valid){
    *fc=p->over_fb[x];
    uint16_t want[OVERVIEW_H];
    unsigned n=xz_layered_span_pixels(&b->overview.fallback_look,fc,want,OVERVIEW_H);
    for(unsigned d=0;d<n;d++)pixels[(OVERVIEW_H-1-d)*OVERVIEW_W+x]=want[d];
    for(unsigned d=n;d<OVERVIEW_H;d++)pixels[(OVERVIEW_H-1-d)*OVERVIEW_W+x]=0;
    b->overview.any=1;
   }
  }
  b->overview.look.bands=NULL;
  if(b->overview.any)__atomic_fetch_add(&xz_layered_wave_proof_v1[11],1,__ATOMIC_RELAXED);
 }
 return b->overview.any;
}
void xz_layered_overview_restore(uint16_t *pixels){
 const struct layered_buffers *b=layered_buffers_held();
 if(!b||!b->overview.any||!pixels)return;
 for(unsigned x=0;x<OVERVIEW_W;x++){
  int pri=b->overview.col[x].valid;
  const struct xz_layered_col *c=pri?&b->overview.col[x]:&b->overview.fb_col[x];
  if(!c->valid)continue;
  const struct xz_layered_data *look=pri?&b->overview.look:&b->overview.fallback_look;
  uint16_t want[OVERVIEW_H];
  unsigned n=xz_layered_span_pixels(look,c,want,OVERVIEW_H);
  for(unsigned d=0;d<n;d++)pixels[(OVERVIEW_H-1-d)*OVERVIEW_W+x]=want[d];
 }
}
int xz_layered_wave_start(void){
 if(xz_layered_wave_enabled())return 0;
 layered_buffers_prepare(1);
 /* wave_mode is the sole user choice; old launch overrides are ignored. */
 static const unsigned char guard[8]={0xf0,0x4f,0x2d,0xe9,0x80,0x52,0xa0,0xe1};
 if(xz_hook_arm(0x1fab28,guard,(void*)column,(void**)&stock_column))return -1;
 pthread_t thread;if(XZ_WORKER_CREATE(&thread,worker,NULL))return -1;
 pthread_detach(thread);__atomic_store_n(&started,1,__ATOMIC_RELEASE);return 0;
}
