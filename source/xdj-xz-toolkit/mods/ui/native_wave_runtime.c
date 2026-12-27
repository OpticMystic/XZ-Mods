/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "native_wave_runtime.h"
#include "layout_cycle.h"
#include "extra_lane.h"
#include "extra_detail.h"
#include "classic_mixer_runtime.h"
#include "route_card.h"
#include "deck_view.h"
#include "native_skin_runtime.h"
#include "native_raw_skin.h"
#include "layered_wave_runtime.h"
#include "ram_notice.h"
#include "play_notice.h"
/* Optional parts: harnesses without them show no RAM card, and an absent column count means nothing is known. */
#pragma weak xz_layered_wave_native_columns
#pragma weak xz_layered_wave_deck_view
#pragma weak xz_ram_notice_two_lane
#pragma weak xz_ram_notice_four_lane
#include "../runtime.h"
#include "../xz_draw_slots.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../stock_dialog.h"
#pragma weak xz_stock_dialog_active
#pragma weak xz_stock_counter_ids
#ifndef _WIN32
extern int xz_mods_is_off(void) __attribute__((weak));
static inline int mods_is_off(void){return xz_mods_is_off&&xz_mods_is_off();}
#else
static inline int mods_is_off(void){return 0;}
#endif
static int stock_dialog_up(void){return (xz_stock_dialog_active&&xz_stock_dialog_active())||mods_is_off();}
#include <sys/syscall.h>
#include "../clock_compat.h"
#include <time.h>
#include <unistd.h>

static int (*stock_lock)(void *,void **,int *);
static int (*stock_unlock)(void *);
static int (*requested)(void);
static xz_native_wave_render renderer;
static void *renderer_context;
static _Thread_local struct xz_native_wave_pair pair;
static _Thread_local struct {uintptr_t gr,hw,thread;uint16_t *pixels;int pitch,deck,x,y;} footer;
__attribute__((visibility("default"))) uint32_t xz_native_wave_skin_v1[4]={1};
static int transformed, drawn_layout, observed, observe_only, focus_verified, align_verified;
static _Thread_local int64_t align_last_lag_us;
/* Four decks: route_up from the draw thread's snapshot at the wave lock; four_drawn is the drawn
   lane order + 1 after a successful four-deck frame, the geometry touches map against. */
static int route_up, four_drawn;
/* The sides that snapshot put on DECK 3 or 4 (bit 0 left, bit 1 right), 0 with the route down: what 2 DECKS has
   to draw in this window for decks 3 and 4. */
static unsigned two_wanted;
static _Thread_local int four_frame_order,four_frame_layout;
/* The DECK 3/4 detail panel (extra_detail.h): the touch thread opens, switches and closes it, and raises
   a refusal as (sequence << 8) | notice; the draw thread reads both once per four-deck frame. */
static int detail_deck=-1;
static uint32_t detail_notice;
static _Thread_local int four_frame_detail=-1;
static _Thread_local uint32_t detail_notice_seen,detail_notice_until;
static _Thread_local int detail_notice_shown;
static uint32_t monotonic_ms(void);
/* What only a thread that draws the wave or an overview needs (xz_draw_slots.h). A captured pair, and a held
   analysis, imply that this thread has them: both start in lock_hook once it does. */
struct wave_buffers {
 uint16_t scratch[XZ_NATIVE_WAVE_PIXELS],footer[300*34];
 struct xz_extra_decks extra;                       /* the snapshot taken at the wave lock */
 struct xz_extra_lane_marks marks[XZ_EXTRA_DECKS];
 uint8_t four_keep[XZ_FOUR_KEEP_BYTES];
};
XZ_DRAW_SLOT_POOL(struct wave_buffers,wave_buffers)
static _Thread_local struct xz_extra_analysis_hold extra_hold;
static _Thread_local uintptr_t extra_hold_window;
/* DECK VIEW 4 DECKS with decks 3 and 4 down (route_card.h). The draw thread owns the frame's card; the
   touch thread reads what was painted (card_painted) and reports input (card_input_at, card_focus). */
static _Thread_local int four_frame_live,card_shown_last,card_state_last;
static _Thread_local uint32_t card_since;
/* One still card (about 140 KB) for the whole process, not one per thread: the draw thread that takes it
   copies from it; another thread meanwhile draws the card directly. */
static struct xz_route_card_cache card_cache;
static int card_cache_busy;
static _Thread_local struct xz_route_card_input card_frame;
static _Thread_local struct xz_extra_route_status card_status;
static uint32_t card_painted,card_input_at,card_success_at;
static int card_focus=-1,card_route_seen;
/* The DECK VIEW route-up banner (deck_view.h). The draw thread that sees the route come up keeps asking for
   up to 5 s (the connector may publish the new ready revision a frame later), takes the shared latch and
   publishes the notice; every draw thread reads it. The route going down ends it. */
static int ready_seen_up,ready_pending;
static uint32_t ready_edge_at,ready_from,ready_ms;
static const char *ready_text;
/* 2 DECKS shows the decks the sides control (extra_lane.h xz_two_frame). two_frame_pair: the pair this frame
   draws, from the snapshot taken at the lock; two_painted: the pair the last completed frame painted, for the
   side column, the bottom panels and touch; revoked with the play scene. */
static _Thread_local unsigned two_frame_pair;
static unsigned two_painted;
/* RAM ONLY (ui_runtime.c, ram/status.h DETACHED): bit d while deck d plays its whole track from RAM since the music
   USB went out. The draw thread shows the RAM card (ram_notice.h) in that deck's lane only while it has no waveform:
   decks 1 and 2 when the player drew fewer than RAM_WAVE_COLUMNS columns from waveform data this frame (or the
   column hook is absent, so nothing is known), decks 3 and 4 when their player published no waveform. */
#define RAM_WAVE_COLUMNS 200
static unsigned ram_mask;
static _Thread_local unsigned ram_frame;
static _Thread_local int ram_rows;
void xz_native_ram_notice_set(unsigned mask){__atomic_store_n(&ram_mask,mask&15u,__ATOMIC_RELEASE);}
static void ram_four(uint16_t *pixels);
struct xz_inline_proof { uint32_t version,captures,frames,skipped; };
__attribute__((visibility("default"))) struct xz_inline_proof xz_inline_proof_v1={1,0,0,0};
/* What the waveform lock and unlock below add to stock's own draw on its interface thread, for the display bridge's
   statistics line: [1] unlocks of a captured waveform surface, [2] their summed microseconds in that hook (the
   scene check, the lane layout, the stem rows, the theme), [3] the longest, which the reader may clear, [4] the
   summed microseconds of the waveform locks (the DECK 3/4 snapshot, the scene check, the layered waveform's start).
   The layered waveform's columns, drawn between the two inside stock's own loop, are not timed. */
__attribute__((visibility("default"))) uint32_t xz_native_wave_cost_v1[5]={1};
static uint32_t cost_us(void){
 struct timespec t;if(xz_clock_gettime_compat(CLOCK_MONOTONIC,&t))return 0;
 return (uint32_t)((uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u);
}
static void cost_note(uint32_t began){
 uint32_t took=cost_us()-began;
 if(!began||took>=1000000u)return;
 __atomic_fetch_add(&xz_native_wave_cost_v1[1],1,__ATOMIC_RELAXED);
 __atomic_fetch_add(&xz_native_wave_cost_v1[2],took,__ATOMIC_RELAXED);
 if(took>__atomic_load_n(&xz_native_wave_cost_v1[3],__ATOMIC_RELAXED))__atomic_store_n(&xz_native_wave_cost_v1[3],took,__ATOMIC_RELAXED);
}

static int word(uint32_t address,uint32_t *out){return xz_read_memory(address,out,4);}
static int play_scene(struct xz_native_wave_scene *s){
    if(stock_dialog_up())return 0;
    uint32_t table,controls,index,visible,gr,set,clear;
    memset(s,0,sizeof(*s));
    if(word(0x3eba54c,&table)||table!=0x4d200c||
       word(0x3eba548,&controls)||controls!=0x4d1f30||word(controls+12,&set)||word(controls+16,&clear)||
       word(0x3c6fc7c,&index)||word(0x1b31f4c,&visible)||word(0x1b31f88,&gr)||!gr)return 0;
    unsigned char data[64];if(xz_read_memory(gr,data,sizeof(data)))return 0;
    uint32_t values[16];memcpy(values,data,sizeof(data));
    s->enabled=1;s->window_table=table;s->control_table=controls;s->control_set=set;s->control_clear=clear;
    s->scene_index=index;s->visible=visible;s->gr=gr;s->hw=values[7];
    s->width=values[0]&65535;s->height=values[0]>>16;s->pixel_type=values[2];s->flags=values[6];
    s->x=(int32_t)values[12];s->y=(int32_t)values[13];s->right=(int32_t)values[14];s->bottom=(int32_t)values[15];
    s->lifecycle_epoch=gr;
    return xz_native_wave_scene_valid(s);
}
/* DECK VIEW 4 DECKS draws four lanes whether or not decks 3 and 4 are up. */
static int four_view(void){return !mods_is_off()&&xz_deck_layout_get()!=XZ_LAYOUT_TWO;}
/* Whether the mods have anything to draw in the waveform window, and then the guarded look at the play scene (8
   reads, and a stock-window observation of 9 more when the last is older than 4 ms). Until 2026-12-26 a connected
   loopback route alone counted as something to draw: with decks 3 and 4 running and both sides on decks 1 and 2,
   every waveform frame looked at the scene at its lock and again at its unlock (16 to 34 guarded reads, 32 to 68
   system calls a frame on the stock interface thread), captured the surface and started the layered waveform, to
   draw nothing. Only a side on DECK 3 or 4 puts a software lane in 2 DECKS. */
static int scene(struct xz_native_wave_scene *s){
 return ((requested&&requested())||xz_mods_native_style_v1()||xz_layered_wave_active()||
         __atomic_load_n(&two_wanted,__ATOMIC_ACQUIRE)||four_view()||
         __atomic_load_n(&ram_mask,__ATOMIC_ACQUIRE))&&play_scene(s);
}
static void ready_route(int up,uint32_t now){
 if(__atomic_exchange_n(&ready_seen_up,up,__ATOMIC_ACQ_REL)!=up){
  __atomic_store_n(&ready_edge_at,now,__ATOMIC_RELAXED);__atomic_store_n(&ready_pending,up,__ATOMIC_RELEASE);
  if(!up)__atomic_store_n(&ready_ms,0,__ATOMIC_RELEASE);
 }
 if(!up||!__atomic_load_n(&ready_pending,__ATOMIC_ACQUIRE))return;
 if(now-__atomic_load_n(&ready_edge_at,__ATOMIC_RELAXED)>=5000u){__atomic_store_n(&ready_pending,0,__ATOMIC_RELEASE);return;}
 struct xz_deck_view_notice n;
 if(!xz_deck_view_route_notice(xz_deck_layout_get(),xz_extra_decks_route_status().ready_revision,now,&n))return;
 __atomic_store_n(&ready_pending,0,__ATOMIC_RELEASE);
 __atomic_store_n(&ready_ms,0,__ATOMIC_RELEASE);
 __atomic_store_n(&ready_text,n.text,__ATOMIC_RELAXED);__atomic_store_n(&ready_from,n.from_ms,__ATOMIC_RELAXED);
 __atomic_store_n(&ready_ms,n.ms,__ATOMIC_RELEASE);
}
static const char *ready_banner(uint32_t now){
 struct xz_deck_view_notice n;n.ms=__atomic_load_n(&ready_ms,__ATOMIC_ACQUIRE);
 n.text=__atomic_load_n(&ready_text,__ATOMIC_RELAXED);n.from_ms=__atomic_load_n(&ready_from,__ATOMIC_RELAXED);
 return xz_deck_view_notice_text(&n,now);
}
static unsigned sides_of(const struct xz_extra_decks *s){
 return s->route_up?(s->left_on_3?1u:0u)|(s->right_on_4?2u:0u):0u;
}
/* The sentence CLASSIC's play screen shows now, for its top bar (play_notice.h), never on this surface (owner
   2026-11-17: no notices over the waveforms): the route-up notice, else the players' notice while it is fresh.
   Quiet ones (notice_policy.h: a new MASTER, the loop's words, a side switching deck) are not shown. Any thread;
   s is the caller's own snapshot, now_ms monotonic like the players' notice_at_ms. */
const char *xz_native_play_notice(const struct xz_extra_decks *s,uint32_t now_ms,char out[XZ_NATIVE_PLAY_NOTICE_BYTES]){
 return xz_play_notice_pick(ready_banner(now_ms),s,now_ms,out,XZ_NATIVE_PLAY_NOTICE_BYTES);
}
uint32_t xz_native_four_card(void){return xz_native_four_order()<0?0:__atomic_load_n(&card_painted,__ATOMIC_ACQUIRE);}
void xz_native_four_card_input(uint32_t now_ms,int focus){
 __atomic_store_n(&card_input_at,now_ms?now_ms:1,__ATOMIC_RELEASE);
 __atomic_store_n(&card_focus,focus,__ATOMIC_RELEASE);
}
uint32_t xz_native_four_card_success(uint32_t now_ms){
 uint32_t at=__atomic_load_n(&card_success_at,__ATOMIC_ACQUIRE);
 return at&&now_ms-at<(uint32_t)(XZ_ROUTE_CARD_READY_HOLD_MS+XZ_ROUTE_CARD_WIPE_MS)?at:0;
}
/* Draw thread, once per four-deck frame: the route coming up while the previous frame drew the card. */
static uint32_t card_success_step(int up,uint32_t now){
 int was=card_route_seen;card_route_seen=up?2:1;
 if(up&&was==1)__atomic_store_n(&card_success_at,now?now:1,__ATOMIC_RELEASE);
 else if(!up)__atomic_store_n(&card_success_at,0,__ATOMIC_RELEASE);
 return xz_native_four_card_success(now);
}
int xz_native_play_visible(void){
 uint32_t table,controls,index;
 return !word(0x3eba54c,&table)&&table==0x4d200c&&!word(0x3eba548,&controls)&&controls==0x4d1f30&&
        !word(0x3c6fc7c,&index)&&index==2;
}
int xz_native_four_order(void){
    struct xz_native_wave_scene current;
    if(!scene(&current)){
        __atomic_store_n(&four_drawn,0,__ATOMIC_RELEASE);xz_native_four_set_detail(-1);return -1;
    }
    return __atomic_load_n(&four_drawn,__ATOMIC_ACQUIRE)-1;
}
/* No memory reads while both sides are native (the usual case): the scene is probed only to revoke a pair. */
unsigned xz_native_two_pair(void){
    unsigned pair=__atomic_load_n(&two_painted,__ATOMIC_ACQUIRE);
    struct xz_native_wave_scene current;
    if(pair&&!scene(&current)){__atomic_store_n(&two_painted,0,__ATOMIC_RELEASE);return 0;}
    return pair;
}
int xz_native_four_mixer_order(void){return xz_deck_layout_get()==XZ_LAYOUT_MIXER;}
void xz_native_four_set_mixer_order(int mixer){xz_deck_layout_set(mixer?XZ_LAYOUT_MIXER:XZ_LAYOUT_FOUR);}
int xz_native_four_detail(void){return __atomic_load_n(&detail_deck,__ATOMIC_ACQUIRE);}
void xz_native_four_set_detail(int deck){
    int next=deck==0||deck==1?deck:-1;
    if(__atomic_exchange_n(&detail_deck,next,__ATOMIC_ACQ_REL)!=next)xz_native_four_detail_notice(XZ_EXTRA_DETAIL_NOTICE_NONE);
}
void xz_native_four_detail_notice(int notice){
    if(notice<XZ_EXTRA_DETAIL_NOTICE_NONE||notice>=XZ_EXTRA_DETAIL_NOTICES)return;
    uint32_t old=__atomic_load_n(&detail_notice,__ATOMIC_ACQUIRE),next;
    do next=(((old>>8)+1u)<<8)|(uint32_t)notice;
    while(!__atomic_compare_exchange_n(&detail_notice,&old,next,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE));
}
/* Draw thread: a newly raised refusal shows for 2.5 s from the first frame that sees it. */
static int detail_notice_now(uint32_t now){
    uint32_t word=__atomic_load_n(&detail_notice,__ATOMIC_ACQUIRE);
    if(word!=detail_notice_seen){detail_notice_seen=word;detail_notice_shown=(int)(word&255u);detail_notice_until=now+2500u;}
    return detail_notice_shown&&(int32_t)(now-detail_notice_until)<0?detail_notice_shown:0;
}
int xz_native_focus_deck(void){
    uint32_t deck;
    if(!focus_verified||word(0x02205d10,&deck)||deck<1||deck>2)return -1;
    return (int)deck-1;
}
int xz_native_inline_active(void){
    struct xz_native_wave_scene current;
    if(!scene(&current)){__atomic_store_n(&transformed,0,__ATOMIC_RELEASE);return 0;}
    return __atomic_load_n(&transformed,__ATOMIC_ACQUIRE)&&requested&&requested()==__atomic_load_n(&drawn_layout,__ATOMIC_ACQUIRE);
}
static int lock_hook(void *window,void **pixels,int *pitch){
    if(mods_is_off())return stock_lock(window,pixels,pitch);
    uintptr_t caller=(uintptr_t)__builtin_return_address(0);
    int result=stock_lock(window,pixels,pitch);
    xz_native_raw_skin_locked(window,pixels,pitch,caller,result);
    if((caller==0x22ee4c||caller==0x22f7bc)&&(xz_mods_native_style_v1()||xz_layered_wave_active()||
        __atomic_load_n(&route_up,__ATOMIC_ACQUIRE)||four_view())){
        memset(&footer,0,sizeof(footer));uint32_t values[16];
        if(result==0&&pixels&&*pixels&&pitch&&*pitch>=600&&*pitch<=4096&&!(*pitch&1)&&!((uintptr_t)*pixels&1)&&
           !xz_read_memory((uint32_t)(uintptr_t)window,values,sizeof(values))&&
           (values[0]&65535)==300&&(values[0]>>16)==34&&values[2]==9&&values[7]){
            footer.gr=(uintptr_t)window;footer.hw=values[7];footer.thread=(uintptr_t)pthread_self();footer.pixels=*pixels;footer.pitch=*pitch;footer.deck=(int32_t)values[12]>=400;
            footer.x=(int32_t)values[12];footer.y=(int32_t)values[13];
        }else __atomic_fetch_add(&xz_native_wave_skin_v1[3],1,__ATOMIC_RELAXED);
    }
    int captured_extra=0;
    uint32_t cost_began=result==0&&caller==0x1fd058?cost_us():0;
    struct wave_buffers *b=result==0&&caller==0x1fd058?wave_buffers():NULL;
    if(b){
        xz_extra_decks_release_analysis(&b->extra,&extra_hold);extra_hold_window=0;
        int up=xz_extra_decks_snapshot_held(&b->extra,&extra_hold)!=0;uint32_t now=monotonic_ms();
        __atomic_store_n(&route_up,up,__ATOMIC_RELEASE);
        __atomic_store_n(&two_wanted,up?(b->extra.left_on_3?1u:0u)|(b->extra.right_on_4?2u:0u):0u,__ATOMIC_RELEASE);
        /* 2 DECKS: the next four-deck view starts without a card to wipe away (the unlock below does the same
           for the frames it captures; a 2 DECKS frame with nothing to draw is no longer captured). */
        if(xz_deck_layout_get()==XZ_LAYOUT_TWO)card_route_seen=0;
        ready_route(up,now);
    }
    struct xz_native_wave_scene current;
    if(b&&scene(&current)&&current.gr==(uintptr_t)window&&pixels&&pitch&&
       xz_native_wave_capture(&pair,&current,caller,(uintptr_t)pthread_self(),*pixels,*pitch)){
        captured_extra=1;extra_hold_window=current.hw;
        __atomic_fetch_add(&xz_inline_proof_v1.captures,1,__ATOMIC_RELAXED);
        four_frame_layout=xz_deck_layout_get();
        four_frame_order=four_frame_layout==XZ_LAYOUT_MIXER?XZ_FOUR_MIXER:XZ_FOUR_STACKED;
        xz_layered_wave_begin(*pixels);
        if(!__atomic_exchange_n(&observed,1,__ATOMIC_ACQ_REL))
            xz_log("INLINE_WAVE_PROOF: native play scene=2 window=536x268 at=131,18 pitch=1072 caller=1fd058");
    }
    if(b&&!captured_extra)xz_extra_decks_release_analysis(&b->extra,&extra_hold);
    if(cost_began){
        uint32_t took=cost_us()-cost_began;
        if(took<1000000u)__atomic_fetch_add(&xz_native_wave_cost_v1[4],took,__ATOMIC_RELAXED);
    }
    return result;
}
static void style_main_wave(uint16_t *pixels,uint32_t count){
 if(count!=XZ_NATIVE_WAVE_PIXELS)return;
 xz_layered_wave_protect(pixels);
 xz_native_skin_wave_pixels(pixels,536,268,-1);
 xz_layered_wave_restore(pixels);
}
/* The raw syscall, as shell_runtime.c: clock_gettime is GLIBC_2.17 and librt is not an allowed dependency. */
static uint64_t monotonic_us(void){
 struct timespec t;if(xz_clock_gettime_compat(CLOCK_MONOTONIC,&t))return 0;
 return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u;
}
static uint32_t monotonic_ms(void){
 return (uint32_t)(monotonic_us()/1000u);
}
static uint32_t le_u32(const unsigned char *p){uint32_t v;memcpy(&v,p,4);return v;}
static double le_f64(const unsigned char *p){double v;memcpy(&v,p,8);return v;}
static int valid_ptr(uint32_t base,unsigned offset,size_t n){
 return base>=0x10000u&&!(base&3u)&&(uint64_t)base+offset+n<=UINT32_MAX;
}
struct native_deck_rate {
 int valid,playing;
 double axis_speed,eff_speed;
 uint64_t pos_us;
};
/* Lock-free native deck speed and live engine position ([player+0xe78]) for waveform zoom and phase alignment. */
static void native_rates_read(unsigned mask,struct native_deck_rate out[2]){
 memset(out,0,2*sizeof *out);
 if(!align_verified||!mask)return;
 uint32_t engine,range[2];
 if(word(0x010e9688,&engine)||!valid_ptr(engine,12,8)||xz_read_memory(engine+12,range,8)||
    range[1]<range[0]||((range[1]-range[0])&3u)||range[1]-range[0]>16u)return;
 unsigned count=(range[1]-range[0])/4u;
 for(unsigned d=0;d<2&&d<count;d++){
  if(!(mask&(1u<<d)))continue;
  uint32_t player,tempo,pause_state[6],cur,check;
  unsigned char state[0x44],speed[0x64];
  if(!valid_ptr(range[0],d*4,4)||word(range[0]+d*4,&player)||!valid_ptr(player,0xe64,sizeof state)||
     xz_read_memory(player+0xe64,state,sizeof state)||!state[2])continue;
  tempo=le_u32(state+0x38);
  if(!valid_ptr(tempo,0,sizeof speed)||xz_read_memory(tempo,speed,sizeof speed))continue;
  if(!valid_ptr(player,0xec8,sizeof pause_state)||xz_read_memory(player+0xec8,pause_state,sizeof pause_state)||
     !valid_ptr(pause_state[0],8,4)||word(pause_state[0]+8,&cur))continue;
  if(word(range[0]+d*4,&check)||check!=player)continue;
  int32_t frames=(int32_t)(cur==pause_state[4]?pause_state[5]:le_u32(state+(state[0x18]?0x1c:0x14)));
  if(frames<0)continue;
  double bend=le_f64(speed+0x38);
  double base=1.0+(speed[0x45]||!speed[0x60]?le_f64(speed+0x30):le_f64(speed+0x50)+le_f64(speed+0x58));
  if(!(base>=0.25&&base<=4.0)||!(bend>=-4.0&&bend<=4.0))continue;
  double eff=base+bend;
  if(!(eff>=0.0&&eff<=8.0))eff=base;
  out[d].valid=1;
  out[d].playing=!!state[0x13]&&!state[0x40];
  out[d].axis_speed=base;
  out[d].eff_speed=eff;
  out[d].pos_us=(uint64_t)((double)frames*(1000000.0/44100.0)+0.5);
 }
}
static void wave_align_prepare(const struct xz_extra_decks *extra,uint32_t *now_ms_out,
 uint32_t *column_us_out,unsigned *bg_out,struct xz_extra_wave_align *align){
 uint64_t now_us=monotonic_us();
 *now_ms_out=(uint32_t)(now_us/1000u);
 memset(align,0,sizeof *align);
 align->now_us=now_us;
 uint32_t col_us=0;unsigned bg=1;
 xz_layered_wave_view(&col_us,&bg);
 *column_us_out=col_us;*bg_out=bg;
 if(!xz_layered_wave_deck_view)return;
 struct xz_layered_wave_deck_zoom z={0};
 xz_layered_wave_deck_view(&z);
 *bg_out=z.background;
 if(!z.seen_mask)return;
 struct native_deck_rate r[2];
 native_rates_read(z.seen_mask|z.playhead_mask,r);
 uint32_t wall_ns[2]={0,0};
 for(unsigned d=0;d<2;d++)if((z.seen_mask&(1u<<d))&&z.column_ns[d]){
  double sp=r[d].valid?r[d].axis_speed:1.0;
  wall_ns[d]=(uint32_t)((double)z.column_ns[d]/sp+0.5);
 }
 int focus=xz_native_focus_deck(),sync_master=-1;
 if(extra&&extra->route_up){
  for(unsigned i=0;i<XZ_EXTRA_DECKS;i++){
   const struct xz_extra_deck *ed=&extra->deck[i];
   if(ed->loaded&&(ed->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_SYNC))&&ed->sync.requested&&
      (ed->sync.master_deck==0||ed->sync.master_deck==1)){
    sync_master=ed->sync.master_deck;break;
   }
  }
  if(sync_master<0&&(extra->master_actual.deck==0||extra->master_actual.deck==1))
   sync_master=extra->master_actual.deck;
 }
 unsigned ref=(z.seen_mask&2u)?1u:0u;
 if(sync_master>=0&&(z.seen_mask&(1u<<(unsigned)sync_master))&&
    (!r[0].valid&&!r[1].valid?1:r[sync_master].playing||!r[1-sync_master].playing))
  ref=(unsigned)sync_master;
 else if(r[0].valid&&r[0].playing&&!(r[1].valid&&r[1].playing)&&(z.seen_mask&1u))ref=0u;
 else if(r[1].valid&&r[1].playing&&!(r[0].valid&&r[0].playing)&&(z.seen_mask&2u))ref=1u;
 else if(focus>=0&&(z.seen_mask&(1u<<(unsigned)focus)))ref=(unsigned)focus;
 uint32_t chosen_ns=wall_ns[ref];
 if(z.seen_mask==3u&&wall_ns[0]&&wall_ns[1]&&focus>=0){
  uint32_t diff=wall_ns[0]>wall_ns[1]?wall_ns[0]-wall_ns[1]:wall_ns[1]-wall_ns[0];
  if(diff*64u<=chosen_ns)chosen_ns=wall_ns[focus];
 }
 if(chosen_ns){
  align->column_ns=chosen_ns;
  *column_us_out=chosen_ns/1000u;
 }
 int lag_deck=-1;
 if(sync_master>=0&&(z.playhead_mask&(1u<<(unsigned)sync_master))&&r[sync_master].valid&&r[sync_master].playing)
  lag_deck=sync_master;
 else if((z.playhead_mask&(1u<<ref))&&r[ref].valid&&r[ref].playing)
  lag_deck=(int)ref;
 else for(int d=0;d<2;d++)if((z.playhead_mask&(1u<<(unsigned)d))&&r[d].valid&&r[d].playing){lag_deck=d;break;}
 if(lag_deck>=0&&r[lag_deck].eff_speed>=0.25){
  uint64_t drawn_us=((uint64_t)z.playhead_sample[lag_deck]*1000000ULL+75ULL)/150ULL;
  int64_t delta_us=(int64_t)r[lag_deck].pos_us-(int64_t)drawn_us;
  int64_t lag=(int64_t)((double)delta_us/r[lag_deck].eff_speed);
  int64_t max_lag=(int64_t)(z.column_ns[lag_deck]?z.column_ns[lag_deck]/1000u:106667u)+80000;
  if(lag>=-15000&&lag<=max_lag){
   align_last_lag_us=lag;
   align->lag_us=lag;
  }else{
   align->lag_us=align_last_lag_us;
  }
 }else if(!(r[0].valid&&r[0].playing)&&!(r[1].valid&&r[1].playing)){
  align_last_lag_us=0;
 }
}
/* The card's input this frame: the runtime's route observation, its rest timer and the encoder focus. A
   READY report this frame's snapshot has not caught up with reads as starting. */
static void card_prepare(uint32_t now){
 uint32_t success=card_success_step(four_frame_live,now);
 card_frame=(struct xz_route_card_input){0};card_frame.focus=-1;
 /* Route up and no success wipe running: no card. READY with no ready_at_ms is the one input the card calls
    hidden (route_card.c xz_route_card_visible); the zeroed input is state 0, NO_ENGINE, which it draws. Until
    2026-12-26 that is what every live four-deck frame did: "FOUR DECKS ARE NOT AVAILABLE" over the lanes of
    two running decks, with the card published for touch in place of their lanes and tags. */
 if(four_frame_live&&!success){card_frame.state=XZ_EXTRA_ROUTE_READY;card_shown_last=0;return;}
 card_status=xz_extra_decks_route_status();
 int state=four_frame_live?XZ_EXTRA_ROUTE_READY:card_status.state==XZ_EXTRA_ROUTE_READY?XZ_EXTRA_ROUTE_STARTING:(int)card_status.state;
 if(!card_shown_last||state!=card_state_last)card_since=now?now:1;
 card_shown_last=1;card_state_last=state;
 uint32_t input=__atomic_load_n(&card_input_at,__ATOMIC_ACQUIRE);
 card_frame.state=state;card_frame.fail_part=card_status.fail_part;card_frame.reason=card_status.reason;
 card_frame.now_ms=now;card_frame.rest_from_ms=input&&(int32_t)(input-card_since)>0?input:card_since;
 card_frame.ready_at_ms=success;card_frame.focus=__atomic_load_n(&card_focus,__ATOMIC_ACQUIRE);
 /* The picture steps at 30 fps here: the wave surface's own rate is not known, so it is never asked for 60. */
 card_frame.step_ms=33u;
}
/* Both DECK 3/4 lanes, the native lanes' deck tags and the open detail panel (extra_detail.h), before the
   theme. Decks 3 and 4 down: the native tags and a dark tint in their lanes; the card comes after the theme. */
static void draw_extra(uint16_t *pixels,uint32_t count){
 struct wave_buffers *b=wave_buffers_held();if(!b)return;
 uint32_t now=0,col_us=0;unsigned bg=1;struct xz_extra_wave_align align;
 wave_align_prepare(&b->extra,&now,&col_us,&bg,&align);
 four_frame_detail=four_frame_live?__atomic_load_n(&detail_deck,__ATOMIC_ACQUIRE):-1;
 card_prepare(now);
 struct xz_four_frame frame={&b->extra,four_frame_order,now,col_us,bg,four_frame_detail,detail_notice_now(now),!four_frame_live};
 xz_four_frame_draw_aligned(pixels,count,&frame,&align,b->marks);
}
/* 2 DECKS with a side on DECK 3 or 4: its half before the theme, the one theme pass with the native decks'
   and the software halves' layer pixels kept, then the banner over the finished surface. */
static void draw_two(uint16_t *pixels,uint32_t count){
 struct wave_buffers *b=wave_buffers_held();if(!b)return;
 uint32_t now=0,col_us=0;unsigned bg=1;struct xz_extra_wave_align align;
 wave_align_prepare(&b->extra,&now,&col_us,&bg,&align);
 struct xz_two_frame f={&b->extra,two_frame_pair,now,col_us,bg};
 xz_two_frame_draw_aligned(pixels,count,&f,&align,b->marks);
}
static void style_two(uint16_t *pixels,uint32_t count){
 struct wave_buffers *b=wave_buffers_held();
 if(!b||count!=XZ_NATIVE_WAVE_PIXELS||!xz_mods_native_style_v1())return;
 xz_layered_wave_protect_decks(pixels,~two_frame_pair&3u);
 xz_two_protect(two_frame_pair,b->marks,pixels,b->four_keep);
 xz_native_skin_wave_pixels(pixels,536,268,-1);
 xz_layered_wave_restore(pixels);
 xz_two_restore(two_frame_pair,b->marks,pixels,b->four_keep);
}
static uint32_t card_word(void){
 if(!xz_route_card_visible(&card_frame))return 0;
 return XZ_NATIVE_CARD_SHOWN|(uint32_t)(four_frame_order&7)<<1|(uint32_t)(card_frame.state&15)<<4|
  (card_frame.ready_at_ms?XZ_NATIVE_CARD_SUCCESS:0u);
}
/* The theme over the whole surface with layer pixels kept exact. Notices go to the top bar (play_notice.h); an
   open DECK 3/4 panel also carries the players' notice in its own status row. */
static void style_four(uint16_t *pixels,uint32_t count){
 struct wave_buffers *b=wave_buffers_held();
 if(!b||count!=XZ_NATIVE_WAVE_PIXELS)return;
 if(xz_mods_native_style_v1()){
  struct xz_four_layout g;xz_four_layout_get(four_frame_order,&g);
  struct xz_four_marks m;memset(&m,0,sizeof(m));
  for(unsigned d=0;d<2;d++)m.col[d]=xz_layered_wave_drawn(d,&m.look[d]);
  for(unsigned i=0;i<XZ_EXTRA_DECKS;i++){m.look[2+i]=b->marks[i].look;m.col[2+i]=four_frame_live?b->marks[i].col:NULL;}
  xz_four_protect(&g,&m,pixels,b->four_keep);
  xz_native_skin_wave_pixels(pixels,536,268,-1);
  xz_four_restore(&g,&m,pixels,b->four_keep);
  /* The deck badges keep their own colours in every theme (deck_colour.h). */
  struct xz_four_frame frame={&b->extra,four_frame_order,0,0,0,four_frame_detail,0,!four_frame_live};
  xz_four_identity_draw(pixels,count,&frame);
 }
 ram_four(pixels);
 /* The card after the theme, in its own colours; it says what a route notice would. */
 if(xz_route_card_visible(&card_frame)){
  struct xz_four_layout g;xz_four_layout_get(four_frame_order,&g);
  int cached=!__atomic_exchange_n(&card_cache_busy,1,__ATOMIC_ACQUIRE);
  xz_route_card_draw((struct xz_canvas){pixels,XZ_WAVE_WIDTH,XZ_WAVE_WIDTH,XZ_WAVE_HEIGHT,0},&xz_route_card_classic,
   (int)g.lane_y[2],(int)g.lane_y[3],&card_frame,cached?&card_cache:NULL);
  if(cached)__atomic_store_n(&card_cache_busy,0,__ATOMIC_RELEASE);
 }
}
/* The decks that show the RAM card this frame; after the player drew its columns, with this frame's snapshot. */
static unsigned ram_cards_now(const struct xz_extra_decks *extra){
 unsigned mask=__atomic_load_n(&ram_mask,__ATOMIC_ACQUIRE),out=0;
 for(unsigned d=0;d<2;d++)if(mask>>d&1u){
  int columns=xz_layered_wave_native_columns?xz_layered_wave_native_columns(d):-1;
  if(columns<RAM_WAVE_COLUMNS)out|=1u<<d;
 }
 for(unsigned i=0;i<XZ_EXTRA_DECKS;i++)if(mask>>(2+i)&1u){
  const struct xz_extra_deck *e=&extra->deck[i];
  int wave=(e->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE))&&e->wave.columns&&e->wave.count;
  if(e->loaded&&!wave)out|=4u<<i;
 }
 return out;
}
static struct xz_canvas ram_surface(uint16_t *pixels){return (struct xz_canvas){pixels,XZ_WAVE_WIDTH,XZ_WAVE_WIDTH,XZ_WAVE_HEIGHT,0};}
/* 2 DECKS, over the finished surface: each native lane where its stem layout put it, a side on DECK 3 or 4 in
   that deck's half. */
static void ram_two(uint16_t *pixels,uint32_t count){
 struct xz_wave_layout g;
 if(count!=XZ_NATIVE_WAVE_PIXELS||!ram_frame||!xz_ram_notice_two_lane||!xz_wave_layout_get(ram_rows,&g))return;
 for(unsigned side=0;side<2;side++){
  if(two_frame_pair>>side&1u){
   if(ram_frame>>(2+side)&1u)xz_ram_notice_two_lane(ram_surface(pixels),(int)XZ_TWO_LANE_Y(side),132);
  }else if(ram_frame>>side&1u)xz_ram_notice_two_lane(ram_surface(pixels),(int)g.lane_y[side],(int)g.lane_height);
 }
}
/* Four decks: below each lane's deck tag, the lane's lower edge left clear. Not over the open DECK 3/4 panel, nor
   over decks 3 and 4 while their route card stands in their lanes. */
static void ram_four(uint16_t *pixels){
 struct xz_four_layout g;
 if(!ram_frame||four_frame_detail>=0||!xz_ram_notice_four_lane||!xz_four_layout_get(four_frame_order,&g))return;
 for(unsigned d=0;d<XZ_FOUR_DECKS;d++)if(ram_frame>>d&1u&&(d<2||four_frame_live))xz_ram_notice_four_lane(ram_surface(pixels),(int)g.lane_y[d]);
}
static int unlock_hook(void *window){
    xz_native_raw_skin_before_unlock(window);
    /* Stock unlocks every window it draws through here, several each frame. Only the unlock of the overview this
       thread captured asks whether a stock window or a counter error has its place: until 2026-12-25 every unlock
       asked both questions (two observations, stock_dialog.c) before it looked at the window. */
    int footer_due=footer.pixels&&footer.hw==(uintptr_t)window&&footer.thread==(uintptr_t)pthread_self();
    if(footer_due&&(stock_dialog_up()||(xz_stock_counter_ids&&(xz_stock_counter_ids(NULL)&(1u<<(unsigned)footer.deck))))){
        memset(&footer,0,sizeof footer);footer_due=0;
    }
    if(footer_due){
        uint32_t values[16];struct wave_buffers *own;
        if(!xz_read_memory((uint32_t)footer.gr,values,sizeof(values))&&values[7]==footer.hw&&
           (values[0]&65535)==300&&(values[0]>>16)==34&&values[2]==9&&(own=wave_buffers())!=NULL){
            uint16_t *footer_scratch=own->footer;
            for(int y=0;y<34;y++)memcpy(footer_scratch+y*300,(unsigned char*)footer.pixels+y*footer.pitch,600);
            int layered=xz_layered_overview(footer_scratch,(unsigned)footer.deck);
            /* Only a theme's map changes a layer pixel; without one there is nothing to put back. */
            if(xz_mods_native_style_v1()){
                xz_native_skin_wave_pixels(footer_scratch,300,34,footer.deck);
                if(layered)xz_layered_overview_restore(footer_scratch);
            }
            xz_classic_mixer_native_overview(footer.deck,footer_scratch,300u*34u,footer.x,footer.y);
            for(int y=0;y<34;y++)memcpy((unsigned char*)footer.pixels+y*footer.pitch,footer_scratch+y*300,600);
            __atomic_fetch_add(&xz_native_wave_skin_v1[2],1,__ATOMIC_RELAXED);
        }
        memset(&footer,0,sizeof(footer));
    }
    struct wave_buffers *b=wave_buffers_held();
    if(b&&pair.captured&&pair.scene.hw==(uintptr_t)window){
      if(mods_is_off()){
        xz_native_wave_reset(&pair);
      }else{
        uint32_t cost_began=cost_us();
        xz_layered_wave_end();
        struct xz_native_wave_scene current;int drawn=0;
        /* Four decks hide the stem rows; the saved layout returns on the first frame after. DECK VIEW alone
           chooses four lanes; decks 3 and 4 are live only while their route is up. */
        int four=four_frame_layout!=XZ_LAYOUT_TWO;
        four_frame_live=__atomic_load_n(&route_up,__ATOMIC_ACQUIRE);
        /* 2 DECKS shows the decks the sides control: a side on DECK 3 or 4 replaces its stock half. */
        two_frame_pair=four?0u:sides_of(&b->extra);
        int inline_rows=four||!requested?XZ_STEM_LAYOUT_HIDDEN:requested();
        /* Two decks again, or decks 3 and 4 down: the DECK 3/4 panel has nothing to show and closes. */
        if(!four||!four_frame_live)xz_native_four_set_detail(-1);
        if(!four)card_route_seen=0;
        ram_frame=ram_cards_now(&b->extra);ram_rows=inline_rows;
        if(scene(&current)&&!observe_only){
            if(four)drawn=xz_native_wave_finish_four(&pair,&current,(uintptr_t)pthread_self(),(uintptr_t)window,
                b->scratch,XZ_NATIVE_WAVE_PIXELS,four_frame_order,draw_extra,style_four);
            else if(two_frame_pair)drawn=xz_native_wave_finish_pair(&pair,&current,(uintptr_t)pthread_self(),(uintptr_t)window,
                b->scratch,XZ_NATIVE_WAVE_PIXELS,renderer,renderer_context,inline_rows,two_frame_pair,draw_two,style_two,
                ram_frame?ram_two:NULL);
            /* The RAM card goes over the finished surface. */
            else if(ram_frame)drawn=xz_native_wave_finish_styled_after(&pair,&current,(uintptr_t)pthread_self(),(uintptr_t)window,
                b->scratch,XZ_NATIVE_WAVE_PIXELS,renderer,renderer_context,
                xz_mods_native_style_v1()?style_main_wave:NULL,inline_rows,ram_two);
            else drawn=xz_native_wave_finish_styled(&pair,&current,(uintptr_t)pthread_self(),(uintptr_t)window,
                b->scratch,XZ_NATIVE_WAVE_PIXELS,renderer,renderer_context,
                xz_mods_native_style_v1()?style_main_wave:NULL,inline_rows);
            if(drawn&&xz_mods_native_style_v1())__atomic_fetch_add(&xz_native_wave_skin_v1[1],1,__ATOMIC_RELAXED);
        }
        else xz_native_wave_reset(&pair);
        __atomic_store_n(&drawn_layout,drawn?inline_rows:0,__ATOMIC_RELEASE);
        __atomic_store_n(&card_painted,drawn&&four?card_word():0u,__ATOMIC_RELEASE);
        __atomic_store_n(&four_drawn,drawn&&four?four_frame_order+1:0,__ATOMIC_RELEASE);
        __atomic_store_n(&two_painted,drawn?two_frame_pair:0u,__ATOMIC_RELEASE);
        __atomic_store_n(&transformed,drawn&&inline_rows,__ATOMIC_RELEASE);
        if(drawn)__atomic_fetch_add(&xz_inline_proof_v1.frames,1,__ATOMIC_RELAXED);
        else __atomic_fetch_add(&xz_inline_proof_v1.skipped,1,__ATOMIC_RELAXED);
        cost_note(cost_began);
      }
    }
    if(b&&extra_hold_window==(uintptr_t)window){
        xz_extra_decks_release_analysis(&b->extra,&extra_hold);extra_hold_window=0;
        for(unsigned i=0;i<XZ_EXTRA_DECKS;i++)b->marks[i].look.bands=NULL;
    }
    return stock_unlock(window);
}
int xz_native_inline_start(int (*enabled)(void),xz_native_wave_render render,void *context){
    static const unsigned char lock_guard[8]={0x38,0x40,0x2d,0xe9,0x00,0x40,0xa0,0xe1};
    static const unsigned char unlock_guard[8]={0x10,0x40,0x2d,0xe9,0x58,0xd0,0x4d,0xe2};
    static const unsigned char focus_guard[16]={0x10,0x3d,0x05,0xe3,0x20,0x32,0x40,0xe3,0x00,0x00,0x93,0xe5,0x1e,0xff,0x2f,0xe1};
    static const unsigned char clock_a[16]={0x0c,0x30,0x90,0xe5,0x10,0x20,0x90,0xe5,0x02,0x20,0x63,0xe0,0x42,0x01,0x51,0xe1};
    static const unsigned char clock_b[12]={0x9c,0x3e,0x90,0xe5,0x28,0x00,0x93,0xe5,0x1e,0xff,0x2f,0xe1};
    static const unsigned char clock_c[16]={0x04,0x00,0x90,0xe5,0x00,0x00,0x50,0xe3,0xa0,0x06,0x90,0x15,0x1e,0xff,0x2f,0xe1};
    unsigned char actual[16];
    focus_verified=!xz_read_memory(0xf3cc4,actual,sizeof(actual))&&!memcmp(actual,focus_guard,sizeof(actual));
    align_verified=!xz_read_memory(0x494ec,actual,16)&&!memcmp(actual,clock_a,16)&&
        !xz_read_memory(0x61a28,actual,12)&&!memcmp(actual,clock_b,12)&&
        !xz_read_memory(0x3ae58,actual,16)&&!memcmp(actual,clock_c,16);
    requested=enabled;renderer=render;renderer_context=context;
    /* Here, not on the drawing thread: it runs at real-time priority. */
    wave_buffers_prepare(1);xz_native_wave_prepare();
    observe_only=0; /* Persisted row layout is the sole visibility choice. */
    if(!stock_lock&&xz_hook_arm(0x156958,lock_guard,(void *)lock_hook,(void **)&stock_lock))return -1;
    if(!stock_unlock&&xz_hook_arm(0x1656c4,unlock_guard,(void *)unlock_hook,(void **)&stock_unlock))return -1;
    static const unsigned char gr_unlock_guard[8]={0x5c,0x30,0x9f,0xe5,0x10,0x40,0x2d,0xe9};
    if(xz_read_memory(0x1569c0,actual,8)||memcmp(actual,gr_unlock_guard,8))return -1;
    int result=xz_native_raw_skin_start(stock_lock,(int(*)(void*))(uintptr_t)0x1569c0);
    if(!result&&xz_layered_wave_start())xz_log("Layered waveform unavailable: native column ABI guard failed");
    return result;
}
