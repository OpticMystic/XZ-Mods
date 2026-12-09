/* Private, opt-in benchmark adapter. Included after the shell's command helpers.
   Catalog identity, media generation and native load refusals remain authoritative. */
extern int xz_runtime_bench_transport(int,int,int32_t) __attribute__((weak));
extern int xz_ui_runtime_bench_link_option(int,int,int[2]) __attribute__((weak));
extern int xz_live_stems_bench(int,int,int32_t[4]) __attribute__((weak));
#include "bench_keys.h"
#pragma weak xz_bench_keys_apply
#include "bench_lights.h"
#pragma weak xz_bench_lights_apply
static void bench_apply(const struct xz_bench_request *q,struct xz_bench_result *r,void *opaque){
 (void)opaque;r->status=-EINVAL;
 if(q->deck>4)return;
 int d=(int)q->deck;
 if(pthread_mutex_trylock(&mutex)){r->status=-EAGAIN;return;}
 struct loaded current=d<2?read_loaded(d):(struct loaded){0};
 if(q->op==9){
  if(d==4){r->args[0]=shell.display.wave_color;r->args[1]=shell.zoom;r->args[2]=xz_deck_layout_get();r->args[3]=owns_flag;r->status=0;}
  else if(d<2){r->args[0]=(int32_t)current.id;r->args[1]=(int32_t)current.state;r->args[2]=current.device_kind;r->args[3]=model.deck[d].elapsed_ms;r->status=current.known?0:-EAGAIN;}
  else{struct xz_extra_decks s;if(xz_extra_decks_snapshot(&s)){r->args[0]=(int32_t)s.deck[d-2].timeline.load_revision;r->args[1]=s.deck[d-2].loaded;r->args[2]=s.route_up;r->args[3]=s.deck[d-2].elapsed_ms;r->status=0;}else r->status=-EAGAIN;}
 }else if(q->op==2){
  int slot=q->args[1]-1;
  if(d<2&&q->args[0]>0&&slot>=0&&slot<2&&q->args[2]>=0&&current.known&&current.id==(uint32_t)q->args[2]&&
     has(G_LOAD)&&load_enabled&&usb[slot].lib&&usb[slot].generation&&xz_shlib_track(usb[slot].lib,(uint32_t)q->args[0])){
   struct xz_shrt_command c={XZ_SHRT_CMD_LOAD,d,0,(uint32_t)q->args[0],(uint8_t)(slot+2),now_ms(),usb[slot].generation};
   if(xz_shrt_load_generation_current(&c,(uint32_t)xz_extra_source_generation(slot+1))){r->status=xz_shrt_queue_push(&queue,&c)?0:-EBUSY;}else r->status=-ESTALE;
  }else if(d==2||d==3){
   struct xz_extra_decks s;
   if(q->args[0]>0&&slot>=0&&slot<2&&usb[slot].lib&&usb[slot].generation&&xz_shlib_track(usb[slot].lib,(uint32_t)q->args[0])&&
      xz_extra_decks_snapshot(&s)&&s.route_up&&s.deck[d-2].timeline.load_revision==(uint32_t)q->args[2]){
    struct xz_extra_deck_event e={.deck=d-2,.kind=XZ_EXTRA_IN_LOAD,.pressed=1};
    e.load.source=slot+1;e.load.track_id=(uint32_t)q->args[0];e.load.media_generation=usb[slot].generation;e.load.route_epoch=xz_extra_decks_epoch();
    r->status=xz_extra_deck_input(&e)?0:-EAGAIN;
   }
  }
 }else if(q->op==10&&(d==2||d==3)&&q->args[0]>=0&&q->args[0]<=2){
  /* Private sync audit control for DECK 3/4: args[0] 0 = SYNC press, 1 = MASTER request,
     2 = tempo fader position args[1]. Buttons get their release, as every producer must send. */
  struct xz_extra_deck_event e={.deck=d-2,.kind=q->args[0]==0?XZ_EXTRA_IN_SYNC:q->args[0]==1?XZ_EXTRA_IN_MASTER:XZ_EXTRA_IN_TEMPO,.pressed=1};
  if(q->args[0]==2)e.tempo_position=q->args[1];
  r->status=xz_extra_deck_input(&e)?0:-EAGAIN;
  if(!r->status&&q->args[0]!=2){e.pressed=0;(void)xz_extra_deck_input(&e);}
 }else if(q->op==11&&(d==2||d==3)){
  /* Private sync audit read-out for DECK 3/4, live from the same snapshot the screens use:
     [0] requested | locked<<1 | playing<<2 | master<<3 | tempo_matched<<4 | reason<<8 | (master_deck+1)<<16,
     [1] phase error in microseconds, [2] correction in ppm, [3] BPM x100. */
  struct xz_extra_decks s;
  if(q->args[0]==1){
   /* Second page, what a beat lock needs:
      [0] quantize | quantize_den<<4 | quantum_unknown<<8 | sync source<<12 | kept offset<<16 | master_paused<<17 | loaded<<18,
      [1] beats in this track's own grid, [2] the track's analysed BPM x100, [3] tempo in 0.01 %. */
   struct xz_extra_analysis_hold hold={0};
   if(xz_extra_decks_snapshot_held(&s,&hold)){
    const struct xz_extra_deck *k=&s.deck[d-2];
    r->args[0]=(int32_t)((k->quantize?1u:0u)|(k->quantize_den&15u)<<4|(k->sync.quantum_unknown?256u:0u)|((unsigned)k->sync.source&15u)<<12|
      (k->sync.offset?1u<<16:0u)|(k->sync.master_paused?1u<<17:0u)|(k->loaded?1u<<18:0u));
    r->args[1]=(int32_t)k->grid_count;r->args[2]=k->track_bpm_x100;r->args[3]=k->tempo_x100;r->status=0;
   }else r->status=-EAGAIN;
   xz_extra_decks_release_analysis(&s,&hold);
  }else if(xz_extra_decks_snapshot(&s)){
   const struct xz_extra_deck *k=&s.deck[d-2];
   r->args[0]=(int32_t)((k->sync.requested?1u:0u)|(k->sync.locked?2u:0u)|(k->playing?4u:0u)|(k->master?8u:0u)|(k->sync.tempo_matched?16u:0u)|
     ((unsigned)k->sync.reason&255u)<<8|((unsigned)(k->sync.master_deck+1)&255u)<<16);
   r->args[1]=k->sync.phase_error_us;r->args[2]=k->sync.correction_ppm;r->args[3]=(int32_t)k->bpm_x100;r->status=0;
  }else r->status=-EAGAIN;
 }else if(q->op==12&&d==2&&q->args[0]>=1&&q->args[0]<=4){
  /* Private diagnostic: capture what the mixer sends back over the loopback USB link (extra_decks.h).
     args[0] 1 start all 8 channels (args[1] ms, at most 4000), 4 start the master pair only (at most 40000),
     2 progress, 3 write the file. Reply: frames filled, frames wanted, done. */
  uint32_t out[3];int rc=xz_extra_decks_usb_capture(q->args[0],(uint32_t)q->args[1],out);
  r->args[0]=(int32_t)out[0];r->args[1]=(int32_t)out[1];r->args[2]=(int32_t)out[2];r->status=rc;
 }else if(q->op==4&&d==4&&q->args[0]>=0&&q->args[0]<=XZ_SHELL_WAVE_STEMS){
  xz_shell_restore_setting(&shell,XZ_SHELL_SET_WAVE_COLOR,q->args[0]);wave_color_explicit=1;dirty_flag=1;r->status=0;
 }else if(q->op==5&&d==4&&q->args[0]>=0&&q->args[0]<XZ_LAYOUT_COUNT){
  xz_deck_layout_load(q->args[0]);dirty_flag=1;r->status=0;
 }else if(q->op==8&&d==4&&q->args[0]>=0&&q->args[0]<=XZ_SHELL_ZOOM_MAX){
  shell.zoom=q->args[0];dirty_flag=1;r->status=0;
 }else if(q->op==31&&d<2&&q->args[0]==-3){
  /* Test only, parity page (fb1125 controls, B2/C1/C2): a0 ON AIR as MODERN's deck has it (1/0, -1 unknown), a1 its
     memory points (-1 unknown), a2 the loaded track's played mark | history running << 1 | registered << 2 |
     UTILITY ON AIR DISPLAY on << 3, a3 stock's raw on-air word (MixerCpuCom +0x194; 0 when unreadable). */
  const struct xz_shell_deck *md=&model.deck[d];
  r->args[0]=(md->known&K(ON_AIR))?!!md->on_air:-1;
  r->args[1]=(md->known&K(MEMORY_CUES))?md->memory_count:-1;
  r->args[2]=(int32_t)((played_has(loaded[d].device_kind,loaded[d].id)?1u:0u)|(history[d].running?2u:0u)|
   (history[d].registered?4u:0u)|(util_on_air_display==1?8u:0u));
  uint32_t root=0,mixer=0,state=0;
  if(has(G_ON_AIR)&&word(ON_AIR_ROOT,&root)&&pointer(root,0x54)&&word(root+0x50,&mixer)&&pointer(mixer,0x198))word(mixer+0x194,&state);
  r->args[3]=(int32_t)state;r->status=0;
 }else if(q->op==31&&d==4&&q->args[0]==-4){
  /* Test only, B1 / MY TAG page: a0 the highlighted row's track id (0 none), a1 its TAG LIST mark (bit 0 known,
     bit 1 listed), a2 the filter: off | conditions << 1 | my_tags_any << 2 | chosen MY TAG bits << 8, a3 the
     browse stick's MY TAGs offered. */
  const struct xz_shell_browse_row *row=xz_shell_browse_highlight(&shell,&model);
  int track=row&&row->kind==XZ_SHELL_ROW_TRACK;
  r->args[0]=track?(int32_t)row->id:0;
  r->args[1]=track?(int32_t)(((row->known>>XZ_SHELL_RF_TAGGED)&1u)|(row->tagged?2u:0u)):0;
  r->args[2]=(int32_t)((shell.filter.off?1u:0u)|(xz_shell_filter_conditions(&shell.filter)?2u:0u)|
   (shell.filter.my_tags_any?4u:0u)|(shell.filter.my_tags&0xffffffu)<<8);
  r->args[3]=pub_tag_count;r->status=0;
 }else if(q->op==31&&d<2&&q->args[0]==-5){
  /* Test only, beat page (plusmain): what the deck has from stock once a track loads. a0 stock's playing BPM x100,
     a1 the track's BPM x100 as stock shows it, a2 bar phase from stock's own clock (1..4, 0 unknown: no grid) |
     MODERN's grid beats << 4 (capped), a3 SYNC on | locked << 1 | MASTER << 2 | playing << 3 | QUANTIZE << 4 |
     total ms << 8 (seconds). */
  const struct xz_shell_deck *md=&model.deck[d];
  r->args[0]=(md->known&K(BPM))?md->bpm_x100:-1;
  r->args[1]=md->track_bpm_x100;
  r->args[2]=(int32_t)(((md->known&K(BAR_PHASE))?(unsigned)md->bar_phase&15u:0u)|((md->known&K(GRID))?(md->grid_count>0xfffffffu?0xfffffffu:md->grid_count)<<4:0u));
  r->args[3]=(int32_t)((md->sync?1u:0u)|(md->sync_status==XZ_SHELL_SYNC_LOCKED?2u:0u)|(md->master?4u:0u)|(md->playing?8u:0u)|
   (md->quantize_on?16u:0u)|((unsigned)(md->total_ms>0?md->total_ms/1000:0)&0xffffffu)<<8);
  r->status=0;
 }else if(q->op==31&&d<2){
  /* Test only, deck page: a0 stock's registered hot cues (DjEngineIF::isRegisteredHotCue(channel, cue) for cue
     0..15, a bit each; the facade 0x4343c is called only with the PlayEngine in place, as runtime.c's transport),
     a1 TRACK SEARCH keys | jog turns seen << 16, a2 jog turns used | loads asked << 16, a3 the list is the deck's. */
  static const unsigned char hot_code[32]={0xf0,0x41,0x2d,0xe9,0x01,0x50,0xa0,0xe1,0x98,0x60,0x9f,0xe5,0x02,0x40,0xa0,0xe1,
   0x00,0x00,0x96,0xe5,0x00,0x00,0x50,0xe3,0x03,0x00,0x00,0x0a,0x05,0x10,0xa0,0xe1};
  uint32_t engine=0,mask=0;
  if(code_is(0x4343cu,hot_code,32)&&word(0x10e9688u,&engine)&&engine)
   for(int t=0;t<16;t++)if(((int(*)(void *,int,int))(uintptr_t)0x4343cu)(NULL,d,t))mask|=1u<<t;
  r->args[0]=(int32_t)mask;
  r->args[1]=(int32_t)((ts_count[d][0]&0xffffu)|ts_count[d][1]<<16);
  r->args[2]=(int32_t)((ts_count[d][2]&0xffffu)|ts_count[d][3]<<16);
  r->args[3]=(int32_t)((ts_list[d].valid?1u:0u)|(ts_list[d].order?2u:0u)|(ts_deck[d].held?4u:0u)|
   (dup_count[d][0]&255u)<<8|(dup_count[d][1]&255u)<<16|(dup_count[d][2]&255u)<<24);r->status=0;
 }else if(q->op==31&&d==4&&q->args[0]==-2){
  /* Test only: the highlighted row's memory points as MODERN's CUE/LOOP LIST has them. Reply a0 the track id the cues
     belong to (0 = none read), a1 their count, a2 the first one's ms (-1 none), a3 owns the screen. */
  int known=model.browse&&((model.browse->known>>XZ_SHELL_BF_CUES)&1u);
  r->args[0]=known?(int32_t)model.browse->cue_track:0;r->args[1]=known?model.browse->cue_count:0;
  r->args[2]=known&&model.browse->cue_count>0&&model.browse->cues?model.browse->cues[0].ms:-1;
  r->args[3]=(int32_t)__atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE);r->status=0;
 }else if(q->op==31&&d==4&&q->args[0]>=0){
  /* Test only, read: MODERN's shown list. Reply a0 rows (0 when no list is built), a1 the track id of row a0
     (0 = not a track), a2 browse slot (-1 none), a3 the shell screen (enum xz_shell_screen). */
  struct list_slot *ls=&lists[shown_list(NULL)];
  const struct xz_extra_order *o=ls->built==ls->wanted?ls->order:NULL;
  r->args[0]=(int32_t)xz_extra_order_count(o);r->args[1]=(int32_t)xz_extra_order_id(o,(uint32_t)q->args[0]);
  r->args[2]=browse_source;r->args[3]=(int32_t)xz_shell_screen(&shell);r->status=0;
 }else if(q->op==30&&d<=4&&q->args[0]>0&&q->args[0]<1000){
  /* Test only: one MODERN action as a touch or the encoder would make it (overview SEEK, a UTILITY setting),
     run through the shell's own action path. a0 action kind (shell.h), a1 value, a2 id; deck 4 = -1.
     Reply a0 commands refused so far, a1 NEEDLE LOCK known | lock<<1 as the shell reads UTILITY. */
  struct xz_shell_action act={(enum xz_shell_action_kind)q->args[0],d==4?-1:d,q->args[1],q->args[2]};
  execute_locked(&act,1,now_ms());
  r->args[0]=(int32_t)xz_mods_shell_proof_v1.commands_refused;
  r->args[1]=(model.settings.needle_lock_known?1:0)|(model.settings.needle_lock?2:0);
  /* a2 HOT CUE AUTO LOAD as stock's setter takes it (0 OFF, 2 rekordbox SETTING, 1 ON), -1 unread. */
  {int u=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_HOT_CUE_AUTO_LOAD);r->args[2]=u>=0&&util.known[u]?util.raw[u]:-1;}
  r->status=0;
 }else if(q->op==29&&d<2&&q->args[0]==1){
  /* Page 1: stock's GRID ADJUST offset of the deck (CmnFunc_CmnInfo_GetGridAdjust_Offset's halfword at 0x222b11c +
     deck*0x50 + 0x3140, signed) and the INFO deck stock's rating edit uses (getInfoSelDeck, 0x224e5f4 + 0x54). */
  uint32_t v=0,sel=0;
  if(word(0x222b11cu+(uint32_t)d*0x50u+0x3140u,&v)&&word(0x224e5f4u+0x54u,&sel)){r->args[0]=(int16_t)(v&0xffffu);r->args[1]=(int32_t)sel;r->status=0;}
  else r->status=-EIO;
 }else if(q->op==29&&d<2){
  /* Test only, plain memory reads of stock's deck records (firmware 1.26 CmnFunc_CmnInfo getters 0x139d24,
     0x139d5c, 0x139de8 read 0x222b11c + deck*0x50 + 0x310c / 0x3128 / 0x3134; stTotalWk + deck*0x60 +
     0x1610 load state, 0x1614 sub-state, 0x166c the 0x40e duplicate flag (kind 3/4)).
     Reply a0 track number, a1 track count, a2 play status, a3 load state | sub-state<<8 | duplicate<<16. */
  uint32_t v[6]={0};uint32_t base=0x222b11cu+(uint32_t)d*0x50u,wk=TOTAL_WK+(uint32_t)d*0x60u;
  if(word(base+0x310cu,&v[0])&&word(base+0x3128u,&v[1])&&word(base+0x3134u,&v[2])&&word(wk+0x1610u,&v[3])&&
     word(wk+0x1614u,&v[4])&&word(wk+0x166cu,&v[5])){
   r->args[0]=(int32_t)v[0];r->args[1]=(int32_t)v[1];r->args[2]=(int32_t)v[2];
   r->args[3]=(int32_t)((v[3]&255u)|(v[4]&255u)<<8|(v[5]&255u)<<16);r->status=0;
  }else r->status=-EIO;
 }else if(q->op==28&&d<2&&q->args[0]>0&&q->args[1]>=1&&q->args[1]<=2&&q->args[2]>=1&&q->args[2]<=4){
  /* Test only: post stock's load-by-id message (0x40e) with a chosen kind, to compare the kinds on the unit.
     a0 track id, a1 slot (1 USB1, 2 USB2), a2 kind. Reply a0 1 when posted. */
  int slot=q->args[1]-1;
  if(code_is(0x135728,load_code,16)&&usb[slot].lib&&xz_shlib_track(usb[slot].lib,(uint32_t)q->args[0])){
   unsigned char id[8]={0,(unsigned char)(slot+2),1,0};uint32_t t=(uint32_t)q->args[0];memcpy(id+4,&t,4);
   pthread_mutex_unlock(&mutex);
   r->args[0]=((int(*)(int,void *,int))(uintptr_t)0x135728)(d,id,q->args[2]);r->status=0;return;
  }
  r->status=-ESTALE;
 }else if(q->op==13&&d==4&&q->args[0]>=0&&q->args[0]<=4&&q->args[1]>=0&&q->args[1]<=1){
  /* Private diagnostic: PRO DJ LINK DECKS 3/4 (0) or ABLETON LINK (1) as the NETWORK page sets it, unsaved; 2 reads;
     3 RECORDING TRACKLIST; 4 INTERFACE (0 CLASSIC, 1 MODERN), unsaved. */
  pthread_mutex_unlock(&mutex);
  int now[2]={0,0};
  r->status=xz_ui_runtime_bench_link_option?xz_ui_runtime_bench_link_option(q->args[0],q->args[1],now):-ENOSYS;
  r->args[0]=now[0];r->args[1]=now[1];return;
 }else if(q->op==23&&(d<2||d==4)&&q->args[0]>=0&&q->args[0]<=2){
  /* Live stems (live_stems.h). DECK 1 or 2: args[0] 0 read, 1 ask, 2 cancel; reply: state, pages published,
     pages in all, pages fetched. deck 4: args[0] 0; reply: bits (1 on, 2 helper alive, 4 provider present,
     8 auto), provider IPv4, RPC timeouts, helper starts. Nothing of the shell's is needed. */
  pthread_mutex_unlock(&mutex);
  r->status=xz_live_stems_bench?xz_live_stems_bench(d,q->args[0],r->args):-ENOSYS;
  return;
 }else if(q->op>=XZ_BL_OP_FIRST&&q->op<=XZ_BL_OP_LAST){
  /* bench_lights.h: MASTER / BEAT SYNC lights and the master state behind them; MASTER, SYNC, deck-select
     presses. Nothing of the shell's is needed, and the keys come back through hooks that take the lock. */
  pthread_mutex_unlock(&mutex);
  if(xz_bench_lights_apply)xz_bench_lights_apply(q,r);else r->status=-ENOSYS;
  return;
 }else if((q->op>=XZ_BK_OP_FIRST&&q->op<=XZ_BK_OP_LAST)||q->op==XZ_BK_OP_USB_STOP||q->op==XZ_BK_OP_RAW_KEY||q->op==XZ_BK_OP_AUTO_CUE||q->op==XZ_BK_OP_DECK_KEY){
  /* bench_keys.h: loops, beat jumps, hot cues, MASTER REC / TRACK MARK. The shell's identity of a stock deck is
     copied under the lock, which is then released: the keys come back through hooks that take it. */
  struct xz_bk_native_deck native={0,0,0};
  if(d<2){native.settled=settled(&current);native.id=current.id;native.contact=(int)__atomic_load_n(&native_contact_down[d],__ATOMIC_ACQUIRE);}
  pthread_mutex_unlock(&mutex);
  if(xz_bench_keys_apply)xz_bench_keys_apply(q,r,&native);else r->status=-ENOSYS;
  return;
 }else if(q->op==29&&d==4&&q->args[0]>=0&&q->args[0]<XZ_SHELL_NATIVE_DECKS+XZ_EXTRA_DECKS){
  /* Private: the PLAY screen's active deck (what a touch on DECK n selects). Reply a0 the active deck PLAY now edits. */
  shell.deck=q->args[0];dirty_flag=1;r->args[0]=xz_shell_play_active_deck(&shell,&model);r->status=0;
 }else if(q->op==32&&d==4&&q->args[0]>0&&q->args[0]<0x10000&&q->args[1]>=0&&q->args[1]<=2){
  /* Private (op 32; native's op 23 before the second merge): one panel key (a0 code, a1 channel) pressed and released through the shell's own key entry, as the
     panel hook delivers it (bench op 21 goes through stock's sendKey, past the shell). Reply a0/a1 the verdicts. */
  int eligible=last_input.eligible,theme=last_input.theme;
  pthread_mutex_unlock(&mutex);
  r->args[0]=xz_shell_runtime_key(eligible,theme,(uint16_t)q->args[0],(unsigned)q->args[1],0);
  r->args[1]=xz_shell_runtime_key(eligible,theme,(uint16_t)q->args[0],(unsigned)q->args[1],2);
  r->status=0;return;
 }else if(q->op==22&&d==4&&q->args[0]>=0&&q->args[0]<XZ_SHUT_DEFS){
  /* Private: one stock UTILITY item as the shell polls it, in either interface. args[1] -1 reads; otherwise
     the value is queued for stock's own setter on the owner tick, as MODERN's UTILITY page does.
     Reply: [0] known, [1] last polled raw value, [2] polls so far, [3] MODERN | owns screen<<1. */
  int i=q->args[0];r->status=0;
  if(q->args[1]!=-1){
   struct xz_shrt_command c={XZ_SHRT_CMD_UTILITY,i,q->args[1],0,0,now_ms(),0};
   r->status=xz_shrt_queue_push(&queue,&c)?0:-EBUSY;
  }
  r->args[0]=util.known[i];r->args[1]=util.raw[i];r->args[2]=(int32_t)util.polls;
  r->args[3]=__atomic_load_n(&interface_modern,__ATOMIC_ACQUIRE)|(owns_flag?2:0);
 }else if(q->op==6&&d==4&&q->args[0]>=0&&q->args[0]<=1){
  pthread_mutex_unlock(&mutex);xz_audio_set_enabled(q->args[0]);r->status=0;return;
 }else if(q->op==7&&d<2&&q->args[0]>0&&settled(&current)&&current.id==(uint32_t)q->args[0]&&
          q->args[1]>=0&&q->args[1]<=100&&q->args[2]>=0&&q->args[2]<=100&&q->args[3]>=0&&q->args[3]<=100){
  pthread_mutex_unlock(&mutex);
  struct xz_audio_status status;
  if(xz_audio_get_status(d,&status)){r->status=-EAGAIN;return;}
  float gains[4]={q->args[1]/100.f,q->args[2]/100.f,q->args[3]/100.f,1.f};
  r->status=xz_audio_set_levels4_for_generation(d,status.generation,gains)?-ESTALE:0;return;
 }else if((q->op==1||q->op==3)&&d<2){
  if(q->args[0]>0&&settled(&current)&&current.id==(uint32_t)q->args[0]&&xz_runtime_bench_transport&&
     ((q->op==1&&q->args[1]>=0&&q->args[1]<=1)||(q->op==3&&q->args[1]>=0&&(model.deck[d].known&K(TOTAL))&&q->args[1]<=model.deck[d].total_ms))){
   if(__atomic_load_n(&native_contact_down[d],__ATOMIC_ACQUIRE)){r->status=-EBUSY;}
   else{pthread_mutex_unlock(&mutex);r->status=xz_runtime_bench_transport(d,(int)q->op,q->args[1]);return;}
  }else r->status=-ESTALE;
 }else if((q->op==1||q->op==3)&&(d==2||d==3)){
  struct xz_extra_decks s;
  if(xz_extra_decks_snapshot(&s)&&s.route_up&&s.deck[d-2].loaded&&s.deck[d-2].timeline.load_revision==(uint32_t)q->args[0]){
   const struct xz_extra_deck *deck=&s.deck[d-2];
   if(deck->platter_contact||deck->held_playing)r->status=-EBUSY;
   else if(q->op==1&&q->args[1]>=0&&q->args[1]<=1){
    if(!!deck->playing==q->args[1])r->status=0;
    else{struct xz_extra_deck_event e={.deck=d-2,.kind=XZ_EXTRA_IN_PLAY,.pressed=1};r->status=xz_extra_deck_input(&e)?0:-EAGAIN;}
   }else if(q->op==3&&q->args[1]>=0&&q->args[1]<=deck->total_ms){
    struct xz_extra_deck_event e={.deck=d-2,.kind=XZ_EXTRA_IN_SEEK,.pressed=1};e.seek_ms=q->args[1];r->status=xz_extra_deck_input(&e)?0:-EAGAIN;
   }
  }else r->status=-ESTALE;
 }
 pthread_mutex_unlock(&mutex);
}
