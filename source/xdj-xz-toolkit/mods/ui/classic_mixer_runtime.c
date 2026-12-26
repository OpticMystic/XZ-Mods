#include "../key/view.h"
/* SPDX-License-Identifier: MIT */
#include "classic_mixer_runtime.h"
#include "classic_mixer.h"
#include "layered_wave.h"
#include "classic_column.h"
#include "layout_cycle.h"
#include "native_wave_runtime.h"
#include "native_skin_runtime.h"
#include "../shell_model.h"
#include "../runtime.h"
#include "../stock_dialog.h"
#pragma weak xz_stock_dialog_active
static int stock_window_up(void){return xz_stock_dialog_active&&xz_stock_dialog_active();}
#include <pthread.h>
#include "../xz_mutex.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define OVERVIEW_PIXELS (300u*34u)
#define XZ_CLASSIC_TITLE_BYTES 769 /* shell_model.c TITLE_BYTES */
static pthread_mutex_t state_mutex=XZ_MUTEX_INITIALIZER;
static pthread_mutex_t overview_mutex=XZ_MUTEX_INITIALIZER;
static struct xz_shell_model_storage *storage;
static struct xz_shell_model native;
static uint32_t refreshed_at;
static int refreshed,visible,drawn_layout;
static unsigned drawn_pair; /* 2 DECKS: the sides whose halves the last frame drew */
static struct { uint16_t pixels[OVERVIEW_PIXELS]; uint32_t sequence; int x,y; } captured[2];
static uint16_t overview[2][OVERVIEW_PIXELS];
static uint32_t overview_sequence[2],invalidated_sequence[2];
/* The four-deck channels' overviews as the band shows them (classic_mixer.h), made once and copied on every paint. */
static uint16_t native_fit[2][XZ_CLASSIC_FIT_PIXELS],extra_fit[XZ_EXTRA_DECKS][XZ_CLASSIC_FIT_PIXELS];
static uint32_t native_fit_sequence[2];
static struct {const void *columns;uint32_t count,span_ms,normalization,epoch;uint16_t colors[3];} extra_fit_key[XZ_EXTRA_DECKS];
/* ---- the native decks' model, gathered off the stock interface thread ----
   A paint draws decks 1 and 2 from this model, at most 100 ms old: 75 guarded reads (150 system calls) ten times a
   second, until 2026-12-26 from inside that paint, which runs in stock's own Flip (gui_task, RR 24). While paints
   keep asking, ui_runtime.c's CLASSIC worker (normal priority, cores 0 and 2) gathers it and hands it over through
   three buffers and one atomic exchange: the worker fills its own, swaps it with the mailbox, the paint swaps its own
   for a full one. Nobody waits, a snapshot is never read while it is written, and there is no lock a preempted
   worker could hold against a paint (the paint gives up on state_mutex when it is taken, and would lose the band).
   A paint that has had nothing from the worker for FRESH gathers for itself as before, so the model is never older
   than it was. storage has one user at a time: gathering. */
#define NATIVE_PERIOD_MS 75u  /* the worker comes by every 50 ms: about every second time */
#define NATIVE_FRESH_MS 150u
#define NATIVE_ASKED_MS 400u  /* no paint asked for this long: the worker leaves it */
struct native_snapshot {struct xz_shell_model model;char title[XZ_SHELL_NATIVE_DECKS][XZ_CLASSIC_TITLE_BYTES];uint32_t at_ms;};
struct native_deck_clock {int valid,moving;int32_t sample_ms,shown_ms;uint32_t sample_at_ms;};
static struct native_deck_clock native_clock[XZ_SHELL_NATIVE_DECKS];
static struct native_snapshot native_slot[3];
#define NATIVE_FULL 4u
static unsigned native_mail=1,native_back=0,native_front=2; /* mail: slot | FULL; back: the gatherer's; front: the paint's */
static unsigned native_changed;                             /* decks whose track changed since a paint last looked */
static uint32_t native_asked_ms,native_worker_ms,native_gathered_ms;
static int gathering;
static char native_title[XZ_SHELL_NATIVE_DECKS][XZ_CLASSIC_TITLE_BYTES];
/* [0] version, [1] gathers by the worker, [2] gathers a paint still ran itself: the statistics line's classic_native. */
__attribute__((visibility("default"),used)) uint32_t xz_classic_native_cost_v1[3]={1};
static unsigned pending_invalidation;
/* ---- the band and the side column, drawn off the stock interface thread ----
   Stock publishes CLASSIC with one flip of its whole surface a frame, so each of its frames paints the band: 1.9
   million instructions, two DECK 3/4 snapshots and the text of four channels in the time stock has for its own frame.
   One that does not fit costs a whole refresh of the panel (xz_classic_flip.h). While paints keep asking, CLASSIC's
   worker (ui_runtime.c classic_refresher: normal priority, cores 0 and 2) draws the next picture into a buffer of its
   own and a paint copies the last finished one, 340 KB. A picture is as a rule one frame old.
   Ownership, no lock: picture[picture_front] is the painter's, the other the worker's, but only between ASKED and
   READY; the painter alone swaps them, on READY, and asks again. The worker draws under state_mutex, which a paint
   only tries. A paint that finds the lock taken shows the picture it has, whatever its age, so the band never drops
   out; one whose picture is older than FRESH with the lock free (no worker, a starved one) draws for itself as before
   and keeps that as its picture. */
#define PICTURE_FRESH_MS 150u
#define PICTURE_PIXELS (800u*480u)
enum {PICTURE_IDLE,PICTURE_ASKED,PICTURE_DRAWING,PICTURE_READY};
static struct {uint16_t *pixels;int valid,layout,theme;uint32_t at;} picture[2];
static unsigned picture_front;
static int picture_state,picture_buffers,picture_painter; /* buffers: both allocated, by the worker */
static struct {uint32_t now;int theme,layout;struct xz_classic_mixer_key keys[2];} picture_ask;
/* [0] version, [1] paints that copied the worker's picture, [2] paints that drew the band on their own thread,
   [3] pictures the worker drew: the statistics line's classic_band. */
__attribute__((visibility("default"),used)) uint32_t xz_classic_band_cost_v1[4]={1};
static void picture_copy(uint16_t *to,size_t to_stride,const uint16_t *from,size_t from_stride){
 for(int y=XZ_CLASSIC_COLUMN_Y;y<XZ_CLASSIC_COLUMN_Y+XZ_CLASSIC_COLUMN_H;y++)
  memcpy(to+(size_t)y*to_stride+XZ_CLASSIC_COLUMN_X,from+(size_t)y*from_stride+XZ_CLASSIC_COLUMN_X,XZ_CLASSIC_COLUMN_W*sizeof *to);
 for(int y=XZ_CLASSIC_HALF_PANEL_Y;y<480;y++)memcpy(to+(size_t)y*to_stride,from+(size_t)y*from_stride,800*sizeof *to);
}
/* The painter, before a paint: the worker's finished picture becomes its own. */
static void picture_take(void){
 if(__atomic_load_n(&picture_state,__ATOMIC_ACQUIRE)!=PICTURE_READY)return;
 picture_front^=1u;__atomic_store_n(&picture_state,PICTURE_IDLE,__ATOMIC_RELEASE);
}
/* The painter, after a paint: asks for the next one. The worker is at a picture, and has the lock, only while the
   painter holds one to show. */
static void picture_want(uint32_t now,int theme,int layout,const struct xz_classic_mixer_key keys[2]){
 if(__atomic_load_n(&picture_state,__ATOMIC_ACQUIRE)!=PICTURE_IDLE)return;
 memset(picture_ask.keys,0,sizeof picture_ask.keys);
 if(keys)memcpy(picture_ask.keys,keys,sizeof picture_ask.keys);
 picture_ask.now=now;picture_ask.theme=theme;picture_ask.layout=layout;
 __atomic_store_n(&picture_state,PICTURE_ASKED,__ATOMIC_RELEASE);
}
static void picture_shown(int layout){
 __atomic_store_n(&drawn_pair,0u,__ATOMIC_RELEASE);__atomic_store_n(&drawn_layout,layout,__ATOMIC_RELEASE);
 __atomic_store_n(&visible,1,__ATOMIC_RELEASE);
}
static void picture_forget(void){
 while(__atomic_exchange_n(&picture_painter,1,__ATOMIC_ACQUIRE)){struct timespec rest={0,1000000};nanosleep(&rest,NULL);}
 picture[0].valid=picture[1].valid=0;__atomic_store_n(&picture_state,PICTURE_IDLE,__ATOMIC_RELEASE);
 __atomic_store_n(&picture_painter,0,__ATOMIC_RELEASE);
}

static int native_read(uintptr_t address,void *out,size_t count){
 return address<=UINT32_MAX?xz_read_memory((uint32_t)address,out,count):-1;
}
/* The native deck's load record, read twice and compared, as shell_runtime.c read_loaded() does: byte 9 is
   the device the loaded track came from (2 USB1, 3 USB2). 0 when unread or unsettled. */
static unsigned loaded_device(int deck){
 unsigned char a[16],b[16];uint32_t at=0x2247cacu+0x1610u+(uint32_t)deck*0x60u,state,id;
 if(xz_read_memory(at,a,16)||xz_read_memory(at,b,16)||memcmp(a,b,16))return 0;
 memcpy(&state,a,4);memcpy(&id,a+12,4);
 return state!=7&&state!=9&&id&&id!=UINT32_MAX&&(a[9]==2||a[9]==3)?a[9]:0;
}
/* The READY hold and wipe after decks 3 and 4 came up under the card: they stay NOT CONNECTED until it ends.
   Weak: hosts without the wave transaction have no card. */
#pragma weak xz_native_four_card_success
/* The native theme map (native_skin_runtime.c); hosts without it draw the halves in the stock colours. */
#pragma weak xz_mods_native_style_v1
#pragma weak xz_mods_native_pixels_v1
int xz_classic_mixer_runtime_start(void){
 pthread_mutex_lock(&state_mutex);
 if(!storage)storage=calloc(1,xz_shell_model_storage_size());
 int ok=storage!=NULL;
 pthread_mutex_unlock(&state_mutex);
 return ok?0:-1;
}
void xz_classic_mixer_runtime_hide(void){
 __atomic_store_n(&drawn_pair,0u,__ATOMIC_RELEASE);
 if(__atomic_exchange_n(&visible,0,__ATOMIC_ACQ_REL))xz_native_skin_request_repaint();
}
unsigned xz_classic_mixer_runtime_pair(void){return __atomic_load_n(&drawn_pair,__ATOMIC_ACQUIRE);}
int xz_classic_mixer_runtime_layout(void){return __atomic_load_n(&drawn_layout,__ATOMIC_ACQUIRE);}
int xz_classic_mixer_runtime_visible(void){return __atomic_load_n(&visible,__ATOMIC_ACQUIRE);}
void xz_classic_mixer_runtime_stop(void){
 xz_classic_mixer_runtime_hide();
 pthread_mutex_lock(&state_mutex);free(storage);__atomic_store_n(&storage,NULL,__ATOMIC_RELEASE);refreshed=0;memset(&native,0,sizeof native);
 /* The worker was joined first (ui_runtime.c classic_refresh_stop). */
 native_mail=1;native_back=0;native_front=2;native_changed=0;native_asked_ms=native_worker_ms=native_gathered_ms=0;
 memset(native_clock,0,sizeof native_clock);
 memset(native_fit_sequence,0,sizeof native_fit_sequence);memset(extra_fit_key,0,sizeof extra_fit_key);
 pthread_mutex_unlock(&state_mutex);
 picture_forget(); /* its buffers stay for the next start, as the players do */
}
void xz_classic_mixer_native_overview(int deck,const uint16_t *pixels,size_t count,int x,int y){
 if(deck<0||deck>1||!pixels||count!=OVERVIEW_PIXELS||x<0||x>500||y<311||y>446||
    (x>=400)!=deck||pthread_mutex_trylock(&overview_mutex))return;
 memcpy(captured[deck].pixels,pixels,OVERVIEW_PIXELS*sizeof *pixels);
 captured[deck].x=x;captured[deck].y=y;
 if(!++captured[deck].sequence)++captured[deck].sequence;
 pthread_mutex_unlock(&overview_mutex);
}
int xz_classic_mixer_runtime_native_point(int deck,int local_x,int local_y,int *x,int *y){
 if(deck<0||deck>1||local_x<0||local_x>=300||local_y<0||local_y>=34||!x||!y||
    pthread_mutex_trylock(&overview_mutex))return 0;
 int valid=captured[deck].sequence!=0;
 if(valid){*x=captured[deck].x+local_x;*y=captured[deck].y+local_y;}
 pthread_mutex_unlock(&overview_mutex);return valid;
}
/* Keeps what the band shows of a deck. The rest points into storage, which its next user changes. */
static void native_keep(struct xz_shell_model *to,char title[][XZ_CLASSIC_TITLE_BYTES],const struct xz_shell_model *from){
 *to=*from;
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  struct xz_shell_deck *k=&to->deck[d];const char *text=k->title;
  if(text)snprintf(title[d],XZ_CLASSIC_TITLE_BYTES,"%s",text);
  k->title=text?title[d]:NULL;
  k->artist=k->key=k->key_original=NULL;k->grid=NULL;k->grid_count=0;k->artwork=NULL;k->artwork_side=0;k->stems_valid=NULL;
  memset(&k->wave,0,sizeof k->wave);memset(&k->overview,0,sizeof k->overview);memset(&k->stems,0,sizeof k->stems);
 }
}
/* One gather into the back buffer and out through the mailbox. 0 when another thread is at it. */
static int native_gather(uint32_t now){
 int idle=0;
 if(!__atomic_compare_exchange_n(&gathering,&idle,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return 0;
 static struct xz_shell_model model; /* gathering */
 for(int d=0;d<2;d++){
  struct xz_shell_deck input={0};
  unsigned device=loaded_device(d);if(device)input.known|=XZ_SHELL_KNOWN(XZ_SHELL_F_SOURCE);
  xz_shell_model_set_input(storage,d,&input,device);
 }
 unsigned changed=xz_shell_model_refresh(&model,storage,native_read,now);
 native_keep(&native_slot[native_back].model,native_slot[native_back].title,&model);
 native_slot[native_back].at_ms=now;
 __atomic_fetch_or(&native_changed,changed,__ATOMIC_RELEASE);
 native_back=__atomic_exchange_n(&native_mail,native_back|NATIVE_FULL,__ATOMIC_ACQ_REL)&3u;
 __atomic_store_n(&native_gathered_ms,now?now:1u,__ATOMIC_RELEASE);
 __atomic_store_n(&gathering,0,__ATOMIC_RELEASE);
 return 1;
}
int xz_classic_mixer_runtime_refresh(uint32_t now){
 uint32_t asked=__atomic_load_n(&native_asked_ms,__ATOMIC_ACQUIRE),gathered=__atomic_load_n(&native_gathered_ms,__ATOMIC_ACQUIRE);
 if(!asked||(int32_t)(now-asked)>=(int32_t)NATIVE_ASKED_MS||(gathered&&(uint32_t)(now-gathered)<NATIVE_PERIOD_MS)||!native_gather(now))return 0;
 __atomic_store_n(&native_worker_ms,now?now:1u,__ATOMIC_RELEASE);
 __atomic_fetch_add(&xz_classic_native_cost_v1[1],1,__ATOMIC_RELAXED);
 return 1;
}
/* Motion-gated native deck clock projection between 75 ms gathers: advances MM:SS.FF smoothly at 30 Hz only after
   two consecutive gathers on the same track confirm forward playback at the deck's tempo, and never drifts at rest. */
static void native_clock_step(int d,const struct xz_shell_deck *k,uint32_t at_ms,int track_changed){
 struct native_deck_clock *c=&native_clock[d];
 uint64_t need=XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED)|XZ_SHELL_KNOWN(XZ_SHELL_F_ELAPSED);
 if((k->known&need)!=need||!k->loaded){memset(c,0,sizeof *c);return;}
 if(track_changed||!c->valid){
  c->valid=1;c->moving=0;c->sample_ms=c->shown_ms=k->elapsed_ms;c->sample_at_ms=at_ms;return;
 }
 int32_t dt=(int32_t)(at_ms-c->sample_at_ms);
 if(dt==0&&k->elapsed_ms==c->sample_ms)return;
 if(dt<=0||dt>300){
  c->moving=0;c->sample_ms=c->shown_ms=k->elapsed_ms;c->sample_at_ms=at_ms;return;
 }
 int32_t tempo=(k->known&XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO))?k->tempo_x100:0;
 int32_t rate=10000+tempo;if(rate>40000)rate=40000;
 int32_t de=k->elapsed_ms-c->sample_ms;
 int wrapped=0;
 if(de<0&&(k->known&XZ_SHELL_KNOWN(XZ_SHELL_F_LOOP))&&k->loop.active&&k->loop.out_ms>k->loop.in_ms&&
    c->sample_ms>=k->loop.in_ms&&c->sample_ms<=k->loop.out_ms&&
    k->elapsed_ms>=k->loop.in_ms&&k->elapsed_ms<c->sample_ms){
  de=(k->loop.out_ms-c->sample_ms)+(k->elapsed_ms-k->loop.in_ms);
  wrapped=1;
 }
 int32_t expected=rate>0?(int32_t)(((uint32_t)dt*(uint32_t)rate)/10000u):0;
 int32_t err=de-expected;if(err<0)err=-err;
 if(rate>0&&de>0&&err<=expected/4+25){
  c->moving=1;
  if(wrapped||k->elapsed_ms>c->shown_ms)c->shown_ms=k->elapsed_ms;
 }else{
  c->moving=0;c->shown_ms=k->elapsed_ms;
 }
 c->sample_ms=k->elapsed_ms;c->sample_at_ms=at_ms;
}
static int32_t native_projected_ms(int d,uint32_t now){
 const struct xz_shell_deck *k=&native.deck[d];
 struct native_deck_clock *c=&native_clock[d];
 uint64_t need=XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED)|XZ_SHELL_KNOWN(XZ_SHELL_F_ELAPSED);
 if(!c->valid||!c->moving||(k->known&need)!=need||!k->loaded)return k->elapsed_ms;
 uint32_t age=now-c->sample_at_ms;
 if(age>NATIVE_FRESH_MS)return k->elapsed_ms;
 int32_t tempo=(k->known&XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO))?k->tempo_x100:0;
 int32_t rate=10000+tempo;if(rate<=0)return c->sample_ms;if(rate>40000)rate=40000;
 int32_t proj=c->sample_ms+(int32_t)(((uint32_t)age*(uint32_t)rate)/10000u);
 if((k->known&XZ_SHELL_KNOWN(XZ_SHELL_F_LOOP))&&k->loop.active&&k->loop.out_ms>k->loop.in_ms&&
    c->sample_ms>=k->loop.in_ms&&c->sample_ms<k->loop.out_ms&&proj>=k->loop.out_ms){
  int32_t span=k->loop.out_ms-k->loop.in_ms;
  if(span>=50){while(proj>=k->loop.out_ms)proj-=span;}
  else proj=k->loop.in_ms+(proj-k->loop.in_ms)%span;
  c->shown_ms=proj;
  return proj;
 }
 if((k->known&XZ_SHELL_KNOWN(XZ_SHELL_F_TOTAL))&&k->total_ms>0&&c->sample_ms<k->total_ms&&proj>=k->total_ms)
  proj=k->total_ms-1;
 if(proj<c->shown_ms&&c->shown_ms-proj<=35)proj=c->shown_ms;
 else c->shown_ms=proj;
 return proj;
}
/* The native model a paint draws, at most a tenth of a second old (state_mutex held); the changed decks. */
static unsigned refresh_native(uint32_t now,const struct xz_classic_mixer_key keys[2]){
 __atomic_store_n(&native_asked_ms,now?now:1u,__ATOMIC_RELEASE);
 uint32_t worker=__atomic_load_n(&native_worker_ms,__ATOMIC_ACQUIRE);
 int served=worker&&(int32_t)(now-worker)<(int32_t)NATIVE_FRESH_MS;
 if(!served&&(!refreshed||(uint32_t)(now-refreshed_at)>=100u)&&native_gather(now)){
  refreshed=1;refreshed_at=now;
  __atomic_fetch_add(&xz_classic_native_cost_v1[2],1,__ATOMIC_RELAXED);
 }
 int got_mail=0;uint32_t snap_at=0;
 if(__atomic_load_n(&native_mail,__ATOMIC_ACQUIRE)&NATIVE_FULL){
  native_front=__atomic_exchange_n(&native_mail,native_front,__ATOMIC_ACQ_REL)&3u;
  native_keep(&native,native_title,&native_slot[native_front].model);
  snap_at=native_slot[native_front].at_ms;
  got_mail=1;
 }
 unsigned changed=__atomic_exchange_n(&native_changed,0u,__ATOMIC_ACQ_REL);
 if(got_mail){
  for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)native_clock_step(d,&native.deck[d],snap_at,(changed&(1u<<d))!=0);
 }else if(changed){
  for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)if(changed&(1u<<d))memset(&native_clock[d],0,sizeof native_clock[d]);
 }
 /* The key names come with the paint, from the UI model it draws everything else from. */
 for(int d=0;d<2;d++){
  int known=keys&&keys[d].valid&&keys[d].effective[0];uint64_t bit=XZ_SHELL_KNOWN(XZ_SHELL_F_KEY);
  native.deck[d].key=known?keys[d].effective:NULL;
  native.deck[d].known=known?native.deck[d].known|bit:native.deck[d].known&~bit;
 }
 return changed;
}
/* DECK 3/4's whole-track wave as its channel shows it: remade when the track or a band colour changes. A deck without
   an identity for its track (epoch 0) is drawn from its samples, as before. */
static const uint16_t *extra_fitted(const struct xz_extra_deck *x,int side){
 const struct xz_extra_wave *w=&x->wave;
 if(!x->loaded||!(x->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE))||!w->columns||!w->count||!x->jog_content_epoch)return NULL;
 __typeof__(extra_fit_key[0]) key;memset(&key,0,sizeof key);
 key.columns=w->columns;key.count=w->count;key.span_ms=w->span_ms;key.normalization=w->normalization;key.epoch=x->jog_content_epoch;
 xz_layered_band_colors(key.colors);
 if(memcmp(&key,&extra_fit_key[side],sizeof key)){xz_classic_mixer_fit_wave(w,extra_fit[side],188);memcpy(&extra_fit_key[side],&key,sizeof key);}
 return extra_fit[side];
}
/* 2 DECKS following the sides: the halves of the sides that both the wave (pair) and this snapshot put on DECK 3
   or 4, mapped through the active theme like the stock halves beside them, their number boxes in their own
   colours. A half returning to stock (a switch, route loss, MODS, a caution) asks for a native repaint. */
int xz_classic_mixer_runtime_pair_frame(uint16_t *pixels,size_t stride,size_t count,int eligible,int theme,uint32_t now,
 const struct xz_classic_mixer_key keys[2],unsigned pair){
 if(!eligible||!(pair&3u)){xz_classic_mixer_runtime_hide();return 0;}
 if(!pixels||stride<800||stride>SIZE_MAX/480||count<stride*480)return 0;
 if(pthread_mutex_trylock(&state_mutex))return 0;
 struct xz_extra_decks extra={0};struct xz_extra_analysis_hold hold={0};
 if(!storage||xz_deck_layout_get()!=XZ_LAYOUT_TWO){
  pthread_mutex_unlock(&state_mutex);xz_classic_mixer_runtime_hide();return 0;
 }
 int up=xz_extra_decks_snapshot_held(&extra,&hold);
 unsigned sides=up?pair&((extra.left_on_3?1u:0u)|(extra.right_on_4?2u:0u)):0u;
 /* The native model still refreshes: a caution owns the screen, and a later four-deck view needs fresh overviews. */
 pending_invalidation|=refresh_native(now,keys);
 if(!sides||stock_window_up()){
  xz_extra_decks_release_analysis(&extra,&hold);
  pthread_mutex_unlock(&state_mutex);xz_classic_mixer_runtime_hide();return 0;
 }
 struct xz_classic_mixer_view view={.extra=&extra,.now_ms=now,.theme=theme,.layout=XZ_LAYOUT_TWO};
 int themed=xz_mods_native_style_v1&&xz_mods_native_pixels_v1&&xz_mods_native_style_v1();
 for(int side=0;side<2;side++){
  if(!(sides&(1u<<side)))continue;
  const struct xz_extra_deck *x=&extra.deck[side];
  int phys=x->physical_source?x->physical_source:x->source;
  struct xz_classic_column_deck column={.live=1,.driven=1,.source=phys==1||phys==2?phys:0};
  if((x->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY))&&x->key[0])snprintf(column.key,sizeof column.key,"%s",xz_extra_key_text(x));column.cents_known=(x->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY_STATE))&&x->key_feedback&&x->key_state.playing_valid;column.cents=column.cents_known?x->key_state.playing.cents:0;column.key_color=xz_extra_key_ink(x,0);
  xz_classic_column_half_draw(pixels,stride,count,2+side,&column);
  xz_classic_mixer_half_draw(pixels,stride,count,&view,2+side);
  if(themed){
   for(int y=xz_classic_column_half_y(side);y<xz_classic_column_half_y(side)+xz_classic_column_half_h(side);y++)
    xz_mods_native_pixels_v1(pixels+(size_t)y*stride+XZ_CLASSIC_COLUMN_X,XZ_CLASSIC_COLUMN_W);
   for(int y=XZ_CLASSIC_HALF_PANEL_Y;y<480;y++)xz_mods_native_pixels_v1(pixels+(size_t)y*stride+xz_classic_half_panel_x(side),400);
   xz_classic_column_half_identity(pixels,stride,count,2+side);
   xz_classic_mixer_half_identity(pixels,stride,count,2+side);
  }
 }
 xz_extra_decks_release_analysis(&extra,&hold);
 if(__atomic_exchange_n(&drawn_pair,sides,__ATOMIC_ACQ_REL)&~sides)xz_native_skin_request_repaint();
 __atomic_store_n(&drawn_layout,XZ_LAYOUT_TWO,__ATOMIC_RELEASE);__atomic_store_n(&visible,1,__ATOMIC_RELEASE);
 pthread_mutex_unlock(&state_mutex);
 return 1;
}
/* The band and the side column of a four-deck layout. state_mutex held. 1 drawn, 0 not, -1 a stock window has the
   screen. */
static int band_draw(uint16_t *pixels,size_t stride,size_t count,int theme,int layout,uint32_t now,
 const struct xz_classic_mixer_key keys[2]){
 struct xz_extra_decks extra={0};struct xz_extra_analysis_hold hold={0};
 /* DECK VIEW alone chooses four channels; decks 3 and 4 are live only with their route up. */
 int live=xz_extra_decks_snapshot_held(&extra,&hold)&&!(xz_native_four_card_success&&xz_native_four_card_success(now));
 unsigned changed=refresh_native(now,keys);
 if(stock_window_up()){xz_extra_decks_release_analysis(&extra,&hold);return -1;}
 pending_invalidation|=changed;
 if(!pthread_mutex_trylock(&overview_mutex)){
  for(int d=0;d<2;d++){
   if(pending_invalidation&(1u<<d))invalidated_sequence[d]=captured[d].sequence;
   if(captured[d].sequence&&captured[d].sequence!=invalidated_sequence[d]){
    if(captured[d].sequence!=overview_sequence[d])memcpy(overview[d],captured[d].pixels,sizeof overview[d]);
    overview_sequence[d]=captured[d].sequence;
   }else overview_sequence[d]=0;
  }
  pending_invalidation=0;
  pthread_mutex_unlock(&overview_mutex);
 }else if(pending_invalidation){
  for(int d=0;d<2;d++)if(pending_invalidation&(1u<<d))overview_sequence[d]=0;
 }
 if(changed)xz_native_skin_request_repaint();
 struct xz_shell_deck native_shown[XZ_SHELL_NATIVE_DECKS]={native.deck[0],native.deck[1]};
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)native_shown[d].elapsed_ms=native_projected_ms(d,now);
 struct xz_classic_mixer_view view={.native=native_shown,.extra=&extra,.now_ms=now,.theme=theme,.layout=layout,.placeholders=!live};
 for(int d=0;d<2;d++){
  uint64_t loaded=XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED);
  if((native.deck[d].known&loaded)&&native.deck[d].loaded&&overview_sequence[d]){
   view.native_overview[d]=overview[d];
   if(native_fit_sequence[d]!=overview_sequence[d]){xz_classic_mixer_fit_native(overview[d],native_fit[d],188);native_fit_sequence[d]=overview_sequence[d];}
   view.fitted[d]=native_fit[d];
  }
 }
 if(live)for(int side=0;side<XZ_EXTRA_DECKS;side++)view.fitted[2+side]=extra_fitted(&extra.deck[side],side);
 int drawn=xz_classic_mixer_draw(pixels,stride,count,&view);
 if(drawn){
  /* The band's top rows and the side column are the mod's too, repainted with it every frame, so stock
     text under them never shows through. */
  for(int y=309;y<311;y++)memset(pixels+(size_t)y*stride,0,800*sizeof *pixels);
  struct xz_classic_column_view column={.layout=layout};
  for(int d=0;d<4;d++){
   struct xz_classic_column_deck *c=&column.deck[d];
   if(d<2){
    const struct xz_shell_deck *n=&native.deck[d];
    c->live=1;c->driven=!(live&&(d?extra.right_on_4:extra.left_on_3));
    c->source=n->known&XZ_SHELL_KNOWN(XZ_SHELL_F_SOURCE)?(int)n->source:0;
    if(keys&&keys[d].valid){
     snprintf(c->key,sizeof c->key,"%s",keys[d].effective);snprintf(c->original,sizeof c->original,"%s",keys[d].original);
     c->cents=keys[d].cents;c->cents_known=1;
    }
   }else if(live){
    const struct xz_extra_deck *x=&extra.deck[d-2];
    int phys=x->physical_source?x->physical_source:x->source;
    c->live=1;c->driven=d==2?extra.left_on_3:extra.right_on_4;
    c->source=phys==1||phys==2?phys:0;
    if((x->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY))&&x->key[0])snprintf(c->key,sizeof c->key,"%s",xz_extra_key_text(x));c->cents_known=(x->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY_STATE))&&x->key_feedback&&x->key_state.playing_valid;c->cents=c->cents_known?x->key_state.playing.cents:0;c->key_color=xz_extra_key_ink(x,0);
   }
  }
  xz_classic_column_draw(pixels,stride,count,&column);
 }
 xz_extra_decks_release_analysis(&extra,&hold);
 return drawn;
}
/* CLASSIC's worker, never a real-time thread. The first time it only makes the buffers. */
int xz_classic_mixer_runtime_draw(void){
 int asked=PICTURE_ASKED;
 if(!__atomic_compare_exchange_n(&picture_state,&asked,PICTURE_DRAWING,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED))return 0;
 if(!picture_buffers){
  for(int i=0;i<2;i++)if(!picture[i].pixels)picture[i].pixels=calloc(PICTURE_PIXELS,sizeof *picture[i].pixels);
  int made=picture[0].pixels&&picture[1].pixels;
  /* Every page is touched here, not by the first paint that copies into it. */
  for(size_t at=0;made&&at<PICTURE_PIXELS;at+=1024)for(int i=0;i<2;i++)((volatile uint16_t *)picture[i].pixels)[at]=0;
  __atomic_store_n(&picture_buffers,made,__ATOMIC_RELEASE);
  __atomic_store_n(&picture_state,PICTURE_IDLE,__ATOMIC_RELEASE);
  return made;
 }
 __typeof__(&picture[0]) next=&picture[picture_front^1u]; /* the painter moves front only on READY */
 pthread_mutex_lock(&state_mutex);
 next->valid=storage&&band_draw(next->pixels,800,PICTURE_PIXELS,picture_ask.theme,picture_ask.layout,picture_ask.now,picture_ask.keys)>0;
 pthread_mutex_unlock(&state_mutex);
 next->layout=picture_ask.layout;next->theme=picture_ask.theme;next->at=picture_ask.now;
 __atomic_fetch_add(&xz_classic_band_cost_v1[3],1,__ATOMIC_RELAXED);
 __atomic_store_n(&picture_state,PICTURE_READY,__ATOMIC_RELEASE);
 return 1;
}
int xz_classic_mixer_runtime_asked(void){return __atomic_load_n(&picture_state,__ATOMIC_ACQUIRE)==PICTURE_ASKED;}
int xz_classic_mixer_runtime_frame(uint16_t *pixels,size_t stride,size_t count,int eligible,int theme,uint32_t now,
 const struct xz_classic_mixer_key keys[2]){
 if(!eligible){xz_classic_mixer_runtime_hide();return 0;}
 if(!pixels||stride<800||stride>SIZE_MAX/480||count<stride*480)return 0;
 int layout=xz_deck_layout_get();
 if(!__atomic_load_n(&storage,__ATOMIC_ACQUIRE)||layout==XZ_LAYOUT_TWO||stock_window_up()){xz_classic_mixer_runtime_hide();return 0;}
 if(__atomic_exchange_n(&picture_painter,1,__ATOMIC_ACQUIRE))return 0; /* one painter: stock's interface thread */
 int buffers=__atomic_load_n(&picture_buffers,__ATOMIC_ACQUIRE);
 picture_take();
 __typeof__(&picture[0]) have=&picture[picture_front];
 int drawn=0,fresh=buffers&&have->valid&&have->layout==layout&&have->theme==theme&&(int32_t)(now-have->at)<(int32_t)PICTURE_FRESH_MS;
 if(!fresh){
  if(!pthread_mutex_trylock(&state_mutex)){
   drawn=storage?band_draw(pixels,stride,count,theme,layout,now,keys):0;
   pthread_mutex_unlock(&state_mutex);
   if(drawn>0){
    __atomic_fetch_add(&xz_classic_band_cost_v1[2],1,__ATOMIC_RELAXED);
    if(buffers){picture_copy(have->pixels,800,pixels,stride);have->valid=1;have->layout=layout;have->theme=theme;have->at=now;}
   }
  }else fresh=buffers&&have->valid; /* the worker is at it: what there is, rather than stock's panels for a frame */
 }
 if(fresh){
  picture_copy(pixels,stride,have->pixels,800);drawn=1;layout=have->layout;
  __atomic_fetch_add(&xz_classic_band_cost_v1[1],1,__ATOMIC_RELAXED);
 }
 if(drawn>0){picture_shown(layout);if(!buffers||have->valid)picture_want(now,theme,xz_deck_layout_get(),keys);}
 __atomic_store_n(&picture_painter,0,__ATOMIC_RELEASE);
 if(drawn<0)xz_classic_mixer_runtime_hide();
 return drawn>0;
}
