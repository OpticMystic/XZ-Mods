#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
/* The STEMS button in four lanes: one press hides every stem button, the next shows them, and the 2 DECKS
   layout neither changes nor applies there. The four waveforms stand flush with nothing between them; each deck's
   column has a dot per stem, and the panel below them has a tab per deck and the shown deck's stems as large faders,
   three or four of them. Two lanes keep stepping. */
#include "four_deck_fixtures.h"
#include "../ui/wave_viewport.h"
#include "shell_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct fx_track track;
static uint16_t pixels[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT],other[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static struct xz_shell_action out[XZ_SHELL_ACTIONS];

static uint16_t rgb565(uint32_t c) { return (uint16_t)(((c>>8)&0xf800)|((c>>5)&0x7e0)|((c>>3)&31)); }
static uint16_t px(const uint16_t *f, int x, int y) { return f[y*XZ_SHELL_WIDTH+x]; }
static void render(const struct xz_shell *u, const struct xz_shell_model *m, uint16_t *f) { assert(xz_shell_render(u,m,f,XZ_SHELL_WIDTH)); }
static int same(const uint16_t *a, const uint16_t *b, struct xz_shell_rect r) {
 for(int y=r.y;y<r.y+r.h;y++)if(memcmp(a+y*XZ_SHELL_WIDTH+r.x,b+y*XZ_SHELL_WIDTH+r.x,(size_t)r.w*sizeof *a))return 0;
 return 1;
}
/* What the runtime's stem state says for a deck: its track has prepared stems (the stem mute bits are known). */
static void stems(struct xz_shell_model *m, int deck, int prepared) {
 const uint64_t bits=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN);
 if(prepared){m->deck[deck].known|=bits;m->deck[deck].stem_muted=0;}
 else m->deck[deck].known&=~bits;
}
static void model(struct xz_shell_model *m, enum xz_shell_stem_layout layout) {
 fx_model_four(m,&track);
 m->capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN;
 m->stems_known=1;m->stems_on=layout!=XZ_SHELL_STEMS_HIDDEN;m->stem_layout_known=1;m->stem_layout=layout;
 for(int d=0;d<4;d++)stems(m,d,d<2);
}
static struct xz_shell_rect lane_of(const struct xz_shell_model *m, int d) { return xz_shell_play_rect(m,XZ_SHELL_R_LANE,d); }
/* The runtime's half (ui_runtime.c XZ_UI_STEMS_OVERLAY with XZ_UI_STEMS_BUTTON): one press of STEMS. */
static enum xz_stems_press press(const struct xz_shell *u, struct xz_shell_model *m) {
 enum xz_stems_press p=xz_stems_press(1,sh_play_four(u,m),m->four_stems_hidden,m->four_stems_lanes);
 if(p==XZ_STEMS_PRESS_PANEL)m->four_stems_hidden=m->four_stems_lanes=0;
 else if(p==XZ_STEMS_PRESS_LANES){m->four_stems_hidden=0;m->four_stems_lanes=1;}
 else if(p==XZ_STEMS_PRESS_HIDE){m->four_stems_hidden=1;m->four_stems_lanes=0;}
 else if(p==XZ_STEMS_PRESS_STEP){
  int at=0;while(at<XZ_SHELL_STEM_LAYOUTS&&xz_shell_stem_cycle[at]!=m->stem_layout)at++;
  m->stem_layout=xz_shell_stem_cycle[(at+1)%XZ_SHELL_STEM_LAYOUTS];
 }
 return p;
}
/* The decks whose stems can be reached in the panel; no lane ever has a stem row. */
static int decks_with(const struct xz_shell_model *m) {
 int n=0;
 for(int d=0;d<4;d++){n+=xz_shell_stem_button(NULL,m,d,0).h>0;assert(!m->play_placeholders||xz_shell_stem_panel(m).h==0);if(!m->play_placeholders)assert(xz_shell_stem_row(m,d).h==0);}
 return n;
}
/* The header STEMS button: lit (blue) or not, and whether its indicator bar carries the six layout marks. */
static int header_lit(const uint16_t *f) { return px(f,XZ_SHELL_STEMS_X+3,3)==rgb565(SH_BLUE); }
static int header_marks(const uint16_t *f) {
 int y=XZ_SHELL_HEADER_BUTTON_H-5,changes=0;
 for(int x=XZ_SHELL_STEMS_X+9;x<XZ_SHELL_STEMS_X+XZ_SHELL_STEMS_W-8;x++)changes+=px(f,x,y)!=px(f,x-1,y);
 return changes>0;
}

static void test_one_press_each(void) {
 struct xz_shell u;xz_shell_init(&u);
 struct xz_shell_model m;
 for(int layout=0;layout<XZ_SHELL_STEM_LAYOUTS;layout++){
  model(&m,(enum xz_shell_stem_layout)layout);
  assert(sh_play_four(&u,&m));
  /* Shown by default, whatever the 2 DECKS layout, HIDDEN included: decks 1 and 2 have stems. */
  assert(decks_with(&m)==2&&xz_shell_stem_panel(&m).h>=60&&xz_shell_stem_button(&u,&m,0,0).h>=60);
  assert(xz_shell_render_frame(&u,&m,pixels,XZ_SHELL_WIDTH));assert(header_lit(pixels)&&!header_marks(pixels));
  /* The header button still sends the one STEMS request; the runtime decides what it does. */
  assert(xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_TOUCH_DOWN,XZ_SHELL_STEMS_X+10,10,0,0,-1},out)==1&&
   out[0].kind==XZ_SHELL_ACT_TOGGLE_STEMS);
  xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_TOUCH_UP,XZ_SHELL_STEMS_X+10,10,0,0,-1},out);
  /* One press: a row on the waveform of each deck with stems, all of them at once, and no panel. */
  assert(press(&u,&m)==XZ_STEMS_PRESS_LANES&&!strcmp(xz_stems_press_notice(XZ_STEMS_PRESS_LANES),"STEM BUTTONS ON EACH WAVEFORM"));
  assert(xz_shell_stem_panel(&m).h==0&&m.stem_layout==(enum xz_shell_stem_layout)layout);
  for(int d=0;d<4;d++){
   struct xz_shell_rect row=xz_shell_stem_row(&m,d),lane=lane_of(&m,d);
   assert(xz_shell_stem_tab(&m,d).h==0&&(row.h>0)==(d<2)&&lane.h==76);
   if(d>=2)continue;
   assert(row.y>=lane.y&&row.y+row.h<=lane.y+lane.h);
   for(int s=0;s<3;s++){struct xz_shell_rect b=xz_shell_stem_button(&u,&m,d,s);assert(b.h>=row.h&&b.w>=44&&b.y+b.h>row.y);}
  }
  render(&u,&m,pixels);assert(header_lit(pixels)&&!header_marks(pixels));
  /* The next: every stem button gone, the layout untouched, STEMS dark. */
  assert(press(&u,&m)==XZ_STEMS_PRESS_HIDE&&!strcmp(xz_stems_press_notice(XZ_STEMS_PRESS_HIDE),"STEM BUTTONS HIDDEN"));
  assert(decks_with(&m)==0&&xz_shell_stem_panel(&m).h==0&&m.stem_layout==(enum xz_shell_stem_layout)layout);
  for(int d=0;d<4;d++)for(int s=0;s<3;s++)assert(xz_shell_stem_button(&u,&m,d,s).h==0);
  render(&u,&m,pixels);assert(!header_lit(pixels)&&!header_marks(pixels));
  /* The next press: the panel again. */
  assert(press(&u,&m)==XZ_STEMS_PRESS_PANEL&&!strcmp(xz_stems_press_notice(XZ_STEMS_PRESS_PANEL),"STEM BUTTONS IN ONE PANEL"));
  assert(decks_with(&m)==2&&m.stem_layout==(enum xz_shell_stem_layout)layout);
  render(&u,&m,pixels);assert(header_lit(pixels));
 }
 /* DECK VIEW 4 DECKS with decks 3 and 4 not connected is four lanes too. */
 fx_model_full(&m,&track);m.capabilities|=XZ_SHELL_CAP_STEM_MUTE;m.layout_preference=1+XZ_LAYOUT_FOUR;
 stems(&m,0,1);stems(&m,1,1);m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_BELOW_FULL;
 struct xz_shell_model view;xz_shell_play_projection(&u,&m,&view);
 /* ... whose lanes hold the connection card, so the stems keep their half rows there. */
 assert(sh_play_four(&u,&m)&&view.play_view_count==4&&view.play_placeholders&&xz_shell_stem_row(&view,1).h==24&&!xz_shell_stem_panel(&view).h);
 assert(press(&u,&m)==XZ_STEMS_PRESS_LANES&&press(&u,&m)==XZ_STEMS_PRESS_HIDE);
 xz_shell_play_projection(&u,&m,&view);assert(xz_shell_stem_row(&view,1).h==0);
 puts("PASS four-lane STEMS: panel, a row on each waveform, hidden, one press each; layout untouched; lamp follows, no marks");
}

/* The rows on the waveforms: every deck's buttons answer at once, with three and with four stems and BYPASS; no two
   controls share a pixel; a tap mutes the stem of the deck it stands on and a slide sets its level. */
static size_t touch(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_event_kind kind, int x, int y);
static void faders(struct xz_shell_model *m, int bypass, int count_);
static void test_lane_rows(void) {
 for(int n=3;n<=4;n++)for(int order=0;order<2;order++){
  struct xz_shell u;xz_shell_init(&u);
  struct xz_shell_model m;faders(&m,1,n);m.wave_order=order;m.four_stems_lanes=1;
  assert(!xz_shell_stem_panel(&m).h);
  for(int d=0;d<4;d++){
   struct xz_shell_rect lane=lane_of(&m,d);
   for(int s=0;s<=n;s++){
    struct xz_shell_rect b=s<n?xz_shell_stem_button(&u,&m,d,s):xz_shell_bypass_button(&u,&m,d);
    assert(b.h>=24&&b.w>=44&&b.y+b.h<=lane.y+lane.h+2);
    for(int e=0;e<4;e++)for(int t=0;t<=n;t++){
     if(e==d&&t==s)continue;
     struct xz_shell_rect o=t<n?xz_shell_stem_button(&u,&m,e,t):xz_shell_bypass_button(&u,&m,e);
     assert(b.x+b.w<=o.x||o.x+o.w<=b.x||b.y+b.h<=o.y||o.y+o.h<=b.y);
    }
    int x=b.x+b.w/2,y=b.y+b.h-6;
    size_t got=touch(&u,&m,XZ_SHELL_TOUCH_DOWN,x,y);
    if(!got)got=touch(&u,&m,XZ_SHELL_TOUCH_UP,x,y);else{struct xz_shell_action first=out[0];touch(&u,&m,XZ_SHELL_TOUCH_UP,x,y);out[0]=first;}
    assert(got==1&&out[0].deck==d&&(s==n?out[0].kind==XZ_SHELL_ACT_STEM_BYPASS:out[0].kind==XZ_SHELL_ACT_STEM_MUTE));
   }
  }
  render(&u,&m,pixels);
  /* Each stem keeps its place from left to right when STEMS steps between the rows and the panel. */
  for(int s=0;s<n;s++)for(int t=0;t<n;t++){
   m.four_stems_lanes=1;int rows=xz_shell_stem_button(&u,&m,u.deck,s).x<xz_shell_stem_button(&u,&m,u.deck,t).x;
   m.four_stems_lanes=0;assert(rows==(xz_shell_stem_button(&u,&m,u.deck,s).x<xz_shell_stem_button(&u,&m,u.deck,t).x));
  }
 }
 puts("PASS stem rows on four waveforms: 3 and 4 stems and BYPASS on every deck, each touch reaches its own deck");
}
static void test_no_stems(void) {
 struct xz_shell u;xz_shell_init(&u);
 struct xz_shell_model m;
 for(int d=0;d<4;d++){
  /* Deck d's track has no prepared stems: no buttons and no BYPASS, and the panel says so when its tab is shown. The
     others keep theirs, and every waveform keeps its place and size. */
  model(&m,XZ_SHELL_STEMS_BELOW_HALF);
  for(int k=0;k<4;k++)stems(&m,k,1);
  m.capabilities|=XZ_SHELL_CAP_STEM_BYPASS;
  struct xz_shell_rect lane=lane_of(&m,d);
  render(&u,&m,other);
  stems(&m,d,0);u.deck=d;
  assert(xz_shell_stem_button(NULL,&m,d,0).h==0&&xz_shell_bypass_button(&u,&m,d).h==0&&xz_shell_stem_panel_deck(&u,&m)==d);
  assert(lane_of(&m,d).y==lane.y&&lane_of(&m,d).h==lane.h&&decks_with(&m)==3);
  render(&u,&m,pixels);assert(same(pixels,other,lane));
  u.deck=0;
 }
 /* No deck has stems, or an empty deck was the only one with them: the lanes take the panel's room back. */
 model(&m,XZ_SHELL_STEMS_BELOW_HALF);stems(&m,1,0);
 assert(xz_shell_stem_panel(&m).h&&lane_of(&m,0).h==62);
 m.deck[0].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED);m.deck[0].loaded=0;
 assert(!xz_shell_stem_panel(&m).h&&lane_of(&m,0).h==76);
 /* Decks 3 and 4 without the runtime's stem capabilities have none, whatever their bits say. */
 model(&m,XZ_SHELL_STEMS_BELOW_HALF);
 for(int k=2;k<4;k++){stems(&m,k,1);m.deck[k].caps_off=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN;}
 assert(decks_with(&m)==2);
 puts("PASS four lanes without stems: no buttons on that deck, every waveform keeps its place; no deck with stems, no panel");
}

static void test_two_decks_unchanged(void) {
 struct xz_shell u;xz_shell_init(&u);
 struct xz_shell_model m;
 static const int heights[XZ_SHELL_STEM_LAYOUTS]={0,48,24,48,24,0};
 fx_model_full(&m,&track);
 m.capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN;
 m.stems_known=1;m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_PADS;
 stems(&m,0,1);stems(&m,1,1);
 assert(!sh_play_four(&u,&m));
 /* Two lanes: each press steps PADS, BELOW FULL, BELOW HALF, OUTER FULL, OUTER HALF, HIDDEN, PADS; the four-lane
    choice changes nothing there. */
 for(int hidden=0;hidden<2;hidden++){
  m.four_stems_hidden=hidden;m.stem_layout=XZ_SHELL_STEMS_PADS;
  for(int i=0;i<XZ_SHELL_STEM_LAYOUTS;i++){
   assert(m.stem_layout==xz_shell_stem_cycle[i]);
   m.stems_on=m.stem_layout!=XZ_SHELL_STEMS_HIDDEN;
   for(int d=0;d<2;d++)assert(xz_shell_stem_row(&m,d).h==heights[m.stem_layout]);
   render(&u,&m,pixels);assert(header_marks(pixels)&&header_lit(pixels)==(m.stem_layout!=XZ_SHELL_STEMS_HIDDEN));
   assert(press(&u,&m)==XZ_STEMS_PRESS_STEP&&m.four_stems_hidden==hidden);
  }
  assert(m.stem_layout==XZ_SHELL_STEMS_PADS);
 }
 /* Two lanes still say why a deck has no stem buttons. */
 m.stem_layout=XZ_SHELL_STEMS_BELOW_FULL;stems(&m,1,0);
 assert(xz_shell_stem_row(&m,1).h==48&&xz_shell_stem_button(NULL,&m,1,0).h==0);
 puts("PASS two lanes: STEMS steps the six layouts as before, untouched by the four-lane choice");
}

static size_t touch(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_event_kind kind, int x, int y) {
 memset(out,0,sizeof out);
 return xz_shell_input(u,m,&(struct xz_shell_event){kind,x,y,0,0,-1},out);
}
static int count(const uint16_t *f, struct xz_shell_rect r, uint32_t c) {
 int n=0;
 for(int y=r.y;y<r.y+r.h;y++)for(int x=r.x;x<r.x+r.w;x++)n+=px(f,x,y)==rgb565(c);
 return n;
}
/* All four decks with stems, BYPASS in the panel or not (it narrows the faders). */
static void faders(struct xz_shell_model *m, int bypass, int count_) {
 model(m,XZ_SHELL_STEMS_PADS);
 m->mods_settings_known=1;m->stem_order=0;
 if(bypass)m->capabilities|=XZ_SHELL_CAP_STEM_BYPASS;
 for(int d=0;d<4;d++){
  stems(m,d,1);m->deck[d].stem_count=(uint8_t)count_;
  if(bypass)m->deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS);
  for(int s=0;s<4;s++)m->deck[d].stem_gain[s]=50;
 }
}
static void show(struct xz_shell *u, const struct xz_shell_model *m, int d) {
 struct xz_shell_rect t=xz_shell_stem_tab(m,d);
 assert(touch(u,m,XZ_SHELL_TOUCH_DOWN,t.x+t.w/2,t.y+t.h/2)==0&&touch(u,m,XZ_SHELL_TOUCH_UP,t.x+t.w/2,t.y+t.h/2)==0);
 assert(xz_shell_stem_panel_deck(u,m)==d);
}
/* Nothing but waveform between the first lane's top and the last lane's foot, and every beat line runs through: with
   the same track at the same place on all four decks, the same columns carry a line in each lane. */
static void test_flush(void) {
 struct xz_shell u;xz_shell_init(&u);u.display.hidden|=XZ_SHELL_IND_WAVE_TITLES;
 struct xz_shell_model m;faders(&m,1,4);
 for(int d=1;d<4;d++){uint32_t off=m.deck[d].caps_off;m.deck[d]=m.deck[0];m.deck[d].caps_off=off;}
 render(&u,&m,pixels);
 struct xz_shell_rect first=lane_of(&m,0);
 int lines=0;
 for(int x=120;x<700;x++){
  int on[4];
  for(int d=0;d<4;d++){struct xz_shell_rect lane=lane_of(&m,d);assert(lane.y==first.y+d*first.h);on[d]=px(pixels,x,lane.y+1)!=0;}
  assert(on[0]==on[1]&&on[1]==on[2]&&on[2]==on[3]);lines+=on[0];
 }
 assert(lines>=8&&lines<120);
 puts("PASS four flush waveforms: no gap, the beat lines stand in the same columns through all four");
}
/* STEMS waveform: decks 3 and 4 draw it exactly as decks 1 and 2 do. */
static void test_stem_waves(void) {
 static struct xz_shell_column columns[6000];
 for(int i=0;i<6000;i++)columns[i]=(struct xz_shell_column){(uint8_t)(i*7%200),(uint8_t)(i*3%160),(uint8_t)(i*5%120)};
 struct xz_shell u;xz_shell_init(&u);u.display.hidden|=XZ_SHELL_IND_WAVE_TITLES;u.display.wave_color=XZ_SHELL_WAVE_STEMS;
 struct xz_shell_model m;faders(&m,1,4);
 for(int d=0;d<4;d++){
  uint32_t off=m.deck[d].caps_off;if(d)m.deck[d]=m.deck[0];
  m.deck[d].caps_off=off;m.deck[d].stems=(struct xz_shell_wave){columns,6000,(uint32_t)m.deck[d].total_ms};m.deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE);
  m.deck[d].stem_muted=(uint8_t)(d&1?4:0);
  m.deck[d].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_MASTER); /* no phase meter: the master has one row of it, the others two */
 }
 render(&u,&m,pixels);
 struct xz_shell_rect first=lane_of(&m,0);
 for(int s=0;s<3;s++)assert(count(pixels,first,sh_stem_wave_fill(sh_stem_bright(&m,s)))+count(pixels,first,sh_stem_bright(&m,s))>50);
 for(int d=2;d<4;d++){
  struct xz_shell_rect lane=lane_of(&m,d),native=lane_of(&m,d-2);
  /* The waveform itself: ZOOM stands on the lowest lane's foot, an ON AIR tag nowhere here. */
  for(int y=0;y<lane.h-20;y++)assert(!memcmp(pixels+(lane.y+y)*XZ_SHELL_WIDTH+lane.x+4,pixels+(native.y+y)*XZ_SHELL_WIDTH+lane.x+4,690*sizeof *pixels));
 }
 puts("PASS STEMS waveform: the same picture on decks 1 to 4, a muted stem grey");
}
static void test_tabs(void) {
 struct xz_shell u;xz_shell_init(&u);
 struct xz_shell_model m;faders(&m,1,4);
 /* The panel follows the active deck, however it became that. */
 for(int d=0;d<4;d++){u.deck=d;assert(xz_shell_stem_panel_deck(&u,&m)==d);}
 u.deck=0;
 /* A tab shows another deck at once and leaves the active deck alone; only the shown deck's faders answer. */
 for(int d=0;d<4;d++){
  show(&u,&m,d);assert(u.deck==0);
  for(int k=0;k<4;k++)for(int s=0;s<4;s++)assert((xz_shell_stem_button(&u,&m,k,s).h>0)==(k==d));
 }
 /* The next deck to become active takes the panel back. */
 struct xz_shell_rect column=xz_shell_play_rect(&m,XZ_SHELL_R_INFO_COLUMN,1);
 touch(&u,&m,XZ_SHELL_TOUCH_DOWN,column.x+40,column.y+30);touch(&u,&m,XZ_SHELL_TOUCH_UP,column.x+40,column.y+30);
 assert(u.deck==1&&xz_shell_stem_panel_deck(&u,&m)==1);
 /* Every pixel of the panel's faders, tabs and BYPASS belongs to one control: no dead strip a finger can hit. */
 int dead=0;struct xz_shell_rect p=xz_shell_stem_panel(&m);
 for(int x=2;x<XZ_SHELL_WIDTH-2;x++){
  int hits=0;
  for(int t=0;t<4;t++){struct xz_shell_rect r=xz_shell_stem_tab(&m,t);hits+=x>=r.x&&x<r.x+r.w;}
  for(int s=0;s<4;s++){struct xz_shell_rect r=xz_shell_stem_button(&u,&m,1,s);assert(r.y==p.y&&r.h==p.h);hits+=x>=r.x&&x<r.x+r.w;}
  struct xz_shell_rect b=xz_shell_bypass_button(&u,&m,1);hits+=x>=b.x&&x<b.x+b.w;
  assert(hits<=1);dead+=!hits;
 }
 assert(dead<=4*6+2);
 puts("PASS stem panel tabs: follows the active deck, a tab shows another at once, no two controls share a pixel");
}
/* The tabs read from left to right as the lanes above them from top to bottom, in both orders, and a touch on a
   place shows the deck that is written there. */
static void test_tab_order(void) {
 static const int want[2][4]={{0,1,2,3},{2,0,1,3}};
 for(int order=0;order<2;order++){
  struct xz_shell u;xz_shell_init(&u);
  struct xz_shell_model m;faders(&m,1,4);m.wave_order=order;
  for(int place=0;place<4;place++){
   int d=want[order][place],left=0,above=0;
   for(int o=0;o<4;o++){left+=xz_shell_stem_tab(&m,o).x<xz_shell_stem_tab(&m,d).x;above+=lane_of(&m,o).y<lane_of(&m,d).y;}
   assert(left==place&&above==place);
   show(&u,&m,d);
  }
 }
 puts("PASS stem panel tabs: 1 2 3 4 or 3 1 2 4, as the waveforms above them");
}
static void test_dots(void) {
 struct xz_shell u;xz_shell_init(&u);
 struct xz_shell_model m;
 for(int d=0;d<4;d++)for(int s=0;s<4;s++){
  /* Usual order: V I B D from the left, 13 px apart, at the foot of the deck's column. */
  static const int place[4]={3,1,0,2};
  faders(&m,1,4);for(int k=0;k<4;k++)m.deck[d].stem_gain[k]=100;
  struct xz_shell_rect col=xz_shell_play_rect(&m,XZ_SHELL_R_INFO_COLUMN,d),dot={4+place[s]*13,col.y+col.h-12,11,11};
  uint32_t bright=sh_stem_bright(&m,s);
  render(&u,&m,pixels);assert(count(pixels,dot,bright)>60);
  m.deck[d].stem_gain[s]=0;render(&u,&m,other);assert(!count(other,dot,bright)); /* the level fills it */
  m.deck[d].stem_gain[s]=100;m.deck[d].stem_muted=(uint8_t)(1u<<s);render(&u,&m,other);
  assert(!count(other,dot,bright)&&count(other,dot,0x101010)>25);
  /* The mute shows on every deck's column whichever deck the panel shows, and changes nothing in the lanes. */
  for(int k=0;k<4;k++)assert(same(pixels,other,lane_of(&m,k)));
  m.deck[d].stem_muted=0;m.deck[d].stem_bypass=1;render(&u,&m,other);assert(!count(other,dot,bright));
 }
 puts("PASS stem dots: V I B D in each deck's column show level, mute and BYPASS");
}
static void test_panel_faders(void) {
 struct xz_shell u;
 struct xz_shell_model m;
 for(int four=3;four<=4;four++)for(int bypass=0;bypass<2;bypass++)for(int order=0;order<2;order++)for(int d=0;d<4;d++)for(int s=0;s<four;s++){
  xz_shell_init(&u);faders(&m,bypass,four);m.wave_order=order;show(&u,&m,d);
  struct xz_shell_rect b=xz_shell_stem_button(&u,&m,d,s);
  assert(sh_play_four(&u,&m)&&b.h>=60&&b.w>=120&&(xz_shell_bypass_button(&u,&m,d).w>0)==bypass);
  int mid=b.x+b.w/2,y=b.y+b.h/2;
  /* A tap, still or with less than a slide's travel, toggles the mute on release, and back; at the panel's edges too. */
  for(int muted=0;muted<2;muted++)for(int dx=-7;dx<=7;dx+=7){
   int at=dx?dx<0?b.y:b.y+b.h-1:y;
   m.deck[d].stem_muted=(uint8_t)(muted<<s);
   assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,mid,at)==0&&touch(&u,&m,XZ_SHELL_TOUCH_MOVE,mid+dx,at)==0);
   assert(touch(&u,&m,XZ_SHELL_TOUCH_UP,mid+dx,at)==1&&out[0].kind==XZ_SHELL_ACT_STEM_MUTE&&out[0].deck==d&&out[0].id==s&&out[0].value==!muted);
  }
  m.deck[d].stem_muted=0;
  /* A slide follows the finger pixel by pixel over the whole range, one way and back, never a jump of more than
     a step or two, and only ever this deck's stem; the finger may leave the panel. */
  assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,mid,y)==0);
  int last=50,low=50,high=50;
  for(int leg=0;leg<3;leg++)for(int i=0;i<=b.w;i++){
   int dx=leg==0?i*(b.w/2+2)/b.w:leg==1?(b.w/2+2)-i*(b.w+4)/b.w:-(b.w/2+2)+i*(b.w/2+2)/b.w;
   size_t n=touch(&u,&m,XZ_SHELL_TOUCH_MOVE,mid+dx,leg==1?y-60:y);
   if(!n)continue;
   assert(n==1&&out[0].kind==XZ_SHELL_ACT_STEM_GAIN&&out[0].deck==d&&out[0].id==s&&out[0].value>=0&&out[0].value<=XZ_SHELL_STEM_GAIN_MAX);
   int step=out[0].value-last;
   assert(low==50&&high==50?step>=-7&&step<=7:step>=-2&&step<=2); /* the first step covers the threshold */
   last=out[0].value;m.deck[d].stem_gain[s]=(uint8_t)last;
   if(last<low)low=last;if(last>high)high=last;
  }
  assert(low==0&&high==XZ_SHELL_STEM_GAIN_MAX&&last==50);
  assert(touch(&u,&m,XZ_SHELL_TOUCH_UP,mid,y)==0&&m.deck[d].stem_muted==0);
  for(int k=0;k<4;k++)for(int t=0;t<4;t++)assert(m.deck[k].stem_gain[t]==50);
  /* The level is the lit part of the button, in proportion, inside its outline. */
  uint32_t bright=sh_stem_bright(&m,s),dark=sh_stem_dark(bright),fill=xz_blend(dark,bright,90);
  struct xz_shell_rect line={b.x+2,b.y+10,b.w-4,1};
  int lit[3];
  static const int levels[3]={0,50,100};
  for(int i=0;i<3;i++){m.deck[d].stem_gain[s]=(uint8_t)levels[i];render(&u,&m,pixels);lit[i]=count(pixels,line,fill);}
  assert(lit[0]==0&&lit[2]==b.w-4&&lit[1]==(b.w-4)/2);
  /* Muted: grey, no fill; BYPASS the same. */
  m.deck[d].stem_muted=(uint8_t)(1u<<s);render(&u,&m,pixels);assert(count(pixels,line,fill)==0);
  if(bypass){m.deck[d].stem_muted=0;m.deck[d].stem_bypass=1;render(&u,&m,pixels);assert(count(pixels,line,fill)==0);}
 }
 /* From the left as the dots: VOCAL INST BASS DRUMS in the usual order, BASS beside INST in every order. */
 xz_shell_init(&u);faders(&m,1,4);
 assert(xz_shell_stem_button(&u,&m,0,2).x<xz_shell_stem_button(&u,&m,0,1).x&&xz_shell_stem_button(&u,&m,0,1).x<xz_shell_stem_button(&u,&m,0,3).x&&
  xz_shell_stem_button(&u,&m,0,3).x<xz_shell_stem_button(&u,&m,0,0).x&&xz_shell_stem_button(&u,&m,0,0).x<xz_shell_bypass_button(&u,&m,0).x);
 for(int order=0;order<6;order++){
  m.stem_order=order;struct xz_shell_rect inst=xz_shell_stem_button(&u,&m,0,1),bass=xz_shell_stem_button(&u,&m,0,3);
  assert(bass.x>inst.x&&bass.x-inst.x-inst.w<=6);
 }
 /* What takes the buttons away under the finger ends the slide: STEMS hides them, the track goes, or live stems for
    the next track are on their way. */
 for(int d=0;d<4;d++)for(int why=0;why<4;why++){
  xz_shell_init(&u);faders(&m,0,4);show(&u,&m,d);
  struct xz_shell_rect b=xz_shell_stem_button(&u,&m,d,3);int mid=b.x+b.w/2,y=b.y+b.h/2;
  touch(&u,&m,XZ_SHELL_TOUCH_DOWN,mid,y);assert(touch(&u,&m,XZ_SHELL_TOUCH_MOVE,mid+30,y)==1);
  if(why==0)m.four_stems_hidden=1;
  else if(why==1)stems(&m,d,0);
  else if(why==2)m.deck[d].caps_off|=XZ_SHELL_CAP_STEM_GAIN;
  else{m.deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_LIVE_NOTE);snprintf(m.deck[d].live_note,sizeof m.deck[d].live_note,"LIVE STEMS");m.deck[d].live_note_level=1;
   assert(xz_shell_stem_row(&m,d).h==0&&xz_shell_stem_panel(&m).h&&xz_shell_stem_button(&u,&m,d,0).h==0);}
  assert(touch(&u,&m,XZ_SHELL_TOUCH_MOVE,mid+60,y)==0&&touch(&u,&m,XZ_SHELL_TOUCH_UP,mid+60,y)==0);
 }
 puts("PASS stem panel faders: 3 and 4 stems on all four decks slide 0-100 % and back, taps mute, the fill follows the level");
}

static void test_sw_decks_no_stems_label_beside_on_air(void) {
 struct xz_shell u,u3;
 struct xz_shell_model m;
 for(int stem_count=3;stem_count<=4;stem_count++)for(int view_mode=0;view_mode<3;view_mode++)for(int hidden=0;hidden<2;hidden++){
  xz_shell_init(&u);
  u.display.wave_color=XZ_SHELL_WAVE_STEMS;u.display.wave_color_override=1;
  u3=u;u3.display.wave_color=XZ_SHELL_WAVE_3BAND;
  faders(&m,0,stem_count);
  m.four_stems_hidden=hidden;
  if(view_mode==1)m.wave_order=1;
  if(view_mode==2){m.layout_preference=1+XZ_LAYOUT_TWO;m.sides_extra=3;}
  for(int d=2;d<4;d++){
   m.deck[d].known&=~XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE);
   m.deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_ON_AIR)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_STATE);
   m.deck[d].on_air=1;
   m.deck[d].stem_state=XZ_SHELL_STEMS_NONE;
  }
  struct xz_shell_model proj;xz_shell_play_projection(&u,&m,&proj);
  /* Prepared & active stems on SW Decks 3/4 (F_STEM_MUTE set, no F_STEM_WAVE): must NOT draw grey "NO STEMS" beside ON AIR. */
  render(&u,&m,pixels);render(&u3,&m,other);
  for(int d=2;d<4;d++){
   struct xz_shell_rect lane=xz_shell_play_rect(&proj,XZ_SHELL_R_LANE,d);
   struct xz_shell_rect row=xz_shell_stem_row(&proj,d);
   struct xz_shell_rect wave_band={lane.x,lane.y,lane.w,lane.h-row.h};
   assert(same(pixels,other,wave_band));
  }
  /* While stems are still loading on SW Deck 3/4, "LOADING STEMS..." is still shown beside ON AIR. */
  for(int d=2;d<4;d++)m.deck[d].stem_state=XZ_SHELL_STEMS_LOADING;
  render(&u,&m,pixels);
  for(int d=2;d<4;d++){
   struct xz_shell_rect lane=xz_shell_play_rect(&proj,XZ_SHELL_R_LANE,d);
   struct xz_shell_rect row=xz_shell_stem_row(&proj,d);
   struct xz_shell_rect wave_band={lane.x,lane.y,lane.w,lane.h-row.h};
   assert(!same(pixels,other,wave_band)&&count(pixels,wave_band,SH_DIM)>count(other,wave_band,SH_DIM)+20);
  }
  /* When SW Deck 3/4 has a track with no stems (F_STEM_MUTE cleared), "NO STEMS" is shown beside ON AIR. */
  for(int d=2;d<4;d++){stems(&m,d,0);m.deck[d].stem_state=XZ_SHELL_STEMS_NONE;}
  xz_shell_play_projection(&u,&m,&proj);
  render(&u,&m,pixels);render(&u3,&m,other);
  for(int d=2;d<4;d++){
   struct xz_shell_rect lane=xz_shell_play_rect(&proj,XZ_SHELL_R_LANE,d);
   assert(!same(pixels,other,lane)&&count(pixels,lane,SH_DIM)>count(other,lane,SH_DIM)+15);
  }
 }
 puts("PASS SW decks 3/4 STEMS waveform: no grey NO STEMS beside ON AIR when stems are active; LOADING STEMS... and true NO STEMS preserved");
}

int main(void) {
 fx_track_build(&track,7);
 test_one_press_each();
 test_no_stems();
 test_two_decks_unchanged();
 test_sw_decks_no_stems_label_beside_on_air();
 test_flush();
 test_stem_waves();
 test_tabs();test_tab_order();test_lane_rows();
 test_dots();
 test_panel_faders();
 return 0;
}
