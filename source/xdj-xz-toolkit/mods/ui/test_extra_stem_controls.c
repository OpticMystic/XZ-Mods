/* DECK 3/4 stem pads, lamps, shell state and touches through the real runtime (ui_runtime.c); no firmware. */
#define main existing_runtime_controls
#include "test_runtime_controls.c"
#undef main
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
int xz_read_memory(uint32_t address,void *out,size_t bytes){(void)address;(void)out;(void)bytes;return -1;}
/* The engine, as extra_stems.h describes it. */
static struct xz_extra_stem_controls fake[2];static int fake_enabled=-1,fake_busy;static uint32_t fake_epoch=5;
#define fake_decks fixture_extra /* test_four_detail_runtime.h answers xz_extra_decks_snapshot from it */
void xz_extra_stems_set_enabled(int on){fake_enabled=on;}
int xz_extra_stems_controls(int d,struct xz_extra_stem_controls *o){if((unsigned)d>1)return 0;*o=fake[d];return 1;}
int xz_extra_stems_controls_try(int d,struct xz_extra_stem_controls *o){return fake_busy?0:xz_extra_stems_controls(d,o);}
static int takes(int d,uint32_t g){return (unsigned)d<2&&fake[d].on_track&&g==fake[d].generation;}
int xz_extra_stems_set_mute(int d,uint32_t g,unsigned s,int m){if(!takes(d,g)||s>=(fake[d].stems==4?4u:3u))return 0;fake[d].muted=m?fake[d].muted|1u<<s:fake[d].muted&~(1u<<s);return 1;}
int xz_extra_stems_set_level(int d,uint32_t g,unsigned s,float v){if(!takes(d,g)||s>=(fake[d].stems==4?4u:3u))return 0;if(v>0)fake[d].muted&=~(1u<<s);fake[d].level[s]=v;return 1;}
int xz_extra_stems_set_bypass(int d,uint32_t g,int on){if(!takes(d,g))return 0;fake[d].bypass=on;return 1;}
size_t xz_extra_stems_status_json(char *o,size_t n){return n>3?(memcpy(o,"[]",3),2u):0u;}
uint32_t xz_extra_decks_epoch(void){return fake_epoch;}

static int press(int deck,enum xz_extra_input kind,int index,int pressed,int shift){
 struct xz_extra_deck_event e={.deck=deck,.kind=kind,.pressed=pressed,.shift=shift};e.hot_cue=index;return xz_ui_runtime_extra_pad(&e);
}
static int tap(int deck,int pad,int shift){int took=press(deck,XZ_EXTRA_IN_HOT_CUE,pad,1,shift);assert(press(deck,XZ_EXTRA_IN_HOT_CUE,pad,0,shift)==took);return took;}
static int lamp(int deck,int page,int pad,unsigned *rgb){int lit=-1;*rgb=0;return xz_ui_runtime_extra_pad_color(deck,page,pad,rgb,&lit)?lit:-1;}
int main(void){
 started=audio_available=1;model.enabled=XZ_UI_STEM;model.pad_feedback=1;model.stem_page=0;model.stem_bank=0;model.stem_order=0;
 settings_running=0;settings_readonly=1;model.jump.enabled=0;
 for(int d=0;d<2;d++){
  fixture_pc_source[d]=(struct xz_pc_stem_source){.slot=-1,.epoch=1};fixture_pc_valid[d]=1;
  fake[d]=(struct xz_extra_stem_controls){.generation=7u+(unsigned)d,.on_track=1,.level={1,1,1,1}};
  fake_decks.deck[d].loaded=1;fake_decks.deck[d].pad_mode=XZ_EXTRA_PAD_HOT_CUE;
 }
 fake_decks.route_up=1;unsigned rgb;
 /* A, B, C are vocals, harmonics, drums and D is BYPASS, as on decks 1 and 2; E..H stay hot cues. */
 for(int d=0;d<2;d++){
  static const unsigned bit[3]={4,2,1};
  for(int pad=0;pad<3;pad++){
   assert(lamp(d,0,pad,&rgb)==1&&rgb==xz_stem_hardware_color(2-pad));
   assert(tap(d,pad,0)&&fake[d].muted==bit[pad]&&!fake[1-d].muted&&lamp(d,0,pad,&rgb)==0);
   assert(tap(d,pad,0)&&!fake[d].muted);
  }
  assert(lamp(d,0,3,&rgb)==0&&tap(d,3,0)&&fake[d].bypass&&lamp(d,0,3,&rgb)==1&&lamp(d,0,0,&rgb)==0);
  assert(tap(d,3,0)&&!fake[d].bypass);
  for(int pad=4;pad<8;pad++)assert(!tap(d,pad,0)&&lamp(d,0,pad,&rgb)==-1);
 }
 assert(!model.deck[0].muted&&!model.deck[1].muted); /* decks 1 and 2 never hear of it */
 /* A four-stem set (audio/RAW4.md): D is BASS there, not BYPASS, and lit in the bass colour; the other deck keeps BYPASS. */
 fake[1].stems=4;
 assert(lamp(1,0,3,&rgb)==1&&rgb==XZ_STEM_HARDWARE_BASS&&tap(1,3,0)&&fake[1].muted==8&&!fake[1].bypass&&lamp(1,0,3,&rgb)==0);
 assert(tap(1,3,0)&&!fake[1].muted&&tap(1,0,0)&&fake[1].muted==4&&tap(1,0,0)&&!fake[1].muted);
 assert(tap(0,3,0)&&fake[0].bypass&&!fake[0].muted&&tap(0,3,0)&&!fake[0].bypass);
 fake[1].stems=3;
 /* Second bank, another order, another page. */
 model.stem_bank=1;model.stem_order=5;assert(!tap(0,0,0)&&tap(0,4,0)&&fake[0].muted==1&&lamp(0,0,4,&rgb)==0&&lamp(0,0,0,&rgb)==-1);
 fake[0].muted=0;model.stem_bank=0;model.stem_order=0;
 fake_decks.deck[0].pad_mode=XZ_EXTRA_PAD_BEAT_LOOP;assert(!tap(0,0,0)&&!fake[0].muted&&lamp(0,XZ_EXTRA_PAD_BEAT_LOOP,0,&rgb)==-1);
 model.stem_page=1;assert(tap(0,0,0)&&fake[0].muted==4);fake[0].muted=0;model.stem_page=0;
 fake_decks.deck[0].pad_mode=XZ_EXTRA_PAD_CALL;assert(!tap(0,0,0)&&lamp(0,XZ_EXTRA_PAD_CALL,0,&rgb)==-1);
 fake_decks.deck[0].pad_mode=XZ_EXTRA_PAD_HOT_CUE;
 /* SHIFT + pad deletes a hot cue: the player's. SHIFT + a pad mode button mutes on any page; plain mode buttons and
    BEAT JUMP are the player's. */
 assert(!tap(0,0,1)&&!fake[0].muted);
 assert(press(0,XZ_EXTRA_IN_PAD_MODE,0,1,1)&&press(0,XZ_EXTRA_IN_PAD_MODE,0,0,1)&&fake[0].muted==4);fake[0].muted=0;
 assert(!press(0,XZ_EXTRA_IN_PAD_MODE,0,1,0)&&!press(0,XZ_EXTRA_IN_PAD_MODE,0,0,0)&&!press(0,XZ_EXTRA_IN_PAD_MODE,3,1,1)&&!press(0,XZ_EXTRA_IN_PAD_MODE,3,0,1));
 /* A release always follows its press, also when the track changed in between. */
 assert(press(0,XZ_EXTRA_IN_HOT_CUE,0,1,0));fake[0].on_track=0;assert(press(0,XZ_EXTRA_IN_HOT_CUE,0,0,0));
 /* No stems on the track: every pad, mode button and lamp is the player's, SHIFT + HOT CUE (CALL) too. */
 fake[0].muted=0;
 for(int pad=0;pad<8;pad++)assert(!tap(0,pad,0)&&lamp(0,0,pad,&rgb)==-1);
 assert(!press(0,XZ_EXTRA_IN_PAD_MODE,0,1,1)&&!press(0,XZ_EXTRA_IN_PAD_MODE,0,0,1)&&!fake[0].muted);
 fake[0].on_track=1;
 /* The route goes with a pad held: its release never comes, and the next press still counts. */
 assert(press(0,XZ_EXTRA_IN_HOT_CUE,0,1,0)&&fake[0].muted==4);fake_epoch++;
 assert(press(0,XZ_EXTRA_IN_HOT_CUE,0,1,0)&&!fake[0].muted&&press(0,XZ_EXTRA_IN_HOT_CUE,0,0,0));
 /* USB STEMS off: hot cues. Busy locks: the last answer again, never a blink to the hot cue colour. */
 model.enabled=0;assert(!tap(0,0,0)&&lamp(0,0,0,&rgb)==-1);model.enabled=XZ_UI_STEM;
 assert(lamp(0,0,0,&rgb)==1);unsigned kept=rgb;fake_busy=1;assert(lamp(0,0,0,&rgb)==1&&rgb==kept&&lamp(0,2,0,&rgb)==-1);fake_busy=0;
 model.pad_feedback=0;assert(lamp(0,0,0,&rgb)==-1);model.pad_feedback=1;
 xz_ui_runtime_notice("X"); /* other deck events pass */
 struct xz_extra_deck_event play={.deck=0,.kind=XZ_EXTRA_IN_PLAY,.pressed=1};assert(!xz_ui_runtime_extra_pad(&play)&&!xz_ui_runtime_extra_pad(NULL));
 /* MODERN: what the shell is told, and what its touches do. */
 struct xz_shell_runtime_frame_input in;fake[0].muted=2;fake[0].bypass=1;fake[0].level[0]=.25f;fake[1].on_track=0;
 pthread_mutex_lock(&ui_mutex);shell_frame_input_locked(&in);
 assert(in.stem_muted_known[2]&&in.stem_muted[2]==2&&in.stem_bypass[2]&&in.stem_level_known[2]&&in.stem_level[2][0]==.25f&&in.stem_level[2][1]==1);
 assert(!in.stem_muted_known[3]&&!in.stem_level_known[3]);
 fake[1].on_track=1;fake[0].muted=0;fake[0].bypass=0;
 struct xz_ui_action a={.kind=XZ_UI_LEVEL,.phase=XZ_UI_PRESS,.deck=3,.index=1,.value=.5f};apply(NULL,&a,1);assert(fake[1].level[1]==.5f&&fake[0].level[1]==1);
 a=(struct xz_ui_action){.kind=XZ_UI_BYPASS,.phase=XZ_UI_PRESS,.deck=2,.value=1};apply(NULL,&a,1);assert(fake[0].bypass&&!fake[1].bypass&&!model.deck[0].bypass);
 a=(struct xz_ui_action){.kind=XZ_UI_MUTE,.phase=XZ_UI_PRESS,.deck=3,.index=2};apply(NULL,&a,1);assert(fake[1].muted==4);
 /* Four stems: the shell gets the count, all four mutes and levels and the bass colour, on decks 3/4 and on 1/2. */
 fake[1].stems=4;fake[1].muted=8;fake[1].level[3]=.75f;shell_frame_input_locked(&in);
 assert(in.stem_count[2]==3&&in.stem_count[3]==4&&in.stem_muted[3]==8&&in.stem_level[3][3]==.75f&&in.stem_rgb[3]==xz_ui_model_local_stem_color(&model,XZ_STEM_BASS));
 a=(struct xz_ui_action){.kind=XZ_UI_MUTE,.phase=XZ_UI_PRESS,.deck=3,.index=3};apply(NULL,&a,1);assert(!fake[1].muted);
 a=(struct xz_ui_action){.kind=XZ_UI_LEVEL,.phase=XZ_UI_PRESS,.deck=3,.index=3,.value=.5f};apply(NULL,&a,1);assert(fake[1].level[3]==.5f);
 a.deck=2;a.index=3;apply(NULL,&a,1);assert(fake[0].level[3]==1); /* no bass on a three-stem track */
 {int ready=model.deck[0].ready;model.deck[0].ready|=XZ_UI_STEM;model.deck[0].stem_count=4;model.deck[0].muted=8;model.deck[0].levels[3]=.25f;
  shell_frame_input_locked(&in);assert(in.stem_muted_known[0]&&in.stem_count[0]==4&&in.stem_muted[0]==8&&in.stem_level[0][3]==.25f);
  model.deck[0].ready=ready;model.deck[0].stem_count=3;model.deck[0].muted=0;model.deck[0].levels[3]=1;}
 fake[1].stems=3;fake[1].muted=4;
 /* MODERN's stem row on decks 1 and 2: "none" only when the look for stems is over. */
 {static const unsigned char want[]={[XZ_AUDIO_LOADING_TRACK]=XZ_SHELL_STEMS_LOADING,[XZ_AUDIO_DECODING]=XZ_SHELL_STEMS_LOADING,
   [XZ_AUDIO_PREPARED_ALIGNING]=XZ_SHELL_STEMS_LOADING,[XZ_AUDIO_PREPARED_BUFFERING]=XZ_SHELL_STEMS_LOADING,[XZ_AUDIO_DECODE_FAILED]=XZ_SHELL_STEMS_FAILED,
   [XZ_AUDIO_ALIGNMENT_BLOCKED]=XZ_SHELL_STEMS_FAILED,[XZ_AUDIO_CACHE_CHOICE_INVALID]=XZ_SHELL_STEMS_FAILED,[XZ_AUDIO_CACHE_AMBIGUOUS]=XZ_SHELL_STEMS_FAILED,
   [XZ_AUDIO_PREPARED_ERROR]=XZ_SHELL_STEMS_FAILED};
  for(int s=0;s<=XZ_AUDIO_PREPARED_ERROR;s++){audio_status[0].state=XZ_AUDIO_CACHE_MISSING;audio_status[1].state=(enum xz_audio_state)s;
   shell_frame_input_locked(&in);assert(in.stem_state[1]==want[s]&&in.stem_state[0]==XZ_SHELL_STEMS_NONE&&!in.stem_state[2]&&!in.stem_state[3]);}
  fake[0].state=XZ_AUDIO_LOADING_TRACK;fake[1].state=XZ_AUDIO_CACHE_MISSING;
  shell_frame_input_locked(&in);assert(in.stem_state[2]==XZ_SHELL_STEMS_LOADING&&in.stem_state[3]==XZ_SHELL_STEMS_NONE);
  assert(!in.stem_muted_known[2]&&!in.stem_level_known[2]); /* the row says so and has no buttons yet, as on decks 1 and 2 */
  fake[0].state=XZ_AUDIO_PREPARED_ALIGNING;shell_frame_input_locked(&in);assert(in.stem_muted_known[2]&&in.stem_state[2]==XZ_SHELL_STEMS_LOADING);
  fake[0].state=fake[1].state=0;
  model.enabled=0;audio_status[1].state=XZ_AUDIO_LOADING_TRACK;shell_frame_input_locked(&in);assert(!in.stem_state[1]);model.enabled=XZ_UI_STEM;}
 stems_set_enabled(1);assert(fake_enabled==1);stems_set_enabled(0);assert(!fake_enabled);
 pthread_mutex_unlock(&ui_mutex);
 puts("PASS DECK 3/4 stem pads, banks, orders, pages, SHIFT, releases, route loss, lamps, MODERN state and touches");
 return 0;
}
