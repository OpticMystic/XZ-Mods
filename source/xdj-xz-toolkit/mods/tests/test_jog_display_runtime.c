/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error Jog display runtime tests require assertions
#endif
#include "../jog_display_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int xz_hook_arm(uint32_t address,const unsigned char expected[8],void *replacement,void **original){
 (void)address;(void)expected;(void)replacement;(void)original;return -1;
}
uint32_t xz_extra_decks_control_revision(void){return 0;}
uint32_t xz_extra_decks_epoch(void){return 3;}

static int sim_mods_off;
int xz_mods_is_off(void){return sim_mods_off;}
static uint64_t sim_now_ms;
static uint32_t sim_ctrl;
static uint16_t sim_seq[2];
static uint8_t sim_next_pkt[2][64];
static void (*assemble_hook)(void *);

static void swap64(uint8_t *out,const uint8_t *in){
 for(unsigned i=0;i<64;i++)out[i]=in[i^3u];
}
static void set16(uint8_t *p,unsigned n){
 p[0]=(uint8_t)n;p[1]=(uint8_t)(n>>8);
}
static unsigned get16(const uint8_t *p){
 return p[0]|((unsigned)p[1]<<8);
}
static uint32_t get32(const uint8_t *p){
 return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}

static void fake_orig_assemble(void *self){
 uint32_t ch=0;memcpy(&ch,(const uint8_t *)self+0x64,4);
 unsigned idx=ch-1u;
 uint8_t *f=(uint8_t *)self+0x104;
 memset(f,0,XZ_JD_FRAME);
 f[0]=0xaa;f[3]=0xff;f[4]=0xff;f[5]=0xff;f[0x4e]=0x40;
 f[0x53]=(uint8_t)(ch<<4);
 set16(f+8,++sim_seq[idx]);
 swap64(f+12,sim_next_pkt[idx]);
 uint32_t crc=xz_jd_crc(f);
 memcpy(f+144,&crc,4);
}
static uint64_t fake_now_ms(void){return sim_now_ms;}
static uint32_t fake_ctrl(void){return sim_ctrl;}

static struct xz_extra_deck make_extra_deck(uint32_t at_ms,uint64_t source_frame,int32_t rate_ppm,int playing){
 struct xz_extra_deck d;memset(&d,0,sizeof d);
 d.loaded=1;d.playing=playing;d.total_ms=180000;d.elapsed_ms=30000;d.elapsed_at_ms=at_ms;
 d.jog_content_epoch=1;
 d.tempo_x100=-250;d.tempo_range=10;d.vinyl=1;d.master_tempo=1;
 d.known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL);
 d.timeline.source_frame=source_frame;
 d.timeline.source_rate=44100;
 d.timeline.at_ms=at_ms;
 d.timeline.route_epoch=3;
 d.timeline.load_revision=7;
 d.timeline.transport_generation=2;
 d.timeline.flags=XZ_EXTRA_TIMELINE_ANCHOR|XZ_EXTRA_TIMELINE_RATE|XZ_EXTRA_TIMELINE_SINK_FRAME|XZ_EXTRA_TIMELINE_MOTION;
 d.timeline.rate_ppm=rate_ppm;
 d.timeline.moving=playing;
 return d;
}

static void bounded_loop_projection(void){
 struct xz_extra_deck d=make_extra_deck(10000,7679998,1000000,0);
 struct xz_jd_snapshot snapshot;
 d.total_ms=7679999;d.timeline.source_rate=1000;
 d.loop.active=1;d.loop.in_ms=100;d.loop.out_ms=101;
 assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&snapshot));
 assert(snapshot.position_ms==100);
 d.timeline.source_rate=44100;d.loop.out_ms=173;
 for(uint64_t frame=4410;frame<441000;frame+=1009){
  d.timeline.source_frame=frame;
  uint64_t remainder=(frame*1000-100*44100)%(73*44100);
  uint32_t expected=100+(uint32_t)((2*remainder+44100)/(2*44100));
  assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&snapshot));
  assert(snapshot.position_ms==expected);
 }
 d.timeline.source_rate=1;d.timeline.source_frame=UINT64_MAX;
 d.loop.out_ms=101;
 puts("CHECK malformed source must not hang loop projection");fflush(stdout);
 assert(!xz_jog_display_snapshot_from_deck(0,&d,10000,&snapshot));
 d.timeline.source_frame=3000000;
 d.loop.in_ms=INT32_MIN;d.loop.out_ms=INT32_MAX;
 assert(!xz_jog_display_snapshot_from_deck(0,&d,10000,&snapshot));
 puts("PASS bounded loop projection, fractional source positions and corrupt-anchor rejection");
}

int main(void){
 bounded_loop_projection();
 {
  struct xz_extra_deck d=make_extra_deck(10000,44100,0,0);
  struct xz_jd_snapshot s;
  strcpy(d.key,"Fm");
  d.bpm_x100=17400;d.track_bpm_x100=13000;
  assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&s)&&s.key_code==0);
  assert(!s.bpm_x100&&!s.track_bpm_x100);
  d.known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_BPM);
  assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&s)&&s.bpm_x100==17400&&s.track_bpm_x100==13000);
  d.bpm_x100=65535;d.track_bpm_x100=65535;
  assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&s)&&!s.bpm_x100&&!s.track_bpm_x100);
  d.known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY);
  assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&s)&&s.key_code==18);
  d.key[0]=0;assert(xz_jog_display_snapshot_from_deck(1,&d,10000,&s)&&s.key_code==0);
  d.remain=1;assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&s)&&s.remain==0);
  d.known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIME_MODE);
  assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&s)&&s.remain==1&&s.position_ms==1000);
  d.remain=0;assert(xz_jog_display_snapshot_from_deck(0,&d,10000,&s)&&s.remain==0);
 }
 sim_now_ms=10000;sim_ctrl=8u|4u; /* AVAILABLE | ROUTE, native sides */
 sim_seq[0]=sim_seq[1]=100;
 struct xz_jog_display_test_ops ops={fake_orig_assemble,fake_now_ms,fake_ctrl};
 xz_jog_display_runtime_test_install(&ops,&assemble_hook);
 assert(assemble_hook);

 unsigned char jog_left[0x200];memset(jog_left,0,sizeof jog_left);
 uint32_t ch1=1;memcpy(jog_left+0x64,&ch1,4);
 uint8_t *frame=jog_left+0x104;

 /* Feed a native wave packet (1/1) and native info packet on Deck 1. */
 memset(sim_next_pkt[0],0,64);
 sim_next_pkt[0][0]=0x10;sim_next_pkt[0][1]=0x2c;sim_next_pkt[0][2]=1;sim_next_pkt[0][4]=1;sim_next_pkt[0][6]=0x55;
 assemble_hook(jog_left);
 assert(xz_jog_display_runtime_state(0)->phase==XZ_JD_NATIVE);

 sim_next_pkt[0][0]=0x10;sim_next_pkt[0][1]=0x21;sim_next_pkt[0][2]=0x08;sim_next_pkt[0][11]=1;
 assemble_hook(jog_left);

 /* Selecting an empty right software deck must never show hidden native Deck 2. */
 assert(xz_jd_select_unavailable(NULL,4)==XZ_JD_BAD_INPUT);
 unsigned char jog_right[0x200]={0};uint32_t ch2=2;memcpy(jog_right+0x64,&ch2,4);
 sim_ctrl|=2u;
 for(unsigned i=0;i<8;i++){
  assemble_hook(jog_right);
  assert((jog_right[0x104+0x53]>>4)==4);
 }
 uint8_t empty_packet[64];swap64(empty_packet,jog_right+0x104+12);
 assert(empty_packet[0]==0x20&&empty_packet[1]==0x21&&empty_packet[0x13]==0);
 assert(xz_jog_display_runtime_state(1)->unavailable);
 sim_ctrl&=~2u;
 for(unsigned i=0;i<20;i++)assemble_hook(jog_right);
 assert(xz_jog_display_runtime_state(1)->phase==XZ_JD_NATIVE);
 assert((jog_right[0x104+0x53]>>4)==2);

 /* Publish Deck 3 state and switch Left side to Deck 3 (ctrl |= 1u). */
 struct xz_extra_deck d3=make_extra_deck(10000,44100*30,1000000,1);
 xz_jog_display_runtime_publish_deck(0,&d3,10000);
 sim_ctrl|=1u;

 /* Next 5 ticks emit EXTRA_CLEAR packets (families 1..5) addressed to physical left (0x10). */
 static const uint8_t exp_clear_cmd[5]={0x2d,0x30,0x3f,0x2c,0x33};
 for(unsigned i=0;i<5;i++){
  uint8_t pkt[64];
  assemble_hook(jog_left);
  swap64(pkt,frame+12);
  assert(pkt[0]==0x10&&pkt[1]==exp_clear_cmd[i]);
  assert((frame[0x53]>>4)==3&&frame[0]==0&&get32(frame+144)==xz_jd_crc(frame));
 }
 /* Tick 6 emits live Deck 3 INFO packet with extrapolated audio timeline position. */
 sim_now_ms=10050; /* 50 ms after anchor at 1.0x -> 30050 ms (0m 30s 50ms) */
 assemble_hook(jog_left);
 uint8_t pkt[64];swap64(pkt,frame+12);
 assert(xz_jog_display_runtime_state(0)->phase==XZ_JD_EXTRA);
 assert(pkt[0]==0x10&&pkt[1]==0x21&&pkt[2]==0x08);
 assert(pkt[11]==0&&pkt[12]==30&&get16(pkt+13)==50);
 assert((int16_t)get16(pkt+0x17)==-250);
 assert(get32(frame+144)==xz_jd_crc(frame));

 /* Stale timeline (> 250 ms without update while playing) clears and marks unavailable. */
 sim_now_ms=10400;
 for(unsigned i=0;i<5;i++)assemble_hook(jog_left);
 assemble_hook(jog_left);
 swap64(pkt,frame+12);
 assert(pkt[0]==0x10&&pkt[1]==0x21&&pkt[0x13]==0&&pkt[0x14]==0);

 /* Switch Left side back to Native Deck 1 (ctrl &= ~1u): 5 native clear packets + replay -> NATIVE. */
 sim_ctrl&=~1u;
 for(unsigned i=0;i<5;i++){
  assemble_hook(jog_left);
  swap64(pkt,frame+12);
  assert(pkt[0]==0x10&&pkt[1]==exp_clear_cmd[i]);
  assert((frame[0x53]>>4)==1&&get32(frame+144)==xz_jd_crc(frame));
 }
 for(unsigned i=0;i<12&&xz_jog_display_runtime_state(0)->phase!=XZ_JD_NATIVE;i++){
  assemble_hook(jog_left);
  assert(get32(frame+144)==xz_jd_crc(frame));
 }
 assert(xz_jog_display_runtime_state(0)->phase==XZ_JD_NATIVE);

 /* Long set >= 128 minutes (3 hours) keeps Deck 3/4 Jog INFO + physical transport LEDs alive instead of blacking out. */
 {
  struct xz_extra_deck long_set=make_extra_deck(10500,(uint64_t)44100*9000,1000000,1);
  long_set.total_ms=180*60000; /* 3h 00m */
  long_set.known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIME_MODE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_CUE);
  long_set.remain=1;long_set.cue_ms=170*60000;
  struct xz_jd_snapshot ls;
  assert(xz_jog_display_snapshot_from_deck(0,&long_set,10500,&ls));
  assert(ls.status_known&&!ls.paused&&ls.vinyl_mode&&ls.length_ms==128u*60000u-1u);
  /* Remaining time 30m 00s encoded cleanly on wire. */
  assert(ls.length_ms-ls.position_ms==30u*60000u);
  sim_now_ms=10500;
  xz_jog_display_runtime_publish_deck(0,&long_set,10500);
  sim_ctrl|=1u;
  for(unsigned i=0;i<6;i++)assemble_hook(jog_left);
  assert(xz_jog_display_runtime_state(0)->phase==XZ_JD_EXTRA&&!xz_jog_display_runtime_state(0)->unavailable);
  assert((frame[0x53]>>4)==3&&(frame[5]&1u)==1u); /* PLAY LED lit on 3-hour set! */
  /* Activating MODS OFF while Left side is on Deck 3 restores Native Deck 1 Jog LCD & hardware LEDs. */
  sim_mods_off=1;
  for(unsigned i=0;i<5;i++){
   assemble_hook(jog_left);
   assert((frame[0x53]>>4)==1&&!(frame[2]&0xc0u));
  }
  for(unsigned i=0;i<12&&xz_jog_display_runtime_state(0)->phase!=XZ_JD_NATIVE;i++)assemble_hook(jog_left);
  assert(xz_jog_display_runtime_state(0)->phase==XZ_JD_NATIVE&&(frame[0x53]>>4)==1);
  sim_mods_off=0;sim_ctrl&=~1u;
 }
 puts("PASS runtime Jog LCD bridge: bounded Deck 3/4 timeline projection, >=128m long sets, MODS OFF native restoration, EXTRA_CLEAR/EXTRA, stale guard, and NATIVE_CLEAR/REPLAY restoration");
 return 0;
}
