/* SPDX-License-Identifier: MIT */
/* CLASSIC's closed frame takes its model from the refresh worker (ui_runtime.c classic_refresh_step): the thread
   that draws the frame, the stock interface thread on the unit, reads no provider while the worker's model is
   fresh, and refreshes itself as before whenever it is not. The real runtime over the controls fixture. */
#define xz_game_milliseconds fixture_refresh_clock
#define main controls_original_main
#include "test_runtime_controls.c"
#undef main
#undef xz_game_milliseconds
#include <time.h>
static uint32_t test_now=1000;
uint32_t fixture_refresh_clock(void){return __atomic_load_n(&test_now,__ATOMIC_RELAXED);}
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
int xz_read_memory(uint32_t address,void *out,size_t n){
 uint32_t value;
 if(n==4&&address==0x3c6fc7c)value=2;
 else if(n==4&&address==0x1c888d0)value=0x10000;
 else return -1;
 memcpy(out,&value,4);return 0;
}
static uint16_t frame[800*480],rows[536*XZ_WAVE_INLINE_HEIGHT];
int xz_shell_runtime_frame(uint16_t *pixels,size_t stride,const struct xz_shell_runtime_frame_input *in){
 (void)pixels;(void)stride;return fake_shell_running&&in->eligible;
}
/* A provider the gather reads: proves which thread's lock state it runs under. */
static int probe_unlocked;static unsigned unlocked_observations;
int xz_shell_runtime_look(struct xz_ui_modern_look *out){
 if(!out)return 0;
 memset(out,0,sizeof *out);out->known=1;
 if(probe_unlocked){
  assert(pthread_mutex_trylock(&ui_mutex)==0);pthread_mutex_unlock(&ui_mutex);unlocked_observations++;
 }
 return 1;
}
/* Reads only a model refresh makes (ui_refresh_gather, refresh_local, pc_refresh_locked): the players' audio status
   and the PC sources. The key controls' own check of the deck they are bound to, on each paint, is not a refresh. */
static unsigned calls(void){
 return fixture_audio_status_calls[0]+fixture_audio_status_calls[1]+fixture_pc_role_reads;
}
static void present(void){assert(xz_mods_render_v1(frame,800,480,800,NULL));}
static int inline_rows(void){return render_inline(NULL,rows,sizeof rows/sizeof *rows,536,536,XZ_WAVE_INLINE_HEIGHT);}
/* The four-deck band's hand-over (classic_mixer_runtime.c) as the paint and the worker use it: a paint asks, the
   worker draws. */
static int band_asks,band_asked;static unsigned band_drawn;
int xz_classic_mixer_runtime_frame(uint16_t *p,size_t stride,size_t count,int eligible,int theme,uint32_t now,const struct xz_classic_mixer_key keys[2]){
 (void)p;(void)stride;(void)count;(void)eligible;(void)theme;(void)now;(void)keys;
 if(band_asks)__atomic_store_n(&band_asked,1,__ATOMIC_RELEASE);
 return 0;
}
int xz_classic_mixer_runtime_asked(void){return __atomic_load_n(&band_asked,__ATOMIC_ACQUIRE);}
int xz_classic_mixer_runtime_draw(void){
 if(!__atomic_exchange_n(&band_asked,0,__ATOMIC_ACQ_REL))return 0;
 __atomic_add_fetch(&band_drawn,1,__ATOMIC_RELEASE);return 1;
}
static uint32_t cost(unsigned word){return __atomic_load_n(&xz_mods_classic_cost_v1[word],__ATOMIC_RELAXED);}
static void advance(uint32_t ms){__atomic_store_n(&test_now,test_now+ms,__ATOMIC_RELAXED);}
int main(void){
 started=audio_available=key_available=requested_stems=1;settings_readonly=1;model.enabled=XZ_UI_STEM;
 xz_ui_init(&ui);xz_ui_init(&inline_ui);xz_native_touch_init(&touch,&ui,&model,apply,NULL);stock_touch=stock;
 model.ui_interface=XZ_UI_INTERFACE_CLASSIC;model.theme=0;model.stems_overlay=XZ_STEM_LAYOUT_BELOW;
 __atomic_store_n(&inline_requested,XZ_STEM_LAYOUT_BELOW,__ATOMIC_RELEASE);
 fake_shell_running=fake_owns=0;fixture_key_valid[0]=1;
 fixture_keys[0]=(struct xz_key_snapshot){.loaded=1,.original={9,1},.format=XZ_KEY_CLASSIC,.tempo_ratio=1};
 model.key_format=1;
 assert(xz_mods_classic_cost_v1[0]==1&&xz_mods_classic_cost_v1[1]==XZ_CLASSIC_COST_WORDS&&XZ_CLASSIC_COST_WORDS>=7);

 /* No worker (this build, or a runtime whose worker did not start): every closed frame refreshes itself, as before. */
 assert(!classic_refresh_running&&!xz_worker_create);
 classic_refresh_start();assert(!classic_refresh_running&&!classic_refresh_created);
 unsigned before=calls();uint32_t own=cost(XZ_CLASSIC_COST_FRAME);
 present();assert(calls()>before&&cost(XZ_CLASSIC_COST_FRAME)==own+1&&!cost(XZ_CLASSIC_COST_SERVED));
 assert(!strcmp(key_strip[0].original,"Am"));
 before=calls();assert(inline_rows()&&calls()>before);
 assert(!__atomic_load_n(&classic_refresh_want_ms,__ATOMIC_ACQUIRE)); /* nobody to ask */

 /* The worker runs. Its first model is not there yet: the frame refreshes itself and asks. */
 __atomic_store_n(&classic_refresh_running,1,__ATOMIC_RELEASE);
 uint32_t woke=xz_wake_ticket(&classic_refresh_wake);
 advance(60);before=calls();own=cost(XZ_CLASSIC_COST_FRAME);present();
 assert(calls()>before&&cost(XZ_CLASSIC_COST_FRAME)==own+1&&!cost(XZ_CLASSIC_COST_SERVED));
 assert(__atomic_load_n(&classic_refresh_want_ms,__ATOMIC_ACQUIRE)==test_now);
 assert(xz_wake_ticket(&classic_refresh_wake)==woke+1); /* the resting worker is woken once */
 advance(10);present();assert(xz_wake_ticket(&classic_refresh_wake)==woke+1); /* not on every frame */

 /* The worker's step: every provider read happens with the UI lock free, the commit under it. */
 fixture_keys[0].original=(struct xz_music_key){0,1}; /* the track's key changes: Cm */
 probe_unlocked=1;before=calls();unlocked_observations=0;
 assert(classic_refresh_step(fixture_refresh_clock()));
 probe_unlocked=0;
 assert(calls()>before&&unlocked_observations==1);
 assert(cost(XZ_CLASSIC_COST_WORKER)==1&&__atomic_load_n(&classic_refresh_done_ms,__ATOMIC_ACQUIRE)==test_now);
 assert(!strcmp(key_strip[0].original,"Cm")); /* the worker's commit is the model the next frame draws */

 /* Closed frames now read no provider on their own thread: the controls' paint and the stem rows. */
 own=cost(XZ_CLASSIC_COST_FRAME);
 for(int i=0;i<6;i++){
  advance(16);before=calls();present();assert(calls()==before);
  before=calls();assert(inline_rows()&&calls()==before);
 }
 /* Every stem-row frame is served; the controls' paint asks only when its model is due (every paint here, every
    50 ms with fix/smooth-display-rendering's throttle). */
 assert(cost(XZ_CLASSIC_COST_FRAME)==own&&cost(XZ_CLASSIC_COST_SERVED)>=6&&cost(XZ_CLASSIC_COST_SERVED)<=12);
 assert(!strcmp(key_strip[0].original,"Cm"));
 /* Pads and touch still change the model at once: no refresh is needed for them to show. */
 {
  static uint16_t unmuted[sizeof rows/sizeof *rows];memcpy(unmuted,rows,sizeof rows);
  model.deck[0].muted=1u;before=calls();assert(inline_rows()&&calls()==before&&memcmp(unmuted,rows,sizeof rows));
  model.deck[0].muted=0;assert(inline_rows()&&!memcmp(unmuted,rows,sizeof rows));
 }

 /* The rows are drawn when something in them changed, else ten times a second, and copied in between: the pixels a
    fresh drawing has. */
 {
  static uint16_t shown[sizeof rows/sizeof *rows];
  assert(classic_refresh_step(fixture_refresh_clock())&&inline_rows());
  unsigned drawn=inline_rows_drawn,frames=0;
  for(int i=0;i<60;i++){
   advance(33);if(i%3==2)assert(classic_refresh_step(fixture_refresh_clock()));
   memset(rows,0xa5,sizeof rows);assert(inline_rows());frames++;memcpy(shown,rows,sizeof rows);
   assert(xz_ui_inline_render(&inline_ui,&model,rows,sizeof rows/sizeof *rows,536,536,XZ_WAVE_INLINE_HEIGHT));
  }
  drawn=inline_rows_drawn-drawn;
  if(drawn>frames/2){fprintf(stderr,"FAIL the stem rows are drawn again on %u of %u waveform frames with nothing changed\n",drawn,frames);assert(0);}
  assert(drawn>=frames*33/(XZ_INLINE_ROWS_MS+50)); /* and never older than the limit */
  /* A mute, a level, a theme and a loading bar show with the next frame. */
  drawn=inline_rows_drawn;model.deck[1].muted=2u;assert(inline_rows()&&inline_rows_drawn==drawn+1);
  model.deck[1].muted=0;assert(inline_rows()&&inline_rows_drawn==drawn+2);
  model.deck[0].levels[1]*=.5f;assert(inline_rows()&&inline_rows_drawn==drawn+3);
  assert(inline_rows()&&inline_rows_drawn==drawn+3);
  model.deck[0].levels[1]*=2.f;assert(inline_rows()&&inline_rows_drawn==drawn+4);
  model.deck[0].stem_loading=1;for(int i=0;i<4;i++)assert(inline_rows()&&inline_rows_drawn==drawn+5+(unsigned)i);
  model.deck[0].stem_loading=0;assert(inline_rows()&&inline_rows_drawn==drawn+9);assert(inline_rows()&&inline_rows_drawn==drawn+9);
 }
 /* A worker that stopped committing (starved, or kept out of the lock) never leaves a frame with an old model:
    past FRESH the frame refreshes itself again. */
 advance(XZ_CLASSIC_REFRESH_FRESH_MS);
 fixture_keys[0].original=(struct xz_music_key){9,1};
 before=calls();own=cost(XZ_CLASSIC_COST_FRAME);present();
 assert(calls()>before&&cost(XZ_CLASSIC_COST_FRAME)==own+1&&!strcmp(key_strip[0].original,"Am"));
 advance(51);before=calls();assert(inline_rows()&&calls()>before);
 assert(classic_refresh_step(fixture_refresh_clock()));
 advance(16);before=calls();present();assert(calls()==before);

 /* The open panel, the key controls and MODERN keep their own refresh: the worker neither serves nor commits. */
 uint32_t worker=cost(XZ_CLASSIC_COST_WORKER);
 pthread_mutex_lock(&ui_mutex);
 touch.visible=1;assert(!classic_refresh_closed_locked()&&!classic_refresh_served_locked(test_now));touch.visible=0;
 play_key.open=1;assert(!classic_refresh_closed_locked()&&!classic_refresh_served_locked(test_now));play_key.open=0;
 __atomic_store_n(&doom_phase,2,__ATOMIC_RELEASE); /* the VJ or Doom screen has the panel */
 assert(takeover_on_screen()&&!classic_refresh_closed_locked()&&!classic_refresh_served_locked(test_now));
 __atomic_store_n(&doom_phase,0,__ATOMIC_RELEASE);
 assert(classic_refresh_closed_locked()&&classic_refresh_served_locked(test_now));
 pthread_mutex_unlock(&ui_mutex);
 touch.visible=1;before=calls();assert(!classic_refresh_step(fixture_refresh_clock())&&calls()==before);touch.visible=0;
 play_key=(struct xz_play_key){.open=1,.deck=0,.classic_side=-1};
 before=calls();assert(!classic_refresh_step(fixture_refresh_clock())&&calls()==before);
 before=calls();present();assert(calls()>before); /* the open key controls still verify live data on their frame */
 play_key.open=0;
 model.ui_interface=XZ_UI_INTERFACE_MODERN;model.theme=XZ_THEME_FLAGSHIP;fake_shell_running=fake_owns=1;
 before=calls();assert(!classic_refresh_step(fixture_refresh_clock())&&calls()==before);
 model.ui_interface=XZ_UI_INTERFACE_CLASSIC;model.theme=0;fake_shell_running=fake_owns=0;
 /* MODS off draws nothing, so nothing is refreshed. */
 __atomic_store_n(&mods_off,1,__ATOMIC_RELEASE);
 before=calls();assert(!classic_refresh_step(fixture_refresh_clock())&&calls()==before);
 __atomic_store_n(&mods_off,0,__ATOMIC_RELEASE);
 assert(cost(XZ_CLASSIC_COST_WORKER)==worker);
 /* The screen taken during the reads: the gathered model is dropped, never committed over the panel's. */
 {
  uint32_t done=__atomic_load_n(&classic_refresh_done_ms,__ATOMIC_ACQUIRE);
  advance(20);
  pthread_mutex_lock(&ui_mutex);
  struct ui_refresh_cfg cfg=ui_refresh_cfg_locked(test_now,0,1);
  pthread_mutex_unlock(&ui_mutex);
  ui_refresh_gather(&classic_snap,&cfg);
  touch.visible=1;assert(!classic_refresh_step(fixture_refresh_clock()));touch.visible=0;
  assert(__atomic_load_n(&classic_refresh_done_ms,__ATOMIC_ACQUIRE)==done);
 }

 /* A frame stamped 1 ms ahead of the worker's clock never underflows idle_at into a 1 s rest; a resting worker
    is woken even when the frame's own delta is below IDLE (boundary race). */
 assert(!classic_refresh_idle_at(5000u,5001u)&&!classic_refresh_idle_at(5000u,5016u));
 assert(classic_refresh_idle_at(5000u,0u)&&classic_refresh_idle_at(5000u+XZ_CLASSIC_REFRESH_IDLE_MS,5000u));
 {
  uint32_t t=xz_wake_ticket(&classic_refresh_wake);
  __atomic_store_n(&classic_refresh_want_ms,test_now,__ATOMIC_RELEASE);
  __atomic_store_n(&classic_refresh_resting,1,__ATOMIC_RELEASE);
  advance(60);present();
  assert(xz_wake_ticket(&classic_refresh_wake)==t+1&&!__atomic_load_n(&classic_refresh_resting,__ATOMIC_ACQUIRE));
  advance(60);present();
  assert(xz_wake_ticket(&classic_refresh_wake)==t+1); /* woken once, not on every frame */
 }

 /* The worker thread itself: woken by a frame, commits without being stepped, rests when frames stop asking, and
    stop joins it. */
 __atomic_store_n(&classic_refresh_running,0,__ATOMIC_RELEASE);
 __atomic_store_n(&classic_refresh_want_ms,0,__ATOMIC_RELEASE);__atomic_store_n(&classic_refresh_done_ms,0,__ATOMIC_RELEASE);
 __atomic_store_n(&classic_refresh_running,1,__ATOMIC_RELEASE);
 assert(!pthread_create(&classic_refresh_thread,NULL,classic_refresher,NULL));classic_refresh_created=1;
 worker=cost(XZ_CLASSIC_COST_WORKER);
 advance(500);present(); /* asks; the model is not the worker's yet */
 for(int waited=0;waited<4000&&cost(XZ_CLASSIC_COST_WORKER)==worker;waited+=2){struct timespec nap={0,2000000};nanosleep(&nap,NULL);}
 assert(cost(XZ_CLASSIC_COST_WORKER)>worker);
 before=fixture_pc_role_reads;pthread_mutex_lock(&ui_mutex);
 int served=classic_refresh_served_locked(test_now);
 pthread_mutex_unlock(&ui_mutex);assert(served&&fixture_pc_role_reads==before);
 /* A paint that wants the band's next picture wakes the worker for it: forty paints of a 30 Hz screen get forty
    pictures, each long before the next paint, not one at each of the model's refreshes. */
 {
  unsigned drawn=0,late=0;band_asks=1;xz_deck_layout_set(XZ_LAYOUT_FOUR);
  for(int i=0;i<40;i++){
   advance(33);present();
   int waited=0;for(;waited<500&&__atomic_load_n(&band_drawn,__ATOMIC_ACQUIRE)==drawn;waited++){struct timespec nap={0,1000000};nanosleep(&nap,NULL);}
   assert(__atomic_load_n(&band_drawn,__ATOMIC_ACQUIRE)==drawn+1);drawn++;late+=waited>20;
  }
  band_asks=0;xz_deck_layout_set(XZ_LAYOUT_TWO);
  if(late>8){fprintf(stderr,"FAIL %u of 40 paints waited for the worker's next turn: it is not woken for the band\n",late);assert(0);}
 }
 /* No frame for longer than IDLE: the worker stops refreshing. */
 advance(XZ_CLASSIC_REFRESH_IDLE_MS+1);
 {
  /* Three of its periods without a refresh, however loaded the host is. */
  int rested=0;
  for(int tries=0;tries<40&&!rested;tries++){
   worker=cost(XZ_CLASSIC_COST_WORKER);
   struct timespec nap={0,3*(long)XZ_CLASSIC_REFRESH_PERIOD_MS*1000000L};nanosleep(&nap,NULL);
   rested=cost(XZ_CLASSIC_COST_WORKER)==worker;
  }
  assert(rested);
 }
 classic_refresh_stop();
 assert(!classic_refresh_running&&!classic_refresh_created&&!classic_refresh_want_ms&&!classic_refresh_done_ms);
 before=calls();advance(60);present();assert(calls()>before); /* stopped: the frame refreshes itself again */
 started=0;assert(!classic_refresh_step(fixture_refresh_clock()));
 puts("PASS CLASSIC closed frames draw from the worker's model with no model refresh on their own thread; unlocked gather, own refresh when the worker is absent or late, panel/keys/MODERN/off untouched, worker wake, rest and stop");
 return 0;
}
