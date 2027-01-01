/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
/* PLAY's additions (shell_deck_extras.h): the phase meter, the status chips, hot cue names on the waveform and looking
   ahead along the overview; and the track's comment in BROWSE. Rules first, then where they draw in both views. */
#include "four_deck_fixtures.h"
#include "browse_fixtures.h"
#include "shell_deck_extras.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define STRIDE 804
#define K(f) XZ_SHELL_KNOWN(XZ_SHELL_F_##f)
static uint16_t a[STRIDE*XZ_SHELL_HEIGHT], b[STRIDE*XZ_SHELL_HEIGHT];
static struct fx_track track;
static struct bx_library lib;
static const struct xz_canvas meas={NULL,XZ_SHELL_WIDTH,XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT,XZ_THEME_FLAGSHIP};
static uint16_t rgb565(uint32_t c) { return (uint16_t)(((c>>8)&0xf800)|((c>>5)&0x07e0)|((c&0xff)>>3)); }
static int inside(struct xz_shell_rect r, int x, int y) { return x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h; }
static void render(const struct xz_shell *u, const struct xz_shell_model *m, uint16_t *f) {
 for(size_t i=0;i<sizeof a/sizeof *a;i++)f[i]=0x5aa5;
 assert(xz_shell_render(u,m,f,STRIDE));
 for(int y=0;y<XZ_SHELL_HEIGHT;y++)for(int x=XZ_SHELL_WIDTH;x<STRIDE;x++)assert(f[y*STRIDE+x]==0x5aa5);
}
static int count(const uint16_t *f, struct xz_shell_rect r, uint32_t color) {
 int n=0;for(int y=r.y;y<r.y+r.h;y++)for(int x=r.x;x<r.x+r.w;x++)n+=f[y*STRIDE+x]==rgb565(color);return n;
}
/* Pixels that differ, all of which must lie inside one of the boxes. */
static int differ_in(const struct xz_shell_rect *r, int boxes) {
 int n=0;
 for(int y=0;y<XZ_SHELL_HEIGHT;y++)for(int x=0;x<XZ_SHELL_WIDTH;x++)if(a[y*STRIDE+x]!=b[y*STRIDE+x]){
  int in=0;for(int i=0;i<boxes;i++)in|=inside(r[i],x,y);
  if(!in){fprintf(stderr,"outside pixel %d,%d\n",x,y);return -1;}
  n++;
 }
 return n;
}
static struct xz_shell_action out[XZ_SHELL_ACTIONS];
static size_t touch(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_event_kind k, int x, int y) {
 return xz_shell_input(u,m,&(struct xz_shell_event){k,x,y,0,0,-1},out);
}

static void test_bar_position(void) {
 /* 120 BPM from 1000 ms, starting on beat 3 of the bar. */
 struct xz_shell_beat g[8];for(int i=0;i<8;i++)g[i]=(struct xz_shell_beat){1000+i*500,(uint8_t)((i+2)%4+1)};
 int p=-1;
 assert(sh_bar_position(g,8,1000000,&p)&&p==2000);
 assert(sh_bar_position(g,8,1250000,&p)&&p==2500);
 assert(sh_bar_position(g,8,1499500,&p)&&p==2999);
 assert(sh_bar_position(g,8,2000000,&p)&&p==0);           /* the bar's first beat */
 assert(sh_bar_position(g,8,4500000,&p)&&p==1000);        /* the last beat of the grid */
 assert(sh_bar_position(g,8,5250000,&p)&&p==2500);        /* past it the last interval goes on */
 assert(sh_bar_position(g,8,750000,&p)&&p==1500);         /* and before the first beat */
 assert(sh_bar_position(g,8,-250000,&p)&&p==3500);        /* preroll: two and a half beats before beat 3 */
 assert(sh_bar_position(g,8,(int64_t)INT32_MAX*1000+999,&p)&&p>=0&&p<4000);
 assert(sh_bar_position(g,8,(int64_t)INT32_MIN*2000,&p)&&p>=0&&p<4000);
 assert(!sh_bar_position(g,1,0,&p)&&!sh_bar_position(NULL,8,0,&p)&&!sh_bar_position(g,0,0,&p));
 struct xz_shell_beat flat[3]={{100,1},{100,2},{100,3}};assert(!sh_bar_position(flat,3,100000,&p));
 g[2].beat_in_bar=9;assert(sh_bar_position(g,8,2000000,&p)&&p==0); /* a broken beat number reads as the first */
 /* Every position of a long run is in range and never goes back but at the bar line. */
 int last=-1;g[2].beat_in_bar=1;
 for(int64_t us=1000000;us<4500000;us+=1777){assert(sh_bar_position(g,8,us,&p)&&p>=0&&p<4000);if(last>=0)assert(p>=last||last>=3990);last=p;}
 puts("PASS bar position: beats, fractions, bar start, outside the grid, preroll, limits, unusable grids");
}
static void test_phase(void) {
 struct sh_phase p=sh_phase_of(0,1200,1210);assert(p.offset==10&&sh_phase_aligned(&p));
 p=sh_phase_of(0,1200,1170);assert(p.offset==-30&&sh_phase_aligned(&p));
 p=sh_phase_of(0,3990,10);assert(p.offset==20&&sh_phase_aligned(&p));      /* across the bar line */
 p=sh_phase_of(0,1200,3240);assert(p.offset==40&&!sh_phase_aligned(&p));   /* two beats out and 40/1000 ahead */
 p=sh_phase_of(0,0,499);assert(p.offset==499);p=sh_phase_of(0,0,500);assert(p.offset==-500);
 p=sh_phase_of(1,1200,1200);assert(!sh_phase_aligned(&p)&&p.is_master);
 /* Drawn: nothing leaves the box for any pair of positions, and the right block is lit. */
 struct xz_shell_rect r=sh_meter_rect(40,60);
 for(int mp=0;mp<4000;mp+=133)for(int dp=0;dp<4000;dp+=117){
  for(size_t i=0;i<sizeof a/sizeof *a;i++)a[i]=0x5aa5;
  struct xz_canvas c={a,STRIDE,XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT,XZ_THEME_FLAGSHIP};
  p=sh_phase_of(0,mp,dp);sh_meter_draw(c,r,&p);
  for(int y=r.y-2;y<r.y+r.h+2;y++)for(int x=r.x-3;x<r.x+r.w+3;x++)assert(inside(r,x,y)==(a[y*STRIDE+x]!=0x5aa5));
  int lit=r.x+SH_METER_SLIDE+(mp/1000)*SH_METER_PITCH;
  assert(a[r.y*STRIDE+lit]==rgb565(SH_METER_MASTER)&&count(a,r,SH_METER_MASTER)==SH_METER_BLOCK*SH_METER_ROW);
  assert(count(a,r,sh_phase_aligned(&p)?SH_GREEN:SH_METER_DECK)==SH_METER_BLOCK*SH_METER_ROW);
  /* Less than half a beat apart, across the beat's edge or not, this deck's lit block is the master's own, moved. */
  if(dp-mp<500&&dp-mp>=-500){
   int at=r.x+SH_METER_SLIDE+(mp/1000)*SH_METER_PITCH+p.offset*SH_METER_PITCH/1000;
   assert(a[(r.y+SH_METER_ROW+1)*STRIDE+at]==rgb565(sh_phase_aligned(&p)?SH_GREEN:SH_METER_DECK));
  }
 }
 puts("PASS phase: offset over the bar line, aligned within a 32nd of a beat, the meter stays in its box");
}
static void test_phase_master(void) {
 struct xz_shell_model m;fx_model_four_players(&m,&track);
 for(int d=0;d<4;d++){m.deck[d].master=0;m.deck[d].master_scope=0;}
 assert(sh_phase_master(&m,1)==-1&&!sh_phase_read(&m,1).shown);
 m.deck[0].master=1;assert(sh_phase_master(&m,1)==0&&sh_phase_master(&m,3)==0);
 /* Two master groups: decks 1/2 have stock's, decks 3/4 their own. */
 m.deck[0].master_scope=3;m.deck[2].master=1;m.deck[2].master_scope=12;
 assert(sh_phase_master(&m,1)==0&&sh_phase_master(&m,3)==2);
 m.deck[2].master=0;assert(sh_phase_master(&m,3)==0);
 struct sh_phase p=sh_phase_read(&m,0);assert(p.shown&&p.is_master);
 p=sh_phase_read(&m,1);assert(p.shown&&!p.is_master);
 m.deck[1].known&=~K(GRID);assert(!sh_phase_read(&m,1).shown);m.deck[1].known|=K(GRID);
 m.deck[1].loaded=0;assert(!sh_phase_read(&m,1).shown);m.deck[1].loaded=1;
 m.deck[0].known&=~K(GRID);assert(!sh_phase_read(&m,1).shown&&!sh_phase_read(&m,0).shown);
 /* A two-deck unit never reads decks 3 and 4. */
 fx_model_full(&m,&track);m.deck[0].master=m.deck[1].master=0;m.deck[3].master=1;m.deck[3].known|=K(MASTER);assert(sh_phase_master(&m,0)==-1);
 puts("PASS phase master: scope, two groups, no master, no grid, not loaded, two-deck unit");
}
/* The meter's box on a deck's lane, as shell_play.c places it. */
static struct xz_shell_rect meter_box(const struct xz_shell *u, const struct xz_shell_model *view, int deck, int title) {
 int ph=98+(u->display.wave_position==XZ_SHELL_POSITION_LEFT?700*27/100:350);
 struct xz_shell_rect lane=xz_shell_play_rect(view,XZ_SHELL_R_LANE,deck);
 return title?sh_meter_rect(ph+10,lane.y+2):sh_meter_rect(ph-10-SH_METER_FULL_W,lane.y);
}
static void test_meter_place(void) {
 for(int four=0;four<2;four++)for(int left=0;left<2;left++)for(int titles=0;titles<=four;titles++){
  struct xz_shell u;struct xz_shell_model m,view;xz_shell_init(&u);
  if(four)fx_model_four_players(&m,&track);else fx_model_full(&m,&track);
  u.display.wave_position=left?XZ_SHELL_POSITION_LEFT:XZ_SHELL_POSITION_CENTER;
  if(!titles)u.display.hidden|=1u<<XZ_SHELL_IND_WAVE_TITLES;
  if(!left&&!four)for(int d=0;d<2;d++)m.deck[d].known&=~K(LOOP);
  xz_shell_play_projection(&u,&m,&view);
  int decks=four?4:2;struct xz_shell_rect box[4];
  render(&u,&m,a);
  struct xz_shell_model none=m;for(int d=0;d<4;d++)none.deck[d].known&=~K(MASTER);
  /* Without a master there is no meter; the MASTER badge and BPM colour change in the strips, nothing else does. */
  render(&u,&none,b);
  struct xz_shell_rect allow[8];int n=0;
  for(int d=0;d<decks;d++){box[d]=meter_box(&u,&view,d,titles);allow[n++]=box[d];allow[n++]=xz_shell_play_rect(&view,XZ_SHELL_R_STRIP,d);
   struct xz_shell_rect lane=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,d);
   assert(box[d].x>=lane.x&&box[d].x+box[d].w<=lane.x+lane.w&&box[d].y>=lane.y&&box[d].y+box[d].h<=lane.y+lane.h);
   assert(box[d].h<=(titles?20:10));}
  /* The keys are read against the master, so the deck columns may change colour too. */
  for(int y=0;y<XZ_SHELL_HEIGHT;y++)for(int x=0;x<96;x++)b[y*STRIDE+x]=a[y*STRIDE+x];
  int changed=differ_in(allow,n);assert(changed>0);
  for(int d=0;d<decks;d++)assert(count(a,box[d],SH_METER_MASTER)>=SH_METER_BLOCK*SH_METER_ROW);
 }
 puts("PASS phase meter place: one box a lane in 2 and 4 decks, CENTER and LEFT, with titles and without, nothing else moves");
}

static const char *words(const struct xz_shell_model *m, int deck, int brief, char *to, size_t cap) {
 struct sh_status s[SH_CHIPS];int n=sh_deck_status(m,deck,brief,s);to[0]=0;
 for(int i=0;i<n;i++)snprintf(to+strlen(to),cap-strlen(to),"%s%s%s",i?"|":"",s[i].text,s[i].filled?"*":"");
 return to;
}
static void test_status(void) {
 struct xz_shell_model m;char t[128];fx_model_full(&m,&track);
 struct xz_shell_deck *d=&m.deck[0];
 d->slip=d->reverse=0;d->pad_mode=XZ_SHELL_PAD_HOT_CUE;d->known|=K(SLIP)|K(REVERSE)|K(PAD_MODE);d->known&=~K(SLIP_POSITION);
 m.cue_modes_known=0;m.pad_stems_mode=0;
 assert(!strcmp(words(&m,0,0,t,sizeof t),"HOT CUE")&&!strcmp(words(&m,0,1,t,sizeof t),"CUE"));
 d->slip=1;assert(!strcmp(words(&m,0,0,t,sizeof t),"SLIP|HOT CUE"));
 d->known|=K(SLIP_POSITION);d->reverse=1;assert(!strcmp(words(&m,0,0,t,sizeof t),"SLIP*|REV*|HOT CUE"));
 m.cue_modes_known=1;m.gate_cue=1;m.smart_cue=1;assert(!strcmp(words(&m,0,0,t,sizeof t),"SLIP*|REV*|HOT CUE|GATE|SMART"));
 m.smart_cue=0;d->slip=d->reverse=0;assert(!strcmp(words(&m,0,0,t,sizeof t),"HOT CUE|GATE"));
 static const char *const full[]={"HOT CUE|GATE","BEAT LOOP|GATE","SLIP LOOP|GATE","BEAT JUMP|GATE","CUE CALL|GATE","PADS OFF|GATE"};
 for(int i=0;i<XZ_SHELL_PAD_MODES;i++){d->pad_mode=i;assert(!strcmp(words(&m,0,0,t,sizeof t),full[i]));}
 /* The pads switch stems on their page, and only on a deck that has stem buttons. */
 d->pad_mode=XZ_SHELL_PAD_BEAT_LOOP;m.pad_stems_mode=1+XZ_SHELL_PAD_BEAT_LOOP;d->known|=K(STEM_MUTE);
 assert(!strcmp(words(&m,0,0,t,sizeof t),"STEMS|GATE"));
 d->known&=~K(STEM_MUTE);assert(!strcmp(words(&m,0,0,t,sizeof t),"BEAT LOOP|GATE"));
 /* Not read, or nonsense: no chip, never a guess. */
 d->pad_mode=77;assert(!strcmp(words(&m,0,0,t,sizeof t),"GATE"));d->pad_mode=-1;assert(!strcmp(words(&m,0,0,t,sizeof t),"GATE"));
 d->known&=~(K(PAD_MODE)|K(SLIP)|K(REVERSE));d->slip=d->reverse=1;m.cue_modes_known=0;assert(!*words(&m,0,0,t,sizeof t));
 puts("PASS deck status: SLIP and REV only while on, pad modes, stems page, GATE and SMART, unread values say nothing");
}
static void test_status_place(void) {
 for(int four=0;four<2;four++){
  struct xz_shell u;struct xz_shell_model m,view,plain;xz_shell_init(&u);
  if(four)fx_model_four_players(&m,&track);else fx_model_full(&m,&track);
  int decks=four?4:2;
  for(int d=0;d<decks;d++){m.deck[d].known|=K(REVERSE)|K(PAD_MODE)|K(SLIP);m.deck[d].known&=~K(SLIP_POSITION);m.deck[d].slip=0;m.deck[d].reverse=1;m.deck[d].pad_mode=XZ_SHELL_PAD_SLIP_LOOP;}
  plain=m;for(int d=0;d<decks;d++)plain.deck[d].known&=~(K(REVERSE)|K(PAD_MODE)|K(SLIP));
  m.cue_modes_known=m.gate_cue=m.smart_cue=1;for(int d=0;d<decks;d++)m.deck[d].slip=1; /* everything at once */
  xz_shell_play_projection(&u,&m,&view);
  render(&u,&m,a);render(&u,&plain,b);
  struct xz_shell_rect box[4];
  for(int d=0;d<decks;d++){
   struct xz_shell_rect s=xz_shell_play_rect(&view,XZ_SHELL_R_STRIP,d);
   /* Two decks: under the time, left of MT and the BPM box, above the cue row. Four: beside the badge, above the rule. */
   box[d]=four?(struct xz_shell_rect){s.x+70,s.y+13,s.w-6-70-16,9}:(struct xz_shell_rect){s.x+8,s.y+78,198,14};
  }
  int n=differ_in(box,decks);assert(n>0);
  for(int d=0;d<decks;d++)assert(count(a,box[d],SH_KEY_AMBER)>10&&count(a,box[d],SH_RED)>10);
 }
 /* Chips stop before the edge given, whole or not at all. */
 struct sh_status s[SH_CHIPS];struct xz_shell_model m;fx_model_full(&m,&track);
 m.deck[0].known|=K(PAD_MODE);m.deck[0].known&=~(K(SLIP)|K(REVERSE));m.cue_modes_known=m.gate_cue=m.smart_cue=1;
 int n=sh_deck_status(&m,0,0,s),all=0;
 for(int i=0;i<n;i++)all+=sh_text_width(meas,s[i].text,SH_SMALL)+8+(i?4:0);
 assert(n==3&&sh_status_draw(meas,0,all,0,1,s,n)==3&&sh_status_draw(meas,0,all-1,0,1,s,n)==2&&sh_status_draw(meas,0,10,0,1,s,n)==0);
 puts("PASS deck status place: inside its line in 2 and 4 decks with every chip on, whole chips only");
}

static void test_labels(void) {
 assert(sh_label_room(100,INT_MAX)==SH_LABEL_MAX&&sh_label_room(-60,INT_MAX)==SH_LABEL_MAX);
 assert(sh_label_room(100,100+SH_LABEL_DX+5+40)==40&&sh_label_room(100,100+SH_LABEL_DX+5+SH_LABEL_MIN-1)==0&&sh_label_room(100,100)==0);
 assert(sh_label_blocked(10,20,25,10)&&!sh_label_blocked(10,20,30,10)&&!sh_label_blocked(10,20,0,10)&&!sh_label_blocked(10,20,15,0));
 /* The name: known by its place, within the tolerance, never on a cue set elsewhere. */
 struct xz_shell_hot_name names[XZ_SHELL_HOT_CUES]={{1000,"DROP"},{5000,""}};
 assert(!strcmp(xz_shell_hot_name(names,0,1,1000),"DROP")&&!strcmp(xz_shell_hot_name(names,0,1,1000+XZ_SHELL_HOT_NAME_MS),"DROP"));
 assert(!*xz_shell_hot_name(names,0,1,1001+XZ_SHELL_HOT_NAME_MS)&&!*xz_shell_hot_name(names,0,0,1000)&&!*xz_shell_hot_name(names,1,1,5000));
 assert(!*xz_shell_hot_name(NULL,0,1,1000)&&!*xz_shell_hot_name(names,-1,1,1000)&&!*xz_shell_hot_name(names,8,1,1000)&&!*xz_shell_hot_name(names,0,1,INT32_MIN));
 for(int four=0;four<2;four++){
  struct xz_shell u;struct xz_shell_model m,view;xz_shell_init(&u);
  if(four)fx_model_four_players(&m,&track);else fx_model_full(&m,&track);
  int deck=four?3:0;struct xz_shell_deck *d=&m.deck[deck];
  d->known|=K(HOT_CUES);d->known&=~(K(LOOP)|K(MEMORY_CUES)|K(CUE_POINT)|K(SLIP));memset(d->hot_cue,0,sizeof d->hot_cue);
  /* 1.5 s ahead: 144 px at the default zoom, right of the countdown readout and its name. */
  int32_t at=d->elapsed_ms+2000;
  d->hot_cue[2]=(struct xz_shell_cue){1,at,0x20c8ff,0,""};
  render(&u,&m,a);strcpy(d->hot_cue[2].comment,"DROP 1");render(&u,&m,b);
  xz_shell_play_projection(&u,&m,&view);
  struct xz_shell_rect lane=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,deck);
  struct xz_shell_rect box[1]={{lane.x+2,lane.y,lane.w-2,44}};
  assert(differ_in(box,1)>0);
  /* Right of the letter, on its row, in the lane. */
  int x=98+350+(int)(sh_axis_px(sh_axis(96,d),at)-sh_axis_px(sh_axis(96,d),d->elapsed_ms)),seen=0;
  for(int y=lane.y;y<lane.y+44;y++)for(int k=x+13;k<x+13+SH_LABEL_MAX+4&&k<798;k++)seen+=a[y*STRIDE+k]!=b[y*STRIDE+k];
  assert(seen>20);
  /* Crowded: the next mark 20 px on leaves no room, and the letters keep every pixel. */
  d->hot_cue[3]=(struct xz_shell_cue){1,at+200,0xff8c1a,0,""};
  render(&u,&m,b);d->hot_cue[2].comment[0]=0;render(&u,&m,a);
  struct xz_shell_rect readout[1]={{98+350+3,lane.y,190,44}};assert(differ_in(readout,1)>=0);
  /* A long, wide or broken name draws nothing outside the lane, wherever the cue is. */
  static const char *const wild[]={"WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW","\xe6\x9d\xb1\xe4\xba\xac","\xff\xfe","   "};
  d->hot_cue[3].set=0;
  for(size_t w=0;w<sizeof wild/sizeof *wild;w++)for(int32_t off=-6000;off<=6000;off+=371){
   d->hot_cue[2].ms=d->elapsed_ms+off;d->hot_cue[2].comment[0]=0;render(&u,&m,a);
   snprintf(d->hot_cue[2].comment,sizeof d->hot_cue[2].comment,"%s",wild[w]);render(&u,&m,b);
   assert(differ_in(box,1)>=0);
  }
 }
 puts("PASS hot cue names: room to the next mark, by place and pad, both views, long and broken names stay in the lane");
}

static void test_look(void) {
 for(int four=0;four<2;four++)for(int deck=0;deck<(four?4:2);deck++){
  struct xz_shell u;struct xz_shell_model m,view;xz_shell_init(&u);
  if(four)fx_model_four_players(&m,&track);else fx_model_full(&m,&track);
  m.capabilities|=XZ_SHELL_CAP_SEEK;for(int d=0;d<4;d++)m.deck[d].caps_off&=~XZ_SHELL_CAP_SEEK;
  struct xz_shell_deck *d=&m.deck[deck];
  d->playing=1;d->known|=K(PLAYING);d->known&=~(K(LOOP)|K(SLIP));
  xz_shell_play_projection(&u,&m,&view);
  struct xz_shell_rect ov=xz_shell_play_rect(&view,XZ_SHELL_R_OVERVIEW,deck),lane=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,deck),strip=xz_shell_play_rect(&view,XZ_SHELL_R_STRIP,deck);
  int y=ov.y+ov.h/2,x1=ov.x+ov.w*3/4,x2=ov.x+ov.w/4;
  /* NEEDLE LOCK off: the touch searches, as before, and never looks. */
  m.settings.needle_lock_known=1;m.settings.needle_lock=0;
  assert(touch(&u,&m,XZ_SHELL_TOUCH_DOWN,x1,y)>=1&&!u.look.on);
  size_t n=touch(&u,&m,XZ_SHELL_TOUCH_MOVE,x2,y);assert(n==1&&out[0].kind==XZ_SHELL_ACT_SEEK&&out[0].deck==deck&&!sh_looking(&u,&m,deck));
  touch(&u,&m,XZ_SHELL_TOUCH_UP,x2,y);
  /* Locked and playing: no action from touch, drag or release. The model and the playhead do not change. */
  m.settings.needle_lock=1;xz_shell_init(&u);render(&u,&m,a);
  struct xz_shell_model before=m;
  n=touch(&u,&m,XZ_SHELL_TOUCH_DOWN,x1,y);for(size_t i=0;i<n;i++)assert(out[i].kind!=XZ_SHELL_ACT_SEEK);
  assert(sh_looking(&u,&m,deck)&&u.look.ms==xz_shell_overview_ms(&view,d->total_ms,x1,deck));
  for(int o=0;o<4;o++)if(o!=deck)assert(!sh_looking(&u,&m,o));
  u.notice=NULL;render(&u,&m,b);
  struct xz_shell_rect boxes[2]={lane,ov};int changed=differ_in(boxes,2);assert(changed>2000);
  assert(count(b,lane,SH_METER_DECK)>=2*(lane.w-2)-8);                  /* the frame round the lane */
  assert(b[y*STRIDE+x1]==rgb565(SH_WHITE)||b[y*STRIDE+x1-1]==rgb565(SH_WHITE)||b[y*STRIDE+x1+1]==rgb565(SH_WHITE));
  assert(touch(&u,&m,XZ_SHELL_TOUCH_MOVE,x2,y)==0&&u.look.ms==xz_shell_overview_ms(&view,d->total_ms,x2,deck));
  /* Off the overview sideways the place stays at the track's ends. */
  touch(&u,&m,XZ_SHELL_TOUCH_MOVE,ov.x-30<0?0:ov.x-30,y);assert(u.look.ms==0&&sh_looking(&u,&m,deck));
  touch(&u,&m,XZ_SHELL_TOUCH_MOVE,sh_min(799,ov.x+ov.w+30),y);assert(u.look.ms==d->total_ms);render(&u,&m,b);
  /* The lock lets go under the finger (the platter is held, or the deck pauses): still no search from this touch. */
  d->playing=0;assert(touch(&u,&m,XZ_SHELL_TOUCH_MOVE,x1,y)==0&&sh_looking(&u,&m,deck));d->playing=1;
  assert(!memcmp(&before,&m,sizeof m));
  n=touch(&u,&m,XZ_SHELL_TOUCH_UP,x1,y);assert(n==0&&!u.look.on&&!sh_looking(&u,&m,deck));
  /* Released: every pixel is back (the refused touch only made the deck's NEEDLE LOCK mark light for a while). */
  u.notice=NULL;u.deck_view.input_at=0;int focus=u.deck;xz_shell_init(&u);assert(focus>=0);render(&u,&m,b);assert(!memcmp(a,b,sizeof a));
  /* Paused, the same touch searches again. */
  d->playing=0;d->held_playing=d->needle_locked=0;n=touch(&u,&m,XZ_SHELL_TOUCH_DOWN,x1,y);
  int seek=0;for(size_t i=0;i<n;i++)seek|=out[i].kind==XZ_SHELL_ACT_SEEK;assert(seek&&!u.look.on);
  touch(&u,&m,XZ_SHELL_TOUCH_UP,x1,y);
  (void)strip;
 }
 /* It ends by itself: another track, an unloaded deck, a finger that never moves; a move shows it again. */
 struct xz_shell u;struct xz_shell_model m;xz_shell_init(&u);fx_model_full(&m,&track);
 m.capabilities|=XZ_SHELL_CAP_SEEK;m.settings.needle_lock_known=m.settings.needle_lock=1;m.deck[0].playing=1;
 struct xz_shell_rect ov=xz_shell_play_rect(&m,XZ_SHELL_R_OVERVIEW,0);
 touch(&u,&m,XZ_SHELL_TOUCH_DOWN,ov.x+40,ov.y+10);assert(sh_looking(&u,&m,0));
 m.deck[0].total_ms-=1000;assert(!sh_looking(&u,&m,0));m.deck[0].total_ms+=1000;
 m.deck[0].loaded=0;assert(!sh_looking(&u,&m,0));m.deck[0].loaded=1;
 m.clock_ms+=SH_LOOK_HOLD_MS;assert(!sh_looking(&u,&m,0));
 touch(&u,&m,XZ_SHELL_TOUCH_MOVE,ov.x+41,ov.y+10);assert(sh_looking(&u,&m,0));
 /* The next touch anywhere starts clean, even when the release was lost. */
 touch(&u,&m,XZ_SHELL_TOUCH_DOWN,300,60);assert(!u.look.on);
 /* A deck without a known length, or not loaded, has nothing to look at. */
 m.deck[0].known&=~K(TOTAL);touch(&u,&m,XZ_SHELL_TOUCH_DOWN,ov.x+40,ov.y+10);assert(!u.look.on);
 touch(&u,&m,XZ_SHELL_TOUCH_MOVE,ov.x+60,ov.y+10);assert(!u.look.on);
 int32_t beats=0;m.deck[0].known|=K(TOTAL);
 assert(sh_look_beats(&m.deck[0],fx_beat_ms(8),fx_beat_ms(40),&beats)&&beats==32&&sh_look_beats(&m.deck[0],fx_beat_ms(40),fx_beat_ms(8),&beats)&&beats==-32);
 m.deck[0].known&=~K(GRID);assert(!sh_look_beats(&m.deck[0],0,1,&beats));
 puts("PASS look ahead: only where NEEDLE LOCK refuses a search, no action sent, drag, ends, release restores every pixel");
}

static void test_browse_comment(void) {
 struct xz_shell u;struct xz_shell_model m;struct xz_shell_browse_model bm;
 for(int decks=2;decks<=4;decks+=2){
  if(decks==4)fx_model_four_players(&m,&track);else fx_model_full(&m,&track);
  bx_tracks(&bm,&lib,XZ_SHELL_BROWSE);m.browse=&bm;m.capabilities|=XZ_SHELL_CAP_BROWSE;
  static const enum xz_shell_browse_column cols[]={XZ_SHELL_COL_TITLE,XZ_SHELL_COL_BPM,XZ_SHELL_COL_KEY,XZ_SHELL_COL_COMMENT};
  memcpy(bm.columns,cols,sizeof cols);bm.column_count=4;bm.known|=1u<<XZ_SHELL_BF_COLUMNS;
  xz_shell_browse_reset();xz_shell_init(&u);
  xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_KEY,0,0,0,XZ_SHELL_KEY_BROWSE,-1},out);
  for(int i=0;i<bm.window_count;i++){lib.tracks[i].comment=NULL;lib.tracks[i].known&=~(1u<<XZ_SHELL_RF_COMMENT);}
  render(&u,&m,a);
  static const char *const notes[]={"Peak time, vocal from bar 33, mixes with Night Drive","\xe6\x9d\xb1\xe4\xba\xac","x"};
  for(int i=0;i<bm.window_count;i++){lib.tracks[i].comment=notes[i%3];lib.tracks[i].known|=1u<<XZ_SHELL_RF_COMMENT;}
  render(&u,&m,b);
  struct xz_shell_rect col=xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_COLUMN,3),list=xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_LIST,0);
  assert(col.w==170);
  struct xz_shell_rect cell={col.x,list.y,col.w,list.h};assert(differ_in(&cell,1)>0);
  /* The title keeps its least width: with every column asked for, COMMENT is the first to go. */
  static const enum xz_shell_browse_column many[]={XZ_SHELL_COL_TITLE,XZ_SHELL_COL_ARTIST,XZ_SHELL_COL_ALBUM,XZ_SHELL_COL_GENRE,XZ_SHELL_COL_BPM,XZ_SHELL_COL_COMMENT};
  memcpy(bm.columns,many,sizeof many);bm.column_count=6;
  assert(xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_COLUMN,0).w>=(decks==4?260:200));
  render(&u,&m,b);
  /* INFO beside the list: the note at its foot, two lines, inside the pane. */
  memcpy(bm.columns,cols,sizeof cols);bm.column_count=3;
  struct xz_shell_rect info=xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_INFO,0);
  touch(&u,&m,XZ_SHELL_TOUCH_DOWN,info.x+info.w/2,info.y+info.h/2);touch(&u,&m,XZ_SHELL_TOUCH_UP,info.x+info.w/2,info.y+info.h/2);
  struct xz_shell_rect pane=xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_INFO_PANE,0);assert(pane.w>0);
  u.stack[u.depth-1].focus=1;
  static const char *const long_notes[]={"Peak time","Peak time, vocal from bar 33, mixes with Night Drive and most of the 8A crate, never after the slow set",
   "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW"};
  for(int art=0;art<2;art++)for(int k=0;k<3;k++){
   static uint16_t cover[48*48];
   for(int i=0;i<bm.window_count;i++){lib.tracks[i].artwork=art?cover:NULL;lib.tracks[i].artwork_side=48;if(art)lib.tracks[i].known|=1u<<XZ_SHELL_RF_ARTWORK;else lib.tracks[i].known&=~(1u<<XZ_SHELL_RF_ARTWORK);
    lib.tracks[i].known&=~(1u<<XZ_SHELL_RF_COMMENT);}
   render(&u,&m,a);
   for(int i=0;i<bm.window_count;i++){lib.tracks[i].comment=long_notes[k];lib.tracks[i].known|=1u<<XZ_SHELL_RF_COMMENT;}
   render(&u,&m,b);
   struct xz_shell_rect foot={pane.x+1,pane.y+pane.h-54,pane.w-2,54};assert(differ_in(&foot,1)>0);
  }
 }
 puts("PASS comments in BROWSE: the column, dropped before the title shrinks, and INFO's two lines beside the cover");
}

int main(void) {
 (void)bx_folders;
 fx_track_build(&track,7);bx_build(&lib);
 test_bar_position();test_phase();test_phase_master();test_meter_place();
 test_status();test_status_place();
 test_labels();
 test_look();
 test_browse_comment();
 return 0;
}
