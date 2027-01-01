/* SPDX-License-Identifier: MIT */
/* 4-deck and 2-deck Classic waveform alignment regression test:
 * Exercises the real native_wave_runtime.c lock/unlock hooks, layered_wave_runtime.c column/zoom capture,
 * wave_align_prepare native rate + stock playhead-lag compensation, xz_four_frame_draw_aligned,
 * xz_two_frame_draw_aligned and extra_lane.c pitch-scaled rendering against XDJ-XZ 1.26 stock column/tick
 * geometry at the RGB565 pixel level. Fails if pitch scaling, per-deck native zoom normalization, or stock
 * stat-lag phase alignment is reverted. */
#define _GNU_SOURCE
#include "../clock_compat.h"
#include <stdint.h>
static uint64_t fake_now_us=20000000ULL;
static int fake_clock(clockid_t clock,struct timespec *out){
 (void)clock;
 out->tv_sec=(time_t)(fake_now_us/1000000ULL);
 out->tv_nsec=(long)((fake_now_us%1000000ULL)*1000ULL);
 return 0;
}
#define xz_clock_gettime_compat fake_clock
static uintptr_t test_caller=0x1fd058;
#define __builtin_return_address(depth) ((void*)test_caller)
#include "native_wave_runtime.c"
#undef __builtin_return_address
#undef xz_clock_gettime_compat

#include "../audio/native_reader.h"
#include "../pc_control/stems.h"
#include "../pc_control/wave.h"
#include "layered_wave_source.h"
#include <assert.h>
#include <math.h>
#ifdef NDEBUG
#error Classic wave alignment regression test requires active assertions
#endif

#if defined(__arm__)
#define TEST_WAVE_ABI __attribute__((pcs("aapcs-vfp")))
#else
#define TEST_WAVE_ABI
#endif
typedef void (TEST_WAVE_ABI *column_hook_fn)(unsigned,unsigned,unsigned,unsigned,unsigned,float);
static column_hook_fn hooked_column;

#define GR 0x5000u
#define HW 0x6000u
#define ENGINE_ADDR 0x100000u
#define RANGE_ADDR 0x100100u
#define PLAYER_ADDR(d) (0x200000u+(d)*0x10000u)
#define TEMPO_ADDR(d) (0x220000u+(d)*0x1000u)
#define PAUSE_CELL(d) (0x230000u+(d)*0x100u)

#define TRACK_SECONDS 240u
#define PWV_SAMPLES (TRACK_SECONDS*150u)
#define MAX_BEATS 1200u
#define BAR_COLOR 0xf800u
#define BEAT_COLOR 0xce59u

static uint16_t surface[536*268];
static int layout_mode=XZ_LAYOUT_MIXER;
static unsigned active_native_deck=0; /* 0 = DECK 1, 1 = DECK 2 */
static struct xz_extra_decks extra_fixture;
static unsigned holds;
static struct xz_extra_column extra_wave[2][PWV_SAMPLES];
static struct xz_extra_beat extra_grid[2][MAX_BEATS];

struct native_sim_deck {
 int loaded,playing;
 int32_t orig_bpm_x100,tempo_x100;
 double bend;
 uint32_t stat_frames,live_frames;
 uint8_t beat_map[PWV_SAMPLES];
};
static struct native_sim_deck native_sim[2];

static void put_u32(unsigned char *p,uint32_t v){memcpy(p,&v,4);}
static void put_f64(unsigned char *p,double v){memcpy(p,&v,8);}

int xz_read_memory(uint32_t address,void *out,size_t size){
 static const unsigned char focus_guard[16]={0x10,0x3d,0x05,0xe3,0x20,0x32,0x40,0xe3,0x00,0x00,0x93,0xe5,0x1e,0xff,0x2f,0xe1};
 static const unsigned char clock_a[16]={0x0c,0x30,0x90,0xe5,0x10,0x20,0x90,0xe5,0x02,0x20,0x63,0xe0,0x42,0x01,0x51,0xe1};
 static const unsigned char clock_b[12]={0x9c,0x3e,0x90,0xe5,0x28,0x00,0x93,0xe5,0x1e,0xff,0x2f,0xe1};
 static const unsigned char clock_c[16]={0x04,0x00,0x90,0xe5,0x00,0x00,0x50,0xe3,0xa0,0x06,0x90,0x15,0x1e,0xff,0x2f,0xe1};
 static const unsigned char gr_unlock_guard[8]={0x5c,0x30,0x9f,0xe5,0x10,0x40,0x2d,0xe9};

 if(address==0xf3cc4&&size==16){memcpy(out,focus_guard,16);return 0;}
 if(address==0x494ec&&size==16){memcpy(out,clock_a,16);return 0;}
 if(address==0x61a28&&size==12){memcpy(out,clock_b,12);return 0;}
 if(address==0x3ae58&&size==16){memcpy(out,clock_c,16);return 0;}
 if(address==0x1569c0&&size==8){memcpy(out,gr_unlock_guard,8);return 0;}
 if(address==GR&&size==64){
  uint32_t values[16]={0};
  values[0]=536u|(268u<<16);values[2]=9u;values[6]=0x41000000u;values[7]=HW;
  values[12]=131u;values[13]=18u;values[14]=667u;values[15]=286u;
  memcpy(out,values,64);return 0;
 }
 if(address==ENGINE_ADDR+12u&&size==8){
  uint32_t range[2]={RANGE_ADDR,RANGE_ADDR+8u};
  memcpy(out,range,8);return 0;
 }
 for(unsigned d=0;d<2;d++){
  if(address==PLAYER_ADDR(d)+0xe64u&&size==0x44u){
   unsigned char state[0x44]={0};
   state[2]=(unsigned char)(native_sim[d].loaded?1:0);
   state[0x13]=(unsigned char)(native_sim[d].playing?1:0);
   put_u32(state+0x14,native_sim[d].live_frames);
   put_u32(state+0x38,TEMPO_ADDR(d));
   memcpy(out,state,sizeof state);return 0;
  }
  if(address==PLAYER_ADDR(d)+0xec8u&&size==24u){
   uint32_t ps[6]={PAUSE_CELL(d),0,0,0,1u,native_sim[d].live_frames};
   memcpy(out,ps,sizeof ps);return 0;
  }
  if(address==TEMPO_ADDR(d)&&size==0x64u){
   unsigned char speed[0x64]={0};
   speed[0x45]=1;
   put_f64(speed+0x30,(double)native_sim[d].tempo_x100/10000.0);
   put_f64(speed+0x38,native_sim[d].bend);
   memcpy(out,speed,sizeof speed);return 0;
  }
  if(address==PAUSE_CELL(d)+8u&&size==4u){
   uint32_t v=native_sim[d].playing?0u:1u;
   memcpy(out,&v,4);return 0;
  }
  if(address==RANGE_ADDR+d*4u&&size==4u){
   uint32_t v=PLAYER_ADDR(d);
   memcpy(out,&v,4);return 0;
  }
 }
 if(size==4u){
  uint32_t v=0;
  switch(address){
  case 0x3eba54cu:v=0x4d200cu;break;
  case 0x3eba548u:v=0x4d1f30u;break;
  case 0x4d1f30u+12u:v=0x1fc2fcu;break;
  case 0x4d1f30u+16u:v=0x1fdbe4u;break;
  case 0x3c6fc7cu:v=2u;break;
  case 0x1b31f4cu:v=1u;break;
  case 0x1b31f88u:v=GR;break;
  case 0x02205d10u:v=active_native_deck+1u;break;
  case 0x010e9688u:v=ENGINE_ADDR;break;
  default:return -1;
  }
  memcpy(out,&v,4);return 0;
 }
 return -1;
}

static void TEST_WAVE_ABI stock_column_fixture(unsigned deck,unsigned x,unsigned first,unsigned end,unsigned bg,float scale){
 (void)first;(void)end;(void)bg;(void)scale;
 if(deck>=2||x>=536)return;
 unsigned cy=65u+deck*136u;
 for(unsigned k=0;k<8;k++){
  surface[(cy-k)*536u+x]=0x2104u;
  surface[(cy+1u+k)*536u+x]=0x2104u;
 }
}
static int stock_lock_fixture(void *w,void **pixels,int *pitch){
 assert(w==(void *)(uintptr_t)GR);
 *pixels=surface;*pitch=1072;return 0;
}
static int stock_unlock_fixture(void *w){
 assert(w==(void *)(uintptr_t)HW);
 return 0;
}
int xz_hook_arm(uint32_t address,const unsigned char expected[8],void *replacement,void **original){
 (void)expected;
 if(address==0x156958u){*original=(void *)stock_lock_fixture;return 0;}
 if(address==0x1656c4u){*original=(void *)stock_unlock_fixture;return 0;}
 if(address==0x1fab28u){hooked_column=(column_hook_fn)replacement;*original=(void *)stock_column_fixture;return 0;}
 return -1;
}
static void *noop_worker(void *arg){(void)arg;return NULL;}
int xz_worker_create(pthread_t *thread,void *(*entry)(void *),void *argument){
 (void)entry;(void)argument;
 return pthread_create(thread,NULL,noop_worker,NULL);
}
void xz_log(const char *s){(void)s;}
int xz_native_raw_skin_start(int(*a)(void*,void**,int*),int(*b)(void*)){(void)a;(void)b;return 0;}
void xz_native_raw_skin_locked(void *w,void **p,int *s,uintptr_t c,int r){(void)w;(void)p;(void)s;(void)c;(void)r;}
void xz_native_raw_skin_before_unlock(void *w){(void)w;}
int xz_mods_native_style_v1(void){return 0;}
void xz_native_skin_wave_pixels(uint16_t *p,unsigned w,unsigned h,int d){(void)p;(void)w;(void)h;(void)d;}
void xz_classic_mixer_native_overview(int d,const uint16_t *p,size_t n,int x,int y){(void)d;(void)p;(void)n;(void)x;(void)y;}
int xz_stock_dialog_active(void){return 0;}
unsigned xz_stock_counter_ids(uint32_t out[2]){(void)out;return 0;}
int xz_deck_layout_get(void){return layout_mode;}
void xz_deck_layout_set(int l){layout_mode=l;}
int xz_pc_stems_native_source(unsigned p,struct xz_pc_stem_source *o){(void)p;(void)o;return 0;}
int xz_pc_wave_native_stamp(unsigned s,struct xz_pc_wave_stamp *o){(void)s;(void)o;return 0;}
int xz_pc_wave_current(unsigned p,unsigned s,uint32_t e,uint32_t sr,uint32_t c){(void)p;(void)s;(void)e;(void)sr;(void)c;return 0;}
int xz_pc_wave_load(unsigned p,struct xz_wave_load *o,unsigned *s,uint32_t *e,uint32_t *sr){(void)p;(void)o;(void)s;(void)e;(void)sr;return -1;}
void xz_pc_wave_state(void){}
int xz126_deck_source_read(xz126_read_fn r,void *c,uint32_t e,unsigned d,struct xz126_deck_source *s){(void)r;(void)c;(void)e;(void)d;(void)s;return -1;}
int xz_wave_load_three_band(const char *p,struct xz_wave_load *o){(void)p;(void)o;return -1;}
int xz_wave_load_stems(const char *p,struct xz_wave_load *o){(void)p;(void)o;return -1;}
int xz_wave_load_stems_with(const char *p,struct xz_wave_load *o,int (*cancelled)(void *),void *ctx){
 (void)cancelled;(void)ctx;return xz_wave_load_stems(p,o);
}
void xz_wave_load_free(struct xz_wave_load *o){if(o)memset(o,0,sizeof *o);}
uint32_t xz_wave_normalization(const uint8_t *b,uint32_t c,unsigned k){(void)b;(void)c;(void)k;return 765u;}
uint32_t xz_wave_normalization_masked(const uint8_t *b,uint32_t c,unsigned k,const uint8_t *d,uint32_t nb,uint32_t bs){
 (void)b;(void)c;(void)k;(void)d;(void)nb;(void)bs;return 765u;
}

int xz_extra_decks_snapshot_held(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){
 assert(!holds);
 *out=extra_fixture;
 hold->analysis[0]=extra_wave[0];
 holds=1;
 return out->route_up;
}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){
 if(hold->analysis[0]){assert(holds);holds=0;hold->analysis[0]=NULL;}
 for(int i=0;i<2;i++){out->deck[i].wave.columns=NULL;out->deck[i].grid=NULL;}
}
struct xz_extra_route_status xz_extra_decks_route_status(void){
 struct xz_extra_route_status s={0};
 s.state=extra_fixture.route_up?XZ_EXTRA_ROUTE_READY:XZ_EXTRA_ROUTE_NOT_DETECTED;
 return s;
}
static int stem_layout_hidden(void){return XZ_STEM_LAYOUT_HIDDEN;}
static int render_rows_noop(void *c,uint16_t *r,size_t n,size_t s,int w,int h){(void)c;(void)r;(void)n;(void)s;(void)w;(void)h;return 0;}

static void setup_native_deck(unsigned d,int loaded,int playing,int32_t orig_bpm_x100,int32_t tempo_x100){
 struct native_sim_deck *nd=&native_sim[d];
 memset(nd,0,sizeof *nd);
 nd->loaded=loaded;nd->playing=playing;
 nd->orig_bpm_x100=orig_bpm_x100;nd->tempo_x100=tempo_x100;
 if(!loaded||orig_bpm_x100<=0)return;
 double beat_ms=6000000.0/(double)orig_bpm_x100;
 for(unsigned k=0;k<MAX_BEATS;k++){
  double ms=k*beat_ms;
  uint32_t idx=(uint32_t)(ms*150.0/1000.0);
  if(idx>=PWV_SAMPLES)break;
  nd->beat_map[idx]=(k%4u)==0u?1u:5u;
 }
}
static void setup_extra_deck(unsigned idx,int loaded,int playing,int32_t orig_bpm_x100,int32_t tempo_x100,int master_deck){
 struct xz_extra_deck *ed=&extra_fixture.deck[idx];
 memset(ed,0,sizeof *ed);
 if(!loaded)return;
 ed->loaded=1;ed->playing=playing;
 ed->known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL)|
  XZ_EXTRA_KNOWN(XZ_EXTRA_F_PLAYING)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TEMPO)|
  XZ_EXTRA_KNOWN(XZ_EXTRA_F_BPM)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_GRID)|
  XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE)|
  XZ_EXTRA_KNOWN(XZ_EXTRA_F_SYNC);
 ed->total_ms=(int32_t)(TRACK_SECONDS*1000u);
 ed->track_bpm_x100=orig_bpm_x100;
 ed->tempo_x100=tempo_x100;
 ed->bpm_x100=(int32_t)llround((double)orig_bpm_x100*(10000.0+tempo_x100)/10000.0);
 ed->sync.requested=master_deck>=0;
 ed->sync.locked=master_deck>=0;
 ed->sync.tempo_matched=master_deck>=0;
 ed->sync.source=XZ_EXTRA_SYNC_SOURCE_LIVE;
 ed->sync.reason=XZ_EXTRA_SYNC_LOCKED;
 ed->sync.master_deck=master_deck;
 double beat_ms=6000000.0/(double)orig_bpm_x100;
 unsigned n=0;
 for(;n<MAX_BEATS;n++){
  int32_t ms=(int32_t)llround(n*beat_ms);
  if(ms>=ed->total_ms)break;
  extra_grid[idx][n]=(struct xz_extra_beat){ms,(uint8_t)(n%4u+1u),0};
 }
 ed->grid=extra_grid[idx];ed->grid_count=n;
 for(unsigned i=0;i<PWV_SAMPLES;i++)extra_wave[idx][i]=(struct xz_extra_column){24,16,8};
 ed->wave=(struct xz_extra_wave){extra_wave[idx],PWV_SAMPLES,TRACK_SECONDS*1000u,200u};
}

/* Simulates XDJ-XZ 1.26 PlayInfoDataUpdate + ui_Playmode_Wave_ST_Init + ui_PLAYMODE_Set + SetUpHalfBeatData. */
static void draw_stock_native_lanes(uint32_t zoom_fp){
 uint32_t scale_x100[2]={zoom_fp,zoom_fp};
 if(native_sim[0].loaded&&native_sim[1].loaded&&native_sim[0].orig_bpm_x100>0&&native_sim[1].orig_bpm_x100>0){
  int32_t play0=(int32_t)llround((double)native_sim[0].orig_bpm_x100*(10000.0+native_sim[0].tempo_x100)/100000.0);
  int32_t play1=(int32_t)llround((double)native_sim[1].orig_bpm_x100*(10000.0+native_sim[1].tempo_x100)/100000.0);
  int32_t hi=play0>play1?play0:play1,lo=play0>play1?play1:play0;
  if(lo>0&&hi/lo==1&&hi-lo<=5){
   unsigned a=active_native_deck&1u,b=1u-a;
   scale_x100[a]=zoom_fp;
   scale_x100[b]=(uint32_t)llround((double)zoom_fp*(double)native_sim[a].orig_bpm_x100/(double)native_sim[b].orig_bpm_x100);
  }
 }
 memset(surface,0,sizeof surface);
 for(unsigned d=0;d<2;d++){
  if(!native_sim[d].loaded)continue;
  unsigned y0=d*136u;
  uint32_t stock_pos_ms=(uint32_t)ceil((double)native_sim[d].stat_frames*(1000.0/44100.0));
  float s=(float)((double)scale_x100[d]/100.0);
  uint32_t pos_col=(uint32_t)(((double)stock_pos_ms/(1000.0/150.0))/(double)s);
  uint16_t pending=0;
  for(unsigned x=0;x<536;x++){
   int32_t r2=(int32_t)x+(int32_t)pos_col-268;
   if(r2<0){pending=0;continue;}
   uint32_t first=(uint32_t)((double)((float)r2*s)+0.5);
   uint32_t end=(uint32_t)((double)((float)(r2+1)*s)+0.5);
   if(end<=first)end=first+1u;
   if(first>=PWV_SAMPLES){pending=0;continue;}
   if(end>PWV_SAMPLES)end=PWV_SAMPLES;
   assert(hooked_column);
   hooked_column(d,x,first,end,1u,s);
   uint8_t found=0;
   for(uint32_t idx=first;idx<end;idx++){
    uint8_t v=native_sim[d].beat_map[idx];
    if(v==1u){found=1u;break;}
    if(v==5u&&!found)found=5u;
   }
   uint16_t tick=found==1u?BAR_COLOR:found==5u?BEAT_COLOR:0u;
   uint16_t draw_color=tick?tick:pending;
   pending=(tick&&s<=4.0f)?tick:0u;
   if(draw_color){
    for(unsigned r=4;r<=13;r++)surface[(y0+r)*536u+x]=draw_color;
    for(unsigned r=118;r<=127;r++)surface[(y0+r)*536u+x]=draw_color;
   }
  }
  uint16_t ph=native_sim[d].playing?BAR_COLOR:0xffffu;
  for(unsigned r=0;r<132;r++){
   surface[(y0+r)*536u+268u]=ph;
   surface[(y0+r)*536u+269u]=ph;
  }
 }
}

/* Renders one complete Classic frame with realistic tPlayerStat -> lock_hook -> stock draw -> unlock_hook timing. */
static void render_synced_frame(uint64_t unlock_us,uint64_t stat_lag_us,uint64_t timeline_age_us,
 double master_beats_per_sec,uint32_t zoom_fp){
 uint64_t stat_us=unlock_us-stat_lag_us;
 uint64_t stamp_us=unlock_us-timeline_age_us;
 uint32_t stamp_ms=(uint32_t)(stamp_us/1000ULL);
 double stamp_mid_us=(double)stamp_ms*1000.0+500.0;

 for(unsigned d=0;d<2;d++){
  if(!native_sim[d].loaded)continue;
  double rate=(10000.0+native_sim[d].tempo_x100)/10000.0;
  double deck_bps=(double)native_sim[d].orig_bpm_x100/6000.0;
  double ratio=deck_bps>0?((double)native_sim[d].orig_bpm_x100*rate/(master_beats_per_sec*6000.0)):1.0;
  /* Scale ratio handles 1x, 2x or half-time decks locked to the same master beat clock. */
  double mult=round(ratio*4.0)/4.0;if(mult<=0.0)mult=1.0;
  double beats_stat=((double)stat_us/1000000.0)*master_beats_per_sec*mult;
  double beats_live=((double)unlock_us/1000000.0)*master_beats_per_sec*mult;
  double ms_stat=beats_stat*(6000000.0/(double)native_sim[d].orig_bpm_x100);
  double ms_live=beats_live*(6000000.0/(double)native_sim[d].orig_bpm_x100);
  native_sim[d].stat_frames=(uint32_t)llround(ms_stat*44.1);
  native_sim[d].live_frames=native_sim[d].playing?(uint32_t)llround(ms_live*44.1):native_sim[d].stat_frames;
 }
 for(unsigned i=0;i<2;i++){
  struct xz_extra_deck *ed=&extra_fixture.deck[i];
  if(!ed->loaded)continue;
  double rate=(10000.0+ed->tempo_x100)/10000.0;
  double ratio=(double)ed->track_bpm_x100*rate/(master_beats_per_sec*6000.0);
  double mult=round(ratio*4.0)/4.0;if(mult<=0.0)mult=1.0;
  double beats_stamp=(stamp_mid_us/1000000.0)*master_beats_per_sec*mult;
  double ms_stamp=beats_stamp*(6000000.0/(double)ed->track_bpm_x100);
  ed->elapsed_ms=(int32_t)ms_stamp;
  ed->elapsed_at_ms=stamp_ms;
  ed->timeline.source_rate=44100u;
  ed->timeline.source_frame=(uint64_t)llround(ms_stamp*44.1);
  ed->timeline.at_ms=stamp_ms;
  ed->timeline.rate_ppm=ed->playing?(int32_t)llround(rate*1000000.0):0;
  ed->timeline.moving=ed->playing;
  ed->timeline.flags=XZ_EXTRA_TIMELINE_ANCHOR|XZ_EXTRA_TIMELINE_RATE|XZ_EXTRA_TIMELINE_MOTION;
 }

 fake_now_us=unlock_us-11000ULL;
 void *pixels=NULL;int pitch=0;
 assert(lock_hook((void *)(uintptr_t)GR,&pixels,&pitch)==0&&pixels==surface);
 draw_stock_native_lanes(zoom_fp);
 fake_now_us=unlock_us;
 assert(unlock_hook((void *)(uintptr_t)HW)==0);
 assert(!holds);
}

/* Extracts the left-edge column x of every rendered beat/bar tick in a lane's bottom tick row.
   Bottom tick row (lane_y + 56 in 64-row lanes, lane_y + 124 in 132-row halves) is clear of top-left tags. */
struct tick_list { int x[128]; uint16_t color[128]; unsigned count; };
static struct tick_list scan_lane_ticks(unsigned lane_y,unsigned lane_h,int bars_only){
 struct tick_list out={.count=0};
 unsigned r=lane_h==64u?56u:124u;
 const uint16_t *row=surface+(size_t)(lane_y+r)*536u;
 unsigned x=4;
 while(x<532u){
  if(x==267u||x==268u||x==269u){x++;continue;}
  uint16_t c=row[x];
  int want=bars_only?(c==BAR_COLOR):(c==BAR_COLOR||c==BEAT_COLOR);
  if(want){
   if(out.count<128){out.x[out.count]=(int)x;out.color[out.count]=c;out.count++;}
   while(x<532u&&(row[x]==c||x==268u||x==269u))x++;
  }else x++;
 }
 return out;
}

static void assert_aligned(const struct tick_list *ref,const struct tick_list *other,int max_dx,
 unsigned *checked,int *worst_dx,const char *label){
 for(unsigned i=0;i<ref->count;i++){
  int rx=ref->x[i];
  if(rx<12||rx>523||(rx>=264&&rx<=272))continue;
  int best=9999;
  for(unsigned j=0;j<other->count;j++){
   int d=other->x[j]-rx;
   if(abs(d)<abs(best))best=d;
  }
  if(abs(best)>40)continue; /* tick near screen edge clipped on one lane */
  (*checked)++;
  if(abs(best)>*worst_dx)*worst_dx=abs(best);
  if(abs(best)>max_dx){
   fprintf(stderr,"FAIL %s: tick at x=%d misaligned by %+d px (limit %d px)\n",label,rx,best,max_dx);
   assert(0);
  }
 }
}

int main(void){
 stock_lock=stock_lock_fixture;
 stock_unlock=stock_unlock_fixture;
 assert(xz_native_inline_start(stem_layout_hidden,render_rows_noop,NULL)==0);
 assert(focus_verified&&align_verified&&hooked_column);

 /* 1. Hardware scenario observed on all-19:
  *    All 4 decks synced at 130.00 BPM effective:
  *      Deck 3: 130.00 BPM @  0.00%
  *      Deck 1: 123.05 BPM @ +5.65%
  *      Deck 2: 130.00 BPM @  0.00%
  *      Deck 4: 121.95 BPM @ +6.60%
  *    Across MIXER (3,1,2,4) and STACKED (1,2,3,4), active Deck 1 and active Deck 2,
  *    zooms fp=100..800, 18.5 ms stock stat lag, and varying 2..14 ms audio block ages. */
 unsigned checked_130=0;int worst_active_vs_extra=0,worst_all_four=0;
 const uint32_t zooms[4]={100u,200u,400u,800u};
 for(int layout=XZ_LAYOUT_FOUR;layout<=XZ_LAYOUT_MIXER;layout++){
  layout_mode=layout;
  int order=layout==XZ_LAYOUT_MIXER?XZ_FOUR_MIXER:XZ_FOUR_STACKED;
  struct xz_four_layout g;assert(xz_four_layout_get(order,&g));
  for(unsigned focus=0;focus<2;focus++){
   active_native_deck=focus;
   memset(&extra_fixture,0,sizeof extra_fixture);
   extra_fixture.route_up=1;
   extra_fixture.master_actual.deck=(int)focus;
   setup_native_deck(0,1,1,12305,565);
   setup_native_deck(1,1,1,13000,0);
   setup_extra_deck(0,1,1,13000,0,(int)focus);
   setup_extra_deck(1,1,1,12195,660,(int)focus);
   for(unsigned zi=0;zi<4;zi++){
    uint32_t fp=zooms[zi];
    for(unsigned step=0;step<24;step++){
     uint64_t t_us=30000000ULL+(uint64_t)step*32467ULL;
     uint64_t block_age_us=2000ULL+((uint64_t)step*3700ULL)%13000ULL;
     render_synced_frame(t_us,18500ULL,block_age_us,130.0/60.0,fp);
     struct tick_list t[4];
     int bars_only=fp>=800u;
     for(unsigned d=0;d<4;d++)t[d]=scan_lane_ticks(g.lane_y[d],64u,bars_only);
     assert(t[0].count>0&&t[1].count>0&&t[2].count>0&&t[3].count>0);
     /* Extra decks 3 & 4 must align within <= 1 px of the active/master native deck and each other! */
     assert_aligned(&t[focus],&t[2],1,&checked_130,&worst_active_vs_extra,"130BPM active vs Deck3");
     assert_aligned(&t[focus],&t[3],1,&checked_130,&worst_active_vs_extra,"130BPM active vs Deck4");
     assert_aligned(&t[2],&t[3],1,&checked_130,&worst_active_vs_extra,"130BPM Deck3 vs Deck4");
     /* Non-active stock deck has integer scale_x100 rounding, so all 4 lanes stay within <= 2 px. */
     for(unsigned a=0;a<4;a++)for(unsigned b=a+1;b<4;b++)
      assert_aligned(&t[a],&t[b],2,&checked_130,&worst_all_four,"130BPM all-four");
    }
   }
  }
 }
 assert(checked_130>4000);

 /* 2. Native Deck 2 paused/unloaded while pitched Deck 1 (+5.65%) is playing master:
  *    Previously zoom_fold() let Deck 2 overwrite Deck 1 and never divided by Deck 1's 1.0565 speed. */
 unsigned checked_master=0;int worst_master=0;
 layout_mode=XZ_LAYOUT_MIXER;active_native_deck=1; /* focus on paused Deck 2 while Deck 1 is playing master! */
 {
  struct xz_four_layout g;assert(xz_four_layout_get(XZ_FOUR_MIXER,&g));
  for(int d2_loaded=0;d2_loaded<=1;d2_loaded++){
   memset(&extra_fixture,0,sizeof extra_fixture);
   extra_fixture.route_up=1;extra_fixture.master_actual.deck=0;
   setup_native_deck(0,1,1,12305,565);
   setup_native_deck(1,d2_loaded,0,9800,-400); /* paused unrelated track or unloaded */
   setup_extra_deck(0,1,1,13000,0,0);
   setup_extra_deck(1,1,1,12195,660,0);
   for(unsigned step=0;step<16;step++){
    render_synced_frame(45000000ULL+(uint64_t)step*33000ULL,21000ULL,5000ULL,130.0/60.0,200u);
    struct tick_list t1=scan_lane_ticks(g.lane_y[0],64u,0);
    struct tick_list t3=scan_lane_ticks(g.lane_y[2],64u,0);
    struct tick_list t4=scan_lane_ticks(g.lane_y[3],64u,0);
    assert(t1.count>2&&t3.count>2&&t4.count>2);
    assert_aligned(&t1,&t3,1,&checked_master,&worst_master,"Deck1-master vs Deck3");
    assert_aligned(&t1,&t4,1,&checked_master,&worst_master,"Deck1-master vs Deck4");
   }
  }
 }
 assert(checked_master>200);

 /* 3. 2x / half-time alignment across all 4 decks with mixed pitch offsets:
  *    Deck 1:  65.00 BPM @  0.00% (half-time)
  *    Deck 2: 130.00 BPM @  0.00% (1x)
  *    Deck 3: 123.05 BPM @ +5.65% (130.00 eff, 1x)
  *    Deck 4: 243.90 BPM @ +6.60% (260.00 eff, 2x double-time)
  *    Every beat of 65 BPM must coincide within <= 1 px with a beat of 130 BPM and 260 BPM! */
 unsigned checked_2x=0;int worst_2x=0;
 active_native_deck=0;layout_mode=XZ_LAYOUT_FOUR;
 {
  struct xz_four_layout g;assert(xz_four_layout_get(XZ_FOUR_STACKED,&g));
  memset(&extra_fixture,0,sizeof extra_fixture);
  extra_fixture.route_up=1;extra_fixture.master_actual.deck=0;
  setup_native_deck(0,1,1,6500,0);
  setup_native_deck(1,1,1,13000,0);
  setup_extra_deck(0,1,1,12305,565,0);
  setup_extra_deck(1,1,1,24390,660,0);
  for(unsigned step=0;step<20;step++){
   render_synced_frame(60000000ULL+(uint64_t)step*31000ULL,17500ULL,6000ULL,130.0/60.0,200u);
   struct tick_list t[4];
   for(unsigned d=0;d<4;d++)t[d]=scan_lane_ticks(g.lane_y[d],64u,0);
   assert(t[0].count>=2&&t[1].count>=4&&t[2].count>=4&&t[3].count>=8);
   /* Every beat on 65 BPM Deck 1 aligns with a beat on 130 BPM Decks 2 & 3 and 260 BPM Deck 4. */
   assert_aligned(&t[0],&t[1],1,&checked_2x,&worst_2x,"65BPM vs 130BPM Deck2");
   assert_aligned(&t[0],&t[2],1,&checked_2x,&worst_2x,"65BPM vs 130BPM(+5.65%) Deck3");
   assert_aligned(&t[0],&t[3],1,&checked_2x,&worst_2x,"65BPM vs 260BPM(+6.60%) Deck4");
   assert_aligned(&t[1],&t[2],1,&checked_2x,&worst_2x,"130BPM Deck2 vs Deck3");
   assert_aligned(&t[2],&t[3],1,&checked_2x,&worst_2x,"130BPM Deck3 vs 260BPM Deck4");
  }
 }
 assert(checked_2x>250);

 /* 4. 2 DECKS side-swap mode (left side on DECK 3 @ +6.60%, right side on native DECK 2 @ +5.65%): */
 unsigned checked_two=0;int worst_two=0;
 layout_mode=XZ_LAYOUT_TWO;active_native_deck=1;
 {
  memset(&extra_fixture,0,sizeof extra_fixture);
  extra_fixture.route_up=1;extra_fixture.left_on_3=1;extra_fixture.right_on_4=0;
  extra_fixture.master_actual.deck=1;
  setup_native_deck(0,1,0,12000,0);
  setup_native_deck(1,1,1,12305,565);
  setup_extra_deck(0,1,1,12195,660,1);
  setup_extra_deck(1,0,0,0,0,-1);
  for(unsigned step=0;step<16;step++){
   render_synced_frame(75000000ULL+(uint64_t)step*33333ULL,19000ULL,4000ULL,130.0/60.0,200u);
   struct tick_list top_d3=scan_lane_ticks(0u,132u,0);
   struct tick_list bot_d2=scan_lane_ticks(136u,132u,0);
   assert(top_d3.count>=4&&bot_d2.count>=4);
   assert_aligned(&bot_d2,&top_d3,1,&checked_two,&worst_two,"2-DECKS Deck2(+5.65%) vs Deck3(+6.60%)");
  }
 }
 assert(checked_two>100);

 printf("PASS Classic 4-deck & 2-deck wave alignment: 130 BPM mixed-pitch (%u checks, max %d px vs active, %d px all-4), "
        "master/paused isolation (%u checks, max %d px), 2x/half-time (%u checks, max %d px), "
        "2-deck side-swap (%u checks, max %d px)\n",
        checked_130,worst_active_vs_extra,worst_all_four,
        checked_master,worst_master,checked_2x,worst_2x,checked_two,worst_two);
 return 0;
}
