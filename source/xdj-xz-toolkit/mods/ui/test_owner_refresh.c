#define xz_game_milliseconds fixture_refresh_clock
#define main controls_original_main
#include "test_runtime_controls.c"
#undef main
#undef xz_game_milliseconds
static uint32_t test_now=1000;
uint32_t fixture_refresh_clock(void){return test_now;}
extern void xz_ui_runtime_owner_tick(void) __attribute__((weak));
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
int xz_read_memory(uint32_t address,void *out,size_t n){
 uint32_t value;
 if(n==4&&address==0x3c6fc7c)value=2;
 else if(n==4&&address==0x1c888d0)value=0x10000;
 else return -1;
 memcpy(out,&value,4);return 0;
}
static uint16_t frame[800*480];
static struct xz_shell_runtime_frame_input shown;
int xz_shell_runtime_frame(uint16_t *pixels,size_t stride,const struct xz_shell_runtime_frame_input *in){
 (void)pixels;(void)stride;shown=*in;return fake_shell_running&&in->eligible;
}
static int probe_unlocked_in_owner_tick, lock_for_handoff_in_owner_tick, unlocked_observations, pad_live_observations;
int xz_shell_runtime_look(struct xz_ui_modern_look *out){
 if(!out)return 0;
 memset(out,0,sizeof *out);
 out->known=1;out->wave_color=XZ_UI_WAVE_3BAND;
 if(probe_unlocked_in_owner_tick){
  /* Prove owner_tick runs external providers with ui_mutex UNLOCKED, so the LED hook and
     display presenter never stall behind provider reads or syscalls. */
  assert(pthread_mutex_trylock(&ui_mutex)==0);
  pthread_mutex_unlock(&ui_mutex);
  unlocked_observations++;
  unsigned rgb=0;int lit=0;
  uint32_t busy_before=xz_mods_ui_lock_proof_v1.pad_busy_cached+xz_mods_ui_lock_proof_v1.pad_busy_stock;
  (void)xz_ui_runtime_pad_color(0,0,&rgb,&lit);
  assert(xz_mods_ui_lock_proof_v1.pad_busy_cached+xz_mods_ui_lock_proof_v1.pad_busy_stock==busy_before);
  pad_live_observations++;
 }
 if(lock_for_handoff_in_owner_tick){
  /* Simulate presenter holding ui_mutex at end of gather so owner_tick hands off instead of dropping. */
  assert(pthread_mutex_trylock(&ui_mutex)==0);
 }
 return 1;
}
static unsigned calls(void){return fixture_audio_status_calls[0]+fixture_audio_status_calls[1]+fixture_key_snapshot_calls[0]+fixture_key_snapshot_calls[1];}
static void tick(void){void (*volatile fn)(void)=xz_ui_runtime_owner_tick;if(fn)fn();}
static void present(void){assert(xz_mods_render_v1(frame,800,480,800,NULL));}
int main(void){
 started=audio_available=key_available=requested_stems=1;settings_readonly=1;model.enabled=XZ_UI_STEM;
 xz_ui_init(&ui);xz_ui_init(&inline_ui);xz_native_touch_init(&touch,&ui,&model,apply,NULL);stock_touch=stock;
 model.ui_interface=XZ_UI_INTERFACE_MODERN;model.theme=XZ_THEME_FLAGSHIP;
 fake_shell_running=fake_owns=1;fixture_key_valid[0]=1;
 fixture_keys[0]=(struct xz_key_snapshot){.loaded=1,.original={9,1},.format=XZ_KEY_CLASSIC,.tempo_ratio=1};
 model.key_feedback=0;model.key_format=1;
 /* No event hook yet: preserve initialization refresh. */
 unsigned before=calls();present();assert(calls()>before);assert(!strcmp(shown.key[0].text,"Am"));
 shell_ui_refreshed_ms=fixture_refresh_clock()-120u;before=calls();present();assert(calls()>before); /* absent hook */
 tick();shell_ui_refreshed_ms=fixture_refresh_clock()-120u;
 before=calls();fixture_keys[0].original=(struct xz_music_key){0,1};present();
 assert(calls()==before); /* Baseline fails here: broad providers run in display. */
 assert(!strcmp(shown.key[0].text,"Am"));
 pthread_mutex_lock(&ui_mutex);tick();present();pthread_mutex_unlock(&ui_mutex);assert(calls()==before);
 /* Owner tick gathers external providers outside ui_mutex; pad colour reads do not hit the busy path. */
 probe_unlocked_in_owner_tick=1;
 tick();
 probe_unlocked_in_owner_tick=0;
 assert(calls()>before&&unlocked_observations==1&&pad_live_observations==1);
 assert(model.modern_look.known&&model.modern_look.wave_color==XZ_UI_WAVE_3BAND);
 before=calls();present();assert(calls()==before);
 assert(strcmp(shown.key[0].text,"Am")); /* owner result is visible next frame */
 /* Phase-3 busy/vblank handoff: owner_tick stages owner_snap without dropping it; presenter commits with 0 provider calls. */
 test_now+=120u;
 fixture_keys[0].original=(struct xz_music_key){9,1}; /* back to Am */
 before=calls();present();assert(calls()==before); /* requests pending refresh */
 lock_for_handoff_in_owner_tick=1;
 tick();
 lock_for_handoff_in_owner_tick=0;
 pthread_mutex_unlock(&ui_mutex);
 assert(calls()>before);
 assert(__atomic_load_n(&owner_handoff,__ATOMIC_ACQUIRE)==OWNER_READY_COMMIT);
 before=calls();present();assert(calls()==before); /* presenter commits staged snapshot with 0 extra provider calls */
 assert(!strcmp(shown.key[0].text,"Am"));
 assert(__atomic_load_n(&owner_handoff,__ATOMIC_ACQUIRE)==OWNER_READY_FLUSH);
 tick(); /* drains post_flush and returns to IDLE */
 assert(__atomic_load_n(&owner_handoff,__ATOMIC_ACQUIRE)==OWNER_IDLE);
 play_key=(struct xz_play_key){.open=1,.deck=0,.classic_side=-1};
 before=calls();present();assert(calls()>before); /* open PLAY still verifies live native data */
 play_key.open=0;before=calls();present();assert(calls()==before);
 /* A stopped owner cannot leave stale UI state forever. */
 shell_ui_refreshed_ms=fixture_refresh_clock()-201u;before=calls();present();assert(calls()>before);
 test_now+=201u;shell_ui_refreshed_ms=test_now-120u;before=calls();present();assert(calls()>before); /* stale heartbeat */
 /* CLASSIC and hand-back keep their synchronous provider refresh. */
 fake_shell_running=fake_owns=0;model.ui_interface=XZ_UI_INTERFACE_CLASSIC;before=calls();present();assert(calls()>before);
 started=0;before=calls();tick();assert(calls()==before);assert(!xz_mods_render_v1(frame,800,480,800,NULL));
 puts("PASS broad provider display budget, unlocked owner gather, next-frame data, busy owner lock, absent/stale fallback, CLASSIC and stop");
 return 0;
}

