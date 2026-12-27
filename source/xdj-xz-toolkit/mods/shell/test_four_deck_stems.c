#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
/* The STEMS button in four lanes: one press hides every stem button, the next shows them, and the 2 DECKS
   layout neither changes nor applies there. A deck whose track has no stems shows no stem row and keeps its
   whole lane, on every deck, and its row appears once a track with stems loads. The half rows are faders on all
   four decks. Two lanes keep stepping. */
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
/* The runtime's half (ui_runtime.c XZ_UI_STEMS_OVERLAY with XZ_UI_STEMS_BUTTON): one press of STEMS. */
static enum xz_stems_press press(const struct xz_shell *u, struct xz_shell_model *m) {
 enum xz_stems_press p=xz_stems_press(1,sh_play_four(u,m),m->four_stems_hidden);
 if(p==XZ_STEMS_PRESS_SHOW)m->four_stems_hidden=0;
 else if(p==XZ_STEMS_PRESS_HIDE)m->four_stems_hidden=1;
 else if(p==XZ_STEMS_PRESS_STEP){
  int at=0;while(at<XZ_SHELL_STEM_LAYOUTS&&xz_shell_stem_cycle[at]!=m->stem_layout)at++;
  m->stem_layout=xz_shell_stem_cycle[(at+1)%XZ_SHELL_STEM_LAYOUTS];
 }
 return p;
}
static int rows(const struct xz_shell_model *m) {
 int n=0;
 for(int d=0;d<4;d++)n+=xz_shell_stem_row(m,d).h>0;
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
  /* Shown by default, whatever the 2 DECKS layout, HIDDEN included: a half row on decks 1 and 2. */
  assert(rows(&m)==2&&xz_shell_stem_row(&m,0).h==24&&xz_shell_stem_button(NULL,&m,0,0).h==44);
  assert(xz_shell_render_frame(&u,&m,pixels,XZ_SHELL_WIDTH));assert(header_lit(pixels)&&!header_marks(pixels));
  /* The header button still sends the one STEMS request; the runtime decides what it does. */
  assert(xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_TOUCH_DOWN,XZ_SHELL_STEMS_X+10,10,0,0,-1},out)==1&&
   out[0].kind==XZ_SHELL_ACT_TOGGLE_STEMS);
  xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_TOUCH_UP,XZ_SHELL_STEMS_X+10,10,0,0,-1},out);
  /* One press: every stem button gone, the layout untouched, STEMS dark. */
  assert(press(&u,&m)==XZ_STEMS_PRESS_HIDE&&!strcmp(xz_stems_press_notice(XZ_STEMS_PRESS_HIDE),"STEM BUTTONS HIDDEN"));
  assert(rows(&m)==0&&m.stem_layout==(enum xz_shell_stem_layout)layout);
  for(int d=0;d<4;d++)for(int s=0;s<3;s++)assert(xz_shell_stem_button(&u,&m,d,s).h==0);
  render(&u,&m,pixels);assert(!header_lit(pixels)&&!header_marks(pixels));
  /* The next press: back, as they were. */
  assert(press(&u,&m)==XZ_STEMS_PRESS_SHOW&&!strcmp(xz_stems_press_notice(XZ_STEMS_PRESS_SHOW),"STEM BUTTONS SHOWN"));
  assert(rows(&m)==2&&m.stem_layout==(enum xz_shell_stem_layout)layout);
  render(&u,&m,pixels);assert(header_lit(pixels));
 }
 /* DECK VIEW 4 DECKS with decks 3 and 4 not connected is four lanes too. */
 fx_model_full(&m,&track);m.capabilities|=XZ_SHELL_CAP_STEM_MUTE;m.layout_preference=1+XZ_LAYOUT_FOUR;
 stems(&m,0,1);stems(&m,1,1);m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_BELOW_FULL;
 struct xz_shell_model view;xz_shell_play_projection(&u,&m,&view);
 assert(sh_play_four(&u,&m)&&view.play_view_count==4&&xz_shell_stem_row(&view,1).h==24);
 assert(press(&u,&m)==XZ_STEMS_PRESS_HIDE);
 xz_shell_play_projection(&u,&m,&view);assert(xz_shell_stem_row(&view,1).h==0);
 puts("PASS four-lane STEMS: one press hides every stem button, one shows them; layout untouched; lamp follows, no marks");
}

static void test_no_stems_full_lane(void) {
 struct xz_shell u;xz_shell_init(&u);
 struct xz_shell_model m;
 for(int d=0;d<4;d++){
  /* Deck d's track has no prepared stems: no row, no buttons, no BYPASS, and its waveform keeps the whole lane,
     drawn exactly as when the STEMS button hid the buttons. Every other deck has stems here (the runtime gives
     decks 3 and 4 none today; the lanes treat all four alike). */
  model(&m,XZ_SHELL_STEMS_BELOW_HALF);
  for(int k=0;k<4;k++)stems(&m,k,1);
  m.capabilities|=XZ_SHELL_CAP_STEM_BYPASS;
  stems(&m,d,0);
  struct xz_shell_rect lane=xz_shell_play_rect(&m,XZ_SHELL_R_LANE,d);
  assert(xz_shell_stem_row(&m,d).h==0&&xz_shell_stem_button(NULL,&m,d,0).h==0&&xz_shell_bypass_button(&u,&m,d).h==0);
  render(&u,&m,pixels);
  m.four_stems_hidden=1;stems(&m,d,1);render(&u,&m,other);
  assert(same(pixels,other,lane));
  /* The decks that have stems still show theirs. */
  m.four_stems_hidden=0;stems(&m,d,0);
  for(int k=0;k<4;k++)if(k!=d)assert(xz_shell_stem_row(&m,k).h==24);
  /* A track with stems loads: the row appears at the foot of the lane, and the waveform gives it room. */
  stems(&m,d,1);
  struct xz_shell_rect row=xz_shell_stem_row(&m,d);
  assert(row.h==24&&row.y+row.h==lane.y+lane.h&&xz_shell_stem_button(NULL,&m,d,2).h==44);
  render(&u,&m,other);assert(!same(pixels,other,lane));
  /* ... and a track without stems after it takes the row away again. */
  stems(&m,d,0);render(&u,&m,other);assert(same(pixels,other,lane));
 }
 /* Decks 3 and 4 as the runtime publishes them (no stem caps): no rows, whole lanes. */
 model(&m,XZ_SHELL_STEMS_BELOW_HALF);
 for(int k=2;k<4;k++){stems(&m,k,1);m.deck[k].caps_off=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN;}
 assert(xz_shell_stem_row(&m,0).h==24&&xz_shell_stem_row(&m,1).h==24&&!xz_shell_stem_row(&m,2).h&&!xz_shell_stem_row(&m,3).h);
 /* An empty deck shows no row either. */
 model(&m,XZ_SHELL_STEMS_BELOW_FULL);
 m.deck[0].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED);m.deck[0].loaded=0;
 assert(xz_shell_stem_row(&m,0).h==0&&xz_shell_stem_row(&m,1).h==24);
 puts("PASS four lanes without stems: no row and the whole lane on every deck; a stems track brings the row, the next takes it");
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
/* All four decks with stems, BYPASS in the row or not (it narrows the stem buttons). */
static void faders(struct xz_shell_model *m, int bypass) {
 model(m,XZ_SHELL_STEMS_PADS);
 if(bypass)m->capabilities|=XZ_SHELL_CAP_STEM_BYPASS;
 for(int d=0;d<4;d++){
  stems(m,d,1);
  if(bypass)m->deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS);
  for(int s=0;s<3;s++)m->deck[d].stem_gain[s]=50;
 }
}
static void test_half_row_faders(void) {
 struct xz_shell u;xz_shell_init(&u);
 struct xz_shell_model m;
 for(int bypass=0;bypass<2;bypass++)for(int order=0;order<2;order++)for(int d=0;d<4;d++)for(int s=0;s<3;s++){
  faders(&m,bypass);m.wave_order=order;
  struct xz_shell_rect row=xz_shell_stem_row(&m,d),b=xz_shell_stem_button(&u,&m,d,s);
  assert(sh_play_four(&u,&m)&&row.h==24&&b.h==44&&(xz_shell_bypass_button(&u,&m,d).w>0)==bypass);
  int mid=b.x+b.w/2,y=row.y+row.h/2;
  /* A tap, still or with less than a slide's travel, toggles the mute on release, and back. */
  for(int muted=0;muted<2;muted++)for(int dx=-7;dx<=7;dx+=7){
   m.deck[d].stem_muted=(uint8_t)(muted<<s);
   assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,mid,y)==0&&touch(&u,&m,XZ_SHELL_TOUCH_MOVE,mid+dx,y)==0);
   assert(touch(&u,&m,XZ_SHELL_TOUCH_UP,mid+dx,y)==1&&out[0].kind==XZ_SHELL_ACT_STEM_MUTE&&out[0].deck==d&&out[0].id==s&&out[0].value==!muted);
  }
  m.deck[d].stem_muted=0;
  /* A slide follows the finger pixel by pixel over the whole range, one way and back, never a jump of more than
     a step or two, and only ever this deck's stem. */
  assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,mid,y)==0);
  int last=50,low=50,high=50;
  for(int leg=0;leg<3;leg++)for(int i=0;i<=b.w;i++){
   int dx=leg==0?i*(b.w/2+2)/b.w:leg==1?(b.w/2+2)-i*(b.w+4)/b.w:-(b.w/2+2)+i*(b.w/2+2)/b.w;
   size_t n=touch(&u,&m,XZ_SHELL_TOUCH_MOVE,mid+dx,y);
   if(!n)continue;
   assert(n==1&&out[0].kind==XZ_SHELL_ACT_STEM_GAIN&&out[0].deck==d&&out[0].id==s&&out[0].value>=0&&out[0].value<=XZ_SHELL_STEM_GAIN_MAX);
   int step=out[0].value-last;
   assert(low==50&&high==50?step>=-5&&step<=5:step>=-2&&step<=2); /* the first step covers the threshold */
   last=out[0].value;m.deck[d].stem_gain[s]=(uint8_t)last;
   if(last<low)low=last;if(last>high)high=last;
  }
  assert(low==0&&high==XZ_SHELL_STEM_GAIN_MAX&&last==50);
  assert(touch(&u,&m,XZ_SHELL_TOUCH_UP,mid,y)==0&&m.deck[d].stem_muted==0);
  for(int k=0;k<4;k++)for(int t=0;t<3;t++)assert(m.deck[k].stem_gain[t]==50);
  /* The level is the lit part of the button's 24 px row, in proportion, clear of the outline; nothing of it above. */
  uint32_t bright=sh_stem_bright(&m,s),dark=sh_stem_dark(bright),fill=xz_blend(dark,bright,90);
  struct xz_shell_rect line={b.x+1,row.y+3,b.w-2,1},above={b.x,b.y,b.w,row.y-b.y};
  int lit[3];
  static const int levels[3]={0,50,100};
  for(int i=0;i<3;i++){
   m.deck[d].stem_gain[s]=(uint8_t)levels[i];render(&u,&m,i==1?other:pixels);
   lit[i]=count(i==1?other:pixels,line,fill);
  }
  assert(lit[0]==0&&lit[2]==b.w-2&&lit[1]==(b.w-2)/2);
  render(&u,&m,pixels);assert(same(pixels,other,above));
  /* The number is there, right of the name and clear of it at its widest, and changes with the level. */
  const struct xz_canvas none={NULL,XZ_SHELL_WIDTH,XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT,XZ_THEME_FLAGSHIP};
  static const char *const names[3]={"DRUMS","INST","VOCAL"};
  int number=sh_text_width(none,"100%",SH_SMALL),name=sh_text_width(none,names[s],SH_SMALL);
  assert((b.w-name)/2>=number+8+8);
  struct xz_shell_rect at={b.x+b.w-8-number,row.y+4,number,row.h-8};
  /* (the font is antialiased: its pixels are whatever is not the plain background, the fill at 100 %, the dark
     interior at 50 %) */
  int all=at.w*at.h;
  assert(all-count(pixels,at,fill)>60&&all-count(other,at,dark)>60&&!same(pixels,other,at));
  /* Muted: grey, no fill, the number stays; BYPASS the same. */
  m.deck[d].stem_muted=(uint8_t)(1u<<s);render(&u,&m,pixels);
  assert(count(pixels,line,fill)==0&&count(pixels,at,0x161616)<all-60&&count(pixels,at,0x161616)>all/4);
  if(bypass){m.deck[d].stem_muted=0;m.deck[d].stem_bypass=1;render(&u,&m,pixels);assert(count(pixels,line,fill)==0);}
 }
 /* What takes the buttons away under the finger ends the slide: STEMS hides them, the track goes, or live stems for
    the next track are on their way (its bar keeps a half row, with no buttons in it). */
 for(int d=0;d<4;d++)for(int why=0;why<4;why++){
  faders(&m,0);
  struct xz_shell_rect b=xz_shell_stem_button(&u,&m,d,0);int mid=b.x+b.w/2,y=b.y+b.h/2;
  touch(&u,&m,XZ_SHELL_TOUCH_DOWN,mid,y);assert(touch(&u,&m,XZ_SHELL_TOUCH_MOVE,mid+30,y)==1);
  if(why==0)m.four_stems_hidden=1;
  else if(why==1)stems(&m,d,0);
  else if(why==2)m.deck[d].caps_off|=XZ_SHELL_CAP_STEM_GAIN;
  else{m.deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_LIVE_NOTE);snprintf(m.deck[d].live_note,sizeof m.deck[d].live_note,"LIVE STEMS");m.deck[d].live_note_level=1;
   assert(xz_shell_stem_row(&m,d).h==24&&xz_shell_stem_button(&u,&m,d,0).h==0);}
  assert(touch(&u,&m,XZ_SHELL_TOUCH_MOVE,mid+60,y)==0&&touch(&u,&m,XZ_SHELL_TOUCH_UP,mid+60,y)==0);
 }
 puts("PASS four-lane faders: every stem on all four decks slides 0-100 % and back, taps mute, fill and number follow the level");
}

static void test_sw_decks_no_stems_label_beside_on_air(void) {
 struct xz_shell u,u3;
 struct xz_shell_model m;
 for(int view_mode=0;view_mode<3;view_mode++)for(int hidden=0;hidden<2;hidden++){
  xz_shell_init(&u);
  u.display.wave_color=XZ_SHELL_WAVE_STEMS;u.display.wave_color_override=1;
  u3=u;u3.display.wave_color=XZ_SHELL_WAVE_3BAND;
  faders(&m,0);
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
 test_no_stems_full_lane();
 test_two_decks_unchanged();
 test_half_row_faders();
 test_sw_decks_no_stems_label_beside_on_air();
 return 0;
}
