/* SPDX-License-Identifier: MIT */
#ifndef XZ_SHELL_DECK_EXTRAS_H
#define XZ_SHELL_DECK_EXTRAS_H
/* PLAY's additions after the current club players, on all four decks: the phase meter over a deck's waveform, the names
   beside the hot cue marks, the status chips in the deck strip and looking ahead along the overview. The rules are here
   and are plain functions of the model; shell_play.c draws them where its layout has the room. Header-only. */
#include "shell_internal.h"
#include "shell_axis.h"
#include <string.h>

/* ---- phase meter ----
   Four blocks, one a beat of the bar. The upper row is the master's: its beat is lit. The lower row is this deck's, moved
   sideways by how far its beat is ahead (right) or behind (left), up to half a beat. Aligned, the two rows stand under
   each other and this deck's beat turns green; a deck on the wrong beat of the bar lights another block than the
   master. The master itself has the upper row only. */
enum { SH_METER_BLOCK=24, SH_METER_GAP=2, SH_METER_PITCH=SH_METER_BLOCK+SH_METER_GAP, SH_METER_W=4*SH_METER_PITCH-SH_METER_GAP,
 SH_METER_SLIDE=SH_METER_PITCH/2, SH_METER_FULL_W=SH_METER_W+2*SH_METER_SLIDE, SH_METER_ROW=4, SH_METER_H=2*SH_METER_ROW+1,
 SH_METER_MASTER=0xff8c1a, SH_METER_DECK=0x2f9cff,
 SH_METER_ALIGNED=31 };                 /* thousandths of a beat: 15 ms at 128 BPM */
/* A position in the bar, in thousandths of a beat (0..3999), from the beat grid. Before the first beat and past the last
   one the grid's nearest interval goes on. 0: no usable grid. */
static inline int sh_bar_position(const struct xz_shell_beat *g, uint32_t n, int64_t us, int *out) {
 if(!g||n<2)return 0;
 int64_t ms=us>=0?us/1000:-((-us+999)/1000);
 uint32_t i=ms<INT32_MIN?0:ms>=INT32_MAX?n:sh_axis_lower(g,n,(int32_t)ms+1); /* the first beat after ms */
 i=i?i-1:0;
 uint32_t a=i<n-1?i:n-2;
 int64_t step=((int64_t)g[a+1].ms-g[a].ms)*1000,from=us-(int64_t)g[i].ms*1000;
 if(step<=0)return 0;
 int64_t beats=sh_axis_floor(from,step),part=(from-beats*step)*1000/step;
 int beat=g[i].beat_in_bar>=1&&g[i].beat_in_bar<=4?g[i].beat_in_bar-1:0;
 *out=(int)((((beat+beats)%4+4)%4)*1000+part);
 return 1;
}
struct sh_phase { int shown, is_master, master, deck, offset; }; /* positions as sh_bar_position; offset -500..499 */
static inline struct sh_phase sh_phase_of(int is_master, int master, int deck) {
 struct sh_phase p={1,is_master,master,deck,0};
 if(!is_master){int d=((deck-master)%1000+1000)%1000;p.offset=d>=500?d-1000:d;}
 return p;
}
/* The master this deck is measured against: one whose scope has the deck (scope 0: every deck), else any master. */
static inline int sh_phase_master(const struct xz_shell_model *m, int deck) {
 int any=-1;
 for(int d=0;d<sh_deck_count(m);d++){
  const struct xz_shell_deck *k=&m->deck[d];
  if(!sh_has(k,XZ_SHELL_F_MASTER)||!k->master)continue;
  if(!k->master_scope||(k->master_scope>>deck&1u))return d;
  if(any<0)any=d;
 }
 return any;
}
static inline int sh_deck_bar_position(const struct xz_shell_model *m, int deck, int *out) {
 const struct xz_shell_deck *d=&m->deck[deck];
 if(!sh_has(d,XZ_SHELL_F_LOADED)||!d->loaded||!sh_has(d,XZ_SHELL_F_ELAPSED)||!sh_has(d,XZ_SHELL_F_GRID))return 0;
 return sh_bar_position(d->grid,d->grid_count,sh_elapsed_us(m,deck),out);
}
static inline struct sh_phase sh_phase_read(const struct xz_shell_model *m, int deck) {
 int master=sh_phase_master(m,deck),mp,dp;
 if(master<0||!sh_deck_bar_position(m,master,&mp))return (struct sh_phase){0};
 if(master==deck)return sh_phase_of(1,mp,mp);
 return sh_deck_bar_position(m,deck,&dp)?sh_phase_of(0,mp,dp):(struct sh_phase){0};
}
static inline int sh_phase_aligned(const struct sh_phase *p) {
 return !p->is_master&&p->offset<=SH_METER_ALIGNED&&p->offset>=-SH_METER_ALIGNED;
}
/* The meter's box, moved blocks included, with x its left edge. */
static inline struct xz_shell_rect sh_meter_rect(int x, int y) {
 return (struct xz_shell_rect){x,y,SH_METER_FULL_W,SH_METER_H};
}
/* Beats as the grids count them: with the deck moved by offset, its beat is the master's plus the whole beats between. */
static inline void sh_meter_draw(struct xz_canvas c, struct xz_shell_rect r, const struct sh_phase *p) {
 if(!p->shown)return;
 xz_rect(c,r.x,r.y,r.w,r.h,SH_BLACK);
 int x=r.x+SH_METER_SLIDE,lit=p->master/1000;
 for(int b=0;b<4;b++)xz_rect(c,x+b*SH_METER_PITCH,r.y,SH_METER_BLOCK,SH_METER_ROW,b==lit?SH_METER_MASTER:xz_blend(SH_BLACK,SH_METER_MASTER,72));
 if(p->is_master)return;
 uint32_t on=sh_phase_aligned(p)?SH_GREEN:SH_METER_DECK;
 int at=x+p->offset*SH_METER_PITCH/1000;
 /* The deck's whole-beat distance is taken from the moved rows, so the lit block does not flicker between two beats
    while the decks run a hair apart. */
 int beats=(p->deck-p->master-p->offset)/1000,mine=((lit+beats)%4+4)%4;
 for(int b=0;b<4;b++)xz_rect(c,at+b*SH_METER_PITCH,r.y+SH_METER_ROW+1,SH_METER_BLOCK,SH_METER_ROW,b==mine?on:xz_blend(SH_BLACK,SH_METER_DECK,72));
}

/* ---- status chips ---- */
enum { SH_CHIPS=5, SH_CHIP_AMBER=SH_KEY_AMBER, SH_CHIP_QUIET=0x5a5a5a, SH_CHIP_WORD=0xb4b4b4 };
struct sh_status { const char *text; uint32_t ink; int filled; };
/* The pads switch stems on this page while the deck has its stem buttons. */
static inline const char *sh_pad_word(const struct xz_shell_model *m, const struct xz_shell_deck *d, int brief) {
 static const char *const full[XZ_SHELL_PAD_MODES]={"HOT CUE","BEAT LOOP","SLIP LOOP","BEAT JUMP","CUE CALL","PADS OFF"};
 static const char *const small[XZ_SHELL_PAD_MODES]={"CUE","LOOP","S.LOOP","JUMP","CALL","OFF"};
 if(!sh_has(d,XZ_SHELL_F_PAD_MODE)||d->pad_mode<0||d->pad_mode>=XZ_SHELL_PAD_MODES)return NULL;
 if(m->pad_stems_mode==d->pad_mode+1&&sh_has(d,XZ_SHELL_F_STEM_MUTE))return "STEMS";
 return (brief?small:full)[d->pad_mode];
}
/* What the deck's strip says, in the order the chips give way when the room ends: SLIP and REV only while they are on
   (SLIP filled while the track plays on underneath), what the pads do, and GATE and SMART while they are switched on.
   Returns how many. */
static inline int sh_deck_status(const struct xz_shell_model *m, int deck, int brief, struct sh_status out[SH_CHIPS]) {
 const struct xz_shell_deck *d=&m->deck[deck];int n=0;
 if(sh_has(d,XZ_SHELL_F_SLIP)&&d->slip)out[n++]=(struct sh_status){"SLIP",SH_CHIP_AMBER,sh_has(d,XZ_SHELL_F_SLIP_POSITION)};
 if(sh_has(d,XZ_SHELL_F_REVERSE)&&d->reverse)out[n++]=(struct sh_status){"REV",SH_RED,1};
 const char *pads=sh_pad_word(m,d,brief);
 if(pads)out[n++]=(struct sh_status){pads,SH_CHIP_WORD,0};
 if(m->cue_modes_known&&m->gate_cue)out[n++]=(struct sh_status){"GATE",SH_GREEN,0};
 if(m->cue_modes_known&&m->smart_cue)out[n++]=(struct sh_status){"SMART",SH_GREEN,0};
 return n;
}
/* The chips from x, none past right: boxed 14 px high, or bare 9 px words (boxed 0) where the strip has one text line. */
static inline int sh_status_draw(struct xz_canvas c, int x, int right, int y, int boxed, const struct sh_status *s, int n) {
 int drawn=0,pad=boxed?4:0,gap=boxed?4:6;
 for(int i=0;i<n;i++){
  int w=sh_text_width(c,s[i].text,SH_SMALL)+2*pad;
  if(x+w>right)break;
  if(boxed){
   if(s[i].filled)xz_rect(c,x,y,w,14,s[i].ink);else xz_border(c,x,y,w,14,s[i].ink==SH_CHIP_WORD?SH_CHIP_QUIET:s[i].ink);
   sh_text(c,x+pad,y+3,s[i].text,SH_SMALL,s[i].filled?sh_ink_on(s[i].ink):s[i].ink);
  }else sh_text(c,x,y,s[i].text,SH_SMALL,s[i].ink);
  x+=w+gap;drawn++;
 }
 return drawn;
}

/* ---- hot cue names on the waveform ----
   A name stands right of its cue's letter, up to SH_LABEL_MAX px and never into the next mark on the lane. */
enum { SH_LABEL_MAX=120, SH_LABEL_MIN=18, SH_LABEL_DX=14 };
/* The room for the name of a cue drawn at x, where next is the x of the nearest mark right of it (INT_MAX: none).
   0: too little to say anything. The room depends on the marks alone, so a name keeps its length as it scrolls. */
static inline int sh_label_room(int x, int next) {
 int64_t room=(int64_t)next-x-SH_LABEL_DX-5;
 if(room>SH_LABEL_MAX)room=SH_LABEL_MAX;
 return room<SH_LABEL_MIN?0:(int)room;
}
/* A name [x, x+w) meets the box [bx, bx+bw): the readouts beside the playhead stay whole, and the name waits. */
static inline int sh_label_blocked(int x, int w, int bx, int bw) { return bw>0&&x<bx+bw&&x+w>bx; }

/* ---- looking ahead ----
   A touch on the overview searches. While NEEDLE LOCK refuses that (the deck plays), it shows the waveform at the finger
   instead: the lane goes there and comes back on release. Nothing is sent to the player. */
#define SH_LOOK_HOLD_MS 15000u /* a finger that never moves: the lane goes back by itself, should a release get lost */
static inline int sh_look_allowed(const struct xz_shell_model *m, int deck) {
 const struct xz_shell_deck *d=&m->deck[deck];
 return sh_has(d,XZ_SHELL_F_LOADED)&&d->loaded&&sh_has(d,XZ_SHELL_F_ELAPSED)&&sh_has(d,XZ_SHELL_F_TOTAL)&&d->total_ms>0;
}
static inline void sh_look_at(struct xz_shell *u, const struct xz_shell_model *m, int deck, int32_t ms) {
 u->look.on=1;u->look.ms=ms;u->look.total_ms=m->deck[deck].total_ms;u->look.at=m->clock_ms;
}
/* The deck's lane shows another place now: the finger is still on its overview and the same track is loaded. */
static inline int sh_looking(const struct xz_shell *u, const struct xz_shell_model *m, int deck) {
 return u&&u->look.on&&u->down&&u->down_region==XZ_SHELL_TOUCH_OVERVIEW&&u->down_deck==deck&&sh_look_allowed(m,deck)&&
  m->deck[deck].total_ms==u->look.total_ms&&m->clock_ms-u->look.at<SH_LOOK_HOLD_MS;
}
/* Beats from one time to another on the deck's grid, negative backwards; 0 returned: no grid. */
static inline int sh_look_beats(const struct xz_shell_deck *d, int32_t from, int32_t to, int32_t *beats) {
 if(!sh_has(d,XZ_SHELL_F_GRID)||!d->grid||!d->grid_count)return 0;
 *beats=(int32_t)sh_axis_lower(d->grid,d->grid_count,to)-(int32_t)sh_axis_lower(d->grid,d->grid_count,from);
 return 1;
}
#endif
