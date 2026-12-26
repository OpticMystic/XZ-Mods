#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
/* Header buttons, BEAT FX readout, playhead extrapolation, stable scrolling,
   key notation and the SHORTCUT display items. */
#include "fixtures.h"
#include "shell_browse.h"
#include "shell_settings.h"
#include "shell_info.h"
#include "shell_source.h"
#include "shell_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct xz_shell_browse_model browse_zero;static struct xz_shell_settings_model settings_zero;static struct xz_shell_info_model info_zero;static struct xz_shell_source_model source_zero;

#define STRIDE 804
#define GUARD 64
#define PIXELS (STRIDE*(XZ_SHELL_HEIGHT+2))
static uint16_t buffer_a[GUARD+PIXELS+GUARD], buffer_b[GUARD+PIXELS+GUARD];
static struct fx_track track;

static uint16_t *frame(uint16_t *buffer) { return buffer+GUARD+STRIDE; }
static void fill(uint16_t *buffer, uint16_t inside) {
 for(size_t i=0;i<GUARD+PIXELS+GUARD;i++)buffer[i]=0xa55a;
 for(int y=0;y<XZ_SHELL_HEIGHT;y++)for(int x=0;x<XZ_SHELL_WIDTH;x++)frame(buffer)[y*STRIDE+x]=inside;
}
static void check_guards(uint16_t *buffer) {
 for(size_t i=0;i<GUARD+STRIDE;i++)assert(buffer[i]==0xa55a);
 for(size_t i=GUARD+STRIDE+(size_t)STRIDE*XZ_SHELL_HEIGHT;i<GUARD+PIXELS+GUARD;i++)assert(buffer[i]==0xa55a);
 for(int y=0;y<XZ_SHELL_HEIGHT;y++)for(int x=XZ_SHELL_WIDTH;x<STRIDE;x++)assert(frame(buffer)[y*STRIDE+x]==0xa55a);
}
static uint16_t at(const uint16_t *f, int x, int y) { return f[(size_t)y*STRIDE+(size_t)x]; }
static uint16_t rgb565(uint32_t c) { return (uint16_t)(((c>>8)&0xf800)|((c>>5)&0x7e0)|((c>>3)&31)); }
static void render_checked(const struct xz_shell *u, const struct xz_shell_model *m, uint16_t *buffer) {
 fill(buffer,0xa55a);
 assert(xz_shell_render(u,m,frame(buffer),STRIDE));
 check_guards(buffer);
}
static size_t press(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_key k, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 struct xz_shell_event e={XZ_SHELL_KEY,0,0,0,k,-1};
 return xz_shell_input(u,m,&e,out);
}
static size_t touch(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_event_kind kind, int x, int y, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 struct xz_shell_event e={kind,x,y,0,0,-1};
 return xz_shell_input(u,m,&e,out);
}
static void enable_all_screens(struct xz_shell_model *m) {
 m->browse=&browse_zero;m->settings_screen=&settings_zero;
 m->source=&source_zero;m->info=&info_zero;
 m->capabilities|=XZ_SHELL_CAP_BROWSE|XZ_SHELL_CAP_TAG_LIST|XZ_SHELL_CAP_SEARCH|XZ_SHELL_CAP_SOURCE;
}

/* The mod header buttons answer on every screen, padded to 44 px, and their touch stays theirs. */
static void test_header_buttons(void) {
 struct xz_shell_model m;struct xz_shell_action out[XZ_SHELL_ACTIONS];
 fx_model_full(&m,&track);enable_all_screens(&m);
 assert(XZ_SHELL_HEADER_HIT_H>=44&&XZ_SHELL_STEMS_X+XZ_SHELL_STEMS_W<=XZ_SHELL_MODS_X&&XZ_SHELL_MODS_X+XZ_SHELL_MODS_W==XZ_SHELL_WIDTH);
 for(int screen=0;screen<XZ_SHELL_SCREEN_COUNT;screen++)for(int popup=0;popup<2;popup++){
  struct xz_shell u;xz_shell_init(&u);
  if(screen!=XZ_SHELL_PLAY){u.depth=2;u.stack[1]=(struct xz_shell_view){(enum xz_shell_screen)screen,0,0,0};}
  u.popup.kind=popup?XZ_SHELL_POPUP_RECENT:XZ_SHELL_POPUP_NONE;
  struct { int x, y; enum xz_shell_action_kind kind; } hits[]={
   {XZ_SHELL_STEMS_X,0,XZ_SHELL_ACT_TOGGLE_STEMS},{XZ_SHELL_STEMS_X+XZ_SHELL_STEMS_W/2,12,XZ_SHELL_ACT_TOGGLE_STEMS},
   {XZ_SHELL_STEMS_X+XZ_SHELL_STEMS_W,XZ_SHELL_HEADER_HIT_H-1,XZ_SHELL_ACT_TOGGLE_STEMS},
   {XZ_SHELL_MODS_X,12,XZ_SHELL_ACT_OPEN_MODS},{XZ_SHELL_WIDTH-1,XZ_SHELL_HEADER_HIT_H-1,XZ_SHELL_ACT_OPEN_MODS}};
  for(size_t i=0;i<sizeof hits/sizeof *hits;i++){
   struct xz_shell before=u;
   assert(xz_shell_render_frame(&u,&m,frame(buffer_a),STRIDE));
   int closing=screen!=XZ_SHELL_PLAY||popup;
   size_t n=touch(&u,&m,XZ_SHELL_TOUCH_DOWN,hits[i].x,hits[i].y,out);
   if(closing){
    assert(!n);
    if(hits[i].kind==XZ_SHELL_ACT_OPEN_MODS){
     if(popup)assert(u.popup.kind==XZ_SHELL_POPUP_NONE&&u.depth==before.depth);
     else assert(xz_shell_screen(&u)==XZ_SHELL_PLAY);
    }else assert(u.depth==before.depth&&u.popup.kind==before.popup.kind);
   }else assert(n==1&&out[0].kind==hits[i].kind&&out[0].deck==-1);
   assert(touch(&u,&m,XZ_SHELL_TOUCH_MOVE,200,300,out)==0);
   assert(touch(&u,&m,XZ_SHELL_TOUCH_UP,200,300,out)==0);
   assert(!u.down);u=before;
  }
  /* Just outside the buttons the screen gets the touch. */
  assert(sh_header_hit(XZ_SHELL_STEMS_X-1,10)==XZ_SHELL_ACT_NONE&&sh_header_hit(XZ_SHELL_MODS_X,XZ_SHELL_HEADER_HIT_H)==XZ_SHELL_ACT_NONE);
  /* Both are drawn on top, in the stock place and size; STEMS lights from the model. */
  m.stems_known=1;m.stems_on=screen&1;
  render_checked(&u,&m,buffer_a);
  assert(at(frame(buffer_a),XZ_SHELL_STEMS_X+2,2)==rgb565(screen!=XZ_SHELL_PLAY||popup?SH_CHROME:m.stems_on?SH_BLUE:XZ_FLAGSHIP_TILE));
  assert(at(frame(buffer_a),XZ_SHELL_MODS_X+2,2)==rgb565(XZ_FLAGSHIP_TILE));
  assert(at(frame(buffer_a),XZ_SHELL_MODS_X+2,XZ_SHELL_HEADER_BUTTON_H-1)==rgb565(SH_BLACK));
 }
 /* An unknown stems state never lights the button. */
 struct xz_shell u;xz_shell_init(&u);m.stems_known=0;m.stems_on=1;
 render_checked(&u,&m,buffer_a);assert(at(frame(buffer_a),XZ_SHELL_STEMS_X+2,2)==rgb565(XZ_FLAGSHIP_TILE));
 /* On PLAY, the header controls left of the buttons are padded the same way; deck 1's tag keeps its touch. */
 struct xz_shell_rect info=xz_shell_play_rect(&m,XZ_SHELL_R_INFO_BUTTON,0);
 assert(info.x+info.w<=XZ_SHELL_HEADER_X&&info.w>=44);
 assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,info.x+info.w/2,XZ_SHELL_HEADER_HIT_H-2,out)==0&&xz_shell_screen(&u)==XZ_SHELL_INFO);
 touch(&u,&m,XZ_SHELL_TOUCH_UP,0,0,out);
 xz_shell_init(&u);u.deck=1;
 struct xz_shell_rect tag=xz_shell_play_rect(&m,XZ_SHELL_R_DECK_TAG,0);
 assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,tag.x+20,tag.y+4,out)==1&&out[0].kind==XZ_SHELL_ACT_ACTIVE_DECK&&out[0].deck==0);
 puts("PASS header MODS and STEMS: every screen and popup, 44 px band, drawn on top");
}
/* Every pixel of the play frame is drawn each time: two different prefills give one image. */
static void test_full_coverage(void) {
 struct xz_shell u;struct xz_shell_model m;
 xz_shell_init(&u);fx_model_full(&m,&track);
 fill(buffer_a,0x0000);assert(xz_shell_render(&u,&m,frame(buffer_a),STRIDE));check_guards(buffer_a);
 fill(buffer_b,0xffff);assert(xz_shell_render(&u,&m,frame(buffer_b),STRIDE));check_guards(buffer_b);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 puts("PASS play frame covers every pixel");
}
static int fx_strip_count(const uint16_t *f, uint32_t color) {
 struct xz_shell_rect r=xz_shell_play_rect(NULL,XZ_SHELL_R_FX,0);
 int n=0;
 for(int y=r.y;y<r.y+r.h;y++)for(int x=r.x;x<r.x+r.w;x++)n+=at(f,x,y)==rgb565(color);
 return n;
}
static void test_fx_readout(void) {
 struct xz_shell u;struct xz_shell_model m;
 xz_shell_init(&u);fx_model_full(&m,&track);
 struct xz_shell_rect r=xz_shell_play_rect(&m,XZ_SHELL_R_FX,0),info=xz_shell_play_rect(&m,XZ_SHELL_R_INFO_BUTTON,0);
 assert(r.w>=240&&r.y>=0&&r.y+r.h<=xz_shell_play_rect(&m,XZ_SHELL_R_TOP_BAR,0).h&&r.x+r.w<info.x);
 /* Nothing read: a quiet strip, no red. */
 render_checked(&u,&m,buffer_a);
 assert(fx_strip_count(frame(buffer_a),SH_RED)==0);
 /* A known name bit with a NULL name, and garbage in every field whose bit is clear. */
 m.fx.known=1u<<XZ_SHELL_FX_F_NAME;m.fx.name=NULL;m.fx.on=1;m.fx.beat_num=-9;m.fx.time_ms=-1;m.fx.channel=(enum xz_shell_fx_channel)77;
 render_checked(&u,&m,buffer_b);
 assert(fx_strip_count(frame(buffer_b),SH_RED)==0);
 m.fx.known=(1u<<XZ_SHELL_FX_FIELD_COUNT)-1;m.fx.name="";m.fx.bpm_x10=-5;m.fx.level_pct=900;
 render_checked(&u,&m,buffer_b);
 /* ON fills the strip with the FX red; OFF does not. */
 fx_beat_fx(&m.fx,1,"ECHO",1,2,234);
 render_checked(&u,&m,buffer_a);
 assert(fx_strip_count(frame(buffer_a),SH_RED)>r.w*r.h/2);
 fx_beat_fx(&m.fx,0,"ECHO",1,2,234);
 render_checked(&u,&m,buffer_b);
 assert(fx_strip_count(frame(buffer_b),SH_RED)==0&&memcmp(buffer_a,buffer_b,sizeof buffer_a));
 /* An overlong name stays inside the strip; a beatless effect draws too. */
 static char wide[300];memset(wide,'W',sizeof wide-1);
 fx_beat_fx(&m.fx,1,wide,64,1,99999999);m.fx.tap=1;
 render_checked(&u,&m,buffer_a);
 for(int y=r.y;y<r.y+r.h;y++)assert(at(frame(buffer_a),r.x-1,y)==rgb565(SH_CHROME)&&at(frame(buffer_a),r.x+r.w,y)==rgb565(SH_CHROME));
 fx_beat_fx(&m.fx,1,"REVERB",0,0,-1);render_checked(&u,&m,buffer_a);
 /* REVERB shows its percent parameter (XZ manual p.104): the strip changes with the value. */
 fx_beat_fx(&m.fx,0,"REVERB",0,0,-1);render_checked(&u,&m,buffer_b);
 m.fx.known|=1u<<XZ_SHELL_FX_F_PERCENT;m.fx.percent=40;render_checked(&u,&m,buffer_a);
 assert(memcmp(buffer_a,buffer_b,sizeof buffer_a));
 m.fx.percent=-25;render_checked(&u,&m,buffer_b);assert(memcmp(buffer_a,buffer_b,sizeof buffer_a));
 /* Held to -100..100 as stock prints it: 100 and 250 read the same, -100 and -300 too, 99 does not. */
 m.fx.percent=100;render_checked(&u,&m,buffer_a);m.fx.percent=250;render_checked(&u,&m,buffer_b);assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 m.fx.percent=99;render_checked(&u,&m,buffer_b);assert(memcmp(buffer_a,buffer_b,sizeof buffer_a));
 m.fx.percent=-100;render_checked(&u,&m,buffer_a);m.fx.percent=-300;render_checked(&u,&m,buffer_b);assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 puts("PASS FX readout: unknown blanks, NULL name, loud ON, bounds, REVERB/PITCH percent");
}
static void test_extrapolation(void) {
 struct xz_shell_model m;fx_model_full(&m,&track);
 struct xz_shell_deck *d=&m.deck[0];
 d->elapsed_ms=60000;d->tempo_x100=0;
 m.clock_ms=10000;d->elapsed_at_ms=10000;
 assert(xz_shell_elapsed_now(&m,0)==60000);
 /* Paused: no movement however long ago it was read. */
 d->playing=0;m.clock_ms=10400;
 assert(xz_shell_elapsed_now(&m,0)==60000);
 /* Playing at 0 %: 1 ms per ms; at +10 %: 1.1 ms per ms; at -50 %: 0.5. */
 d->playing=1;
 assert(xz_shell_elapsed_now(&m,0)==60400);
 d->tempo_x100=1000;assert(xz_shell_elapsed_now(&m,0)==60440);
 m.clock_ms=10100;assert(xz_shell_elapsed_now(&m,0)==60110);
 d->tempo_x100=-5000;assert(xz_shell_elapsed_now(&m,0)==60050);
 /* Tempo unknown counts as 0 %; PLAYING unknown, no stamp, or a clock before the stamp: no movement. */
 d->tempo_x100=1000;d->known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO);assert(xz_shell_elapsed_now(&m,0)==60100);
 d->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO);
 d->known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_PLAYING);assert(xz_shell_elapsed_now(&m,0)==60000);
 d->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_PLAYING);
 d->elapsed_at_ms=0;assert(xz_shell_elapsed_now(&m,0)==60000);
 d->elapsed_at_ms=10200;assert(xz_shell_elapsed_now(&m,0)==60000);
 /* A stale reading stops after the cap instead of running on. */
 d->elapsed_at_ms=10000;d->tempo_x100=0;m.clock_ms=10000+5000;
 assert(xz_shell_elapsed_now(&m,0)==60000+XZ_SHELL_EXTRAPOLATE_MAX_MS);
 /* The clock wrapping past 2^32 still advances. */
 d->elapsed_at_ms=0xfffffff0u;m.clock_ms=0x10;assert(xz_shell_elapsed_now(&m,0)==60032);
 /* Clamped to the track, and wrapped inside an active loop. */
 d->elapsed_at_ms=10000;m.clock_ms=10300;d->elapsed_ms=FX_TOTAL_MS-100;assert(xz_shell_elapsed_now(&m,0)==FX_TOTAL_MS);
 d->elapsed_ms=1900;d->loop=(struct xz_shell_loop){1,1,1,1000,2000};assert(xz_shell_elapsed_now(&m,0)==1200);
 d->known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_ELAPSED);assert(xz_shell_elapsed_now(&m,0)==-1);
 assert(xz_shell_elapsed_now(&m,2)==-1&&xz_shell_elapsed_now(NULL,0)==-1);
 /* The render follows the clock while the model stays put; paused, it does not move. */
 struct xz_shell u;xz_shell_init(&u);
 fx_model_full(&m,&track);m.deck[0].elapsed_at_ms=m.clock_ms;
 render_checked(&u,&m,buffer_a);
 m.clock_ms+=17;render_checked(&u,&m,buffer_b);
 assert(memcmp(buffer_a,buffer_b,sizeof buffer_a));
 m.deck[0].playing=0;render_checked(&u,&m,buffer_b);
 m.clock_ms-=17;render_checked(&u,&m,buffer_a);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 puts("PASS playhead extrapolation: paused holds, tempo scales, stale caps, loops wrap");
}
/* Moving n track pixels moves the lane picture by exactly n pixels: no column shimmer. */
static void test_scroll_is_stable(void) {
 static const int pps[XZ_SHELL_ZOOM_MAX+1]={32,48,64,96,128,192,256};
 struct xz_shell u;struct xz_shell_model m;
 xz_shell_init(&u);fx_model_full(&m,&track);
 m.deck[0].known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_GRID)|XZ_SHELL_KNOWN(XZ_SHELL_F_HOT_CUES)|XZ_SHELL_KNOWN(XZ_SHELL_F_MEMORY_CUES)|
  XZ_SHELL_KNOWN(XZ_SHELL_F_CUE_POINT)|XZ_SHELL_KNOWN(XZ_SHELL_F_LOOP));
 struct xz_shell_rect lane=xz_shell_play_rect(&m,XZ_SHELL_R_LANE,0);
 for(int color=0;color<4;color++)for(int zoom=0;zoom<=XZ_SHELL_ZOOM_MAX;zoom++)for(int step=1;step<=9;step+=4){
  u.zoom=zoom;u.display.wave_color=(enum xz_shell_wave_color)color;
  int32_t from=90000+zoom*7;
  m.deck[0].elapsed_ms=from;render_checked(&u,&m,buffer_a);
  int32_t to=from+(step*1000+pps[zoom]/3)/pps[zoom];
  /* Real-time pitch-scaled axis: rate = 10000 + tempo_x100. */
  int64_t den=(int64_t)(10000+m.deck[0].tempo_x100)*1000;
  int shift=(int)(((int64_t)to*pps[zoom]*10000+den/2)/den-
    ((int64_t)from*pps[zoom]*10000+den/2)/den);
  m.deck[0].elapsed_ms=to;render_checked(&u,&m,buffer_b);
  int ph=-1;
  for(int x=lane.x;x<lane.x+lane.w;x++)if(at(frame(buffer_a),x,lane.y+1)==rgb565(SH_PLAYHEAD)){ph=x;break;}
  assert(ph>0&&shift>=0);
  for(int y=lane.y;y<lane.y+lane.h;y++)for(int x=lane.x+4+shift;x<lane.x+lane.w-4;x++){
   if(x==ph||x-shift==ph)continue;
   assert(at(frame(buffer_b),x-shift,y)==at(frame(buffer_a),x,y));
  }
 }
 puts("PASS lane scroll is whole-pixel stable at every zoom and colour");
}
static void test_key_display(void) {
 char b[8];
 static const struct { const char *in; enum xz_shell_key_display mode; const char *out; } cases[]={
  {"Am",XZ_SHELL_KEY_ALPHANUMERIC,"8A"},{"C",XZ_SHELL_KEY_ALPHANUMERIC,"8B"},{"Abm",XZ_SHELL_KEY_ALPHANUMERIC,"1A"},
  {"G#m",XZ_SHELL_KEY_ALPHANUMERIC,"1A"},{"B",XZ_SHELL_KEY_ALPHANUMERIC,"1B"},{"F#m",XZ_SHELL_KEY_ALPHANUMERIC,"11A"},
  {"E",XZ_SHELL_KEY_ALPHANUMERIC,"12B"},{"Fm",XZ_SHELL_KEY_ALPHANUMERIC,"4A"},
  {"9A",XZ_SHELL_KEY_CLASSIC,"Em"},{"12A",XZ_SHELL_KEY_CLASSIC,"Dbm"},{"10b",XZ_SHELL_KEY_CLASSIC,"D"},{"1B",XZ_SHELL_KEY_CLASSIC,"B"},
  {"9A",XZ_SHELL_KEY_ALPHANUMERIC,"9A"},{"Em",XZ_SHELL_KEY_CLASSIC,"Em"},{"F\xe2\x99\xafm",XZ_SHELL_KEY_ALPHANUMERIC,"11A"},
  {"Abmaj7/Eb",XZ_SHELL_KEY_ALPHANUMERIC,"Abmaj7/Eb"},{"13A",XZ_SHELL_KEY_CLASSIC,"13A"},{"",XZ_SHELL_KEY_CLASSIC,""},
  {"Am",XZ_SHELL_KEY_AS_DECK,"Am"}};
 for(size_t i=0;i<sizeof cases/sizeof *cases;i++)assert(!strcmp(sh_key_text(cases[i].in,cases[i].mode,b,sizeof b),cases[i].out));
 assert(sh_key_text(NULL,XZ_SHELL_KEY_CLASSIC,b,sizeof b)==NULL);
 /* Every alphanumeric key survives a round trip through classic. */
 for(int n=1;n<=12;n++)for(int l=0;l<2;l++){
  char key[4],c[8],a[8];snprintf(key,sizeof key,"%d%c",n,l?'B':'A');
  const char *classic=sh_key_text(key,XZ_SHELL_KEY_CLASSIC,c,sizeof c);
  assert(!strcmp(sh_key_text(classic,XZ_SHELL_KEY_ALPHANUMERIC,a,sizeof a),key));
 }
 puts("PASS key notation converts both ways and leaves other text alone");
}
/* SHORTCUT over the runtime's real table: display items present and settable, read-only items hand off. */
static void test_shortcut_items(void) {
 struct xz_shell u;struct xz_shell_model m;struct xz_shell_action out[XZ_SHELL_ACTIONS];
 static const char *const time_c[]={"REMAIN","TIME"},*const q_c[]={"1/8","1/4","1/2","1"},*const off_on[]={"OFF","ON"};
 static struct xz_shell_setting_item items[3];
 items[0]=(struct xz_shell_setting_item){XZ_SHELL_ITEM_TIME_MODE,XZ_SHELL_SETTING_CAT_DJ_SETTING,"TIME MODE",time_c,2,0,1,1};
 items[1]=(struct xz_shell_setting_item){XZ_SHELL_ITEM_QUANTIZE_BEAT,XZ_SHELL_SETTING_CAT_DJ_SETTING,"QUANTIZE BEAT VALUE",q_c,4,3,1,1};
 items[2]=(struct xz_shell_setting_item){XZ_SHELL_ITEM_AUTO_CUE,XZ_SHELL_SETTING_CAT_DJ_SETTING,"AUTO CUE",off_on,2,1,1,0};
 static struct xz_shell_settings_model table={3,items,NULL};
 fx_model_full(&m,&track);m.settings_screen=&table;
 m.settings.writable=((uint64_t)1<<XZ_SHELL_SET_TIME_MODE)|((uint64_t)1<<XZ_SHELL_ITEM_QUANTIZE_BEAT);
 xz_shell_init(&u);
 assert(press(&u,&m,XZ_SHELL_KEY_SHORTCUT,out)==0&&xz_shell_screen(&u)==XZ_SHELL_SHORTCUT);
 /* Reading order: player settings, the four display items, then my settings. */
 static const int order[]={XZ_SHELL_ITEM_QUANTIZE_BEAT,XZ_SHELL_ITEM_BEAT_JUMP_BEAT,XZ_SHELL_ITEM_HOT_CUE_AUTO_LOAD,
  XZ_SHELL_ITEM_WAVE_COLOR,XZ_SHELL_ITEM_WAVE_POSITION,XZ_SHELL_ITEM_KEY_DISPLAY,XZ_SHELL_ITEM_WAVE_ZOOM,
  XZ_SHELL_ITEM_TIME_MODE,XZ_SHELL_ITEM_PLAY_MODE,XZ_SHELL_ITEM_AUTO_CUE};
 for(size_t i=0;i<sizeof order/sizeof *order;i++){
  render_checked(&u,&m,buffer_a);
  assert(u.stack[1].cursor-1==order[i]||(i==0&&u.stack[1].cursor==0));
  struct xz_shell_event push={XZ_SHELL_ENCODER_PUSH,0,0,0,0,-1};
  struct xz_shell before=u;
  size_t n=xz_shell_input(&u,&m,&push,out);
  switch(order[i]){
  case XZ_SHELL_ITEM_QUANTIZE_BEAT:assert(n==1&&out[0].kind==XZ_SHELL_ACT_SET_SETTING&&out[0].id==order[i]&&out[0].value==0);break;
  case XZ_SHELL_ITEM_TIME_MODE:assert(n==1&&out[0].kind==XZ_SHELL_ACT_SET_SETTING&&out[0].value==XZ_SHELL_TIME_ELAPSED);break;
  case XZ_SHELL_ITEM_WAVE_COLOR:   /* a local pick also stops the waveform following the sticks' colours */
   assert(n==2&&out[0].kind==XZ_SHELL_ACT_SET_SETTING&&out[0].id==order[i]&&out[0].value==XZ_SHELL_WAVE_STEMS&&u.display.wave_color==XZ_SHELL_WAVE_STEMS);
   assert(out[1].id==XZ_SHELL_ITEM_USB_COLORS&&out[1].value==XZ_SHELL_USB_COLORS_TILE);break;
  case XZ_SHELL_ITEM_WAVE_POSITION:assert(n==1&&out[0].id==order[i]&&u.display.wave_position==XZ_SHELL_POSITION_LEFT);break;
  case XZ_SHELL_ITEM_KEY_DISPLAY:assert(n==1&&out[0].id==order[i]&&u.display.key_display==XZ_SHELL_KEY_CLASSIC);break;
  case XZ_SHELL_ITEM_WAVE_ZOOM:assert(n==1&&out[0].kind==XZ_SHELL_ACT_ZOOM&&u.zoom==XZ_SHELL_ZOOM_DEFAULT+1);break;
  default:  /* read only: keep the screen and its current value */
   assert(n==0);
   assert(!memcmp(&before.display,&u.display,sizeof u.display)&&before.zoom==u.zoom);
  }
  struct xz_shell_event next={XZ_SHELL_ENCODER_TURN,0,0,1,0,-1};
  xz_shell_input(&u,&m,&next,out);
 }
 /* Without the capability the runtime items go read only; the display items stay live. */
 struct xz_shell_model no_set=m;no_set.capabilities&=~(uint32_t)XZ_SHELL_CAP_SET_SETTING;
 xz_shell_init(&u);press(&u,&no_set,XZ_SHELL_KEY_SHORTCUT,out);
 struct xz_shell_event push={XZ_SHELL_ENCODER_PUSH,0,0,0,0,-1},three={XZ_SHELL_ENCODER_TURN,0,0,3,0,-1};
 assert(xz_shell_input(&u,&no_set,&push,out)==0);
 xz_shell_input(&u,&no_set,&three,out);
 assert(xz_shell_input(&u,&no_set,&push,out)==2&&out[0].kind==XZ_SHELL_ACT_SET_SETTING&&out[0].id==XZ_SHELL_ITEM_WAVE_COLOR);
 /* The display settings drive the play screen: BLUE paints no amber in the lanes. */
 xz_shell_init(&u);u.display.wave_color=XZ_SHELL_WAVE_BLUE;
 render_checked(&u,&m,buffer_a);
 struct xz_shell_rect lane=xz_shell_play_rect(&m,XZ_SHELL_R_LANE,0);
 int amber=0,lit=0;
 for(int y=lane.y;y<lane.y+lane.h;y++)for(int x=lane.x+4;x<lane.x+lane.w;x++){amber+=at(frame(buffer_a),x,y)==rgb565(SH_WAVE_MID);lit+=at(frame(buffer_a),x,y)!=0;}
 assert(amber==0&&lit>1000);
 /* Restoring persisted values: only shell-owned ids, only in range. */
 assert(xz_shell_restore_setting(&u,XZ_SHELL_SET_WAVE_COLOR,XZ_SHELL_WAVE_RGB)==1&&u.display.wave_color==XZ_SHELL_WAVE_RGB);
 assert(xz_shell_restore_setting(&u,XZ_SHELL_SET_WAVE_COLOR,4)==0&&u.display.wave_color==XZ_SHELL_WAVE_RGB);
 assert(xz_shell_restore_setting(&u,XZ_SHELL_SET_WAVE_COLOR,XZ_SHELL_WAVE_STEMS)==1&&u.display.wave_color==XZ_SHELL_WAVE_STEMS);
 assert(xz_shell_restore_setting(&u,XZ_SHELL_ITEM_KEY_DISPLAY,XZ_SHELL_KEY_ALPHANUMERIC)==1&&u.display.key_display==XZ_SHELL_KEY_ALPHANUMERIC);
 assert(xz_shell_restore_setting(&u,XZ_SHELL_ITEM_WAVE_ZOOM,XZ_SHELL_ZOOM_MAX)==1&&u.zoom==XZ_SHELL_ZOOM_MAX);
 assert(xz_shell_restore_setting(&u,XZ_SHELL_ITEM_WAVE_ZOOM,-1)==0&&xz_shell_restore_setting(&u,XZ_SHELL_SET_TIME_MODE,0)==0);
 assert(xz_shell_restore_setting(NULL,XZ_SHELL_SET_WAVE_COLOR,0)==0);
 /* A corrupt display value draws the defaults instead of reading past a table. */
 u.display.wave_color=(enum xz_shell_wave_color)99;u.display.key_display=(enum xz_shell_key_display)-3;
 u.display.wave_position=(enum xz_shell_wave_position)7;render_checked(&u,&m,buffer_a);
 puts("PASS SHORTCUT items: display settings shell-owned and live, read-only items hand off");
}

/* Runtime notices: shown for XZ_SHELL_NOTICE_MS from notice_at_ms, on every screen, inside their box,
   never over the header buttons. */
static int differs_outside(const uint16_t *a, const uint16_t *b, struct xz_shell_rect r) {
 for(int y=0;y<XZ_SHELL_HEIGHT;y++)for(int x=0;x<XZ_SHELL_WIDTH;x++){
  if(x>=r.x-1&&x<r.x+r.w+1&&y>=r.y-1&&y<r.y+r.h+1)continue;
  if(at(a,x,y)!=at(b,x,y))return 1;
 }
 return 0;
}
static void test_notice(void) {
 struct xz_shell u;struct xz_shell_model m,plain;
 fx_model_full(&m,&track);enable_all_screens(&m);
 m.clock_ms=50000;m.notice="DECK 1 DID NOT LOAD THE TRACK";m.notice_at_ms=50000;
 assert(sh_notice_shown(&m));
 m.clock_ms=50000+XZ_SHELL_NOTICE_MS-1;assert(sh_notice_shown(&m));
 m.clock_ms=50000+XZ_SHELL_NOTICE_MS;assert(!sh_notice_shown(&m));
 m.clock_ms=49999;assert(!sh_notice_shown(&m));                 /* raised after this frame's clock */
 m.notice_at_ms=0xffffff00u;m.clock_ms=0x100;assert(sh_notice_shown(&m));   /* across the clock wrap */
 m.notice=NULL;assert(!sh_notice_shown(&m));
 m.notice="";assert(!sh_notice_shown(&m));
 /* Drawn over every screen, inside its box, below the header buttons. */
 static char wide[400];memset(wide,'W',sizeof wide-1);
 static char words[400];
 for(int i=0;i<(int)sizeof words-1;i++)words[i]=i%9==8?' ':'A'+i%7;words[sizeof words-1]=0;
 const char *texts[]={"DECK 1 DID NOT LOAD THE TRACK","SELECT A TRACK, THEN PRESS LOAD",
  "THE TRACK ON USB 2 COULD NOT BE READ BECAUSE THE DEVICE WAS REMOVED WHILE IT WAS LOADING",wide,words,"OK",
  "\xc3\x89T\xc3\x89 \xff\xfe BAD BYTES"};
 for(size_t t=0;t<sizeof texts/sizeof *texts;t++){
  int lines;struct xz_shell_rect r=sh_notice_rect(texts[t],&lines);
  assert(r.x>=0&&r.x+r.w<=XZ_SHELL_WIDTH&&r.y>=XZ_SHELL_HEADER_HIT_H&&r.y+r.h<=XZ_SHELL_HEIGHT&&r.w>=200&&(lines==1||lines==2));
  for(int screen=0;screen<XZ_SHELL_SCREEN_COUNT;screen++){
   xz_shell_init(&u);
   if(screen!=XZ_SHELL_PLAY){u.depth=2;u.stack[1]=(struct xz_shell_view){(enum xz_shell_screen)screen,0,0,0};}
   m.notice=texts[t];m.notice_at_ms=m.clock_ms=7000;
   plain=m;plain.notice=NULL;
   render_checked(&u,&plain,buffer_b);
   render_checked(&u,&m,buffer_a);
   /* PLAY: the top bar's BEAT FX strip, not the centred box (test_notice_place.c covers it in every view). */
   struct xz_shell_rect box=sh_notice_place(&u,&m,texts[t],NULL);
   uint32_t fill=screen==XZ_SHELL_PLAY?0x2b1d00:SH_ROW_ALT;
   int inset=screen==XZ_SHELL_PLAY?4:1;
   if(screen==XZ_SHELL_PLAY)assert(box.y+box.h<=26&&box.x>=8&&box.x+box.w<=498);
   else assert(box.x==r.x&&box.y==r.y&&box.w==r.w&&box.h==r.h);
   assert(!differs_outside(frame(buffer_a),frame(buffer_b),box));
   assert(memcmp(buffer_a,buffer_b,sizeof buffer_a));
   /* Text stays inside the box: its edge columns are border, never ink. */
   int top=screen==XZ_SHELL_PLAY?box.y+1:box.y+3;
   for(int y=top;y<box.y+box.h-1;y++)for(int x=box.x+inset;x<box.x+(screen==XZ_SHELL_PLAY?8:12);x++)assert(at(frame(buffer_a),x,y)==rgb565(fill));
   for(int y=top;y<box.y+box.h-1;y++)for(int x=box.x+box.w-(screen==XZ_SHELL_PLAY?8:12);x<box.x+box.w-1;x++)assert(at(frame(buffer_a),x,y)==rgb565(fill));
   m.clock_ms=7000+XZ_SHELL_NOTICE_MS;plain.clock_ms=m.clock_ms;
   render_checked(&u,&m,buffer_a);render_checked(&u,&plain,buffer_b);
   assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
  }
 }
 /* The two runtime sentences each read on one line. */
 int lines;sh_notice_rect("DECK 1 DID NOT LOAD THE TRACK",&lines);assert(lines==1);
 sh_notice_rect("SELECT A TRACK, THEN PRESS LOAD",&lines);assert(lines==1);
 sh_notice_rect(texts[2],&lines);assert(lines==2);
 puts("PASS notice toast: timing, wrap, every screen, inside its box, under the header; on PLAY in the top bar");
}
/* Held MENU opens MODS > UTILITY and remains there on another hold; a short
   MENU on PLAY does nothing. The runtime's key probe reads exactly this: an effect without HAND_OFF
   means SWALLOW, so a held MENU never reaches the stock menu while the shell draws. */
static void test_menu_hold(void) {
 struct xz_shell_model m;struct xz_shell_action out[XZ_SHELL_ACTIONS];
 fx_model_full(&m,&track);enable_all_screens(&m);
 for(int screen=0;screen<XZ_SHELL_SCREEN_COUNT;screen++){
  struct xz_shell u;xz_shell_init(&u);
  if(screen!=XZ_SHELL_PLAY){u.depth=2;u.stack[1]=(struct xz_shell_view){(enum xz_shell_screen)screen,0,0,0};}
  struct xz_shell before=u;
  size_t n=press(&u,&m,XZ_SHELL_KEY_MENU_HOLD,out);
  for(size_t i=0;i<n;i++)assert(out[i].kind!=XZ_SHELL_ACT_HAND_OFF);
  if(screen==XZ_SHELL_UTILITY){
   assert(n==0&&memcmp(&u,&before,sizeof u)&&u.depth==2&&u.mods_view.tab==0&&u.mods_view.on_tabs);
   struct xz_shell at_row=u;
   assert(press(&u,&m,XZ_SHELL_KEY_MENU_HOLD,out)==0&&!memcmp(&u,&at_row,sizeof u)&&u.depth==2);
  }
  else assert(xz_shell_screen(&u)==XZ_SHELL_UTILITY&&u.depth==before.depth+1&&u.mods_view.tab==0&&u.mods_view.on_tabs);
  render_checked(&u,&m,buffer_a);
 }
 /* Short MENU on PLAY asks for the one MODS menu (the runtime's panel); the shell stays on PLAY under it. */
 struct xz_shell u;xz_shell_init(&u);
 assert(press(&u,&m,XZ_SHELL_KEY_MENU,out)==1&&out[0].kind==XZ_SHELL_ACT_OPEN_MODS&&out[0].value==-1&&xz_shell_screen(&u)==XZ_SHELL_PLAY&&u.depth==1);
 /* Only without the settings slot does held MENU go to the stock UTILITY. */
 m.settings_screen=NULL;
 assert(press(&u,&m,XZ_SHELL_KEY_MENU_HOLD,out)==1&&out[0].kind==XZ_SHELL_ACT_HAND_OFF&&out[0].id==XZ_SHELL_UTILITY);
 puts("PASS held MENU opens UTILITY on every screen; short MENU on PLAY opens the one MODS menu");
}

/* STEMS: the stem layer in the stem pad colours, muted stems grey, 3BAND while a deck has no layer. */
static int lane_count(const uint16_t *f, int deck, uint32_t color) {
 struct xz_shell_rect lane=xz_shell_play_rect(NULL,XZ_SHELL_R_LANE,deck);
 int n=0;
 for(int y=lane.y;y<lane.y+lane.h;y++)for(int x=lane.x+4;x<lane.x+lane.w;x++)n+=at(f,x,y)==rgb565(color);
 return n;
}
static void test_stem_wave(void) {
 struct xz_shell u;struct xz_shell_model m;
 xz_shell_init(&u);fx_model_full(&m,&track);
 for(int d=0;d<2;d++)m.deck[d].known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_LOOP)|XZ_SHELL_KNOWN(XZ_SHELL_F_HOT_CUES));
 /* Deck 1 sits in a drop (drums, harmonics), deck 2 in the break, where the vocal sings. */
 m.deck[1].elapsed_ms=FX_BEAT_MS*4*8*3/100+FX_BEAT_MS/100;
 u.display.wave_color=XZ_SHELL_WAVE_STEMS;
 render_checked(&u,&m,buffer_a);
 const uint16_t *f=frame(buffer_a);
 /* Two tones per layer, as the stem buttons: a lighter interior fills, the bright colour outlines. */
 const uint32_t drums=sh_stem_bright(&m,0),harmonics=sh_stem_bright(&m,1),vocal=sh_stem_bright(&m,2);
 assert(drums==0x4b4ace&&harmonics==0xac1f12&&vocal==0x15b634);
 assert(lane_count(f,0,sh_stem_wave_fill(drums))>200&&lane_count(f,0,drums)>40);
 assert(lane_count(f,0,sh_stem_wave_fill(harmonics))>200&&lane_count(f,0,harmonics)>40);
 assert(lane_count(f,1,sh_stem_wave_fill(vocal))>100&&lane_count(f,1,vocal)>20);
 assert(lane_count(f,0,SH_WAVE_MID)==0&&lane_count(f,1,SH_WAVE_MID)==0);     /* not 3BAND */
 /* Colours the DJ picked win over the defaults; the runtime's other colours do not. */
 m.stem_rgb_known=1;m.stem_rgb[0]=0xffff00;m.stem_rgb[1]=0x00ffff;m.stem_rgb[2]=0xff00ff;
 render_checked(&u,&m,buffer_a);
 assert(lane_count(f,0,sh_stem_wave_fill(drums))>200&&lane_count(f,0,0xffff00)==0);
 m.stem_rgb_custom=5;
 render_checked(&u,&m,buffer_a);
 assert(lane_count(f,0,0xffff00)>40&&lane_count(f,0,sh_stem_wave_fill(0xffff00))>200&&lane_count(f,0,sh_stem_wave_fill(drums))==0);
 assert(lane_count(f,0,sh_stem_wave_fill(harmonics))>200&&lane_count(f,1,0xff00ff)>20);
 m.stem_rgb_known=0;m.stem_rgb_custom=0;
 /* Muted stems grey out; the mute bits mean nothing without their known bit. */
 m.deck[0].stem_muted=1;m.deck[1].stem_muted=4;
 struct xz_shell_model unknown_mute=m;
 for(int d=0;d<2;d++)unknown_mute.deck[d].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE);
 render_checked(&u,&unknown_mute,buffer_b);
 assert(lane_count(frame(buffer_b),0,sh_stem_wave_fill(drums))>200);
 render_checked(&u,&m,buffer_a);
 /* A muted layer is a dim grey with no outline. */
 assert(lane_count(f,0,sh_stem_wave_fill(drums))==0&&lane_count(f,0,drums)==0&&lane_count(f,0,0x2a2a2a)>200);
 assert(lane_count(f,0,sh_stem_wave_fill(harmonics))>200&&lane_count(f,1,vocal)==0&&lane_count(f,1,sh_stem_wave_fill(vocal))==0);
 m.deck[0].stem_muted=m.deck[1].stem_muted=0;
 /* No stem layer: that deck draws 3BAND and says NO STEMS or LOADING STEMS...; the other keeps its stems. */
 render_checked(&u,&m,buffer_a);
 int dim_with=lane_count(f,1,SH_DIM);
 struct xz_shell_model half=m;half.deck[1].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE);
 render_checked(&u,&half,buffer_a);
 int dim_none=lane_count(f,1,SH_DIM);
 assert(lane_count(f,1,SH_WAVE_MID)>200&&dim_none>dim_with+20&&lane_count(f,0,sh_stem_wave_fill(drums))>200);
 /* Loading stems shows LOADING STEMS... instead of NO STEMS (longer label, more dim pixels). */
 {
  struct xz_shell_model loading=half;
  loading.deck[1].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_STATE);
  loading.deck[1].stem_state=XZ_SHELL_STEMS_LOADING;
  render_checked(&u,&loading,buffer_b);
  assert(memcmp(buffer_a,buffer_b,sizeof buffer_a)!=0&&lane_count(frame(buffer_b),1,SH_DIM)>dim_none+15);
 }
 half.deck[1].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE);half.deck[1].stems.columns=NULL;
 render_checked(&u,&half,buffer_b);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 /* With neither layer the lane is empty but the frame still draws. */
 half.deck[1].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_WAVE);render_checked(&u,&half,buffer_b);
 assert(lane_count(frame(buffer_b),1,SH_WAVE_MID)==0);
 /* Overviews follow the mode: stem colours in the strip, played part grey. */
 struct xz_shell_rect ov=xz_shell_play_rect(&m,XZ_SHELL_R_OVERVIEW,0);
 render_checked(&u,&m,buffer_a);
 int stem=0,amber=0;
 for(int y=ov.y;y<ov.y+ov.h;y++)for(int x=ov.x;x<ov.x+ov.w;x++){
  uint16_t p=at(f,x,y);stem+=p==rgb565(sh_stem_wave_fill(drums))||p==rgb565(drums)||p==rgb565(sh_stem_wave_fill(harmonics))||p==rgb565(harmonics);amber+=p==rgb565(SH_WAVE_MID);
 }
 assert(stem>200&&amber==0);
 /* Partial progressive live stems: valid columns draw STEMS, unanalysed columns fall back to 3BAND in both
    lane and overview, and the "NO STEMS" hint drops once any stem blocks are present. */
 {
  static uint8_t partial[(FX_LANE_COLUMNS+7)/8];
  memset(partial,0,sizeof partial);
  /* Mark a quarter-track window starting at elapsed_ms analysed on deck 0: left of the playhead in the lane
     and the unplayed tail of the overview stay 3BAND, while right of the playhead draws STEMS in both. */
  uint32_t split_col=(uint32_t)((uint64_t)m.deck[0].elapsed_ms*FX_LANE_COLUMNS/FX_TOTAL_MS);
  uint32_t end_col=split_col+FX_LANE_COLUMNS/4;
  if(end_col>FX_LANE_COLUMNS)end_col=FX_LANE_COLUMNS;
  for(uint32_t i=split_col;i<end_col;i++)partial[i>>3]|=(uint8_t)(1u<<(i&7u));
  struct xz_shell_model prog=m;
  prog.deck[0].stems_valid=partial;
  prog.deck[1].stems_valid=partial;
  render_checked(&u,&prog,buffer_a);
  const uint16_t *pf=frame(buffer_a);
  /* Both STEMS colours and 3BAND fallback coexist on deck 0's lane and overview! */
  assert(lane_count(pf,0,sh_stem_wave_fill(drums))>80&&lane_count(pf,0,SH_WAVE_MID)>80);
  /* No "NO STEMS" hint once progressive stem blocks are drawing (same dim pixel count as full stems). */
  assert(lane_count(pf,1,SH_DIM)<=dim_with+10);
  int ov_stem=0,ov_amber=0;
  for(int y=ov.y;y<ov.y+ov.h;y++)for(int x=ov.x;x<ov.x+ov.w;x++){
   uint16_t p=at(pf,x,y);
   ov_stem+=p==rgb565(sh_stem_wave_fill(drums))||p==rgb565(drums)||p==rgb565(sh_stem_wave_fill(harmonics))||p==rgb565(harmonics);
   ov_amber+=p==rgb565(SH_WAVE_MID);
  }
  assert(ov_stem>40&&ov_amber>40);
  /* Marking every column valid eliminates the 3BAND fallback completely. */
  memset(partial,0xff,sizeof partial);
  render_checked(&u,&prog,buffer_b);
  assert(lane_count(frame(buffer_b),0,SH_WAVE_MID)==0&&lane_count(frame(buffer_b),0,sh_stem_wave_fill(drums))>200);
 }
 /* Wild stem data is tolerated: huge counts with a short span, all-zero columns, a one-column track. */
 static struct xz_shell_column silent[3],loud[1]={{255,255,255}};
 m.deck[0].stems=(struct xz_shell_wave){silent,3,FX_TOTAL_MS};m.deck[1].stems=(struct xz_shell_wave){loud,1,1};
 render_checked(&u,&m,buffer_a);
 m.deck[0].stems=(struct xz_shell_wave){track.stems,FX_LANE_COLUMNS,1};
 for(int zoom=0;zoom<=XZ_SHELL_ZOOM_MAX;zoom++){u.zoom=zoom;render_checked(&u,&m,buffer_a);}
 puts("PASS STEMS: stem colours, runtime colours, muted grey, 3BAND fallback with a hint, overview, wild data");
}
/* Pixels that differ between two frames, and their bounding box. */
static int diff_box(const uint16_t *a, const uint16_t *b, struct xz_shell_rect *box) {
 int n=0,x0=XZ_SHELL_WIDTH,y0=XZ_SHELL_HEIGHT,x1=-1,y1=-1;
 for(int y=0;y<XZ_SHELL_HEIGHT;y++)for(int x=0;x<XZ_SHELL_WIDTH;x++)if(at(a,x,y)!=at(b,x,y)){
  n++;x0=x<x0?x:x0;y0=y<y0?y:y0;x1=x>x1?x:x1;y1=y>y1?y:y1;
 }
 *box=n?(struct xz_shell_rect){x0,y0,x1-x0+1,y1-y0+1}:(struct xz_shell_rect){0,0,0,0};
 return n;
}
static int box_inside(struct xz_shell_rect in, struct xz_shell_rect out) {
 return in.x>=out.x&&in.y>=out.y&&in.x+in.w<=out.x+out.w&&in.y+in.h<=out.y+out.h;
}
static int count_in(const uint16_t *f, struct xz_shell_rect r, uint32_t color) {
 int n=0;
 for(int y=r.y;y<r.y+r.h;y++)for(int x=r.x;x<r.x+r.w;x++)n+=at(f,x,y)==rgb565(color);
 return n;
}
static int ink_in(const uint16_t *f, struct xz_shell_rect r) { return r.w*r.h-count_in(f,r,SH_CHROME); }
/* The column's key block: everything under the source row. */
static struct xz_shell_rect key_block(int deck) {
 struct xz_shell_rect col=xz_shell_play_rect(NULL,XZ_SHELL_R_INFO_COLUMN,deck);
 return (struct xz_shell_rect){col.x,col.y+47,col.w,col.h-47};
}
/* The XZ has a pad bank for beat jumps and its QUANTIZE lamp in each deck strip: the column draws
   neither. The deck's live key takes their place, with cents, the analysed key and KEY SYNC. */
static void test_live_key(void) {
 struct xz_shell u;struct xz_shell_model m,other;
 xz_shell_init(&u);fx_model_full(&m,&track);
 /* Beat jump draws nowhere; quantize only in its strip, on the caption row over the time. */
 render_checked(&u,&m,buffer_a);
 other=m;for(int d=0;d<2;d++){other.deck[d].beat_jump_num=d?1:64;other.deck[d].beat_jump_den=d?2:1;}
 render_checked(&u,&other,buffer_b);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 struct xz_shell_rect box;
 for(int d=0;d<2;d++){
  other=m;other.deck[d].quantize_on=!m.deck[d].quantize_on;other.deck[d].quantize_den=8;
  render_checked(&u,&other,buffer_b);
  struct xz_shell_rect s=xz_shell_play_rect(&m,XZ_SHELL_R_STRIP,d),row={s.x,s.y+30,s.w,16};
  assert(diff_box(frame(buffer_a),frame(buffer_b),&box)>20&&box_inside(box,row));
  assert(box.x>xz_shell_play_rect(&m,XZ_SHELL_R_TIME,d).x+60);   /* right of REMAIN / TIME */
 }
 /* Nearby compatible keys within 25 cents are green, including wheel neighbours. */
 struct xz_shell_rect k1=key_block(0),k2=key_block(1);
 struct xz_shell_rect name2={k2.x,k2.y+22,60,20},name1={k1.x,k1.y+22,60,20};
 assert(count_in(frame(buffer_a),name2,SH_KEY_GREEN)>40&&count_in(frame(buffer_a),name1,SH_WHITE)>40);
 other=m;other.deck[1].key_cents=40;render_checked(&u,&other,buffer_b);
 assert(count_in(frame(buffer_b),name2,SH_KEY_AMBER)>40);
 /* The KEY SYNC lamp replaces the KEY caption: blue on deck 2, none on deck 1. */
 struct xz_shell_rect cap2={k2.x,k2.y,k2.w,19},cap1={k1.x,k1.y,k1.w,19};
 assert(count_in(frame(buffer_a),cap2,SH_BLUE)>40&&count_in(frame(buffer_a),cap1,SH_BLUE)==0);
 /* The analysed key shows under the playing key only once they differ. */
 struct xz_shell_rect from2={k2.x,k2.y+50,k2.w,14},from1={k1.x,k1.y+50,k1.w,14};
 assert(count_in(frame(buffer_a),from2,SH_CHROME)<from2.w*from2.h-20&&count_in(frame(buffer_a),from1,SH_CHROME)==from1.w*from1.h);
 /* Every key change stays in the key block (KEY SYNC also blinks MASTER TEMPO, checked below). */
 other=m;other.deck[1].key="F#m";other.deck[1].key_cents=-37;other.deck[1].key_original="Abmaj7/Eb";
 render_checked(&u,&other,buffer_b);
 assert(diff_box(frame(buffer_a),frame(buffer_b),&box)>0&&box_inside(box,k2));
 /* Cents: the tail right of the name, gone on the semitone. */
 struct xz_shell_rect tail={k2.x+62,k2.y+20,k2.w-62,14};
 other=m;other.deck[1].key_cents=0;render_checked(&u,&other,buffer_b);
 assert(ink_in(frame(buffer_a),tail)>10&&ink_in(frame(buffer_b),tail)==0);
 /* A name the key face cannot draw, wild cents and a NULL analysed key stay in the column. */
 other=m;other.deck[1].key="Abmaj7/Eb";other.deck[1].key_cents=-999;other.deck[1].key_original=NULL;other.deck[0].key="";
 render_checked(&u,&other,buffer_b);
 for(int d=0;d<2;d++){struct xz_shell_rect k=key_block(d),edge={k.x+k.w-5,k.y,5,k.h};assert(count_in(frame(buffer_b),edge,SH_CHROME)==edge.w*edge.h);}
 /* An older runtime: no analysed key, no KEY SYNC. The key draws as before, with its key-shift step and
    no cents; nothing reads key_original, key_cents or key_synced, and MASTER TEMPO is steady. */
 struct xz_shell_model old=m;
 for(int d=0;d<2;d++)old.deck[d].known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_KEY_ORIGINAL)|XZ_SHELL_KNOWN(XZ_SHELL_F_KEY_SYNC));
 render_checked(&u,&old,buffer_b);
 assert(count_in(frame(buffer_b),name2,SH_KEY_GREEN)>40&&count_in(frame(buffer_b),cap2,SH_BLUE)==0);
 assert(count_in(frame(buffer_b),from2,SH_CHROME)==from2.w*from2.h&&ink_in(frame(buffer_b),tail)>10);  /* the step, not cents */
 other=old;for(int d=0;d<2;d++){other.deck[d].key_original=(const char *)1;other.deck[d].key_cents=77;other.deck[d].key_synced=1;}
 render_checked(&u,&other,buffer_a);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 other.clock_ms+=500;render_checked(&u,&other,buffer_a);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 /* No key read: the blank, dim. */
 other=m;other.deck[1].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_KEY);render_checked(&u,&other,buffer_b);
 assert(count_in(frame(buffer_b),name2,SH_KEY_AMBER)==0&&count_in(frame(buffer_b),name2,0x5a5a5a)>10);
 puts("PASS live key: no beat jump or quantize in the column, playing key, cents, analysed key, KEY SYNC, old runtime");
}
/* KEY SYNC blinks MASTER TEMPO from the model clock alone: 500 ms lit, 500 ms dark, only the chip changes. */
static void test_key_sync_blink(void) {
 assert(sh_key_sync_lit(0)&&sh_key_sync_lit(499)&&!sh_key_sync_lit(500)&&!sh_key_sync_lit(999)&&sh_key_sync_lit(1000));
 assert(sh_key_sync_lit(123456)&&!sh_key_sync_lit(123999));
 struct xz_shell u;struct xz_shell_model m;struct xz_shell_rect box;
 xz_shell_init(&u);fx_model_full(&m,&track);
 struct xz_shell_rect s=xz_shell_play_rect(&m,XZ_SHELL_R_STRIP,1);
 m.clock_ms=40000;render_checked(&u,&m,buffer_a);
 m.clock_ms=40500;render_checked(&u,&m,buffer_b);
 int n=diff_box(frame(buffer_a),frame(buffer_b),&box);
 assert(n>20&&box_inside(box,s)&&box.w<=30&&box.h<=16);
 assert(count_in(frame(buffer_a),box,SH_RED)>20&&count_in(frame(buffer_b),box,SH_RED)==0);
 /* Every frame inside a phase is the same picture: the presenter redraws at 61.6 Hz without flicker. */
 m.clock_ms=40016;render_checked(&u,&m,buffer_b);assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 m.clock_ms=40499;render_checked(&u,&m,buffer_b);assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 m.clock_ms=41000;render_checked(&u,&m,buffer_b);assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 /* KEY SYNC off: MASTER TEMPO shows its own state and the clock changes nothing. */
 m.deck[1].key_synced=0;m.deck[1].master_tempo=1;
 m.clock_ms=40000;render_checked(&u,&m,buffer_a);
 m.clock_ms=40500;render_checked(&u,&m,buffer_b);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a)&&count_in(frame(buffer_a),box,SH_RED)>20);
 m.deck[1].master_tempo=0;render_checked(&u,&m,buffer_b);assert(count_in(frame(buffer_b),box,SH_RED)==0);
 /* KEY SYNC with MASTER TEMPO unread still blinks the chip. */
 m.deck[1].key_synced=1;m.deck[1].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_MASTER_TEMPO);
 m.clock_ms=40000;render_checked(&u,&m,buffer_a);
 m.clock_ms=40500;render_checked(&u,&m,buffer_b);
 assert(count_in(frame(buffer_a),box,SH_RED)>20&&count_in(frame(buffer_b),box,SH_RED)==0);
 puts("PASS KEY SYNC blinks MASTER TEMPO on the model clock, 500 ms phases, nothing else moves");
}
/* The stock indicators the DJ may hide: the mode lamps (and their touch) and each deck's QUANTIZE lamp. */
static void test_hidden_indicators(void) {
 struct xz_shell u;struct xz_shell_model m;struct xz_shell_action out[XZ_SHELL_ACTIONS];struct xz_shell_rect box;
 xz_shell_init(&u);fx_model_full(&m,&track);
 assert(u.display.hidden==0);
 render_checked(&u,&m,buffer_a);
 struct xz_shell_rect lamps={0,0,xz_shell_play_rect(&m,XZ_SHELL_R_FX,0).x-2,24};
 assert(count_in(frame(buffer_a),lamps,SH_RED)>20);   /* A. HOT CUE lights red for ON */
 assert(xz_shell_restore_setting(&u,XZ_SHELL_ITEM_MODE_LAMPS,1)==1&&u.display.hidden==1u<<XZ_SHELL_IND_MODE_LAMPS);
 render_checked(&u,&m,buffer_b);
 /* The FX strip takes the room; no lamp ink is left, and the lamps no longer answer touch. */
 assert(count_in(frame(buffer_b),lamps,SH_RED)==0&&count_in(frame(buffer_b),lamps,SH_WHITE)==0);
 assert(at(frame(buffer_b),8,12)==rgb565(SH_RAIL));
 assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,20,12,out)==0);touch(&u,&m,XZ_SHELL_TOUCH_UP,0,0,out);
 assert(diff_box(frame(buffer_a),frame(buffer_b),&box)>0&&box_inside(box,xz_shell_play_rect(&m,XZ_SHELL_R_TOP_BAR,0)));
 /* QUANTIZE hidden: the strip draws as though quantize were unread. */
 assert(xz_shell_restore_setting(&u,XZ_SHELL_ITEM_QUANTIZE_LAMP,1)==1);
 render_checked(&u,&m,buffer_a);
 struct xz_shell_model unread=m;
 for(int d=0;d<2;d++)unread.deck[d].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_QUANTIZE);
 render_checked(&u,&unread,buffer_b);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 /* Shown again, both come back; only 0 and 1 are values. */
 assert(xz_shell_restore_setting(&u,XZ_SHELL_ITEM_MODE_LAMPS,0)==1&&xz_shell_restore_setting(&u,XZ_SHELL_ITEM_QUANTIZE_LAMP,0)==1&&u.display.hidden==0);
 assert(xz_shell_restore_setting(&u,XZ_SHELL_ITEM_QUANTIZE_LAMP,2)==0&&xz_shell_restore_setting(&u,XZ_SHELL_ITEM_MODE_LAMPS,-1)==0&&u.display.hidden==0);
 assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,20,12,out)==1&&out[0].kind==XZ_SHELL_ACT_SET_SETTING);touch(&u,&m,XZ_SHELL_TOUCH_UP,0,0,out);
 /* The items read the shell's state, for the runtime's APPEARANCE tab and its store. */
 struct xz_shell_setting_item it;
 u.display.hidden=1u<<XZ_SHELL_IND_QUANTIZE;
 assert(sh_settings_item(&u,&m,XZ_SHELL_ITEM_QUANTIZE_LAMP,&it)&&it.known&&it.current==1&&it.writable&&it.choice_count==2);
 assert(sh_settings_item(&u,&m,XZ_SHELL_ITEM_MODE_LAMPS,&it)&&it.current==0);
 assert(sh_settings_set(&u,XZ_SHELL_ITEM_MODE_LAMPS,1,out)==1&&out[0].kind==XZ_SHELL_ACT_SET_SETTING&&out[0].id==XZ_SHELL_ITEM_MODE_LAMPS
  &&out[0].value==1&&out[0].deck==-1&&!sh_indicator_shown(&u,XZ_SHELL_IND_MODE_LAMPS));
 puts("PASS hidden indicators: mode lamps and their touch, QUANTIZE lamp, restore values, settings items");
}
static void same_key_blocks(const struct xz_shell_model *m){
 for(int deck=0;deck<(m->deck_count==4?4:2);deck++){
  struct xz_shell_rect b=xz_shell_play_rect(m,XZ_SHELL_R_INFO_COLUMN,deck);b.y+=47;b.h-=47;
  for(int y=b.y;y<b.y+b.h;y++)for(int x=b.x;x<b.x+b.w;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
 }
}
static void test_mods_key_policy(void){
 struct xz_shell u,ref;struct xz_shell_model m,expected;
 for(int count=2;count<=4;count+=2){
  xz_shell_init(&u);fx_model_full(&m,&track);m.deck_count=count;
  for(int deck=0;deck<count;deck++){
   m.deck[deck]=m.deck[0];m.deck[deck].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_KEY_ORIGINAL)|XZ_SHELL_KNOWN(XZ_SHELL_F_KEY_SYNC);
   m.deck[deck].master=0;m.deck[deck].key="Fm";m.deck[deck].key_original="Am";m.deck[deck].key_cents=12;m.deck[deck].key_synced=1;m.deck[deck].key_matches_master=0;
  }
  m.mods_settings_known=1;m.key_feedback=0;m.browse_traffic=0;m.stem_order=4;
  render_checked(&u,&m,buffer_a);expected=m;expected.mods_settings_known=0;
  for(int deck=0;deck<count;deck++){expected.deck[deck].key="Am";expected.deck[deck].key_cents=0;expected.deck[deck].key_shift=0;expected.deck[deck].key_synced=0;}
  render_checked(&u,&expected,buffer_b);same_key_blocks(&m);
  m.key_feedback=1;m.key_format=2;u.display.key_display=XZ_SHELL_KEY_CLASSIC;
  ref=u;ref.display.key_display=XZ_SHELL_KEY_ALPHANUMERIC;expected=m;expected.mods_settings_known=0;
  render_checked(&u,&m,buffer_a);render_checked(&ref,&expected,buffer_b);same_key_blocks(&m);
  m.key_format=1;u.display.key_display=XZ_SHELL_KEY_ALPHANUMERIC;ref=u;ref.display.key_display=XZ_SHELL_KEY_CLASSIC;
  render_checked(&u,&m,buffer_a);render_checked(&ref,&expected,buffer_b);same_key_blocks(&m);
 }
 m.deck[0].master=1;m.deck[0].key="Fm";
 assert(sh_key_ink(&m,"Fm",1,SH_WHITE)==SH_WHITE);
 m.browse_traffic=1;assert(sh_key_ink(&m,"Fm",1,SH_WHITE)==SH_KEY_GREEN);
 puts("PASS MODS key policy: original key with feedback off, shared notation on all four lanes, traffic colors off/on");
}

static void test_colored_memory_cues_and_countdown(void) {
 struct xz_shell u;struct xz_shell_model m;
 xz_shell_init(&u);fx_model_full(&m,&track);
 /* Clear hot cues and ordinary cue point so memory cues alone drive both markers and countdown. */
 struct xz_shell_deck *d=&m.deck[0];
 memset(d->hot_cue,0,sizeof d->hot_cue);
 d->known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_HOT_CUES)|XZ_SHELL_KNOWN(XZ_SHELL_F_CUE_POINT)|XZ_SHELL_KNOWN(XZ_SHELL_F_LOOP));
 d->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_MEMORY_CUES)|XZ_SHELL_KNOWN(XZ_SHELL_F_GRID);
 d->elapsed_ms=fx_beat_ms(64);d->playing=0;
 /* 1) Colored memory cue (Aqua), uncolored memory cue (fallback SH_MEMORY), uncolored memory loop (fallback SH_LOOP). */
 const uint32_t aqua=0x20c8ff,purple=0x9b3cff;
 d->memory_count=3;
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(66),aqua,0,""};
 d->memory_cue[1]=(struct xz_shell_cue){1,fx_beat_ms(68),0,0,""};
 d->memory_cue[2]=(struct xz_shell_cue){1,fx_beat_ms(70),0,1,""};
 render_checked(&u,&m,buffer_a);
 /* Lane top downward triangles + bottom ticks carry each memory cue's colour. */
 struct xz_shell_rect lane=xz_shell_play_rect(&m,XZ_SHELL_R_LANE,0);
 int found_aqua_lane=0,found_mem_lane=0,found_loop_lane=0;
 for(int x=lane.x;x<lane.x+lane.w;x++){
  uint16_t top=at(frame(buffer_a),x,lane.y),bot=at(frame(buffer_a),x,lane.y+lane.h-1);
  if(top==rgb565(aqua)&&bot==rgb565(aqua))found_aqua_lane=1;
  if(top==rgb565(SH_MEMORY)&&bot==rgb565(SH_MEMORY))found_mem_lane=1;
  if(top==rgb565(SH_LOOP)&&bot==rgb565(SH_LOOP))found_loop_lane=1;
 }
 assert(found_aqua_lane&&found_mem_lane&&found_loop_lane);
 /* Overview memory cue triangles carry the same colours above the overview strip. */
 struct xz_shell_rect ov=xz_shell_play_rect(&m,XZ_SHELL_R_OVERVIEW,0);
 int found_aqua_ov=0,found_mem_ov=0,found_loop_ov=0;
 for(int y=ov.y-12;y<ov.y;y++)for(int x=ov.x;x<ov.x+ov.w;x++){
  uint16_t p=at(frame(buffer_a),x,y);
  if(p==rgb565(aqua))found_aqua_ov=1;
  if(p==rgb565(SH_MEMORY))found_mem_ov=1;
  if(p==rgb565(SH_LOOP))found_loop_ov=1;
 }
 assert(found_aqua_ov&&found_mem_ov&&found_loop_ov);
 /* 2) 32-bar (128 beats) beat countdown: visible at 96 beats (24.0) and 128 beats (32.0) with purple cue triangle + white text; hidden at 129 beats (32.1). */
 int ph_x=98+(XZ_SHELL_WIDTH-98-2)/2;
 int cd_x=ph_x+5,cd_y=lane.y+10+3;
 d->memory_count=1;
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+96),purple,0,""};
 render_checked(&u,&m,buffer_a);
 int tri_purple=0,txt_white=0;
 for(int y=cd_y;y<cd_y+SH_CAP_SMALL;y++)for(int x=cd_x;x<cd_x+7;x++)if(at(frame(buffer_a),x,y)==rgb565(purple))tri_purple++;
 for(int y=cd_y;y<cd_y+SH_CAP_SMALL;y++)for(int x=cd_x+9;x<cd_x+42;x++)if(at(frame(buffer_a),x,y)==rgb565(SH_WHITE))txt_white++;
 assert(tri_purple>=8&&txt_white>=10);
 /* Exactly 128 beats (32.0 bars) is still shown. */
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+128),purple,0,""};
 render_checked(&u,&m,buffer_a);
 tri_purple=0;txt_white=0;
 for(int y=cd_y;y<cd_y+SH_CAP_SMALL;y++)for(int x=cd_x;x<cd_x+7;x++)if(at(frame(buffer_a),x,y)==rgb565(purple))tri_purple++;
 for(int y=cd_y;y<cd_y+SH_CAP_SMALL;y++)for(int x=cd_x+9;x<cd_x+42;x++)if(at(frame(buffer_a),x,y)==rgb565(SH_WHITE))txt_white++;
 assert(tri_purple>=8&&txt_white>=10);
 /* 129 beats (32.1 bars) is hidden (matches no-cue baseline in the countdown region). */
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+129),purple,0,""};
 render_checked(&u,&m,buffer_a);
 d->memory_count=0;
 render_checked(&u,&m,buffer_b);
 for(int y=cd_y-1;y<cd_y+SH_CAP_SMALL+2;y++)for(int x=cd_x-2;x<cd_x+44;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
 puts("PASS colored memory cues & 32-bar countdown: lane/overview triangles, fallbacks, 128-beat threshold, colored triangle");
}

static int count_white_box(const uint16_t *fb, int x0, int y0, int x1, int y1) {
 int n=0;
 for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++)if(at(frame((uint16_t *)fb),x,y)==rgb565(SH_WHITE))n++;
 return n;
}
static void test_memory_cue_comments(void) {
 struct xz_shell u;struct xz_shell_model m;
 xz_shell_init(&u);fx_model_full(&m,&track);
 struct xz_shell_deck *d=&m.deck[0];
 memset(d->hot_cue,0,sizeof d->hot_cue);
 d->known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_HOT_CUES)|XZ_SHELL_KNOWN(XZ_SHELL_F_CUE_POINT)|XZ_SHELL_KNOWN(XZ_SHELL_F_LOOP)|XZ_SHELL_KNOWN(XZ_SHELL_F_ON_AIR));
 d->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_MEMORY_CUES)|XZ_SHELL_KNOWN(XZ_SHELL_F_GRID);
 d->elapsed_ms=fx_beat_ms(64);d->playing=0;
 const uint32_t purple=0x9b3cff,aqua=0x20c8ff,orange=0xff8c1a,green=0x28e028;
 struct xz_shell_rect lane=xz_shell_play_rect(&m,XZ_SHELL_R_LANE,0);
 int ph_x=98+(XZ_SHELL_WIDTH-98-2)/2;
 int cd_x=ph_x+5,cd_y=lane.y+10+3;
 const struct xz_canvas meas={NULL,XZ_SHELL_WIDTH,XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT,XZ_THEME_FLAGSHIP};
 int tw=sh_text_width(meas,"16.0",SH_SMALL);
 int lx=cd_x+tw+13;
 /* 1) Strict stock parity: blank, ASCII whitespace, C0/DEL/C1 controls, NBSP/Unicode spaces, and BOM/ZWSP render identically across the full frame. */
 d->memory_count=1;
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+64),purple,0,""};
 render_checked(&u,&m,buffer_a);
 static const char *const invisible[]={
  "   ","\t\r\n","\x7f\xc2\x80\xc2\x9f","\xc2\xa0\xe2\x80\x83\xe3\x80\x80","\xef\xbb\xbf\xe2\x80\x8b"
 };
 for(size_t k=0;k<sizeof invisible/sizeof invisible[0];k++){
  xz_shell_cue_copy_comment(d->memory_cue[0].comment,sizeof d->memory_cue[0].comment,invisible[k]);
  render_checked(&u,&m,buffer_b);
  assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 }
 /* Smart quotes, em-dash, and horizontal ellipsis normalize cleanly to crisp ASCII instead of '?' placeholders. */
 xz_shell_cue_copy_comment(d->memory_cue[0].comment,sizeof d->memory_cue[0].comment,"Drop \xe2\x80\x94 \xe2\x80\x98Vox\xe2\x80\x99");
 render_checked(&u,&m,buffer_b);
 xz_shell_cue_copy_comment(d->memory_cue[0].comment,sizeof d->memory_cue[0].comment,"Drop - 'Vox'");
 render_checked(&u,&m,buffer_a);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 /* Restore blank baseline in buffer_a before checking "Drop" placement. */
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+64),purple,0,""};
 render_checked(&u,&m,buffer_a);
 /* 2) Short comment ("Drop") renders right next to the countdown pill while keeping triangle + digits intact. */
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+64),purple,0,"Drop"};
 render_checked(&u,&m,buffer_b);
 /* Countdown triangle and digits match the blank-comment baseline pixel-for-pixel. */
 for(int y=cd_y-1;y<cd_y+SH_CAP_SMALL+2;y++)for(int x=cd_x-2;x<cd_x+tw+11;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
 /* Divider and white comment text appear right next to the pill. */
 assert(at(frame(buffer_b),lx-1,cd_y+3)==rgb565(xz_blend(SH_BLACK,purple,180)));
 int drop_w=sh_text_width(meas,"Drop",SH_SMALL);
 assert(count_white_box(buffer_b,lx+2,cd_y,lx+2+drop_w,cd_y+SH_CAP_SMALL)>=12);
 /* Past the short comment backing, pixels still match the baseline waveform. */
 for(int y=cd_y-1;y<cd_y+SH_CAP_SMALL+2;y++)for(int x=lx+drop_w+6;x<lx+170;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
 /* 3) Long comment truncation (ASCII & UTF-8): bounded within 160 px cap and never overlaps ON AIR badge. */
 d->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_ON_AIR);d->on_air=1;
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+64),aqua,0,""};
 render_checked(&u,&m,buffer_a);
 xz_shell_cue_copy_comment(d->memory_cue[0].comment,sizeof d->memory_cue[0].comment,
  "Super Long Memory Cue Comment \xc3\x89t\xc3\xa9 Describing Big Second Drop");
 render_checked(&u,&m,buffer_b);
 assert(count_white_box(buffer_b,lx+2,cd_y,lx+162,cd_y+SH_CAP_SMALL)>=40);
 int on_air_w=sh_text_width(meas,"ON AIR",SH_SMALL)+12;
 int on_air_x=98+(XZ_SHELL_WIDTH-98-2)-on_air_w-4;
 for(int y=cd_y-1;y<cd_y+SH_CAP_SMALL+2;y++)for(int x=lx+166;x<on_air_x;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
 for(int y=lane.y+3;y<lane.y+19;y++)for(int x=on_air_x;x<on_air_x+on_air_w;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
 /* 4) Closer hot cue without comment hides the farther memory cue's comment; coincident hot cue + memory cue keeps hot cue colour and memory cue comment. */
 d->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_HOT_CUES);
 d->hot_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+16),green,0,""};
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+64),purple,0,"Drop"};
 render_checked(&u,&m,buffer_a);
 d->memory_cue[0].comment[0]=0;
 render_checked(&u,&m,buffer_b);
 assert(!memcmp(buffer_a,buffer_b,sizeof buffer_a));
 d->hot_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+64),green,0,""};
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+64),purple,0,"Drop"};
 render_checked(&u,&m,buffer_b);
 assert(at(frame(buffer_b),lx-1,cd_y+3)==rgb565(xz_blend(SH_BLACK,green,180)));
 assert(count_white_box(buffer_b,lx+2,cd_y,lx+2+drop_w,cd_y+SH_CAP_SMALL)>=12);
 /* LEFT playhead position + ON AIR: long comment stays strictly inside [WAVE_X, on_air_x). */
 u.display.wave_position=XZ_SHELL_POSITION_LEFT;
 d->hot_cue[0].set=0;
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+64),aqua,0,""};
 render_checked(&u,&m,buffer_a);
 xz_shell_cue_copy_comment(d->memory_cue[0].comment,sizeof d->memory_cue[0].comment,
  "Left Playhead Very Long Memory Cue Comment That Truncates At 160px Cap");
 render_checked(&u,&m,buffer_b);
 for(int y=lane.y+3;y<lane.y+19;y++)for(int x=on_air_x;x<on_air_x+on_air_w;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
 u.display.wave_position=XZ_SHELL_POSITION_CENTER;
 /* 5) 32-bar boundary with comment: visible at 128 beats, hidden at 129 beats. */
 d->known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_HOT_CUES)|XZ_SHELL_KNOWN(XZ_SHELL_F_ON_AIR));
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+128),orange,0,"Outro"};
 render_checked(&u,&m,buffer_a);
 int tw32=sh_text_width(meas,"32.0",SH_SMALL),lx32=cd_x+tw32+13;
 assert(count_white_box(buffer_a,lx32+2,cd_y,lx32+60,cd_y+SH_CAP_SMALL)>=12);
 d->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+129),orange,0,"Outro"};
 render_checked(&u,&m,buffer_a);
 d->memory_count=0;
 render_checked(&u,&m,buffer_b);
 for(int y=cd_y-1;y<cd_y+SH_CAP_SMALL+2;y++)for(int x=cd_x-2;x<lx32+64;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
 /* 6) All 4 decks (Decks 1-4) in four-deck view: commented decks draw labels, blank deck stays identical. */
 xz_shell_init(&u);fx_model_full(&m,&track);m.deck_count=4;
 const uint32_t cols[4]={purple,aqua,green,orange};
 const char *labels[4]={"Drop","","Buildup","Breakdown Very Long Transition Label That Must Truncate Cleanly"};
 for(int deck=0;deck<4;deck++){
  m.deck[deck]=m.deck[0];
  struct xz_shell_deck *k=&m.deck[deck];
  memset(k->hot_cue,0,sizeof k->hot_cue);
  k->known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_HOT_CUES)|XZ_SHELL_KNOWN(XZ_SHELL_F_CUE_POINT)|XZ_SHELL_KNOWN(XZ_SHELL_F_LOOP)|XZ_SHELL_KNOWN(XZ_SHELL_F_ON_AIR));
  k->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_MEMORY_CUES)|XZ_SHELL_KNOWN(XZ_SHELL_F_GRID);
  k->elapsed_ms=fx_beat_ms(64);k->playing=0;k->memory_count=1;
  k->memory_cue[0]=(struct xz_shell_cue){1,fx_beat_ms(64+32),cols[deck],0,""};
 }
 render_checked(&u,&m,buffer_a);
 for(int deck=0;deck<4;deck++)xz_shell_cue_copy_comment(m.deck[deck].memory_cue[0].comment,sizeof m.deck[deck].memory_cue[0].comment,labels[deck]);
 render_checked(&u,&m,buffer_b);
 int tw8=sh_text_width(meas,"8.0",SH_SMALL),lx8=cd_x+tw8+13;
 for(int deck=0;deck<4;deck++){
  struct xz_shell_rect r=xz_shell_play_rect(&m,XZ_SHELL_R_LANE,deck);
  int y0=r.y+20+8+3; /* four_deck wave title (20) + tick_h (8) + 3 */
  if(!labels[deck][0]){
   for(int y=r.y;y<r.y+r.h;y++)for(int x=r.x;x<r.x+r.w;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
  }else{
   assert(at(frame(buffer_b),lx8-1,y0+3)==rgb565(xz_blend(SH_BLACK,cols[deck],180)));
   assert(count_white_box(buffer_b,lx8+2,y0,lx8+162,y0+SH_CAP_SMALL)>=12);
   for(int y=y0-1;y<y0+SH_CAP_SMALL+2;y++)for(int x=lx8+166;x<r.x+r.w;x++)assert(at(frame(buffer_a),x,y)==at(frame(buffer_b),x,y));
  }
 }
 puts("PASS memory cue comments: blank parity, short label, long truncation, ON AIR clearance, precedence, 32-bar boundary, Decks 1-4");
}

int main(void) {
 fx_track_build(&track,7);
 test_header_buttons();
 test_full_coverage();
 test_fx_readout();
 test_extrapolation();
 test_scroll_is_stable();
 test_mods_key_policy();
 test_key_display();
 test_shortcut_items();
 test_notice();
 test_menu_hold();
 test_stem_wave();
 test_live_key();
 test_key_sync_blink();
 test_hidden_indicators();
 test_colored_memory_cues_and_countdown();
 test_memory_cue_comments();
 puts("PASS play header, FX, extrapolation and shortcut");
 return 0;
}
