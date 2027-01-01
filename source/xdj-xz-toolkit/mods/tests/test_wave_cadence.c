#ifdef NDEBUG
#error Cadence acceptance requires active assertions
#endif
#define _GNU_SOURCE
#include <sys/time.h>
#include <time.h>
#include <stdint.h>
static uint64_t fake_us=1000000;
static unsigned wall_calls,mono_calls,present_calls,render_calls;
static int fixture_wall(struct timeval *v,void *z){(void)z;wall_calls++;v->tv_sec=(time_t)(fake_us/1000000);v->tv_usec=(suseconds_t)(fake_us%1000000);return 0;}
static int fixture_mono(clockid_t c,struct timespec *v){(void)c;mono_calls++;v->tv_sec=(time_t)(fake_us/1000000);v->tv_nsec=(long)(fake_us%1000000)*1000;return 0;}
#define gettimeofday fixture_wall
#define XZ_CLOCK_COMPAT_H
#define xz_clock_gettime_compat fixture_mono
#define xz_shell_render fixture_render
/* The runtime draws a frame through xz_shell_render_frame (shell/shell.c, which then calls the real renderer and
   publishes the header and key frames); the frame-level hook counts and checks it there. */
#define xz_shell_render_frame fixture_render_frame
#define xz_deck_layout_get fixture_layout_get
#include "shell_runtime.c"
#undef xz_deck_layout_get
#undef xz_shell_render_frame
int xz_shell_render_frame(struct xz_shell *,const struct xz_shell_model *,uint16_t *,size_t);
int fixture_layout_get(void){return XZ_LAYOUT_FOUR;}
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out,struct xz_extra_analysis_hold *h){memset(h,0,sizeof *h);return xz_extra_decks_snapshot(out);}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *h){(void)out;(void)h;}
#undef xz_shell_render
#include "shell/shell_axis.h"
#include <math.h>
#include <assert.h>
void xz_extra_order_release(struct xz_extra_order *o){assert(!o);}
int xz_shell_render(const struct xz_shell *,const struct xz_shell_model *,uint16_t *,size_t);
enum {STRIDE=804,BEATS=129,COLS=32000};
static uint16_t frame[STRIDE*480],reference[STRIDE*480];
static struct xz_shell_column peaks[4][COLS];
static struct xz_shell_beat beats[4][BEATS];
static struct xz_extra_column producer_peaks[2][COLS];
static struct xz_extra_beat producer_beats[2][BEATS];
static struct xz_extra_decks sample;
static int originals[4]={12000,15000,10000,16000};
static int effective=12000,read_cost[2]={4,4},model_cost=4,snapshot_cost;
static int native_ok=1,native_moving=1,extra_moving=1,route_up=1,unloaded;
static int snapshot_fresh=1,coarse_native;
static int slider_only; /* 1: the stock frame tells where the slider stands (+8.35 %), not the speed SYNC plays */
static unsigned checks,failures,frames,exact_frames;
static int max_source_error,max_lane_offset,max_delta_error;
static const char *output;
static void check(int good,const char *what){checks++;if(!good){if(failures++<12)fprintf(stderr,"RED %s time=%llu effective=%d\n",what,(unsigned long long)fake_us,effective);}}
/* A deck moved by hand: its position (ms) at a time (us), instead of steady play. */
static double (*hand)(double us);
static int hand_manual,hand_extra; /* stock's jog-touch flag; DECK 3/4: 1 held, 2 held with the speed not known yet */
static int source_at(int d,uint32_t at){if(hand)return (int)hand(at*1000.);return (int)(192000000LL/originals[d]+(int64_t)(int32_t)(at-1000)*effective/originals[d]);}
static int rate_at(int d){return (int)(1000000LL*effective/originals[d]);}
static int rgb(unsigned c){return (int)(((c>>8)&0xf800)|((c>>5)&0x7e0)|((c>>3)&31));}
static void attach(struct xz_shell_deck *k,int d){
 k->known|=K(TRACK_BPM)|K(BPM)|K(TEMPO)|K(GRID)|K(WAVE)|K(TOTAL)|K(TITLE);
 k->track_bpm_x100=originals[d];k->bpm_x100=effective;k->tempo_x100=rate_at(d)/100-10000;k->title="CADENCE";
 k->total_ms=COLS;k->grid=beats[d];k->grid_count=BEATS;k->wave=(struct xz_shell_wave){peaks[d],COLS,COLS};
}
static void publish_extra(uint32_t at){
 for(int i=0;i<2;i++){
  int d=i+2;struct xz_extra_deck *k=&sample.deck[i];memset(k,0,sizeof *k);k->loaded=!unloaded;k->playing=extra_moving;
  k->elapsed_ms=source_at(d,at);k->elapsed_at_ms=at;k->total_ms=COLS;k->track_bpm_x100=originals[d];k->bpm_x100=effective;k->tempo_x100=rate_at(d)/100-10000;
  k->known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_PLAYING)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_BPM)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TEMPO)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_GRID)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TITLE);
  snprintf(k->title,sizeof k->title,"CADENCE");k->grid=producer_beats[i];k->grid_count=BEATS;k->wave=(struct xz_extra_wave){producer_peaks[i],COLS,COLS,765};
  k->timeline=(struct xz_extra_timeline){.source_frame=(uint64_t)k->elapsed_ms*48,.source_rate=48000,.at_ms=at,.rate_ppm=extra_moving?rate_at(d):0,.moving=extra_moving,.flags=7,.revision=at,.load_revision=1,.route_epoch=1,.transport_generation=1};
  if(hand){
   double here=hand(at*1000.+500.),before=hand(at*1000.-9500.);
   k->timeline.source_frame=(uint64_t)llround(here*48);k->timeline.rate_ppm=(int32_t)((here-before)*100000.);
   k->held_playing=k->platter_contact=hand_extra!=0;k->playing=!hand_extra;
   if(hand_extra==2){k->timeline.flags=XZ_EXTRA_TIMELINE_MOTION;k->timeline.rate_ppm=0;}
  }
 }
 sample.snapshot_revision++;sample.route_up=route_up;
}
int xz_extra_decks_snapshot(struct xz_extra_decks *out){
 fake_us+=(unsigned)snapshot_cost*1000u;
 if(snapshot_fresh){uint32_t at=(uint32_t)(fake_us/1000u);publish_extra(at-at%20u);}
 *out=sample;return sample.route_up;
}
uint32_t xz_extra_decks_revision(void){return sample.snapshot_revision;}
uint32_t xz_extra_decks_control_revision(void){return sample.control_revision;}
int xz_native_four_mixer_order(void){return 0;}
int xz_native_skin_on_owner_thread(void){return 0;}
void xz_native_skin_request_repaint(void){}
void xz_log(const char *s){(void)s;}
int xz_read_memory(uint32_t a,void *p,size_t n){(void)a;(void)p;(void)n;return -1;}
/* The shell reads stock positions through the timed position clock, which brackets the source read with the
   caller's observation clock. Here the read takes its cost, then the position is sampled at one instant that is
   both ends of the bracket, stamped by the runtime's own clock (which reads fake_us). */
static int platter_observed,platter_state,platter_input[2];
int xz_native_position_clock_read_timed(xz_arcade_memory_read r,void *p,unsigned d,struct xz_arcade_track_clock *c,xz_arcade_observation_clock stamp,void *clock_ctx){
 (void)r;(void)p;fake_us+=(unsigned)read_cost[d]*1000u;memset(c,0,sizeof *c);
 uint32_t at=(uint32_t)(fake_us/1000u);if(coarse_native)at=1000+(at-1000)/66*66;
 c->position_ms=(uint32_t)source_at((int)d,at);c->speed=(float)rate_at((int)d)/1e6f;c->playing=native_moving;c->track=d+1;
 if(platter_observed)c->observed|=XZ_ARCADE_CLOCK_PLATTER;
 c->platter_held=(unsigned)platter_state;
 /* As the stock engine reports it: 44.1 kHz frames (the shell steps its position from these). */
 c->position_frames=(uint32_t)((uint64_t)c->position_ms*441u/10u);
 if(hand){
  /* Stock moves its position once per audio block: 64 frames (rbp main 0x109e0, PlayEngine::update). */
  const double block=64000000./44100.;c->position_frames=(uint32_t)(hand(floor((double)fake_us/block)*block)*44.1);
  c->manual=hand_manual;c->playing=native_moving&&!hand_manual;}
 if(native_ok&&stamp)c->position_observed_begin_us=c->position_observed_end_us=stamp(clock_ctx);
 return native_ok;
}
/* Producer seams only. The complete refresh, clock conversion, smoother,
   scheduling, frame-time selection, and renderer are unchanged own C. */
void xz_shell_model_set_input(struct xz_shell_model_storage *s,int d,const struct xz_shell_deck *i,unsigned kind){(void)s;(void)kind;if(i&&d>=0&&d<2)platter_input[d]=i->platter_held;}
void xz_shell_model_set_wave(struct xz_shell_model_storage *s,int d,const struct xz_shell_column *a,size_t n,uint32_t span,const struct xz_shell_column *b,size_t bn,uint32_t bs){(void)s;(void)d;(void)a;(void)n;(void)span;(void)b;(void)bn;(void)bs;}
void xz_shell_model_set_stems(struct xz_shell_model_storage *s,int d,const struct xz_shell_column *a,size_t n,uint32_t span){(void)s;(void)d;(void)a;(void)n;(void)span;}
void xz_shell_model_set_hot_names(struct xz_shell_model_storage *s,int d,const struct xz_shell_hot_name n[XZ_SHELL_HOT_CUES]){(void)s;(void)d;(void)n;}
void xz_shell_model_set_stems_partial(struct xz_shell_model_storage *s,int d,const struct xz_shell_column *a,const uint8_t *v,size_t n,uint32_t span){(void)s;(void)d;(void)a;(void)v;(void)n;(void)span;}
unsigned xz_shell_model_refresh(struct xz_shell_model *m,struct xz_shell_model_storage *s,xz_shell_read_fn r,uint32_t at){
 (void)s;(void)r;fake_us+=(unsigned)model_cost*1000u;memset(m,0,sizeof *m);m->clock_ms=at;
 for(int d=0;d<2;d++){
  m->deck[d]=(struct xz_shell_deck){.known=K(LOADED)|K(ELAPSED)|K(PLAYING),.loaded=!unloaded,.playing=native_moving&&!hand_manual,.elapsed_ms=source_at(d,at),.elapsed_at_ms=at};attach(&m->deck[d],d);
  if(slider_only)m->deck[d].tempo_x100=835;
 }
 return 0;
}
void xz_shell_model_set_grid(struct xz_shell_model_storage *s,int d,const struct xz_shell_beat *g,uint32_t n){(void)s;(void)d;(void)g;(void)n;}
uint32_t xz_shell_model_caution(const struct xz_shell_model_storage *s){(void)s;return 0;}
int xz_shell_model_fx_raw(const struct xz_shell_model_storage *s,unsigned char out[12]){(void)s;(void)out;return 0;}
uint32_t xz_shell_model_holds(const struct xz_shell_model_storage *s){(void)s;return 0;}
uint32_t xz_shell_model_fx_failures(const struct xz_shell_model_storage *s){(void)s;return 0;}
void xz_shell_model_diagnostics(const struct xz_shell_model_storage *s,uint32_t out[4]){(void)s;memset(out,0,4*sizeof *out);}
static uint64_t panel_us; /* 0: always 8 ms ahead; else the next blank of a panel with this period */
static uint64_t fake_present(void){present_calls++;return panel_us?(fake_us/panel_us+1)*panel_us:fake_us+8000;}
int fixture_render(const struct xz_shell *u,const struct xz_shell_model *m,uint16_t *pixels,size_t stride){
 unsigned before=wall_calls+mono_calls;render_calls++;
 int result=xz_shell_render(u,m,pixels,stride);
 check(wall_calls+mono_calls==before,"no clock syscall from any lane/pixel render");return result;
}
int fixture_render_frame(struct xz_shell *u,const struct xz_shell_model *m,uint16_t *pixels,size_t stride){
 unsigned before=wall_calls+mono_calls;render_calls++;
 int result=xz_shell_render_frame(u,m,pixels,stride);
 check(wall_calls+mono_calls==before,"no clock syscall from any lane/pixel render");return result;
}
static void reset(void){
 memset(&model,0,sizeof model);memset(&sample,0,sizeof sample);memset(position,0,sizeof position);memset(motion,0,sizeof motion);
 hand=NULL;hand_manual=hand_extra=0;memset(native_contact_down,0,sizeof native_contact_down);
 memset(&handoff,0,sizeof handoff);memset(&caution_state,0,sizeof caution_state);memset(&step,0,sizeof step);
 memset(wave_job,0,sizeof wave_job);extra_reset();xz_shell_init(&shell);shell.play_decks=4;shell.zoom=6;
 guards=1u<<G_CLOCK;enabled=interface_modern=1;dirty_flag=1;owns_flag=0;refreshed=0;follow_bits=0;last_drawn_ms=last_refresh_ms=0;
 native_ok=native_moving=extra_moving=route_up=snapshot_fresh=1;unloaded=coarse_native=snapshot_cost=0;fake_us=1000000;next_present=fake_present;
 shown_extra_revision=shown_extra_control=shown_native_input=0;native_input_revision=0;memset(native_input_at,0,sizeof native_input_at);
 period_ms=100;read_cost[0]=4;read_cost[1]=4;model_cost=4;
 memset(peaks,0,sizeof peaks);
 for(int d=0;d<4;d++){
  for(int i=0;i<BEATS;i++)beats[d][i]=(struct xz_shell_beat){(int)(6000000LL*i/originals[d]),(uint8_t)(i%4+1)};
  int peak=beats[d][34].ms;for(int i=peak-4;i<=peak+4;i++)peaks[d][i]=(struct xz_shell_column){255,255,255};
  if(d>=2){memcpy(producer_peaks[d-2],peaks[d],sizeof peaks[d]);for(int i=0;i<BEATS;i++)producer_beats[d-2][i]=(struct xz_extra_beat){beats[d][i].ms,beats[d][i].beat_in_bar,0};}
 }
 publish_extra(1000);
}
static void paint(void){
 if(snapshot_fresh){uint32_t at=(uint32_t)(fake_us/1000u);publish_extra(at-at%20u);}
 for(unsigned i=0;i<sizeof frame/sizeof *frame;i++)frame[i]=0xa55a;
 unsigned prev=present_calls,draws=render_calls;struct xz_shell_runtime_frame_input in={.eligible=1,.theme=XZ_THEME_FLAGSHIP};
 int result=xz_shell_runtime_frame(frame,STRIDE,&in);
 check(result==1,"actual runtime frame is drawn");check(present_calls==prev+1&&render_calls==draws+1,"one frame-global presentation time selected once");
 for(int y=0;y<480;y++)for(int x=800;x<STRIDE;x++)assert(frame[y*STRIDE+x]==0xa55a);
 frames++;
}
static void save(const char *name){
 if(!output)return;char path[1024];snprintf(path,sizeof path,"%s/%s.rgb565",output,name);FILE *f=fopen(path,"wb");assert(f);
 for(int y=0;y<480;y++)assert(fwrite(frame+y*STRIDE,2,800,f)==800);assert(!fclose(f));
}
static int peak_x(const uint16_t *pixels,struct xz_shell_rect r){
 int y=r.y+20+(r.h-20)/2;
 for(int x=110;x<790;x++)if((x<445||x>451)&&pixels[y*STRIDE+x]&&pixels[(y-1)*STRIDE+x]&&pixels[(y+1)*STRIDE+x])return x;
 return -1;
}
static void canvas_check(void){
 struct xz_shell_model expected=model,projected;
 for(int d=0;d<4;d++){
  struct xz_shell_deck *k=&model.deck[d];
  int want=source_at(d,model.clock_ms),got=xz_shell_elapsed_now(&model,d),error=abs(want-got);
  if(error>max_source_error)max_source_error=error;
  check(error<=2,"all native/PCM lanes use source position at the common render instant");
  expected.deck[d]=*k;expected.deck[d].elapsed_ms=want;expected.deck[d].elapsed_at_ms=0;
 }
 unsigned calls=wall_calls+mono_calls;xz_shell_render(&shell,&expected,reference,STRIDE);
 check(calls==wall_calls+mono_calls,"direct full-canvas paths contain no clock calls");
 xz_shell_play_projection(&shell,&model,&projected);
 int exact=1;
 for(int d=0;d<4;d++){
  struct xz_shell_rect r=xz_shell_play_rect(&projected,XZ_SHELL_R_LANE,d);int got=peak_x(frame,r),want=peak_x(reference,r);
  int offset=abs(got-want);if(offset>max_lane_offset)max_lane_offset=offset;
  printf("TRACE effective=%d frame_clock=%u deck=%d source=%d oracle=%d impulse_x=%d oracle_x=%d\n",effective,model.clock_ms,d+1,xz_shell_elapsed_now(&model,d),expected.deck[d].elapsed_ms,got,want);
  check(got>=0&&want>=0&&offset<=1,"actual C impulse offset <=1 pixel from source-time oracle");
  int y=r.y+r.h-1,bad=0;
  for(int x=100;x<796;x++)if(reference[y*STRIDE+x]==rgb(SH_WHITE)){
   int hit=0;for(int n=-1;n<=1;n++)hit|=frame[y*STRIDE+x+n]==rgb(SH_WHITE);bad+=!hit;
  }
  check(!bad,"actual C grid edge <=1 pixel from source-time oracle");
  for(int y0=r.y+20;y0<r.y+r.h;y0++)for(int x=100;x<796;x++)if(frame[y0*STRIDE+x]!=reference[y0*STRIDE+x])exact=0;
 }
 if(exact)exact_frames++;
}
static void temporal_frames(void){
 for(int b=0;b<4;b++){
  effective=(int[]){6000,12000,24000,36000}[b];reset();snapshot_cost=b==3?5:0;
  int last[4]={0},last_want[4]={0};
  for(int i=0;i<18;i++){
   fake_us=1000000+(uint64_t)i*20000;paint();canvas_check();
   for(int d=0;d<4;d++){
    int got=xz_shell_elapsed_now(&model,d),want=source_at(d,model.clock_ms);
    if(i){int off=abs((got-last[d])-(want-last_want[d]));if(off>max_delta_error)max_delta_error=off;check(off<=3,"frame motion delta follows observed source speed");}
    last[d]=got;last_want[d]=want;
   }
   if(i==0&&b==1)save("first-common-frame");
   if(i==8&&b==3)save("fast-motion-frame");
  }
 }
}
/* PLAY on the real panel (61.58 Hz, 16.24 ms): each frame starts shortly after a blank and is shown at the next.
   The refresh then lands every 2 or 3 frames. Whatever the mix, DECK 1/2 must advance by the track time between
   two scan-outs: a forecast that stops short on a 3-frame cycle shows as one short step and one long one. */
static void panel_cadence(void){
 static const unsigned late[]={300,900,2100,300,1500,600,3000};
 for(int jitter=0;jitter<2;jitter++){
  effective=12000;reset();panel_us=16240;read_cost[0]=read_cost[1]=model_cost=1;
  double last[2]={0},worst=0;uint32_t last_clock=0,last_read=0,debug_us=0;unsigned cycles[5]={0},run=0;
  for(unsigned i=0;i<310;i++){
   fake_us=(100+(uint64_t)i)*panel_us+(jitter?late[i%7]:300u);paint();
   if(last_refresh_ms!=last_read){if(i>=30)cycles[run<4?run:4]++;run=0;last_read=last_refresh_ms;}
   run++;
   if(i<30)sec.jitter_us_max=0;
   else if(sec.jitter_us_max>debug_us)debug_us=sec.jitter_us_max;
   for(int d=0;d<2;d++){
    double at=model.deck[d].elapsed_ms+model.deck[d].elapsed_fraction_ms;
    if(i>=30){double off=fabs(at-last[d]-(double)(model.clock_ms-last_clock)*rate_at(d)/1e6);if(off>worst)worst=off;}
    last[d]=at;
   }
   last_clock=model.clock_ms;
  }
  panel_us=0;
  printf("PANEL 61.58Hz late_starts=%d refresh_cycles_2/3/4+=%u/%u/%u worst_step_error_ms=%.2f debug_step_jitter_ms=%.1f\n",jitter,cycles[2],cycles[3],cycles[4],worst,debug_us/1000.);
  check(cycles[2]&&cycles[3],"the refresh beats between 2 and 3 panel frames");
  check(worst<=2.,"DECK 1/2 step stays within 2 ms of the scan-out interval across a 3-frame refresh cycle");
 }
}
/* ---- the jog ----
   Every case plays on the 61.58 Hz panel at 0 % (deck 1 of the pair: 1 ms of track a ms), then the hand acts at
   HAND_US. The lane must show where the track is at the scan-out: no step when the jog takes the deck or gives it
   back, no run past a turn, and exact at rest. */
#define HAND_US 3000000.
static double after(double us){return (us-HAND_US)/1000.;} /* ms since the hand acted */
static double at_play(double us){return 6000+after(us);}
static double hand_nudge(double us){double t=after(us);return at_play(us)+(t<0?0:t<900?.06*t:54);}
static double hand_scratch(double us){double t=after(us);return t<0?at_play(us):6000+100*sin(2*M_PI*t/1000.)*1000./(2*M_PI*100);}
static double hand_hold(double us){double t=after(us);return t<0?at_play(us):6000;}
static double hand_reverse(double us){double t=after(us);return t<0?at_play(us):6000-t;}
static double hand_release(double us){double t=after(us);return t<0?6000:6000+t;}
static double hand_loop(double us){double t=after(us);return t<0?at_play(us):6000+fmod(1.05*t,250.);}
struct jog_result { double step,error,back,rest; };
/* A frame every blank from 1 s before the hand to 1.4 s after. ticks: jog counts every so many ms (0 none). contact
   from/to: the platter is touched (ms since the hand). */
static struct jog_result jog_run(const char *name,double (*path)(double),unsigned ticks,double from,double to,int deck,double watch_from,double watch_to){
 static const unsigned late[]={300,900,2100,300,1500,600,3000};
 struct jog_result r={0};double last=0,last_want=0,next=0;int have=0,touched=0;
 reset();hand=path;panel_us=16240;read_cost[0]=read_cost[1]=model_cost=1;effective=12000;
 for(unsigned i=0;;i++){
  uint64_t blank=(123+(uint64_t)i)*panel_us;double t=after((double)blank);if(t>1400)break;
  fake_us=blank+late[i%7];
  int touch=t>=from&&t<to;hand_manual=touch;hand_extra=touch?(t<from+40?2:1):0;
  if(touch!=touched){for(int d=0;d<2;d++)xz_shell_runtime_native_contact(d,(uint32_t)(fake_us/1000u),touch);touched=touch;}
  if(ticks&&t>=next&&t<900){for(int d=0;d<2;d++)xz_shell_runtime_native_input(d,(uint32_t)(fake_us/1000u));next+=ticks;}
  paint();
  double got=xz_shell_elapsed_precise(&model,deck),want=path((double)model.clock_ms*1000.);
  if(have&&t>=watch_from&&t<watch_to){
   double step=fabs(got-last-(want-last_want)),error=fabs(got-want);
   if(fabs(want-last_want)>100||step>200)step=0; /* the loop's own jump */
   if(step>r.step)r.step=step;
   if(error>r.error&&error<200)r.error=error;
   if(last-got>r.back)r.back=last-got;
   r.rest=error;
  }
  last=got;last_want=want;have=1;
 }
 panel_us=0;
 printf("JOG %-8s deck=%d worst_step_error_ms=%.1f worst_position_error_ms=%.1f largest_step_back_ms=%.1f last_error_ms=%.2f\n",name,deck+1,r.step,r.error,r.back,r.rest);
 return r;
}
static void jog_motion(void){
 for(int deck=0;deck<4;deck+=2){
  struct jog_result r;
  if(!deck){
   /* Counts 150 ms apart: the input window (120 ms) closes between them, so the jog takes and gives back the deck
      again and again. */
   r=jog_run("nudge",hand_nudge,150,1e9,1e9,deck,-200,1390);
   check(r.step<=2.5&&r.error<=4,"NUDGE: the lane keeps moving evenly each time the jog takes and gives back the deck");
   r=jog_run("loop",hand_loop,30,1e9,1e9,deck,60,890);
   check(r.step<=16&&r.error<=26,"NUDGE in a loop: the speed survives the loop's jump");
  }
  r=jog_run("scratch",hand_scratch,0,0,1000,deck,120,990);
  check(r.error<=12,"SCRATCH: the lane shows where the hand has the track, not a frame and a half behind");
  check(r.step<=4,"SCRATCH: even steps through both turns");
  r=jog_run("hold",hand_hold,0,0,1e9,deck,-200,1390);
  check(r.back<=8,"HOLD: the forecast is taken back over several frames, not in one");
  check(r.rest<=.6,"HOLD: at rest the lane is exact");
  r=jog_run("reverse",hand_reverse,0,0,1e9,deck,150,1390);
  check(r.error<=3&&r.step<=2.5,"REVERSE: the lane runs backwards at the scan-out position");
  r=jog_run("release",hand_release,0,-500,0,deck,-100,1390);
  check(r.back<=.5,"RELEASE: the lane never steps back");
  check(r.step<=18&&r.rest<=2.5,"RELEASE: play is picked up without a jump");
 }
}
static void boundaries(void){
 effective=12000;reset();snapshot_cost=24;paint();
 check(sh_has(&model.deck[2],XZ_SHELL_F_PLAYBACK_RATE),"snapshot published during copy is aged against clocks sampled after copy");
 check(abs(xz_shell_elapsed_now(&model,2)-source_at(2,model.clock_ms))<=1,"post-copy clock pairing preserves new anchor");
 reset();route_up=0;paint();check(sh_deck_count(&model)==2,"route off retains native-only view");
 reset();native_moving=0;paint();int native=xz_shell_elapsed_now(&model,0);model.clock_ms+=30;check(xz_shell_elapsed_now(&model,0)==native,"paused native does not extrapolate");
 reset();extra_moving=0;paint();int extra_pos=xz_shell_elapsed_now(&model,2);model.clock_ms+=30;check(xz_shell_elapsed_now(&model,2)==extra_pos,"paused PCM does not extrapolate");
 reset();wave_job[0].request.track_id=1164;wave_job[0].request.device_kind=3;
 wave_job[0].request.media.generation=usb[1].generation;paint();
 check((model.deck[0].known&K(WAVE))&&model.deck[0].wave.columns,"transient loaded-record read keeps a confirmed waveform");
 reset();wave_job[0].request.track_id=1164;wave_job[0].request.device_kind=3;
 wave_job[0].request.media.generation=usb[1].generation-1;paint();
 check(!(model.deck[0].known&K(WAVE)),"USB generation change invalidates waveform even during unknown loaded read");
 reset();unloaded=1;paint();check(!model.deck[0].loaded&&!model.deck[2].loaded,"LOAD/unloaded never projects old displayed audio");
 reset();native_ok=0;paint();check(!engine[0].ok&&model.deck[0].elapsed_ms>=0,"native-reader failure retains honest model fallback");
 reset();native_moving=0;paint();check((xz_shrt_moving_decks(&model)&12)==12,"extra-only motion keeps live cadence");
 reset();extra_moving=0;paint();check((xz_shrt_moving_decks(&model)&3)==3,"native-only motion keeps live cadence");
 reset();snapshot_fresh=0;publish_extra(1100);fake_us=1020000;extra_refresh_locked(1000);
 check(!model.deck[2].elapsed_at_ms&&!sh_has(&model.deck[2],XZ_SHELL_F_PLAYBACK_RATE),"future producer anchor holds without guessed phase");
 reset();snapshot_fresh=0;publish_extra(1000);fake_us=1300000;extra_refresh_locked(1200);
 check(!model.deck[2].elapsed_at_ms&&!sh_has(&model.deck[2],XZ_SHELL_F_PLAYBACK_RATE),"stale producer anchor holds without nominal-rate fallback");
 reset();snapshot_fresh=0;publish_extra(0xfffffff0u);fake_us=((uint64_t)UINT32_MAX+17)*1000;extra_refresh_locked(0xfffffff0u);model.clock_ms=32;
 /* A DECK 3/4 timeline is projected to the model's monotonic now and anchored at the model clock (map_deck), so a
    valid observation keeps its rate, an anchor and its true age: 0xfffffff0 seen at 16 after the wrap is 32 ms old,
    not a future or stale anchor (the two holds above). */
 {double expect=source_at(2,0xfffffff0u)+32.*rate_at(2)/1e6,got=model.deck[2].elapsed_ms+model.deck[2].elapsed_fraction_ms;
  check(sh_has(&model.deck[2],XZ_SHELL_F_PLAYBACK_RATE)&&model.deck[2].elapsed_at_ms&&model.deck[2].playback_projection_age_ms==32&&
        got>expect-1&&got<expect+1,"clock-domain conversion preserves a valid wrapped observation");}
 /* Renderer boundary behavior is unchanged by the runtime-only fix: a fresh anchor (no projection age, no fraction). */
 struct xz_shell_deck *k=&model.deck[2];k->elapsed_ms=1990;k->elapsed_fraction_ms=0;k->playback_projection_age_ms=0;k->elapsed_at_ms=1000;k->playback_rate_ppm=1000000;k->moving=1;k->known|=K(MOTION)|K(PLAYBACK_RATE)|K(LOOP);k->loop=(struct xz_shell_loop){1,1,1,1000,2000};model.clock_ms=1040;
 check(xz_shell_elapsed_now(&model,2)==1030,"real source loop wraps without phase snapping");
 k->elapsed_at_ms=1050;check(xz_shell_elapsed_now(&model,2)==1990,"future render clock holds");
 k->elapsed_at_ms=1000;model.clock_ms=9000;check(xz_shell_elapsed_now(&model,2)==1040,"stale render anchor stops at existing50ms bound");
 k->elapsed_ms=1500;k->elapsed_at_ms=9000;check(xz_shell_elapsed_now(&model,2)==1500,"discontinuity takes the new source coordinate immediately");
}
static void coarse_attribution(void){
 struct xz_shrt_position good={0},unstamped={0};unsigned good_follow=0,bad_follow=0;
 for(uint32_t t=1000;t<1400;t+=16){
  uint32_t observed=1000+(t-1000)/66*66;int32_t ms;uint32_t at;
  good_follow+=(unsigned)xz_shrt_position_step(&good,1,8000+(int32_t)(observed-1000),observed,1000000,1,&ms,&at);
  bad_follow+=(unsigned)xz_shrt_position_step(&unstamped,1,8000+(int32_t)(observed-1000),t,1000000,1,&ms,&at);
 }
 check(!good_follow&&bad_follow>0,"coarse updates with true anchors pass; re-stamped held native values remain attribution gap");
 printf("ATTRIBUTION coarse66ms true_anchor_follow=%u poll_stamp_follow=%u native_producer_anchor_unavailable=1\n",good_follow,bad_follow);
}
/* SYNC far from the slider, as on a unit on 2027-01-01 (123 BPM track under a 174 BPM master, slider at +8.35 %): DECK
   1/2 are drawn as with a frame that tells the played speed, also in a frame whose clock read failed, and a paused
   deck too. Only where the clock was never read does the frame's tempo decide. */
static void sync_far_from_slider(void){
 static uint16_t good[STRIDE*480];
 effective=17410;
 for(int paused=0;paused<2;paused++){
  for(int far=0;far<2;far++){
   reset();slider_only=far;native_moving=!paused;
   for(int i=0;i<4;i++){fake_us=1000000+(uint64_t)i*20000;paint();}
   struct xz_shell_model view;xz_shell_play_projection(&shell,&model,&view);
   if(!far){memcpy(good,frame,sizeof good);continue;}
   for(int d=0;d<2;d++){
    struct xz_shell_rect l=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,d);int bad=0;
    for(int y=l.y;y<l.y+l.h;y++)for(int x=l.x;x<l.x+l.w;x++)bad+=frame[y*STRIDE+x]!=good[y*STRIDE+x];
    check(!bad,"a DECK 1/2 that SYNC holds far from its slider has the lane of its played speed");
    check(sh_axis(96,&model.deck[d]).rate==(uint32_t)((rate_at(d)+50)/100),"the lane scale is the played speed");
   }
   native_ok=0;fake_us+=20000;paint();
   for(int d=0;d<2;d++)check(sh_axis(96,&model.deck[d]).rate==(uint32_t)((rate_at(d)+50)/100),"a missed clock read does not change the lane scale");
   unloaded=1;fake_us+=20000;last_refresh_ms=0;paint();unloaded=0;fake_us+=20000;last_refresh_ms=0;paint();
   for(int d=0;d<2;d++)check(sh_axis(96,&model.deck[d]).rate==10835u,"the next track does not take over the speed of the last");
  }
 }
 slider_only=0;
}
int main(int argc,char **argv){
 if(argc>2&&!strcmp(argv[2],"retention")){
  struct xz_shell_runtime_frame_input in={0};
  reset();wave_job[0].request.track_id=1164;wave_job[0].request.device_kind=3;
  wave_job[0].request.media.generation=usb[1].generation;refresh_locked(1000,&in);
  check((model.deck[0].known&K(WAVE))&&model.deck[0].wave.columns,"transient loaded-record read keeps a confirmed waveform");
  check(wave_job[0].request.track_id==1164,"transient read retains confirmed identity");
  reset();wave_job[0].request.track_id=1164;wave_job[0].request.device_kind=3;
  wave_job[0].request.media.generation=usb[1].generation-1;refresh_locked(1000,&in);
  check(!(model.deck[0].known&K(WAVE)),"USB replacement invalidates cached waveform immediately");
  /* The platter hold NEEDLE LOCK asks about reaches the model only with its evidence. */
  for(int seen=0;seen<2;seen++)for(int held=0;held<2;held++){
   reset();platter_observed=seen;platter_state=held;platter_input[0]=platter_input[1]=-1;refresh_locked(1000,&in);
   check(platter_input[0]==(seen&&held)&&platter_input[1]==(seen&&held),"platter hold reaches both stock decks' model input");
  }
  platter_observed=platter_state=0;
  printf("%s waveform retention checks=%u failures=%u\n",failures?"RED":"PASS",checks,failures);return !!failures;
 }

 if(argc>1)output=argv[1];temporal_frames();panel_cadence();jog_motion();boundaries();coarse_attribution();sync_far_from_slider();
 printf("%s cadence checks=%u failures=%u frames=%u exact_lane_frames=%u max_source_error_ms=%d max_impulse_offset_px=%d max_motion_delta_error_ms=%d\n",failures?"RED":"PASS",checks,failures,frames,exact_frames,max_source_error,max_lane_offset,max_delta_error);
 return !!failures;
}
