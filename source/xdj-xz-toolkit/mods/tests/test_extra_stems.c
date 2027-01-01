/* SPDX-License-Identifier: GPL-2.0-only */
#ifdef NDEBUG
#error Deck 3/4 stem acceptance requires active assertions
#endif
#define _GNU_SOURCE
/* DECK 3/4 stems (extra_stems.c) through the real player, stem stream, store and media readers.
   The proof of the playhead lock: DECK 3 plays the whole track with its vocals muted, DECK 4 plays a plain file of
   the same drums and harmonics, both get the same controls at the same times, and every output sample must match.
   The three stems are noise, so one source frame of error anywhere shows at once. */
#include "extra_player.h"
#include "extra_stems.h"
#include "audio/overcue.h"
#include "audio/stem_pool.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ---- calls a real-time thread may not make, counted while the stem side of a deck worker runs ---- */
static _Thread_local int watched; static atomic_uint forbidden, stem_calls;
#define SEEN() do{if(watched)atomic_fetch_add(&forbidden,1);}while(0)
#ifdef XZ_WRAP
void *__real_malloc(size_t);void *__real_calloc(size_t,size_t);void *__real_realloc(void *,size_t);void __real_free(void *);
int __real_pthread_mutex_lock(pthread_mutex_t *);int __real_pthread_mutex_trylock(pthread_mutex_t *);
size_t __real_fread(void *,size_t,size_t,FILE *);FILE *__real_fopen(const char *,const char *);
int __real_nanosleep(const struct timespec *,struct timespec *);int __real_fseeko(FILE *,off_t,int);
void *__wrap_malloc(size_t n){SEEN();return __real_malloc(n);}
void *__wrap_calloc(size_t a,size_t b){SEEN();return __real_calloc(a,b);}
void *__wrap_realloc(void *p,size_t n){SEEN();return __real_realloc(p,n);}
void __wrap_free(void *p){SEEN();__real_free(p);}
int __wrap_pthread_mutex_lock(pthread_mutex_t *m){SEEN();return __real_pthread_mutex_lock(m);}
int __wrap_pthread_mutex_trylock(pthread_mutex_t *m){SEEN();return __real_pthread_mutex_trylock(m);}
static _Thread_local unsigned long file_reads;
size_t __wrap_fread(void *p,size_t a,size_t b,FILE *f){SEEN();file_reads++;return __real_fread(p,a,b,f);}
FILE *__wrap_fopen(const char *p,const char *m){SEEN();return __real_fopen(p,m);}
int __wrap_nanosleep(const struct timespec *a,struct timespec *b){SEEN();return __real_nanosleep(a,b);}
int __wrap_fseeko(FILE *f,off_t o,int w){SEEN();return __real_fseeko(f,o,w);}
#endif
static const struct xz_xp_stem_service *real;
#define WATCH(call) do{atomic_fetch_add(&stem_calls,1);watched=1;call;watched=0;}while(0)
static uint32_t w_prepare(void *c,int d,const char *p,uint32_t r,uint64_t n,int m){return real->prepare(c,d,p,r,n,m);}
static void w_commit(void *c,int d,uint32_t t){WATCH(real->commit(c,d,t));}
static void w_begin(void *c,int d,struct xz_xp_stem_block *b){WATCH(real->begin(c,d,b));}
static void w_mix(void *c,struct xz_xp_stem_block *b,float *p,size_t n,int64_t at,const float l[XZ_XP_STEMS]){
 for(unsigned i=0;i<XZ_XP_STEMS;i++)assert(l[i]>=0&&l[i]<=2);
 WATCH(real->mix(c,b,p,n,at,l));
}
static void w_hint(void *c,struct xz_xp_stem_block *b,int64_t f,int p,int64_t l,const int32_t *a,unsigned n){WATCH(real->hint(c,b,f,p,l,a,n));}
static void w_end(void *c,int d,struct xz_xp_stem_block *b){WATCH(real->end(c,d,b));}
static const struct xz_xp_stem_service watched_service={NULL,w_prepare,w_commit,w_begin,w_mix,w_hint,w_end};

/* ---- a sink that keeps what was submitted ---- */
#define BLOCKS 512
#define OUT 400000
static struct sink_deck {
 struct { uint32_t generation,frames; uint64_t after; } q[BLOCKS]; unsigned r,w; uint32_t generation; double credit;
 xz_usb_deck_position at; float *out; size_t n; int keep;
} k[2];
static double wire; static uint32_t clock_ms=1000; static int threads;
static pthread_mutex_t sink_lock=PTHREAD_MUTEX_INITIALIZER;
static uint32_t now_ms(void){
 if(!threads)return clock_ms;
 struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint32_t)((uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u);
}
static uint32_t s_link(void *c){(void)c;return 7;}
static xz_usb_result put(int d,uint32_t g,const float *pcm,uint32_t n,uint64_t after){
 struct sink_deck *s=&k[d];
 if(g!=s->generation)return XZ_USB_STALE;
 if(s->w-s->r>=BLOCKS)return XZ_USB_AGAIN;
 for(uint32_t i=0;i<n*2;i++)assert(isfinite(pcm[i])&&fabsf(pcm[i])<=1);
 s->q[s->w%BLOCKS].generation=g;s->q[s->w%BLOCKS].frames=n;s->q[s->w++%BLOCKS].after=after;
 if(s->keep&&s->n+n<=OUT){memcpy(s->out+s->n*2,pcm,n*8);s->n+=n;}
 return XZ_USB_OK;
}
static xz_usb_result s_submit(void *c,uint32_t e,int d,uint32_t g,const float *p,uint32_t n,uint64_t a){
 (void)c;(void)e;pthread_mutex_lock(&sink_lock);xz_usb_result r=put(d,g,p,n,a);pthread_mutex_unlock(&sink_lock);return r;}
static xz_usb_result s_flush(void *c,uint32_t e,int d,uint32_t *g){
 (void)c;(void)e;pthread_mutex_lock(&sink_lock);*g=++k[d].generation;pthread_mutex_unlock(&sink_lock);return XZ_USB_OK;}
static xz_usb_result s_transition(void *c,uint32_t e,int d,uint32_t old,const float *p,uint32_t n,uint64_t a,uint32_t *g){
 (void)c;(void)e;pthread_mutex_lock(&sink_lock);
 xz_usb_result r=old!=k[d].generation?XZ_USB_STALE:XZ_USB_OK;
 if(!r){*g=++k[d].generation;r=put(d,*g,p,n,a);assert(!r);}
 pthread_mutex_unlock(&sink_lock);return r;}
static xz_usb_result s_position(void *c,uint32_t e,xz_usb_position *o){
 (void)c;(void)e;pthread_mutex_lock(&sink_lock);memset(o,0,sizeof *o);o->state=XZ_USB_RUNNING;
 for(int d=0;d<2;d++){o->deck[d]=k[d].at;o->requested_generation[d]=k[d].generation;}
 o->wire_completed_frames=(uint64_t)wire;o->wire_submitted_frames=(uint64_t)wire;o->wire_observed_at_us=(uint64_t)now_ms()*1000u;
 pthread_mutex_unlock(&sink_lock);return XZ_USB_OK;}
static void consume(double frames){
 pthread_mutex_lock(&sink_lock);wire+=frames;
 for(int d=0;d<2;d++){
  struct sink_deck *s=&k[d];
  if(s->at.applied_generation!=s->generation){memset(&s->at,0,sizeof s->at);s->at.applied_generation=s->generation;s->credit=0;}
  s->credit+=frames;
  while(s->r!=s->w){
   unsigned i=s->r%BLOCKS;
   if(s->q[i].generation!=s->generation){s->r++;continue;}
   if(s->credit<s->q[i].frames)break;
   s->credit-=s->q[i].frames;s->r++;s->at.staged_frames+=s->q[i].frames;s->at.completed_frames+=s->q[i].frames;
   s->at.source_after_staged=s->at.source_after_completed=s->q[i].after;s->at.source_valid=3;
   s->at.source_staged_output_frames=s->at.source_completed_output_frames=s->at.completed_frames;
   s->at.source_staged_wire_frame=s->at.source_completed_wire_frame=(uint64_t)(wire-s->credit+.00001);
  }
  if(s->r==s->w)s->credit=0;
 }
 pthread_mutex_unlock(&sink_lock);
}

/* ---- the rig ---- */
static char root[600];static struct xz_xp_players *p;
static float *part[3];static size_t part_frames; /* drums, harmonics, vocals as written by the fixture */
static float *apart[4];static size_t aframes;     /* the same of the M4A's set, and the M4A itself as the app decodes it */
static char pulled[80]; /* a copy of the M4A that this run may empty; its set is found by its content */
static int resolve(int source,uint32_t id,struct xz_extra_track *o){
 const char *const file[]={"","one/Contents/a/full.wav","one/Contents/a/novox.wav","late/Contents/a/full.wav","bad/Contents/a/full.wav","mp3/Contents/a/full.mp3",
  "long/Contents/a/full.wav","long/Contents/a/novox.wav","aac/Contents/a/full.m4a","aac/Contents/a/novox.wav","aactrim/Contents/a/full.m4a",
  pulled,"aacloop/Contents/a/full.m4a","raw/Contents/a/full.wav","raw/Contents/a/novox.wav","raw/Contents/a/nobass.wav"};
 if(id<1||id>15)return -1;
 memset(o,0,sizeof *o);o->source=source;o->track_id=id;o->track_bpm_x100=12000;
 snprintf(o->path,sizeof o->path,"%s/%s",root,file[id]);snprintf(o->title,sizeof o->title,"T%u",id);return 0;
}
static void run(unsigned ms){for(unsigned i=0;i<ms;i+=2){xz_xp_step(p,0);xz_xp_step(p,1);clock_ms+=2;consume(88.2);}}
static void key(int d,enum xz_extra_input kind,int pressed,int value){
 struct xz_extra_deck_event e={.deck=d,.kind=kind,.pressed=pressed};
 if(kind==XZ_EXTRA_IN_JOG_TURN)e.jog.delta=value;else if(kind==XZ_EXTRA_IN_TEMPO)e.tempo_position=value;
 else if(kind==XZ_EXTRA_IN_SEEK)e.seek_ms=value;else if(kind==XZ_EXTRA_IN_BEAT_JUMP)e.beats=value;
 else if(kind==XZ_EXTRA_IN_LOAD){e.load.source=1;e.load.track_id=(uint32_t)value;}else e.hot_cue=value;
 assert(xz_xp_input(p,&e));
}
static void both(enum xz_extra_input kind,int value){for(int d=0;d<2;d++)key(d,kind,1,value);}
static void tap(enum xz_extra_input kind,int value){both(kind,value);run(4);for(int d=0;d<2;d++)key(d,kind,0,value);run(4);}
static struct xz_extra_stem_controls stems(int d){struct xz_extra_stem_controls c;assert(xz_extra_stems_controls(d,&c));return c;}
static void nap(unsigned ms){struct timespec t={ms/1000,(long)(ms%1000)*1000000L};nanosleep(&t,NULL);}
/* Real time for the stem worker; the decks stand still. */
static void ready(int d){
 struct xz_audio_status s;
 for(int i=0;i<4000;i++){
  xz_xp_step(p,d);assert(!xz_extra_stems_get_status(d,&s));
  if(s.aligned_from&&s.flat_chunks&&s.flat_built==s.flat_chunks)return;
  assert(s.state!=XZ_AUDIO_PREPARED_ERROR);nap(5);
 }
 fprintf(stderr,"state %d error %s built %u/%u\n",s.state,s.error,s.flat_built,s.flat_chunks);assert(!"stems never became ready");
}
static void settled(int d,enum xz_audio_state want){
 for(int i=0;i<4000&&stems(d).state!=want;i++){xz_xp_step(p,d);nap(2);}
 assert(stems(d).state==want);
}
static void forget(void){for(int d=0;d<2;d++){k[d].n=0;k[d].keep=1;}}
static void same(const char *what,size_t least){
 assert(k[0].n==k[1].n&&k[0].n>=least);
 float worst=0;double energy=0;
 for(size_t i=0;i<k[0].n*2;i++){float e=fabsf(k[0].out[i]-k[1].out[i]);if(e>worst)worst=e;energy+=(double)k[1].out[i]*k[1].out[i];}
 printf("  %-46s %7zu frames, worst difference %.7f\n",what,k[0].n,(double)worst);
 if(!(worst<4.f/32768))for(size_t i=0,shown=0;i<k[0].n&&shown<6;i++)if(fabsf(k[0].out[i*2]-k[1].out[i*2])>=4.f/32768){fprintf(stderr,"    at %zu: %f against %f\n",i,(double)k[0].out[i*2],(double)k[1].out[i*2]);shown++;}
 assert(energy>1&&worst<4.f/32768);forget();
}
static void load(int d,int id){key(d,XZ_EXTRA_IN_LOAD,1,id);run(4);}

static void locked_everywhere(int with,int without){
 load(0,with);load(1,without);ready(0);settled(1,XZ_AUDIO_CACHE_MISSING);
 struct xz_extra_stem_controls c=stems(0);
 assert(c.on_track&&!stems(1).on_track&&c.state==XZ_AUDIO_EXPERIMENTAL_READY&&!c.loading);
 struct xz_audio_status s;xz_extra_stems_get_status(0,&s);
 assert(s.aligned_from==XZ_OC_ALIGNED_FILE&&s.aligned_milli==0); /* lined up at the load, before any audio played */
 assert(xz_extra_stems_set_mute(0,c.generation,2,1)&&stems(0).muted==4);
 forget();
 tap(XZ_EXTRA_IN_PLAY,0);run(600);same("play from the cue, muted before PLAY",20000);
 both(XZ_EXTRA_IN_SEEK,7000);run(300);same("needle search",10000);
 tap(XZ_EXTRA_IN_HOT_CUE,0);run(400);tap(XZ_EXTRA_IN_HOT_CUE,0);run(300);same("hot cue set and recalled",20000);
 both(XZ_EXTRA_IN_BEAT_JUMP,4);run(200);both(XZ_EXTRA_IN_BEAT_JUMP,-8);run(200);same("beat jumps",10000);
 both(XZ_EXTRA_IN_BEAT_LOOP,2);run(1200);same("one-beat loop",40000);
 for(int i=0;i<5;i++)tap(XZ_EXTRA_IN_LOOP_HALF,0);
 run(500);same("loop halved to a few hundred frames",20000);
 tap(XZ_EXTRA_IN_RELOOP,0);run(200);same("loop exit",5000);
 both(XZ_EXTRA_IN_TEMPO,6300);run(500);both(XZ_EXTRA_IN_TEMPO,-9100);run(500);same("tempo fader",30000);
 for(int i=0;i<30;i++){both(XZ_EXTRA_IN_JOG_TURN,i%7-2);run(6);}
 same("side nudge",5000);
 tap(XZ_EXTRA_IN_REVERSE,0);run(400);same("direction reverse",10000);
 both(XZ_EXTRA_IN_BEAT_LOOP,1);run(600);tap(XZ_EXTRA_IN_RELOOP,0);same("loop in reverse",20000);
 tap(XZ_EXTRA_IN_REVERSE,0);run(100);
 tap(XZ_EXTRA_IN_VINYL,0);both(XZ_EXTRA_IN_JOG_TOUCH,0);run(20);
 for(int i=0;i<60;i++){both(XZ_EXTRA_IN_JOG_TURN,(i/12)%2?-9:7);run(8);}
 for(int d=0;d<2;d++)key(d,XZ_EXTRA_IN_JOG_TOUCH,0,0);
 run(300);same("scratch both ways and release",20000);
 both(XZ_EXTRA_IN_SEEK,3000);run(50);
 for(int d=0;d<2;d++)key(d,XZ_EXTRA_IN_SEARCH,1,0);
 run(200);for(int d=0;d<2;d++)key(d,XZ_EXTRA_IN_SEARCH,0,0);
 run(100);same("SEARCH held",8000);
 tap(XZ_EXTRA_IN_PLAY,0);run(100);both(XZ_EXTRA_IN_SEEK,2000);run(20);tap(XZ_EXTRA_IN_PLAY,0);run(300);same("pause, seek, play",10000);
 tap(XZ_EXTRA_IN_MASTER_TEMPO,0);both(XZ_EXTRA_IN_SEEK,1000);run(1500);same("Master Tempo at -9 %",50000);
 both(XZ_EXTRA_IN_BEAT_LOOP,1);run(800);tap(XZ_EXTRA_IN_RELOOP,0);run(300);same("Master Tempo loop and exit",40000);
 both(XZ_EXTRA_IN_SEEK,11000);run(1800);same("to the end of the track",20000);
}

/* Each sample is drums + harmonics + g x vocals at a known frame: solve for g. */
static double gain_at(size_t i,uint64_t frame){
 double top=0,bottom=0;
 for(unsigned c=0;c<2;c++){
  double v=part[2][frame*2+c],rest=(double)part[0][frame*2+c]+part[1][frame*2+c];
  top+=(k[0].out[i*2+c]-rest)*v;bottom+=v*v;
 }
 return bottom>2e-4?top/bottom:NAN;
}
static void ramp(int back,int to_muted){
 struct xz_extra_stem_controls c=stems(0);
 struct xz_xp_debug at;
 run(100);xz_xp_debug(p,0,&at);forget();
 /* Nothing pending: the next rendered sample is frame at.position (forward), and goes down from there in reverse. */
 assert(xz_extra_stems_set_mute(0,c.generation,2,to_muted));run(100);
 double last=to_muted;size_t began=0,done=0;unsigned seen=0;
 for(size_t i=0;i<k[0].n&&i<3000;i++){
  uint64_t frame=back?at.position-i:at.position+i;
  double g=gain_at(i,frame);
  if(!isfinite(g))continue;
  double along=to_muted?1-g:g;
  assert(along>-.02&&along<1.02);
  double step=fabs(g-last);
  /* 128 steps of 1/128; samples too quiet to solve were skipped, so allow a few steps between two readings. */
  assert(step<.1);
  if(along>.02&&!began)began=i+1;
  if(along>.98&&!done)done=i+1;
  if(done)assert(along>.98);
  last=g;seen++;
 }
 printf("  %s %s: starts at sample %zu, there at %zu\n",to_muted?"mute":"unmute",back?"in reverse":"forward",began,done);
 assert(seen>1500&&began&&began<=8&&done>=100&&done<=140);
}
static void click_free(void){
 load(0,1);ready(0);
 tap(XZ_EXTRA_IN_VINYL,0);
 key(0,XZ_EXTRA_IN_TEMPO,1,0);key(0,XZ_EXTRA_IN_MASTER_TEMPO,1,0);run(4);
 struct xz_extra_decks v;xz_xp_read(p,&v);if(v.deck[0].master_tempo){key(0,XZ_EXTRA_IN_MASTER_TEMPO,0,0);key(0,XZ_EXTRA_IN_MASTER_TEMPO,1,0);run(4);}
 xz_xp_read(p,&v);assert(!v.deck[0].master_tempo&&!v.deck[0].tempo_x100);
 key(0,XZ_EXTRA_IN_SEEK,1,1500);key(0,XZ_EXTRA_IN_PLAY,1,0);
 ramp(0,1);ramp(0,0);
 key(0,XZ_EXTRA_IN_SEEK,1,6000);run(20);key(0,XZ_EXTRA_IN_REVERSE,1,0);
 ramp(1,1);ramp(1,0);
 key(0,XZ_EXTRA_IN_REVERSE,0,0);key(0,XZ_EXTRA_IN_REVERSE,1,0);run(100);
 /* Level, solo and BYPASS arithmetic at rest. */
 struct xz_extra_stem_controls c=stems(0);struct xz_xp_debug at;
 static const struct { float level[3]; unsigned muted; int bypass; float want[3]; } mix[]={
  {{1,1,1},3,0,{0,0,1}},{{1,1,1},6,0,{1,0,0}},{{.5f,1,.25f},0,0,{.5f,1,.25f}},{{.5f,1,.25f},2,0,{.5f,0,.25f}},
  {{.5f,1,.25f},2,1,{1,1,1}},{{1,1,1},7,0,{0,0,0}},{{1,1,1},0,0,{1,1,1}}};
 for(size_t m=0;m<sizeof mix/sizeof *mix;m++){
  key(0,XZ_EXTRA_IN_SEEK,1,2000+(int)m*300);run(10);
  for(unsigned r=0;r<3;r++){
   assert(xz_extra_stems_set_level(0,c.generation,r,mix[m].level[r]));
   assert(xz_extra_stems_set_mute(0,c.generation,r,(int)((mix[m].muted>>r)&1u)));
  }
  assert(xz_extra_stems_set_bypass(0,c.generation,mix[m].bypass));
  run(60);xz_xp_debug(p,0,&at);forget();run(60);
  float worst=0;
  for(size_t i=0;i<k[0].n;i++)for(unsigned ch=0;ch<2;ch++){
   float want=0;for(unsigned r=0;r<3;r++)want+=mix[m].want[r]*part[r][(at.position+i)*2+ch];
   float e=fabsf(want-k[0].out[i*2+ch]);if(e>worst)worst=e;
  }
  assert(k[0].n>1000&&worst<4.f/32768);
 }
 /* Back at unity the track itself plays, bit for bit, and nothing is mixed any more. */
 struct xz_audio_status before,after;run(40);xz_extra_stems_get_status(0,&before);run(100);xz_extra_stems_get_status(0,&after);
 assert(before.mixed_blocks==after.mixed_blocks);
 printf("PASS mute, solo, level and BYPASS sums; 128-frame fades forward and in reverse\n");
}
static void master_tempo_mute(void){
 /* With Master Tempo the change rides on the stretcher's own crossfade: heard within a hop and its fade, and the
    track's file is not read again for it. */
 struct xz_extra_stem_controls c=stems(0);
 key(0,XZ_EXTRA_IN_MASTER_TEMPO,1,0);run(4);
 struct xz_extra_decks v;xz_xp_read(p,&v);if(!v.deck[0].master_tempo){key(0,XZ_EXTRA_IN_MASTER_TEMPO,0,0);key(0,XZ_EXTRA_IN_MASTER_TEMPO,1,0);run(4);}
 key(0,XZ_EXTRA_IN_SEEK,1,3000);run(400);
 for(unsigned r=0;r<3;r++)assert(xz_extra_stems_set_mute(0,c.generation,r,1));
 forget();run(200);
 size_t quiet=k[0].n;while(quiet&&fabsf(k[0].out[quiet*2-1])<1e-4f&&fabsf(k[0].out[quiet*2-2])<1e-4f)quiet--;
 printf("  all stems muted with Master Tempo: silent after %zu frames\n",quiet);
 assert(quiet>200&&quiet<=2*1024+512);
 for(unsigned r=0;r<3;r++)assert(xz_extra_stems_set_mute(0,c.generation,r,0));
 run(300);
#ifdef XZ_WRAP
 /* The same stretch of track with and without mutes costs the same file reads. */
 unsigned long reads[2];
 for(int pass=0;pass<2;pass++){
  key(0,XZ_EXTRA_IN_SEEK,1,5000);run(200);unsigned long from=file_reads;
  for(int i=0;i<20;i++){if(pass)assert(xz_extra_stems_set_mute(0,c.generation,2,i&1));run(50);}
  reads[pass]=file_reads-from;
 }
 printf("  file reads over one second: %lu, with 20 mute changes %lu\n",reads[0],reads[1]);
 assert(reads[1]<=reads[0]+1);
#endif
}
static void loads_and_fallback(void){
 uint32_t old=stems(0).generation;
 assert(xz_extra_stems_set_mute(0,old,0,1));
 /* A new track starts at unity, and a late command for the old one changes nothing. */
 load(0,3);ready(0);
 struct xz_extra_stem_controls c=stems(0);
 assert(c.generation!=old&&!c.muted&&!c.bypass&&c.level[0]==1&&!xz_extra_stems_set_mute(0,old,1,1)&&!stems(0).muted);
 struct xz_audio_status s;xz_extra_stems_get_status(0,&s);
 printf("  a set that starts 29 frames late: lined up at %.3f frames\n",(double)s.aligned_milli/1000);
 assert(s.aligned_milli==29000);
 /* No set: the plain track, no controls. */
 load(0,2);load(1,2);settled(0,XZ_AUDIO_CACHE_MISSING);
 c=stems(0);assert(!c.on_track&&!xz_extra_stems_set_mute(0,c.generation,0,1)&&!xz_extra_stems_set_level(0,c.generation,0,.5f)&&!xz_extra_stems_set_bypass(0,c.generation,1));
 /* A damaged set: said, and the track plays. */
 load(0,4);settled(0,XZ_AUDIO_PREPARED_ERROR);xz_extra_stems_get_status(0,&s);assert(s.error[0]&&!stems(0).on_track);
 key(0,XZ_EXTRA_IN_PLAY,1,0);forget();run(200);assert(k[0].n>5000);
 /* USB STEMS off while a mute holds: the deck fades back to its track; on again: the same track gets its stems back. */
 load(0,1);ready(0);c=stems(0);assert(xz_extra_stems_set_mute(0,c.generation,2,1));
 xz_extra_stems_set_enabled(0);assert(stems(0).state==XZ_AUDIO_DISABLED&&!stems(0).on_track);
 for(int i=0;i<2000;i++){xz_extra_stems_get_status(0,&s);if(!s.prepared)break;xz_xp_step(p,0);nap(2);}
 assert(!s.prepared);
 xz_extra_stems_set_enabled(1);ready(0);assert(stems(0).on_track&&!stems(0).muted&&stems(0).generation==c.generation);
 /* Bad input. */
 assert(!xz_extra_stems_set_mute(2,c.generation,0,1)&&!xz_extra_stems_set_mute(-1,c.generation,0,1)&&!xz_extra_stems_set_mute(0,c.generation,3,1));
 assert(!xz_extra_stems_set_level(0,c.generation,0,NAN)&&!xz_extra_stems_set_level(0,c.generation,0,-1)&&!xz_extra_stems_set_level(0,c.generation,0,3)&&!xz_extra_stems_controls(2,&c));
 char json[2048];size_t n=xz_extra_stems_status_json(json,sizeof json);assert(n&&json[0]=='['&&json[n-1]==']'&&!xz_extra_stems_status_json(json,40));
 printf("PASS new track at unity, stale commands, no set, damaged set, USB STEMS off and on\n");
}
/* An MP3: the deck's timeline has the info frame in front, the set's does not. */
static void mp3(void){
 char name[700];snprintf(name,sizeof name,"%s/mp3/vocal.s16",root);FILE *f=fopen(name,"rb");assert(f);
 fseek(f,0,SEEK_END);size_t frames=(size_t)ftell(f)/4;rewind(f);int16_t *vocal=malloc(frames*4);
 assert(fread(vocal,4,frames,f)==frames);fclose(f);
 load(0,5);ready(0);
 struct xz_audio_status s;xz_extra_stems_get_status(0,&s);struct xz_extra_stem_controls c=stems(0);
 long offset=lround(s.aligned_milli/1000.0);
 printf("  MP3 lined up at the load, before PLAY: %.3f frames\n",(double)s.aligned_milli/1000);
 assert(s.aligned_from==XZ_OC_ALIGNED_FILE&&abs(s.aligned_milli-(int)offset*1000)<=50&&offset==-1152);
 for(unsigned r=0;r<2;r++)assert(xz_extra_stems_set_mute(0,c.generation,r,1));
 struct xz_extra_decks v;xz_xp_read(p,&v);if(v.deck[0].master_tempo){key(0,XZ_EXTRA_IN_MASTER_TEMPO,1,0);run(4);}
 key(0,XZ_EXTRA_IN_SEEK,1,4000);key(0,XZ_EXTRA_IN_PLAY,1,0);run(60);
 struct xz_xp_debug at;xz_xp_debug(p,0,&at);forget();run(100);
 double cross=0,mine=0,theirs=0;
 for(size_t i=0;i<k[0].n*2;i++){double a=k[0].out[i],b=vocal[((long)at.position+offset)*2+(long)i]/32768.;cross+=a*b;mine+=a*a;theirs+=b*b;}
 printf("  vocal solo of the MP3 against the set's vocal: correlation %.6f, level %.4f\n",cross/sqrt(mine*theirs),sqrt(mine/theirs));
 assert(cross/sqrt(mine*theirs)>.9999&&fabs(sqrt(mine/theirs)-1)<.01);
 key(0,XZ_EXTRA_IN_PLAY,1,0);run(100);free(vocal);
 printf("PASS MP3: lined up from the file at the load, solo at the exact frame\n");
}
/* An M4A. Its sets start where the file does (made by the desktop app, on the decks' own timeline) or an encoder's delay
   later (made from a decode that trims it). */
static void plain_speed(void){
 struct xz_extra_decks v;xz_xp_read(p,&v);
 for(int d=0;d<2;d++)if(v.deck[d].master_tempo){key(d,XZ_EXTRA_IN_MASTER_TEMPO,1,0);run(4);}
 both(XZ_EXTRA_IN_TEMPO,0);
}
static void aac(void){
 plain_speed();locked_everywhere(8,9);printf("PASS DECK 3 playing an M4A with vocals muted equals its set without vocals, sample for sample\n");
 tap(XZ_EXTRA_IN_VINYL,0);both(XZ_EXTRA_IN_PLAY,0);run(100);plain_speed(); /* as it was before */
 struct xz_audio_status s;struct xz_extra_stem_controls c;
 struct xz_extra_decks v;
 load(0,10);load(1,9);ready(0);xz_extra_stems_get_status(0,&s);
 printf("  a set without the encoder's delay: lined up at the load, %.3f frames\n",(double)s.aligned_milli/1000);
 assert(s.aligned_from==XZ_OC_ALIGNED_FILE&&s.aligned_milli==-1024000);
 /* A track that repeats every 512 frames fits its set at every repeat. The set is as long as the track, so the start is
    the right one; before that was asked, this deck never got its stems. */
 load(0,12);ready(0);xz_extra_stems_get_status(0,&s);assert(s.aligned_from==XZ_OC_ALIGNED_FILE&&!s.aligned_milli);
 load(0,8);load(1,9);ready(0);xz_extra_stems_get_status(0,&s);c=stems(0);
 assert(s.aligned_from==XZ_OC_ALIGNED_FILE&&!s.aligned_milli);
 /* The slider: half the vocals is the mean of the track and the track without them. BYPASS: the track, bit for bit. */
 assert(xz_extra_stems_set_level(0,c.generation,2,.5f)&&stems(0).level[2]==.5f);
 both(XZ_EXTRA_IN_SEEK,4000);run(10);both(XZ_EXTRA_IN_PLAY,0);run(60);
 struct xz_xp_debug at;xz_xp_debug(p,0,&at);forget();run(100);
 float worst=0;assert(k[0].n==k[1].n&&k[0].n>4000);
 for(size_t i=0;i<k[0].n*2;i++){float e=fabsf(k[0].out[i]-(k[1].out[i]+.5f*apart[2][at.position*2+i]));if(e>worst)worst=e;}
 printf("  vocals at half level: worst difference %.7f\n",(double)worst);assert(worst<4.f/32768);
 assert(xz_extra_stems_set_bypass(0,c.generation,1));run(60);xz_xp_debug(p,0,&at);forget();run(100);
 for(size_t i=0;i<k[0].n*2;i++)assert(k[0].out[i]==apart[3][at.position*2+i]);
 assert(xz_extra_stems_set_bypass(0,c.generation,0)&&xz_extra_stems_set_level(0,c.generation,2,1));
 both(XZ_EXTRA_IN_PLAY,0);run(200);
 /* Instant Doubles: DECK 4 takes DECK 3's M4A with its stems, and plays the same samples with the same mute. */
 key(0,XZ_EXTRA_IN_SEEK,1,3000);run(20);key(1,XZ_EXTRA_IN_INSTANT_DOUBLES,1,0);run(4);ready(1);
 assert(stems(1).on_track&&!stems(1).muted&&stems(1).generation!=stems(0).generation);
 xz_xp_read(p,&v);assert(v.deck[1].track_id==8&&v.deck[1].elapsed_ms==v.deck[0].elapsed_ms);
 for(int d=0;d<2;d++)assert(xz_extra_stems_set_mute(d,stems(d).generation,2,1));
 run(20);forget();both(XZ_EXTRA_IN_PLAY,0);run(400);same("Instant Doubles, both muted",15000);
 both(XZ_EXTRA_IN_BEAT_JUMP,4);run(200);same("beat jump on both",8000);
 both(XZ_EXTRA_IN_PLAY,0);run(200);
 printf("PASS M4A: both kinds of set, a loop as a track, slider, BYPASS bit for bit, Instant Doubles\n");
 /* The stick goes while the vocals are muted: the emergency loop repeats four beats of what was heard, still muted. */
 char name[700],data[4096];size_t n;
 snprintf(pulled,sizeof pulled,"aac/Contents/a/pulled-%ld.m4a",(long)getpid());
 snprintf(name,sizeof name,"%s/aac/Contents/a/full.m4a",root);FILE *from_=fopen(name,"rb");
 snprintf(name,sizeof name,"%s/%s",root,pulled);FILE *f=fopen(name,"wb");assert(from_&&f);
 while((n=fread(data,1,sizeof data,from_)))assert(fwrite(data,1,n,f)==n);
 fclose(from_);assert(!fclose(f));
 load(0,11);load(1,9);ready(0);assert(xz_extra_stems_set_mute(0,stems(0).generation,2,1));
 both(XZ_EXTRA_IN_SEEK,2000);run(20);both(XZ_EXTRA_IN_PLAY,0);run(2600);
 f=fopen(name,"r+b");assert(f&&!ftruncate(fileno(f),0));fclose(f);
 for(int i=0;i<3000;i++){run(2);xz_xp_read(p,&v);if(v.deck[0].sync.source==XZ_EXTRA_SYNC_SOURCE_EMERGENCY)break;}
 assert(v.deck[0].sync.source==XZ_EXTRA_SYNC_SOURCE_EMERGENCY);
 forget();run(4600);
 const size_t four=88200;double energy=0,vocal=0,vv=0;assert(k[0].n>2*four);
 for(size_t i=0;i<four*2;i++){assert(k[0].out[i]==k[0].out[four*2+i]);energy+=(double)k[0].out[i]*k[0].out[i];}
 /* Where in the track the loop starts: the one place where the drums and harmonics are what is heard. */
 size_t from=0;
 for(size_t t=0;t+four<aframes&&!from;t++){
  size_t i=1000;while(i<1040&&fabsf(k[0].out[i*2]-(apart[0][(t+i)*2]+apart[1][(t+i)*2]))<4.f/32768)i++;
  if(i==1040)from=t;
 }
 assert(from);
 for(size_t i=1000;i<20000;i++){double o=k[0].out[i*2]-(apart[0][(from+i)*2]+apart[1][(from+i)*2]),w=apart[2][(from+i)*2];vocal+=o*w;vv+=w*w;}
 printf("  emergency loop: four beats repeat exactly, vocals at level %.5f\n",fabs(vocal/vv));
 assert(energy>10&&fabs(vocal/vv)<.001);
 load(0,2);load(1,2);settled(0,XZ_AUDIO_CACHE_MISSING);remove(name);
 printf("PASS M4A: the emergency loop keeps the mute\n");
}
/* A four-stem set: the same proof as for three, then BASS, which only such a set has. */
static void four_stems(void){
 plain_speed();
 locked_everywhere(13,14);printf("PASS DECK 3 playing a four-stem set with vocals muted equals its set without vocals, sample for sample\n");
 tap(XZ_EXTRA_IN_VINYL,0);both(XZ_EXTRA_IN_PLAY,0);run(100);plain_speed();
 load(0,13);load(1,15);ready(0);settled(1,XZ_AUDIO_CACHE_MISSING);
 struct xz_extra_stem_controls c=stems(0);struct xz_audio_status s;xz_extra_stems_get_status(0,&s);
 assert(c.stems==4&&s.stem_count==4&&!strcmp(s.format_name,"XZ RAW 4")&&!c.muted);
 assert(xz_extra_stems_set_mute(0,c.generation,3,1)&&stems(0).muted==8&&!xz_extra_stems_set_mute(0,c.generation,4,1));
 forget();both(XZ_EXTRA_IN_SEEK,3000);both(XZ_EXTRA_IN_PLAY,0);run(400);same("bass muted",15000);
 both(XZ_EXTRA_IN_BEAT_JUMP,4);run(200);both(XZ_EXTRA_IN_TEMPO,-9100);run(400);same("bass muted, jump and tempo",15000);
 both(XZ_EXTRA_IN_PLAY,0);run(200);plain_speed();
 /* The next track has three stems: BASS is refused, and a new track starts with nothing muted. */
 load(0,1);ready(0);c=stems(0);assert(c.stems==3&&!c.muted&&!xz_extra_stems_set_mute(0,c.generation,3,1)&&!xz_extra_stems_set_level(0,c.generation,3,.5f));
 printf("PASS DECK 3/4 four stems: BASS mutes, refused on a three-stem track\n");
}
/* ---- a store that cannot hold the whole track (the four decks share one pool): a bubble around the playhead ---- */
static float *lpart[3];static size_t lframes;
/* The decks at real time, so the stem worker builds as it would beside a playing deck. */
static void paced(unsigned ms){for(unsigned i=0;i<ms;i+=2){xz_xp_step(p,0);xz_xp_step(p,1);clock_ms+=2;consume(88.2);nap(2);}}
/* What DECK 3 played from source frame `first` on (step +1, or -1 in reverse), in windows of 32 frames: each is
   a x (drums + harmonics) + b x vocals. Returns the first sample from which every window is the muted mix (a 1, b 0)
   to the end: 0 when the vocals never came through and the deck never went quiet. */
static size_t heard(const char *what,uint64_t first,int step){
 size_t n=k[0].n/32,full=0,quiet=0,muted=0,other=0,since=0;
 /* DECK 4 got the same controls and plays the file without vocals: it proves which frame each sample is. */
 assert(k[1].n==k[0].n&&n>100);
 for(size_t i=0;i<k[1].n;i++){
  uint64_t f=step>0?first+i:first-i;assert(f<lframes);
  for(unsigned c=0;c<2;c++)assert(fabsf(k[1].out[i*2+c]-(lpart[0][f*2+c]+lpart[1][f*2+c]))<4.f/32768);
 }
 for(size_t w=0;w<n;w++){
  double rr=0,rv=0,vv=0,ro=0,vo=0,oo=0;
  for(size_t i=w*32;i<w*32+32;i++){
   uint64_t f=step>0?first+i:first-i;
   for(unsigned c=0;c<2;c++){
    double r=(double)lpart[0][f*2+c]+lpart[1][f*2+c],v=lpart[2][f*2+c],o=k[0].out[i*2+c];
    rr+=r*r;rv+=r*v;vv+=v*v;ro+=r*o;vo+=v*o;oo+=o*o;
   }
  }
  double det=rr*vv-rv*rv;assert(det>1e-6);
  double a=(ro*vv-vo*rv)/det,b=(vo*rr-ro*rv)/det;
  double left=oo-a*ro-b*vo; /* what two levels do not explain: the last sample fading into a hold */
  int explained=left<1e-4*rr;
  if(explained)assert(a>-.05&&a<1.05&&b>-.05&&b<1.05);
  if(explained&&fabs(a-1)<.02&&fabs(b)<.02){muted++;continue;}
  since=w+1;
  if(explained&&fabs(a-1)<.02&&fabs(b-1)<.02)full++;else if(oo<1e-6*rr)quiet++;else other++;
 }
 printf("  %-40s %6zu frames muted mix, %zu whole track, %zu held quiet, %zu fading\n",what,muted*32,full*32,quiet*32,other*32);
 return since*32;
}
static void bubble(void){
 struct xz_audio_status s;struct xz_xp_debug at;
 /* The pool reads its size again once nobody holds anything. */
 load(0,2);load(1,2);settled(0,XZ_AUDIO_CACHE_MISSING);
 for(int i=0;i<4000;i++){xz_extra_stems_get_status(0,&s);if(!s.prepared)break;xz_xp_step(p,0);nap(2);}
 assert(!s.prepared);nap(50);
 for(unsigned r=0;r<3;r++){
  char name[700];snprintf(name,sizeof name,"%s/long/part%u.s16",root,r);FILE *f=fopen(name,"rb");assert(f);
  fseek(f,0,SEEK_END);lframes=(size_t)ftell(f)/4;rewind(f);int16_t *raw=malloc(lframes*4);
  assert(fread(raw,4,lframes,f)==lframes);fclose(f);lpart[r]=malloc(lframes*8);
  for(size_t i=0;i<lframes*2;i++)lpart[r][i]=raw[i]/32768.f;
  free(raw);
 }
 setenv("XZ_MODS_STEM_POOL_EXTENTS","3",1);
 load(0,6);load(1,7);settled(1,XZ_AUDIO_CACHE_MISSING);
 for(int i=0;i<6000;i++){xz_xp_step(p,0);xz_extra_stems_get_status(0,&s);if(s.aligned_from&&s.store_held==3&&s.store_lead_ms>=4000)break;nap(5);}
 printf("  a %zu s track, three of its %u store segments granted: %u of %u chunks built\n",lframes/44100,s.store_need,s.flat_built,s.flat_chunks);
 assert(s.store_need==5&&s.store_held==3&&s.store_grant==3&&s.flat_built<s.flat_chunks);
 struct xz_extra_stem_controls c=stems(0);assert(c.on_track);
 key(0,XZ_EXTRA_IN_REVERSE,0,0); /* click_free left DECK 3's REV key down */
 both(XZ_EXTRA_IN_TEMPO,0);
 struct xz_extra_decks v;xz_xp_read(p,&v);
 for(int d=0;d<2;d++)if(v.deck[d].master_tempo){key(d,XZ_EXTRA_IN_MASTER_TEMPO,1,0);run(4);}
 assert(xz_extra_stems_set_mute(0,c.generation,2,1));
 /* Played forward across every kind of segment edge with the vocals muted, the deck never leaves the muted mix. The
    last one is the track's last segment: no segment lies beyond it to push the ones behind out of the store, and
    before the store took the playhead's next segment without a margin (overcue_flat.h xz_oc_flat_slide_limit) the deck arrived
    there with nothing built and held quiet until the first chunk was. */
 static const int from_ms[3]={10000,22000,45000};
 for(int e=0;e<3;e++){
  both(XZ_EXTRA_IN_SEEK,from_ms[e]);
  /* Cued there until four seconds ahead are built (five at most: with the margin the last segment never is). */
  for(int i=0;i<250;i++){paced(20);xz_extra_stems_get_status(0,&s);if(s.store_lead_ms>=4000)break;}
  run(4);xz_xp_debug(p,0,&at);forget();
  tap(XZ_EXTRA_IN_PLAY,0);paced(3200);
  char what[64];snprintf(what,sizeof what,"forward from %d s across an edge:",from_ms[e]/1000);
  assert(!heard(what,at.position,1));
  tap(XZ_EXTRA_IN_PLAY,0);paced(60);
 }
 /* The same backward, from a store that holds what lies ahead of a forward deck. */
 both(XZ_EXTRA_IN_SEEK,40000);paced(1500);both(XZ_EXTRA_IN_SEEK,26000);paced(1500);
 tap(XZ_EXTRA_IN_REVERSE,0);run(4);xz_xp_debug(p,0,&at);forget();
 tap(XZ_EXTRA_IN_PLAY,0);paced(4000);
 assert(!heard("in reverse from 26 s across an edge:",at.position,-1));
 tap(XZ_EXTRA_IN_PLAY,0);tap(XZ_EXTRA_IN_REVERSE,0);paced(60);
 xz_extra_stems_get_status(0,&s);assert(!s.starve_runs&&!s.stream_miss_blocks);
 /* A jump, muted, into a part the store gave up: as on decks 1 and 2 the mute holds (the deck is quiet, the vocals
    do not come back for the gap), and the muted mix is there again once the part is built. */
 both(XZ_EXTRA_IN_SEEK,44000);run(4);xz_xp_debug(p,0,&at);forget();
 tap(XZ_EXTRA_IN_PLAY,0);paced(3000);
 size_t back=heard("a jump into a part not in the store:",at.position,1);
 xz_extra_stems_get_status(0,&s);
 printf("  after the jump the muted mix is back from sample %zu on (the store was short for %u ms)\n",back,s.starve_max_ms);
 assert(back&&back<k[0].n-44100&&s.starve_runs);
 tap(XZ_EXTRA_IN_PLAY,0);paced(60);
 unsetenv("XZ_MODS_STEM_POOL_EXTENTS");
 for(unsigned r=0;r<3;r++)free(lpart[r]);
 printf("PASS a store smaller than the track: no gap at any segment edge, forward or in reverse; recovers after a jump\n");
}
/* UNLOAD gives the stem memory of its deck back at once, also while the store is still being built, and the other deck,
   which nobody touches, takes it: it is held whole where it had a part. Decks 1 and 2 are holders of the same pool. */
static unsigned segments(unsigned *joined){
 struct xz_stem_pool_status s;xz_stem_pool_status(&s);unsigned held=0;*joined=0;
 for(unsigned i=0;i<XZ_STEM_HOLDERS;i++)if(s.holder[i].joined){(*joined)++;held+=s.holder[i].held;}
 assert(!s.lost);return held;
}
static void unload(int d){
 struct xz_extra_decks v;xz_xp_read(p,&v);
 if(v.deck[d].unload!=XZ_EXTRA_UNLOAD_READY){fprintf(stderr,"DECK %d cannot be unloaded: %d, %s\n",d+3,v.deck[d].unload,v.notice);assert(0);}
 key(d,XZ_EXTRA_IN_UNLOAD,1,0);xz_xp_step(p,d);xz_xp_read(p,&v);
 if(v.deck[d].loaded){fprintf(stderr,"DECK %d stays: %s\n",d+3,v.notice);assert(0);}
}
static void unloads(void){
 struct xz_audio_status s;unsigned joined,held=0;
 for(int d=0;d<2;d++)unload(d);
 for(int i=0;i<4000&&segments(&joined)|joined;i++)nap(2);
 assert(!segments(&joined)&&!joined);
 setenv("XZ_MODS_STEM_POOL_EXTENTS","6",1); /* one long track whole, or two in part */
 for(int round=0;round<4;round++){
  load(0,6);load(1,6);
  for(int i=0;i<6000;i++){
   xz_xp_step(p,0);xz_xp_step(p,1);xz_extra_stems_get_status(0,&s);
   if(s.store_need==5&&s.store_grant<5&&segments(&joined)==6)break;
   nap(2);
  }
  assert(s.store_need==5&&s.store_grant>0&&s.store_grant<5&&joined==2);
  unsigned part=s.store_grant;
  if(round&1){xz_extra_stems_get_status(1,&s);printf("  unloaded with %u of %u chunks built\n",s.flat_built,s.flat_chunks);}
  else for(int i=0;i<300;i++){xz_xp_step(p,0);xz_xp_step(p,1);nap(2);}
  unload(1);
  /* From here on DECK 3's worker passes are all that runs, as on a paused deck. */
  for(int i=0;i<6000;i++){xz_xp_step(p,0);xz_extra_stems_get_status(0,&s);held=segments(&joined);if(joined==1&&s.store_held==5&&s.flat_built==s.flat_chunks)break;nap(2);}
  printf("  DECK 3 held %u of 5 segments beside DECK 4, %u after DECK 4 was unloaded\n",part,s.store_held);
  assert(s.store_held==5&&held==5&&joined==1&&stems(0).on_track);
  unload(0);
  for(int i=0;i<4000&&segments(&joined)|joined;i++)nap(2);
  assert(!segments(&joined)&&!joined&&!stems(0).on_track&&!stems(1).on_track);
 }
 /* Right behind the load: its set is not even found yet. The decks' clock stood above, and a deck keeps up to eight old
    analyses for two seconds of it; a LOAD waits for a free place. */
 run(2500);
 for(int i=0;i<20;i++){load(i&1,i%3?6:1);nap((unsigned)i);unload(i&1);run(600);}
 for(int i=0;i<4000&&segments(&joined)|joined;i++)nap(2);
 assert(!segments(&joined)&&!joined);
 unsetenv("XZ_MODS_STEM_POOL_EXTENTS");
 load(0,1);load(1,2);ready(0);
 printf("PASS UNLOAD: the stem memory of the deck is back at once, and the other deck takes it without a load\n");
}
/* The runtime's shape: both deck workers, the loader, the stem worker, and a DJ pressing everything. */
static void threaded(void){
 threads=1;for(int d=0;d<2;d++)k[d].keep=0;
 assert(!xz_xp_start(p));
 for(int i=0;i<150;i++){
  int d=i&1;
  if(i%30<2){struct xz_extra_deck_event e={.deck=d,.kind=XZ_EXTRA_IN_LOAD,.pressed=1};e.load.source=1;e.load.track_id=(uint32_t)(i%60<30?8:3);xz_xp_input(p,&e);}
  if(i%30==14||i%30==15){struct xz_extra_deck_event e={.deck=d,.kind=XZ_EXTRA_IN_PLAY,.pressed=1};xz_xp_input(p,&e);}
  if(i%11==5){struct xz_extra_deck_event e={.deck=d,.kind=XZ_EXTRA_IN_SEEK,.pressed=1,.seek_ms=(i*137)%10000};xz_xp_input(p,&e);}
  struct xz_extra_stem_controls c=stems(d);
  if(i%30==25){struct xz_extra_deck_event e={.deck=d,.kind=XZ_EXTRA_IN_PLAY,.pressed=1};xz_xp_input(p,&e);e.kind=XZ_EXTRA_IN_UNLOAD;xz_xp_input(p,&e);}
  if(c.on_track){xz_extra_stems_set_mute(d,c.generation,(unsigned)i%3u,i%4<2);if(i%7==0)xz_extra_stems_set_bypass(d,c.generation,i%2);}
  if(i==80)xz_extra_stems_set_enabled(0);
  if(i==90)xz_extra_stems_set_enabled(1);
  for(int t=0;t<4;t++){consume(220.5);nap(5);}
 }
 xz_xp_stop(p);threads=0;
 printf("PASS deck workers, loader, stem worker and controls together\n");
}
int main(int argc,char **argv){
 setvbuf(stdout,NULL,_IOLBF,0);
 assert(argc>1);snprintf(root,sizeof root,"%s",argv[1]);int only_threads=argc>2;
 for(unsigned r=0;r<3;r++){
  char name[700];snprintf(name,sizeof name,"%s/part%u.s16",root,r);FILE *f=fopen(name,"rb");assert(f);
  fseek(f,0,SEEK_END);part_frames=(size_t)ftell(f)/4;rewind(f);int16_t *raw=malloc(part_frames*4);
  assert(fread(raw,4,part_frames,f)==part_frames);fclose(f);part[r]=malloc(part_frames*8);
  for(size_t i=0;i<part_frames*2;i++)part[r][i]=raw[i]/32768.f;
  free(raw);
 }
 for(unsigned r=0;r<4;r++){
  char name[700];snprintf(name,sizeof name,"%s/aac/part%u.s16",root,r);FILE *f=fopen(name,"rb");assert(f);
  fseek(f,0,SEEK_END);aframes=(size_t)ftell(f)/4;rewind(f);int16_t *raw=malloc(aframes*4);
  assert(fread(raw,4,aframes,f)==aframes);fclose(f);apart[r]=malloc(aframes*8);
  for(size_t i=0;i<aframes*2;i++)apart[r][i]=raw[i]/32768.f;
  free(raw);
 }
 for(int d=0;d<2;d++){k[d].out=malloc(OUT*8);k[d].generation=XZ_USB_INITIAL_GENERATION;k[d].at.applied_generation=XZ_USB_INITIAL_GENERATION;}
 struct xz_xp_env env={{NULL,s_link,s_submit,s_flush,s_position,s_transition},now_ms,resolve,NULL,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);
 real=xz_extra_stems_service();xz_xp_set_stem_service(p,&watched_service);
 xz_extra_stems_set_enabled(1);assert(!xz_extra_stems_start());
 xz_xp_step(p,0);xz_xp_step(p,1);
 if(!only_threads){
  locked_everywhere(1,2);printf("PASS DECK 3 with vocals muted equals the file without vocals, sample for sample\n");
  click_free();master_tempo_mute();loads_and_fallback();mp3();
  key(0,XZ_EXTRA_IN_REVERSE,0,0); /* click_free left DECK 3's REV key down */
  aac();four_stems();bubble();unloads();
 }
 threaded();
 assert(atomic_load(&stem_calls)>1000);
 printf("  stem calls on deck workers: %u, of them with a lock, allocation, file or sleep: %u\n",atomic_load(&stem_calls),atomic_load(&forbidden));
 assert(!atomic_load(&forbidden));
 xz_xp_destroy(p);xz_extra_stems_stop();
 for(unsigned i=0;i<3;i++)free(part[i]);
 for(unsigned i=0;i<4;i++)free(apart[i]);
 for(int d=0;d<2;d++)free(k[d].out);
 puts("PASS deck 3/4 stems");return 0;
}
