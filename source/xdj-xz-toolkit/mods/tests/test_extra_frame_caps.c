/* DECK 3/4 keep their own capabilities on every frame, not only on the frames that refresh the whole model.

   While DECK 3 or 4 plays, its player publishes a new revision between two model refreshes (XZ_SHRT_REFRESH_MS). Such a
   frame takes only the DECK 3/4 snapshot, and mapping it clears both decks. With caps_off lost, a focused DECK 3 or 4
   took stock's GRID edit for one frame and gave it back on the next refresh: the ZOOM box at the foot of the lowest lane
   changed between "ZOOM" and "ZOOM GRID" many times a second. Here the real runtime draws the real frames. */
#ifdef NDEBUG
#error Extra frame capability tests require active assertions
#endif
#define _GNU_SOURCE
#include <sys/time.h>
#include <time.h>
#include <stdint.h>
static uint64_t fake_us=1000000;
static int fixture_wall(struct timeval *v,void *z){(void)z;v->tv_sec=(time_t)(fake_us/1000000);v->tv_usec=(suseconds_t)(fake_us%1000000);return 0;}
static int fixture_mono(clockid_t c,struct timespec *v){(void)c;v->tv_sec=(time_t)(fake_us/1000000);v->tv_nsec=(long)(fake_us%1000000)*1000;return 0;}
#define gettimeofday fixture_wall
#define XZ_CLOCK_COMPAT_H
#define xz_clock_gettime_compat fixture_mono
#define xz_deck_layout_get fixture_layout_get
#include "shell_runtime.c"
#undef xz_deck_layout_get
#include <assert.h>
enum { STRIDE=800, FRAME_US=16240, FRAMES=60 };
static uint16_t frame[STRIDE*480], first[STRIDE*480];
static struct xz_extra_decks sample;
static int layout=XZ_LAYOUT_FOUR;
int fixture_layout_get(void){return layout;}
int xz_native_four_mixer_order(void){return layout==XZ_LAYOUT_MIXER;}
int xz_native_skin_on_owner_thread(void){return 0;}
void xz_native_skin_request_repaint(void){}
void xz_log(const char *s){(void)s;}
void xz_extra_order_release(struct xz_extra_order *o){assert(!o);}

/* Stock's GRID ADJUST functions as firmware 1.26 has them, so the runtime offers GRID as it does on the unit. */
int xz_read_memory(uint32_t a,void *p,size_t n){
 static const struct { uint32_t at; const unsigned char *code; size_t n; } stock[]={
  {0xf3494u,grid_adjust_code,32},{0xf35c0u,grid_reset_code,32},{0xf36b0u,grid_near_code,32},
  {0xf37fcu,grid_set_code,32},{0xf3cf4u,active_set_code,16},{0x13366cu,grid_mode_set_code,20}};
 for(size_t i=0;i<sizeof stock/sizeof *stock;i++)if(a==stock[i].at&&n==stock[i].n){memcpy(p,stock[i].code,n);return 0;}
 return -1;
}
int xz_native_position_clock_read_timed(xz_arcade_memory_read r,void *p,unsigned d,struct xz_arcade_track_clock *c,xz_arcade_observation_clock stamp,void *ctx){
 (void)r;(void)p;(void)d;(void)stamp;(void)ctx;memset(c,0,sizeof *c);return 0;
}
/* The players: both loaded and playing, a new revision for every frame, as their workers publish. */
static void publish_extra(void){
 uint32_t at=(uint32_t)(fake_us/1000u);
 for(int i=0;i<XZ_EXTRA_DECKS;i++){
  struct xz_extra_deck *k=&sample.deck[i];memset(k,0,sizeof *k);k->loaded=k->playing=1;
  k->elapsed_ms=(int32_t)at;k->elapsed_at_ms=at;k->total_ms=300000;
  k->known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_PLAYING)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL);
 }
 sample.snapshot_revision++;
}
int xz_extra_decks_snapshot(struct xz_extra_decks *out){*out=sample;return sample.route_up;}
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out,struct xz_extra_analysis_hold *h){memset(h,0,sizeof *h);return xz_extra_decks_snapshot(out);}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *h){(void)out;(void)h;}
uint32_t xz_extra_decks_revision(void){return sample.snapshot_revision;}
uint32_t xz_extra_decks_control_revision(void){return sample.control_revision;}
/* The stock decks: loaded, standing still. */
void xz_shell_model_set_input(struct xz_shell_model_storage *s,int d,const struct xz_shell_deck *i,unsigned kind){(void)s;(void)d;(void)i;(void)kind;}
void xz_shell_model_set_wave(struct xz_shell_model_storage *s,int d,const struct xz_shell_column *a,size_t n,uint32_t span,const struct xz_shell_column *b,size_t bn,uint32_t bs){(void)s;(void)d;(void)a;(void)n;(void)span;(void)b;(void)bn;(void)bs;}
void xz_shell_model_set_stems(struct xz_shell_model_storage *s,int d,const struct xz_shell_column *a,size_t n,uint32_t span){(void)s;(void)d;(void)a;(void)n;(void)span;}
void xz_shell_model_set_grid(struct xz_shell_model_storage *s,int d,const struct xz_shell_beat *g,uint32_t n){(void)s;(void)d;(void)g;(void)n;}
void xz_shell_model_set_hot_names(struct xz_shell_model_storage *s,int d,const struct xz_shell_hot_name n[XZ_SHELL_HOT_CUES]){(void)s;(void)d;(void)n;}
void xz_shell_model_set_stems_partial(struct xz_shell_model_storage *s,int d,const struct xz_shell_column *a,const uint8_t *v,size_t n,uint32_t span){(void)s;(void)d;(void)a;(void)v;(void)n;(void)span;}
unsigned xz_shell_model_refresh(struct xz_shell_model *m,struct xz_shell_model_storage *s,xz_shell_read_fn r,uint32_t at){
 (void)s;(void)r;memset(m,0,sizeof *m);m->clock_ms=at;
 for(int d=0;d<2;d++)m->deck[d]=(struct xz_shell_deck){.known=K(LOADED)|K(ELAPSED)|K(PLAYING)|K(TOTAL),.loaded=1,.total_ms=300000,.elapsed_at_ms=at};
 return 0;
}
uint32_t xz_shell_model_caution(const struct xz_shell_model_storage *s){(void)s;return 0;}
int xz_shell_model_fx_raw(const struct xz_shell_model_storage *s,unsigned char out[12]){(void)s;(void)out;return 0;}
uint32_t xz_shell_model_holds(const struct xz_shell_model_storage *s){(void)s;return 0;}
uint32_t xz_shell_model_fx_failures(const struct xz_shell_model_storage *s){(void)s;return 0;}
void xz_shell_model_diagnostics(const struct xz_shell_model_storage *s,uint32_t out[4]){(void)s;memset(out,0,4*sizeof *out);}

static void reset(int view,int focus){
 memset(&model,0,sizeof model);memset(&sample,0,sizeof sample);memset(position,0,sizeof position);memset(motion,0,sizeof motion);
 memset(&handoff,0,sizeof handoff);memset(&caution_state,0,sizeof caution_state);memset(&step,0,sizeof step);
 memset(wave_job,0,sizeof wave_job);extra_reset();xz_shell_init(&shell);shell.play_decks=4;shell.deck=focus;layout=view;
 guards=1u<<G_CLOCK;enabled=interface_modern=1;stock_edits=1;dirty_flag=1;owns_flag=0;refreshed=0;follow_bits=0;
 last_drawn_ms=last_refresh_ms=0;shown_extra_revision=shown_extra_control=0;period_ms=XZ_SHRT_FRAME_IDLE_MS;fake_us=1000000;
 sample.route_up=1;publish_extra();
}
/* Draws one frame; 1 when it refreshed the whole model, 0 when it took only the DECK 3/4 snapshot. */
static int paint(void){
 struct xz_shell_runtime_frame_input in={.eligible=1,.theme=XZ_THEME_FLAGSHIP,.stem_muted_known={1,1}};
 uint32_t before=last_refresh_ms;
 assert(xz_shell_runtime_frame(frame,STRIDE,&in)==1);
 return last_refresh_ms!=before;
}
/* The ZOOM box (shell_play.c zoom_box; these decks have no stem row) in the frame just drawn. */
static struct xz_shell_rect zoom_rect(void){
 struct xz_shell_model view;xz_shell_play_projection(&shell,&model,&view);
 return xz_shell_play_rect(&view,XZ_SHELL_R_ZOOM,0);
}
static int zoom_same(void){
 struct xz_shell_rect r=zoom_rect();
 for(int y=r.y;y<r.y+r.h;y++)if(memcmp(frame+y*STRIDE+r.x,first+y*STRIDE+r.x,(size_t)r.w*sizeof *frame))return 0;
 return 1;
}
int main(void){
 unsigned changed=0,caps_lost=0,partial=0,full=0;
 for(int view=XZ_LAYOUT_FOUR;view<=XZ_LAYOUT_MIXER;view++)for(int focus=0;focus<4;focus++){
  reset(view,focus);
  assert(paint());memcpy(first,frame,sizeof first);
  assert(model.deck_count==4&&(model.capabilities&XZ_SHELL_CAP_GRID)&&(model.capabilities&XZ_SHELL_CAP_STEM_MUTE));
  uint32_t off[4];for(int d=0;d<4;d++)off[d]=model.deck[d].caps_off;
  assert(!(off[0]&XZ_SHELL_CAP_GRID)&&(off[2]&XZ_SHELL_CAP_GRID)&&(off[3]&XZ_SHELL_CAP_GRID));
  for(int i=1;i<FRAMES;i++){
   fake_us+=FRAME_US;publish_extra();
   if(paint())full++;else partial++;
   changed+=!zoom_same();
   for(int d=0;d<4;d++)caps_lost+=model.deck[d].caps_off!=off[d];
  }
 }
 assert(full&&partial); /* both kinds of frame were drawn */
 printf("frames: %u refresh the model, %u take only the DECK 3/4 snapshot; ZOOM box changed on %u, caps_off on %u decks\n",full,partial,changed,caps_lost);fflush(stdout);
 assert(!changed&&"ZOOM_BOX_BLINKS");
 assert(!caps_lost&&"EXTRA_CAPS_LOST");
 puts("PASS the ZOOM box and every deck's capabilities stand still while DECK 3 and DECK 4 play");

 /* A tap on the box between two refreshes: DECK 4 has no GRID edit, so the encoder stays on zoom. */
 reset(XZ_LAYOUT_FOUR,3);assert(paint());
 fake_us+=FRAME_US;publish_extra();assert(!paint());
 {
  struct xz_shell_rect r=zoom_rect();struct xz_shell_action out[XZ_SHELL_ACTIONS];
  struct xz_shell_event e={.kind=XZ_SHELL_TOUCH_DOWN,.x=r.x+r.w/2,.y=r.y+r.h/2};
  (void)xz_shell_input(&shell,&model,&e,out);
  assert(!shell.grid_mode);
 }
 puts("PASS a tap on the ZOOM box between refreshes gives DECK 4 no GRID mode");

 /* The route goes down and comes back between two refreshes: that frame's capabilities fit its deck count. */
 reset(XZ_LAYOUT_FOUR,0);assert(paint());uint32_t four=model.capabilities,off4=model.deck[3].caps_off;
 fake_us+=FRAME_US;sample.route_up=0;publish_extra();assert(!paint());
 assert(model.deck_count==2&&!(model.capabilities&XZ_SHELL_CAP_SEEK)&&!model.deck[3].caps_off);
 fake_us+=FRAME_US;sample.route_up=1;publish_extra();assert(!paint());
 assert(model.deck_count==4&&model.capabilities==four&&model.deck[3].caps_off==off4);
 puts("PASS a route change between refreshes brings its own capabilities with it");
 return 0;
}
