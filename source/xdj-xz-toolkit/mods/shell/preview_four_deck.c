/* Renders the four-deck view to PPM files in argv[1]. Host only. */
#include "four_deck_fixtures.h"
#include "../extra_decks.h"
#include "browse_fixtures.h"
#include "settings_fixtures.h"
#include "utility_sections.h"
#include "shell_info_fixtures.h"
#include <stdio.h>
#include <stdlib.h>

static struct fx_track track;
static struct bx_library lib;
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static uint16_t art[FXI_ART_SIDE*FXI_ART_SIDE];
static const char *out_dir;
static struct xz_shell_action out[XZ_SHELL_ACTIONS];

static void save(const char *name) {
 char path[1024];FILE *f;
 snprintf(path,sizeof path,"%s/%s.ppm",out_dir,name);
 f=fopen(path,"wb");if(!f){perror(path);exit(1);}
 fprintf(f,"P6\n%d %d\n255\n",XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT);
 for(size_t i=0;i<sizeof frame/sizeof *frame;i++){
  unsigned p=frame[i];
  unsigned char rgb[3]={(unsigned char)(((p>>11)&31)*255/31),(unsigned char)(((p>>5)&63)*255/63),(unsigned char)((p&31)*255/31)};
  fwrite(rgb,1,3,f);
 }
 fclose(f);
}
static void shot(const struct xz_shell *u, const struct xz_shell_model *m, const char *name) {
 if(!xz_shell_render(u,m,frame,XZ_SHELL_WIDTH)){fprintf(stderr,"render failed: %s\n",name);exit(1);}
 save(name);
}
static void key(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_key k) {
 xz_shell_input(u,m,&(struct xz_shell_event){XZ_SHELL_KEY,0,0,0,k,-1},out);
}
static void open_screen(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_key k) { xz_shell_init(u);key(u,m,k); }
static void stems_on(struct xz_shell_model *m, int deck, uint8_t muted) {
 m->deck[deck].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN);
 m->deck[deck].stem_muted=muted;
 m->deck[deck].stem_gain[0]=100;m->deck[deck].stem_gain[1]=70;m->deck[deck].stem_gain[2]=85;m->deck[deck].stem_gain[3]=60;
}

int main(int argc, char **argv) {
 struct xz_shell u;struct xz_shell_model m;
 if(argc<2){fputs("usage: preview_four_deck OUTPUT_DIR\n",stderr);return 2;}
 out_dir=argv[1];
 (void)bx_folders;(void)fxs_item;
 fx_track_build(&track,7);
 xz_shell_init(&u);
 fx_model_four(&m,&track);
 shot(&u,&m,"play-4deck-full");
 /* Explicit synthetic status fixtures; no firmware or audio acceptance claim. */
 for(int d=2;d<4;d++)m.deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_SYNC)|XZ_SHELL_KNOWN(XZ_SHELL_F_SYNC_STATUS);
 m.deck[2].master=1;m.deck[2].master_scope=12u;m.deck[2].sync=1;m.deck[2].sync_status=XZ_SHELL_SYNC_MASTER;
 m.deck[3].sync=1;m.deck[3].sync_status=XZ_SHELL_SYNC_LOCKED;m.deck[3].sync_master_deck=2;
 shot(&u,&m,"play-4deck-software-sync-status");
 m.deck[2].master=0;m.deck[2].sync_status=XZ_SHELL_SYNC_TEMPO_ONLY;m.deck[2].sync_master_deck=0;
 m.deck[3].sync_status=XZ_SHELL_SYNC_ENABLED;
 shot(&u,&m,"play-4deck-sync-pending-status");
 fx_model_four(&m,&track);

 m.wave_order=1;shot(&u,&m,"play-4deck-mixer-waves");m.wave_order=0;
 u.deck=2;shot(&u,&m,"play-4deck-active-3");u.deck=0;

 fx_deck_unloaded(&m.deck[2],XZ_SHELL_SRC_USB2);fx_deck_unloaded(&m.deck[3],XZ_SHELL_SRC_NONE);
 shot(&u,&m,"play-4deck-decks-3-4-unloaded");
 fx_model_four(&m,&track);

 /* Deck 4 takes MASTER and plays its loop; deck 1 follows. */
 m.deck[0].master=0;m.deck[3].master=1;m.deck[3].sync=0;
 shot(&u,&m,"play-4deck-master-4-loop");
 fx_model_four(&m,&track);

 m.deck[0].title="Alone (feat. A Very Long Featured Vocalist Name) [Extended Club Remix]";
 m.deck[2].title="Sunrise Theme For The Last Hour Of The Night (Original Mix)";
 m.deck[3].title="Warehouse Tool Number Seventeen (Dub Version)";
 shot(&u,&m,"play-4deck-long-titles");
 fx_model_four(&m,&track);

 /* Stems on decks 1 and 2 (deck 2's vocals muted): the four waveforms stand flush, dots in the columns, and the panel
    below holds deck 1's faders. The 2 DECKS layout does not apply to four lanes; STEMS shows or hides the panel. */
 m.capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN;
 m.stems_known=1;m.stems_on=1;m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_BELOW_FULL;
 stems_on(&m,0,0);stems_on(&m,1,4);
 for(int d=2;d<4;d++)m.deck[d].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE);
 shot(&u,&m,"play-4deck-stems-shown");
 m.four_stems_hidden=1;shot(&u,&m,"play-4deck-stems-hidden");m.four_stems_hidden=0;
 /* Tracks with stems on decks 3 and 4 too (extra_stems.h), deck 3's drums muted. */
 {struct xz_shell_model all=m;for(int d=2;d<4;d++)all.deck[d].caps_off&=~(uint32_t)(XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN);
  stems_on(&all,2,1);stems_on(&all,3,0);shot(&u,&all,"play-4deck-stems-all");
  /* Four-stem sets (audio/RAW4.md) on decks 1, 3 and 4, with BYPASS; the D3 tab, bass and vocal muted there; then the
     deck without one of the four, on BYPASS. */
  all.capabilities|=XZ_SHELL_CAP_STEM_BYPASS;
  for(int d=0;d<4;d++){all.deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS)|XZ_SHELL_KNOWN(XZ_SHELL_F_VINYL);all.deck[d].caps_off&=~(uint32_t)XZ_SHELL_CAP_STEM_BYPASS;all.deck[d].stem_count=d==1?3:4;}
  all.deck[2].stem_muted=12;all.deck[2].vinyl=1;all.deck[3].stem_gain[3]=0;
  all.mods_settings_known=1;all.stem_order=0;all.key_feedback=1;
  shot(&u,&all,"play-4deck-four-stems");
  struct xz_shell_rect t=xz_shell_stem_tab(&all,2);
  xz_shell_input(&u,&all,&(struct xz_shell_event){XZ_SHELL_TOUCH_DOWN,t.x+t.w/2,t.y+t.h/2,0,0,-1},out);
  xz_shell_input(&u,&all,&(struct xz_shell_event){XZ_SHELL_TOUCH_UP,t.x+t.w/2,t.y+t.h/2,0,0,-1},out);
  shot(&u,&all,"play-4deck-four-stems-tab-3");
  u.stem_tab.deck=2;all.deck[1].stem_bypass=1;shot(&u,&all,"play-4deck-four-stems-bypass");u.stem_tab.deck=0;
  all.wave_order=1;shot(&u,&all,"play-4deck-four-stems-mixer");all.four_stems_lanes=1;shot(&u,&all,"play-4deck-four-stems-lanes");all.four_stems_lanes=0;all.wave_order=0;
  all.deck[3].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_ALERT);all.deck[3].alert=(struct xz_shell_alert){XZ_SHELL_ALERT_EMERGENCY_LOOP,NULL,NULL};
  shot(&u,&all,"play-4deck-four-stems-alert");}
 /* Deck 2's track has no prepared stems: no dots; the panel says so when deck 2 is shown. */
 m.deck[1].known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN));
 shot(&u,&m,"play-4deck-stems-deck2-none");
 stems_on(&m,1,4);
 m.capabilities|=XZ_SHELL_CAP_STEM_BYPASS;
 for(int d=0;d<2;d++)m.deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS);
 m.deck[1].stem_bypass=1;shot(&u,&m,"play-4deck-stems-bypass");
 m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_BELOW_HALF;

 /* GRID on deck 4: its buttons stand on its waveform; the stems stay in reach below. */
 m.capabilities|=XZ_SHELL_CAP_GRID_EDIT;
 u.deck=3;u.grid_mode=1;shot(&u,&m,"play-4deck-grid-deck4");
 stems_on(&m,3,2);shot(&u,&m,"play-4deck-grid-deck4-stems");
 u.deck=0;u.grid_mode=0;
 fx_model_four(&m,&track);

 m.deck[2].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_ALERT);
 m.deck[2].alert=(struct xz_shell_alert){XZ_SHELL_ALERT_READ_ERROR,"E-8302",NULL};
 shot(&u,&m,"play-4deck-alert-deck3");
 fx_model_four(&m,&track);

 m.deck[1].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_ON_AIR);m.deck[1].on_air=1;
 m.deck[3].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_ON_AIR);m.deck[3].on_air=1;
 m.settings.needle_lock_known=1;m.settings.needle_lock=1;
 u.display.wave_position=XZ_SHELL_POSITION_LEFT;shot(&u,&m,"play-4deck-on-air-needle-lock-left");
 u.display.wave_position=XZ_SHELL_POSITION_CENTER;
 fx_model_four(&m,&track);

 /* The bottom strip on the other screens: four compact quarters. */
 struct xz_shell_browse_model b;
 bx_build(&lib);bx_tracks(&b,&lib,XZ_SHELL_BROWSE);
 m.capabilities|=XZ_SHELL_CAP_BROWSE|XZ_SHELL_CAP_LOAD;m.browse=&b;
 open_screen(&u,&m,XZ_SHELL_KEY_BROWSE);u.deck=2;shot(&u,&m,"browse-4deck");
 struct xz_shell_rect row=xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_ROW,3);
 xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_TOUCH_DOWN,row.x+row.w/2,row.y+row.h/2,0,0,-1},out);
 xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_TOUCH_UP,row.x+row.w/2,row.y+row.h/2,0,0,-1},out);
 shot(&u,&m,"browse-4deck-load-cells");
 xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_KEY,0,0,0,XZ_SHELL_KEY_LOAD,0},out);
 shot(&u,&m,"browse-4deck-load-pair-1-3");key(&u,&m,XZ_SHELL_KEY_BACK);
 xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_KEY,0,0,0,XZ_SHELL_KEY_LOAD,1},out);
 shot(&u,&m,"browse-4deck-load-pair-2-4");key(&u,&m,XZ_SHELL_KEY_BACK);
 xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_ENCODER_PUSH,0,0,0,0,-1},out);
 shot(&u,&m,"browse-4deck-load-all");key(&u,&m,XZ_SHELL_KEY_BACK);
 m.settings_screen=fxs_reset();
 m.mods=&mods_model;
 open_screen(&u,&m,XZ_SHELL_KEY_MENU_HOLD);shot(&u,&m,"utility-4deck");
 open_screen(&u,&m,XZ_SHELL_KEY_SHORTCUT);shot(&u,&m,"shortcut-4deck");
 /* The software players: DECK SELECT on SHORTCUT, the left side on DECK 3. */
 {
  struct xz_shell_model p;fx_model_four_players(&p,&track);
  p.capabilities|=XZ_SHELL_CAP_BROWSE|XZ_SHELL_CAP_LOAD;p.browse=&b;p.settings_screen=m.settings_screen;
  open_screen(&u,&p,XZ_SHELL_KEY_SHORTCUT);shot(&u,&p,"shortcut-4deck-deck-select-left-3");
  p.sides_extra=3;shot(&u,&p,"shortcut-4deck-deck-select-both");
  p.sides_extra=0;shot(&u,&p,"shortcut-4deck-deck-select-native");
  xz_shell_init(&u);u.deck=2;p.sides_extra=1;shot(&u,&p,"play-4deck-players-left-3");
  open_screen(&u,&p,XZ_SHELL_KEY_BROWSE);u.deck=2;shot(&u,&p,"browse-4deck-players");
 }
 struct xz_shell_info_model im;struct xz_shell_source_model sm;
 fxi_artwork(art);fxi_info_full(&im,art);fxi_source_full(&sm);
 m.info=&im;m.source=&sm;m.capabilities|=XZ_SHELL_CAP_SOURCE;
 open_screen(&u,&m,XZ_SHELL_KEY_INFO);shot(&u,&m,"info-4deck");
 /* UNLOAD on the tabs of decks 3 and 4: deck 3 is cued, deck 4 plays. */
 {
  struct xz_shell_info_track row={0};
  row.known=XZ_SHELL_KNOWN(XZ_SHELL_I_ALBUM)|XZ_SHELL_KNOWN(XZ_SHELL_I_GENRE)|XZ_SHELL_KNOWN(XZ_SHELL_I_BITRATE)|XZ_SHELL_KNOWN(XZ_SHELL_I_RATING)|
   XZ_SHELL_KNOWN(XZ_SHELL_I_DATE_ADDED)|XZ_SHELL_KNOWN(XZ_SHELL_I_COMMENT);
  row.album="Coastline";row.genre="Melodic Techno";row.bitrate_kbps=320;row.rating=3;row.date_added="2026-09-14";row.comment="Long outro";
  for(int d=2;d<4;d++){xz_shell_info_player(&im.deck[d],&m.deck[d]);xz_shell_info_library(&im.deck[d],&row);im.deck[d].artwork=art;im.deck[d].artwork_side=FXI_ART_SIDE;im.deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_I_ARTWORK);}
  m.deck[3].unload=XZ_EXTRA_UNLOAD_PLAYING;
  open_screen(&u,&m,XZ_SHELL_KEY_INFO);u.stack[1].focus=3;shot(&u,&m,"info-4deck-unload");
  struct xz_shell_rect b3=xz_shell_info_rect(XZ_SHELL_INFO_R_UNLOAD,0);
  xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_TOUCH_DOWN,b3.x+b3.w/2,b3.y+b3.h/2,0,0,-1},out);
  xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_TOUCH_UP,b3.x+b3.w/2,b3.y+b3.h/2,0,0,-1},out);
  shot(&u,&m,"info-4deck-unload-now");
  open_screen(&u,&m,XZ_SHELL_KEY_INFO);u.stack[1].focus=4;
  m.notice=xz_extra_unload_text(1,XZ_EXTRA_UNLOAD_PLAYING);m.notice_at_ms=m.clock_ms;shot(&u,&m,"info-4deck-unload-playing");m.notice=NULL;m.notice_at_ms=0;
 }
 open_screen(&u,&m,XZ_SHELL_KEY_SOURCE);shot(&u,&m,"source-4deck");
 fx_deck_unloaded(&m.deck[3],XZ_SHELL_SRC_NONE);
 open_screen(&u,&m,XZ_SHELL_KEY_BROWSE);shot(&u,&m,"browse-4deck-deck4-unloaded");
 return 0;
}
