/* SPDX-License-Identifier: MIT */
/* The key master a model refresh reads (ui_runtime.c ui_refresh_gather) while stock's sync pass keeps publishing:
   an observation stamped after the refresh began is aged against the clock read after its copy, not against the
   refresh's start, where its unsigned age was 49 days. The real runtime over the controls fixture. On the unit that
   took MASTER off the CLASSIC key readout for a refresh and made stock redraw its whole screen twice, every second
   or two. The refreshes that still miss a healthy master (a late or unreadable observation, a torn key read) show the
   last confirmed one for a bounded time, and the play screen, where no browse list shows, never asks for the redraw. */
#define xz_game_milliseconds fixture_refresh_clock
#define main controls_original_main
#include "test_runtime_controls.c"
#undef main
#undef xz_game_milliseconds
static uint32_t test_now=1000;
uint32_t fixture_refresh_clock(void){return __atomic_load_n(&test_now,__ATOMIC_RELAXED);}
static void advance(uint32_t ms){__atomic_store_n(&test_now,test_now+ms,__ATOMIC_RELAXED);}
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
int xz_read_memory(uint32_t address,void *out,size_t n){
 uint32_t value;
 if(n==4&&address==0x3c6fc7c)value=2;
 else if(n==4&&address==0x1c888d0)value=0x10000;
 else return -1;
 memcpy(out,&value,4);return 0;
}
static uint16_t frame[800*480];
int xz_shell_runtime_frame(uint16_t *pixels,size_t stride,const struct xz_shell_runtime_frame_input *in){
 (void)pixels;(void)stride;return fake_shell_running&&in->eligible;
}
int xz_shell_runtime_look(struct xz_ui_modern_look *out){if(!out)return 0;memset(out,0,sizeof *out);out->known=1;return 1;}
/* Stock's sync pass (sync_link_runtime.c hook_sync_mgr_sync) stamps an observation each time it runs, on its own
   real-time thread. publish_gap: how long the refresh had been reading its providers when the newest one was
   stamped, so the copy below is that much newer than the refresh's own start. stale: how old the newest one is. */
static int master_deck=0,unreadable;static uint32_t publish_gap,stale;static unsigned observations;
int xz_sync_link_runtime_master_observe(struct xz_master_observation *m){
 observations++;
 if(publish_gap)advance(publish_gap);
 /* Every copy met a publication, or a pass was invalidated: the control token alone, without a revision. */
 if(unreadable){*m=(struct xz_master_observation){.deck=XZ_MASTER_UNKNOWN,.operator_epoch=1};return 1;}
 *m=(struct xz_master_observation){.deck=master_deck,.revision=1,.operator_epoch=1,.observed_ms=test_now-stale};
 return 1;
}
static uint32_t cost(unsigned word){return __atomic_load_n(&xz_mods_classic_cost_v1[word],__ATOMIC_RELAXED);}
static void present(void){assert(xz_mods_render_v1(frame,800,480,800,NULL));}
/* What the stock interface thread does with the refresh's result on its next event: the real decision of
   native_skin_runtime.c event_hook (browse_redraw_due), 1 when it redraws the whole stock screen. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Waddress" /* both weak functions are linked here */
#include "browse_redraw_source.inc"
#pragma GCC diagnostic pop
static int stock_repaints(void){return browse_redraw_due();}
static int step(uint32_t ms){advance(ms);return classic_refresh_step(fixture_refresh_clock());}
static int master_shown(void){return key_strip[0].sync_master&&model.deck[0].key_master;}
int main(void){
 started=audio_available=key_available=requested_stems=1;settings_readonly=1;model.enabled=XZ_UI_STEM;
 xz_ui_init(&ui);xz_ui_init(&inline_ui);xz_native_touch_init(&touch,&ui,&model,apply,NULL);stock_touch=stock;
 model.ui_interface=XZ_UI_INTERFACE_CLASSIC;model.theme=0;model.key_feedback=1;model.key_format=1;
 fake_shell_running=fake_owns=0;fixture_key_valid[0]=1;
 fixture_keys[0]=(struct xz_key_snapshot){.loaded=1,.epoch=7,.original={9,1},.format=XZ_KEY_CLASSIC,.tempo_ratio=1};
 __atomic_store_n(&classic_refresh_running,1,__ATOMIC_RELEASE); /* the worker, stepped by hand */

 native_play=0; /* a browse screen: the list's key colours follow the master */
 /* A healthy master: deck 1, published as the refresh copies it. */
 assert(classic_refresh_step(fixture_refresh_clock())&&observations==1);
 assert(key_strip[0].valid&&key_strip[0].sync_master&&!key_strip[1].sync_master&&model.deck[0].key_master);
 assert(stock_repaints()&&!stock_repaints()); /* the master's first appearance redraws the browse colours once */
 uint32_t changes=cost(XZ_CLASSIC_COST_MASTER);

 /* The worker read its clock, was kept off its core while stock's sync pass ran again, and then copied the
    observation: stamped 1, 3 and 40 ms after the refresh began. MASTER stays and stock is asked for nothing. */
 static const uint32_t gaps[]={1,3,40,XZ_MASTER_MAX_AGE_MS};
 for(unsigned i=0;i<sizeof gaps/sizeof *gaps;i++){
  advance(50);publish_gap=gaps[i];
  uint32_t began=fixture_refresh_clock();
  assert(classic_refresh_step(began)&&fixture_refresh_clock()==began+gaps[i]);
  publish_gap=0;
  assert(key_strip[0].sync_master&&model.deck[0].key_master);
  assert(!stock_repaints()&&cost(XZ_CLASSIC_COST_MASTER)==changes);
  present();assert(key_strip[0].sync_master);
 }
 /* The same on a frame that refreshes itself (no worker's model: MODERN's owner and a late worker use this path). */
 __atomic_store_n(&classic_refresh_running,0,__ATOMIC_RELEASE);
 advance(50);publish_gap=2;unsigned before=observations;
 pthread_mutex_lock(&ui_mutex);refresh();pthread_mutex_unlock(&ui_mutex);
 publish_gap=0;
 assert(observations>before&&key_strip[0].sync_master&&!stock_repaints()&&cost(XZ_CLASSIC_COST_MASTER)==changes);
 __atomic_store_n(&classic_refresh_running,1,__ATOMIC_RELEASE);

 /* The limit still holds: an observation is current up to XZ_MASTER_MAX_AGE_MS and unconfirmed past it. */
 uint32_t held=cost(XZ_CLASSIC_COST_HELD);
 stale=XZ_MASTER_MAX_AGE_MS;assert(step(50)&&master_shown()&&!stock_repaints()&&cost(XZ_CLASSIC_COST_HELD)==held);
 /* One refresh that cannot tell keeps the last confirmed master: stock's sync pass was late, its publication was not
    readable, or the master deck's key read tore. No loss, no redraw on the browse screen either. */
 stale=XZ_MASTER_MAX_AGE_MS+1;assert(step(50)&&master_shown()&&!stock_repaints());stale=0;
 assert(step(50)&&master_shown()&&!stock_repaints());
 unreadable=1;assert(step(50)&&master_shown()&&!stock_repaints());unreadable=0;
 assert(step(50)&&master_shown()&&!stock_repaints());
 fixture_key_valid[0]=0;assert(step(50)&&master_shown()&&!key_strip[0].valid&&!stock_repaints());fixture_key_valid[0]=1;
 assert(step(50)&&master_shown()&&!stock_repaints());
 assert(cost(XZ_CLASSIC_COST_MASTER)==changes&&cost(XZ_CLASSIC_COST_HELD)==held+3);
 /* KEY SYNC's own check is not held: an unconfirmed master is still no target for an action. */
 stale=XZ_MASTER_MAX_AGE_MS+1;assert(step(50)&&master_shown());
 pthread_mutex_lock(&ui_mutex);assert(key_master().deck==XZ_MASTER_UNKNOWN);pthread_mutex_unlock(&ui_mutex);
 stale=0;assert(step(50)&&master_shown());
 /* Refreshes before the clock wraps and after it: the hold's age is unsigned time since the last confirmation. */
 uint32_t back=test_now;__atomic_store_n(&test_now,UINT32_MAX-20u,__ATOMIC_RELAXED);assert(step(0)&&master_shown());
 unreadable=1;assert(step(50)&&master_shown()&&!stock_repaints());unreadable=0;
 __atomic_store_n(&test_now,back,__ATOMIC_RELAXED);assert(step(0)&&master_shown()&&!stock_repaints());
 /* The hold is bounded from the last confirmation, not from the last held refresh. */
 stale=100000;held=cost(XZ_CLASSIC_COST_HELD);
 for(uint32_t t=50;t<XZ_KEY_MASTER_HOLD_MS;t+=50)assert(step(50)&&master_shown()&&!stock_repaints());
 assert(cost(XZ_CLASSIC_COST_HELD)==held+XZ_KEY_MASTER_HOLD_MS/50-1);
 assert(step(50)&&!key_strip[0].sync_master&&!model.deck[0].key_master);
 assert(stock_repaints()&&cost(XZ_CLASSIC_COST_MASTER)==changes+1); /* a real loss is counted and redraws once */
 assert(step(50)&&!key_strip[0].sync_master&&!stock_repaints());
 stale=0;assert(step(50)&&master_shown()&&stock_repaints()&&cost(XZ_CLASSIC_COST_MASTER)==changes+2);
 /* A pass that says there is no master, or an external one, is an answer: nothing is held. */
 static const int answers[]={XZ_MASTER_NONE,XZ_MASTER_EXTERNAL};
 for(unsigned i=0;i<2;i++){
  master_deck=answers[i];assert(step(50)&&!key_strip[0].sync_master&&!model.deck[0].key_master&&stock_repaints());
  unreadable=1;assert(step(50)&&!key_strip[0].sync_master&&!stock_repaints());unreadable=0; /* nor afterwards */
  master_deck=0;assert(step(50)&&master_shown()&&stock_repaints());
 }
 changes+=4;

 /* The play screen shows no browse list: a real loss, its return and a new key ask stock for nothing, so its MASTER
    badge is not redrawn. Back on a browse screen nothing is owed: the list was drawn there from the current colours. */
 native_play=1;uint32_t skipped=cost(XZ_CLASSIC_COST_SKIPPED);
 master_deck=XZ_MASTER_NONE;assert(step(50)&&!key_strip[0].sync_master&&!stock_repaints());
 master_deck=0;assert(step(50)&&master_shown()&&!stock_repaints());
 fixture_keys[0].original.root=2;assert(step(50)&&master_shown()&&!stock_repaints());
 fixture_keys[0].original.root=9;assert(step(50)&&master_shown()&&!stock_repaints());
 assert(cost(XZ_CLASSIC_COST_SKIPPED)==skipped+4);changes+=2;
 native_play=0;assert(!stock_repaints());
 /* A change of master deck is not a gain or a loss. */
 advance(50);master_deck=1;fixture_key_valid[1]=1;
 fixture_keys[1]=(struct xz_key_snapshot){.loaded=1,.epoch=9,.original={9,1},.format=XZ_KEY_CLASSIC,.tempo_ratio=1};
 assert(classic_refresh_step(fixture_refresh_clock())&&!key_strip[0].sync_master&&key_strip[1].sync_master);
 assert(cost(XZ_CLASSIC_COST_MASTER)==changes+2);

 /* The redraws the mods ask of stock are counted where they are made. */
 uint32_t redraws=cost(XZ_CLASSIC_COST_REPAINT);
 xz_ui_runtime_stock_repainted();assert(cost(XZ_CLASSIC_COST_REPAINT)==redraws+1);
 assert(xz_mods_classic_cost_v1[0]==1&&xz_mods_classic_cost_v1[1]==XZ_CLASSIC_COST_WORDS&&XZ_CLASSIC_COST_WORDS==11);
 started=0;
 printf("PASS a key master published during a model refresh stays the master: no MASTER loss on the key readout, no whole-screen stock redraw; the %u ms limit and real changes still apply\n",XZ_MASTER_MAX_AGE_MS);
 printf("PASS a refresh that cannot tell keeps the last confirmed master for up to %u ms (late pass, unreadable publication, torn key); an answer applies at once; the play screen asks stock for no redraw\n",XZ_KEY_MASTER_HOLD_MS);
 return 0;
}
