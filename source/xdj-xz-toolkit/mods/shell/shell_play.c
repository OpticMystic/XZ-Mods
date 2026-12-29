#include "../ui/stem_pads.h"
/* PLAY screen at 800x480, dark mode, after the flagship's two- and four-deck
   views (the 2026-10-18 flagship UI study in docs/research, sections 4.4, 5
   and 6.2): a slim top bar of global chips and the BEAT FX readout, one
   waveform lane per deck stacked under one zoom with a narrow deck-info column
   each, and one bottom deck strip per deck (halves for two decks, quarters for
   four). The mod header buttons are drawn over the bar's right end by
   shell.c. Positions are extrapolated to this frame (xz_shell_elapsed_now)
   and lanes scroll in whole track pixels, so the picture moves every frame
   without shimmer. */
#include "shell_internal.h"
#include "../ui/ui_about.h"
#include "shell_axis.h"
#include "shell_phrase.h"
#include "shell_deck_extras.h"
#include "../ui/layout_cycle.h"
#include "../ui/deck_view.h"
#include "../ui/route_card.h"
#include "../ui/deck_colour.h"
#include "../ui/ram_notice.h"
#include "../ui/rec_mark.h"
#include "../ui/tempo_text.h"
#include "../xz_draw_slots.h"
#include <stdio.h>
#include <string.h>

enum {
 TOP_H=26, COL_W=96, WAVE_X=98, WAVE_W=XZ_SHELL_WIDTH-WAVE_X-2, PAD=8,
 STEM_X=46, STEM_W=62, STEM_GAP=6, STEM_H=22, LAMP_W=14, LAMP_GAP=3,
 CHIP_Y=1, CHIP_H=24, CHIP_PAD=5, CHIP_GAP=6, CHIP_LINE1=2, CHIP_LINE2=13,
 /* INFO's touch target meets STEMS's as STEMS meets MODS (shell.c header_hit): no dead column between them. */
 INFO_W=44, INFO_X=XZ_SHELL_HEADER_X-INFO_W, FX_X=251, FX_Y=2, FX_H=22,
 STATUS_DY=78, ALERT_BTN_W=150, GRID_BTN_W=78, GRID_BTN_GAP=4, HIT_H=44,
 /* The BEAT FX strip ends here in every view and state: the REC slot and the DECK VIEW button follow it. */
 FX_END=498
};
/* Play-screen geometry for one deck count, chosen once per call (layout_of). The drawing and the hit
   tests read every position from here; an element a view leaves out has a negative position or no
   size. Strip offsets are from the strip's top left. */
struct strip_layout {
 int y, h, x0, pitch, w, pad;        /* strip i spans x0+i*pitch .. +w */
 int badge_y, badge_w, badge_h;      /* DECK n; the play state icon sits on the same row */
 int title_y, title_artist_y, artist_y; /* title alone, title over the artist (artist_y < 0: no artist line) */
 int artwork;                        /* artwork, or a note, before the title */
 int rule_y;
 int track;                          /* the TRACK number at the left of the numbers row */
 int num_y;                          /* REMAIN / TIME caption row */
 int time_dx, time_value_dy, time_face, time_frac; /* time column; time_frac: the .ms digits */
 struct xz_shell_rect time_hit;      /* REMAIN / TIME touch target */
 int quantize_right;                 /* where the QUANTIZE lamp and beat end; 0: not in the strip */
 int tempo_dx, tempo_dy, tempo_value_dy;
 int lamps_dx, lamps_dy;             /* MT and SYNC */
 int bpm_dx, bpm_dy, bpm_h;          /* the BPM box runs from bpm_dx to the strip's padded right edge */
 int chip_dy, overview_dy, overview_h;
 int scale;                          /* the minute scale under the overview */
};
struct play_layout {
 int lane_y, lane_h, lane_gap;
 int tag_h, tag_text_dy, phase_dy, source_y;
 int key_rule_y, key_caption_y, key_name_y, key_original_y; /* key_caption_y < 0: no KEY caption or KEY SYNC chip */
 int key_text;                       /* the key name in the text face: no room for the numeral one */
 int title_h;                        /* the band of a track title on a lane (WAVE TITLES), 0: 20 px, in the text face */
 int column_q;                       /* the QUANTIZE lamp ends the source row instead of the strip's caption row */
 int tick_h, edge, alert_h;
 int grid_dy, grid_h, grid_right;    /* GRID buttons: drawn grid_h tall, answering HIT_H tall */
 int grid_in_stem_row;               /* GRID edit takes the active deck's stem row while it shows */
 int pad_row_y, pad_row_h;           /* the pad row between lanes and strips; 0 high: none */
 int stem_rows_half;                 /* stem rows draw half height below the lane, only for a deck with stem buttons */
 struct strip_layout strip;
};
static const struct play_layout two_deck={
 .lane_y=26, .lane_h=116, .lane_gap=3,
 .tag_h=23, .tag_text_dy=4, .phase_dy=10, .source_y=28,
 .key_rule_y=46, .key_caption_y=47, .key_name_y=69, .key_original_y=99, .column_q=0,
 .tick_h=10, .edge=12, .alert_h=52,
 .grid_dy=28, .grid_h=44, .grid_right=710, .grid_in_stem_row=0,
 .pad_row_y=264, .pad_row_h=28, .stem_rows_half=0,
 .strip={.y=292, .h=188, .x0=2, .pitch=XZ_SHELL_WIDTH/2, .w=XZ_SHELL_WIDTH/2-4, .pad=8,
  .badge_y=5, .badge_w=44, .badge_h=20, .title_y=6, .title_artist_y=1, .artist_y=19, .artwork=1, .rule_y=29,
  .track=1, .num_y=34, .time_dx=48, .time_value_dy=12, .time_face=SH_NUM_BIG, .time_frac=1,
  .time_hit={56,32,150,56}, .quantize_right=196,
  .tempo_dx=204, .tempo_dy=34, .tempo_value_dy=18, .lamps_dx=204, .lamps_dy=76,
  .bpm_dx=298, .bpm_dy=32, .bpm_h=52, .chip_dy=97, .overview_dy=112, .overview_h=44, .scale=1}
};
/* Four lanes of 76 px share the zoom; four quarter strips keep the numbers a DJ reads mid-mix. Left
   out: the pad row, the strip's artist, artwork, TRACK, .ms digits and minute scale, and the column's
   KEY caption and KEY SYNC chip (MT blinks while KEY SYNC holds). */
#define FOUR_STRIP {.y=339, .h=141, .x0=2, .pitch=XZ_SHELL_WIDTH/4, .w=XZ_SHELL_WIDTH/4-4, .pad=6, \
  .badge_y=2, .badge_w=56, .badge_h=22, .title_y=1, .title_artist_y=1, .artist_y=-1, .artwork=0, .rule_y=24, \
  .track=0, .num_y=28, .time_dx=0, .time_value_dy=12, .time_face=SH_NUM_MID, .time_frac=0, \
  .time_hit={6,26,84,44}, .quantize_right=0, \
  .tempo_dx=0, .tempo_dy=64, .tempo_value_dy=12, .lamps_dx=92, .lamps_dy=80, \
  .bpm_dx=90, .bpm_dy=27, .bpm_h=50, .chip_dy=100, .overview_dy=113, .overview_h=24, .scale=0}
static const struct play_layout four_deck={
 .lane_y=26, .lane_h=76, .lane_gap=2,
 .tag_h=22, .tag_text_dy=2, .phase_dy=8, .source_y=23,
 .key_rule_y=41, .key_caption_y=-1, .key_name_y=44, .key_original_y=65, .column_q=1,
 .tick_h=8, .edge=9, .alert_h=48,
 .grid_dy=52, .grid_h=24, .grid_right=710, .grid_in_stem_row=1,
 .pad_row_y=0, .pad_row_h=0, .stem_rows_half=1,
 .strip=FOUR_STRIP
};
/* Four lanes with the stem panel under them (xz_shell_stem_panel): the lanes give 14 px each and their gaps, and no
   deck's waveform is cut by a stem row. The column keeps its rows closer together and ends with the stem dots; the
   original key is left out (INFO shows it). The strips are four_deck's own. */
enum { PANEL_LANE_H=62, PANEL_Y=26+4*PANEL_LANE_H, PANEL_H=339-PANEL_Y, PANEL_INSET=3, PANEL_TAB_W=44, PANEL_TAB_GAP=2, PANEL_X=188,
 PANEL_BYPASS_W=66, STEM_DOT=11, STEM_DOT_GAP=2 };
static const struct play_layout four_panel={
 .lane_y=26, .lane_h=PANEL_LANE_H, .lane_gap=0,
 .tag_h=17, .tag_text_dy=0, .phase_dy=6, .source_y=17,
 .key_rule_y=33, .key_caption_y=-1, .key_name_y=34, .key_original_y=-1, .column_q=1, .key_text=1, .title_h=13,
 .tick_h=8, .edge=9, .alert_h=PANEL_LANE_H-2,
 .grid_dy=PANEL_LANE_H-24, .grid_h=24, .grid_right=710, .grid_in_stem_row=0,
 .pad_row_y=0, .pad_row_h=0, .stem_rows_half=0,
 .strip=FOUR_STRIP
};
static int panel_wanted(const struct xz_shell_model *m);
static const struct play_layout *layout_of(const struct xz_shell_model *m) {
 return sh_play_deck_count(m)!=4?&two_deck:panel_wanted(m)?&four_panel:&four_deck;
}
static int is_panel(const struct xz_shell_model *m) { return layout_of(m)==&four_panel; }
/* The route came up under the decks 3 and 4 card: READY holds, then the card wipes away (route_card.h). */
static int card_success(const struct xz_shell_model *m) {
 return sh_deck_count(m)==4&&m->route_card_ready_at_ms&&
  m->clock_ms-m->route_card_ready_at_ms<(uint32_t)(XZ_ROUTE_CARD_READY_HOLD_MS+XZ_ROUTE_CARD_WIPE_MS);
}
int sh_play_four(const struct xz_shell *u, const struct xz_shell_model *m) {
 if(m->layout_preference>0)return xz_deck_view_valid(m->layout_preference-1)!=XZ_LAYOUT_TWO;
 return sh_deck_count(m)==4&&(!u||u->play_decks!=2);
}
/* DECK VIEW chooses the geometry alone: four slots even while only two decks play, decks 3 and 4 then
   drawn as placeholders. TWO keeps MODERN's assigned pair. Audio deck_count never changes here. */
void xz_shell_play_projection(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_shell_model *view) {
 *view=*m;view->play_placeholders=0;
 view->play_view_count=sh_play_four(u,m)?4:2;
 if(m->layout_preference>0){
  view->wave_order=xz_deck_view_valid(m->layout_preference-1)==XZ_LAYOUT_MIXER;
  if(view->play_view_count==4&&(sh_deck_count(m)!=4||card_success(m)))view->play_placeholders=0xc;
 }
}
static const int zoom_pps[XZ_SHELL_ZOOM_MAX+1]={32,48,64,96,128,192,256};
static const char *const cue_letters[XZ_SHELL_HOT_CUES]={"A","B","C","D","E","F","G","H"};
static const struct xz_canvas measure={NULL,XZ_SHELL_WIDTH,XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT,XZ_THEME_FLAGSHIP};

/* ---- top bar geometry ----
   Left of the BEAT FX strip, CHIP_GAP dead columns apart, each a 24 px box in the small face:
     PLAY MODE x 8..66 (SINGLE over CONTINUE) | A. HOT CUE 73..134 | A. CUE 141..180 | ABLETON LINK 187..244
   The two words of PLAY MODE stand one over the other, so the three chips end 60 px sooner than they did on one
   16 px row (8..240) and ABLETON LINK fits before the strip, which keeps the place, size and time readout it had
   before the control (x 251..497). */
struct chip { struct xz_shell_rect r; enum xz_shell_setting setting; };
static void top_chips(struct chip out[3]) {
 int x=PAD;
 int w0=sh_max(sh_text_width(measure,"SINGLE",SH_SMALL),sh_text_width(measure,"CONTINUE",SH_SMALL))+2*CHIP_PAD;
 out[0]=(struct chip){{x,CHIP_Y,w0,CHIP_H},XZ_SHELL_SET_PLAY_MODE};x+=w0+CHIP_GAP;
 int w1=sh_text_width(measure,"A. HOT CUE",SH_SMALL)+2*CHIP_PAD;
 out[1]=(struct chip){{x,CHIP_Y,w1,CHIP_H},XZ_SHELL_SET_HOT_CUE_AUTO_LOAD};x+=w1+CHIP_GAP;
 int w2=sh_text_width(measure,"A. CUE",SH_SMALL)+2*CHIP_PAD;
 out[2]=(struct chip){{x,CHIP_Y,w2,CHIP_H},XZ_SHELL_SET_AUTO_CUE};
}
static int chips_end(void) { struct chip k[3];top_chips(k);return k[2].r.x+k[2].r.w; }
/* ABLETON LINK (shell.h xz_shell_ableton_rect) takes the bar's columns after A. CUE, up to XZ_SHELL_ABLETON_GAP
   before the BEAT FX strip, which never moves for it. */
static int link_known(const struct xz_shell_model *m) { return m&&m->ableton.known; }
/* The right of the top bar, the same whether or not the unit records:
     BEAT FX strip ..497 | REC slot 502..571 | DECKS 576..629 | INFO 630..673 | STEMS 674.. | MODS 744..
   The REC mark (ui/rec_mark.h) owns the slot and is right-aligned in it; nothing is drawn there while the
   recorder is idle or unknown. The slot fits the pill's dot and clock up to "99:59:59" (70 px), so the
   time always shows, with the BEAT FX strip lit or not, and the strip never yields a column. The room came
   from the DECKS button (120 px with its word, now its deck numbers alone, deck_view.h) and from the dead
   columns around INFO; INFO keeps its 44 px target. The slot answers no touch. */
enum { REC_Y=3, REC_GAP=4, REC_LEFT=FX_END+REC_GAP, REC_RIGHT=XZ_DECK_VIEW_MODERN_X-REC_GAP, REC_ROOM=REC_RIGHT-REC_LEFT };
_Static_assert(REC_ROOM==70, "the REC slot holds the dot and the widest clock, 99:59:59");
_Static_assert(XZ_DECK_VIEW_MODERN_X+XZ_DECK_VIEW_MODERN_W==INFO_X, "DECKS ends where INFO's touch target starts");
static struct xz_rec_view rec_view(const struct xz_shell_model *m) {
 return m?xz_rec_view_at(&m->recorder,m->clock_ms):(struct xz_rec_view){XZ_REC_NONE,0,0,0};
}
/* The BEAT FX strip ends before the REC slot in every view and every state. */
static int fx_right(const struct xz_shell_model *m) { (void)m;return FX_END; }
static int mode_lamps(const struct xz_shell *u) { return sh_indicator_shown(u,XZ_SHELL_IND_MODE_LAMPS); }
/* The BEAT FX strip as drawn: XZ_SHELL_R_FX, reaching to the bar's left edge (or to ABLETON LINK there) while the
   mode lamps are hidden; ABLETON LINK then stands at x 8. */
static struct xz_shell_rect fx_rect(const struct xz_shell *u, const struct xz_shell_model *m) {
 struct xz_shell_rect r=xz_shell_play_rect(m,XZ_SHELL_R_FX,0);
 if(!mode_lamps(u)){int left=link_known(m)?PAD+XZ_SHELL_ABLETON_W+XZ_SHELL_ABLETON_GAP:PAD;r.w+=r.x-left;r.x=left;}
 return r;
}

static int lane_y(const struct play_layout *L, const struct xz_shell_model *m, int deck) {
 int row=L==&two_deck?(deck&1):m&&m->wave_order==1?sh_strip_column(4,deck):deck;
 return L->lane_y+row*(L->lane_h+L->lane_gap);
}
/* The stem rows (shell.h enum xz_shell_stem_layout): -1 while the layout is not read, which keeps the
   small mute buttons in the pad row. */
enum { STEM_ROW_FULL=48, STEM_ROW_HALF=24, STEM_ROW_GAP=6, STEM_SLIDE=8 };
static int stem_layout(const struct xz_shell_model *m) {
 return m->stem_layout_known&&(unsigned)m->stem_layout<XZ_SHELL_STEM_LAYOUTS?(int)m->stem_layout:-1;
}
/* The small buttons in the pad row: the PADS layout, and an unread layout (an older runtime). */
static int pad_row(const struct xz_shell_model *m) { int layout=stem_layout(m);return layout_of(m)->pad_row_h&&(layout<0||layout==XZ_SHELL_STEMS_PADS); }
static int stem_row_full(int layout) { return layout==XZ_SHELL_STEMS_BELOW_FULL||layout==XZ_SHELL_STEMS_OUTSIDE_FULL; }
static int stem_buttons(const struct xz_shell_model *m, int deck);
static int live_note_level(const struct xz_shell_deck *d);
static int panel_wanted(const struct xz_shell_model *m) {
 if(!m||m->play_placeholders||(m->four_stems_lanes&&!m->four_stems_hidden))return 0;
 for(int d=0;d<4;d++)if(live_note_level(&m->deck[d])||(!m->four_stems_hidden&&stem_buttons(m,d)))return 1;
 return 0;
}
struct xz_shell_rect xz_shell_stem_panel(const struct xz_shell_model *m) {
 return m&&is_panel(m)?(struct xz_shell_rect){0,PANEL_Y,XZ_SHELL_WIDTH,PANEL_H}:(struct xz_shell_rect){0,0,0,0};
}
struct xz_shell_rect xz_shell_stem_tab(const struct xz_shell_model *m, int deck) {
 if(!m||deck<0||deck>3||!is_panel(m))return (struct xz_shell_rect){0,0,0,0};
 int place=m->wave_order==1?sh_strip_column(4,deck):deck; /* left to right as the lanes above stand top to bottom */
 return (struct xz_shell_rect){2+place*(PANEL_TAB_W+PANEL_TAB_GAP),PANEL_Y,PANEL_TAB_W+PANEL_TAB_GAP,PANEL_H};
}
int xz_shell_stem_panel_deck(const struct xz_shell *u, const struct xz_shell_model *m) {
 int active=sh_play_active_deck(u,m);
 return u->stem_tab.deck>0&&u->stem_tab.deck<=4&&u->stem_tab.active==active?u->stem_tab.deck-1:active;
}
/* Where a deck's stem buttons lie: the panel's right part, for every deck, or the deck's own row. */
static struct xz_shell_rect stem_area(const struct xz_shell_model *m, int deck) {
 if(is_panel(m))return (struct xz_shell_rect){PANEL_X,PANEL_Y+PANEL_INSET,XZ_SHELL_WIDTH-2-PANEL_X,PANEL_H-2*PANEL_INSET};
 return xz_shell_stem_row(m,deck);
}
struct xz_shell_rect xz_shell_stem_row(const struct xz_shell_model *m, int deck) {
 if(!m||!sh_play_visible(m,deck))return (struct xz_shell_rect){0,0,0,0};
 const struct play_layout *L=layout_of(m);
 int layout=stem_layout(m);
 if(L==&four_panel)return (struct xz_shell_rect){0,0,0,0};
 if(L->stem_rows_half){
  /* Four lanes: one half row for a deck whose track has stems, unless the STEMS button hid them; the 2 DECKS
     layouts do not apply. A deck without stems keeps its whole lane. A deck on its way to live stems has the half
     row for its bar even while STEMS hides the buttons: the DJ asked to see when stems will come; it goes when
     they are usable. */
  if(live_note_level(&m->deck[deck]))return (struct xz_shell_rect){WAVE_X,lane_y(L,m,deck)+L->lane_h-STEM_ROW_HALF,WAVE_W,STEM_ROW_HALF};
  if(m->four_stems_hidden||!stem_buttons(m,deck))return (struct xz_shell_rect){0,0,0,0};
  return (struct xz_shell_rect){WAVE_X,lane_y(L,m,deck)+L->lane_h-STEM_ROW_HALF,WAVE_W,STEM_ROW_HALF};
 }
 /* HIDDEN: no stem row, except a half row under the lane for a deck on its way to live stems (its bar). */
 if(layout==XZ_SHELL_STEMS_HIDDEN&&live_note_level(&m->deck[deck]))
  return (struct xz_shell_rect){WAVE_X,lane_y(L,m,deck)+L->lane_h-STEM_ROW_HALF,WAVE_W,STEM_ROW_HALF};
 if(layout<=XZ_SHELL_STEMS_HIDDEN||layout==XZ_SHELL_STEMS_PADS)return (struct xz_shell_rect){0,0,0,0};
 int h=stem_row_full(layout)?STEM_ROW_FULL:STEM_ROW_HALF;
 int top=(deck&1)==0&&(layout==XZ_SHELL_STEMS_OUTSIDE_FULL||layout==XZ_SHELL_STEMS_OUTSIDE_HALF);
 return (struct xz_shell_rect){WAVE_X,top?lane_y(L,m,deck):lane_y(L,m,deck)+L->lane_h-h,WAVE_W,h};
}
/* The waveform's part of a deck's band: all of it, less the stem row. */
/* The height of the title band at the top of a four-deck view's lanes, 0 while the titles are hidden. */
static int wave_title_h(const struct xz_shell *u,const struct xz_shell_model *m) {
 int h=layout_of(m)->title_h;
 return sh_four_view(m)&&sh_indicator_shown(u,XZ_SHELL_IND_WAVE_TITLES)?h?h:20:0;
}
static struct xz_shell_rect wave_band(const struct play_layout *L,const struct xz_shell *u, const struct xz_shell_model *m, int deck) {
 struct xz_shell_rect row=xz_shell_stem_row(m,deck),w={WAVE_X,lane_y(L,m,deck),WAVE_W,L->lane_h};
 if(row.h){w.h-=row.h;if(row.y==w.y)w.y+=row.h;}
 int title_h=wave_title_h(u,m);w.y+=title_h;w.h-=title_h;
 return w;
}
static int strip_x(const struct play_layout *L, int deck) { return L->strip.x0+(L!=&two_deck?sh_strip_column(4,deck):(deck&1))*L->strip.pitch; }
/* A touch target padded upwards to HIT_H. */
static struct xz_shell_rect hit_up(struct xz_shell_rect r) {
 if(r.h<HIT_H){r.y-=HIT_H-r.h;r.h=HIT_H;}
 return r;
}
/* The lowest lane that shows a playing deck: ZOOM / GRID sit at its foot (beside the card while decks 3
   and 4 are placeholders). */
static int zoom_deck(const struct xz_shell_model *m) {
 for(int slot=sh_play_deck_count(m)-1;slot>0;slot--)if(!sh_play_placeholder(m,sh_play_deck(m,slot)))return sh_play_deck(m,slot);
 return sh_play_deck(m,0);
}
struct xz_shell_rect xz_shell_play_rect(const struct xz_shell_model *m, enum xz_shell_play_region r, int deck) {
 const struct play_layout *L=layout_of(m);
 const struct strip_layout *S=&L->strip;
 int ly=lane_y(L,m,deck),sx=strip_x(L,deck),last=m?zoom_deck(m):1;
 if(m&&!sh_play_visible(m,deck)&&r!=XZ_SHELL_R_TOP_BAR&&r!=XZ_SHELL_R_ZOOM&&r!=XZ_SHELL_R_INFO_BUTTON&&r!=XZ_SHELL_R_FX&&r!=XZ_SHELL_R_VIEW_TWO&&r!=XZ_SHELL_R_VIEW_FOUR)return (struct xz_shell_rect){0,0,0,0};
 /* A placeholder keeps its column, lane and strip for drawing; nothing on it answers touch. */
 if(sh_play_placeholder(m,deck)&&r!=XZ_SHELL_R_INFO_COLUMN&&r!=XZ_SHELL_R_LANE&&r!=XZ_SHELL_R_STRIP&&r!=XZ_SHELL_R_TOP_BAR&&
    r!=XZ_SHELL_R_ZOOM&&r!=XZ_SHELL_R_INFO_BUTTON&&r!=XZ_SHELL_R_FX&&r!=XZ_SHELL_R_VIEW_TWO&&r!=XZ_SHELL_R_VIEW_FOUR)return (struct xz_shell_rect){0,0,0,0};
 switch(r){
 case XZ_SHELL_R_VIEW_TWO:{
  const struct xz_dv_rect b=xz_deck_view_modern.button;
  return (struct xz_shell_rect){b.x,b.y,b.w,b.h};
 }
 case XZ_SHELL_R_VIEW_FOUR:return (struct xz_shell_rect){0,0,0,0};
 case XZ_SHELL_R_TOP_BAR:return (struct xz_shell_rect){0,0,XZ_SHELL_WIDTH,TOP_H};
 case XZ_SHELL_R_INFO_COLUMN:return (struct xz_shell_rect){0,ly,COL_W,L->lane_h};
 case XZ_SHELL_R_KEY:return (struct xz_shell_rect){0,ly+L->lane_h-44,COL_W,44};
 case XZ_SHELL_R_DECK_TAG:return (struct xz_shell_rect){0,ly,COL_W,L->tag_h};
 case XZ_SHELL_R_LANE:return (struct xz_shell_rect){COL_W,ly,XZ_SHELL_WIDTH-COL_W,L->lane_h};
 case XZ_SHELL_R_STRIP:return (struct xz_shell_rect){sx,S->y,S->w,S->h};
 case XZ_SHELL_R_TIME:return (struct xz_shell_rect){sx+S->time_hit.x,S->y+S->time_hit.y,S->time_hit.w,S->time_hit.h};
 case XZ_SHELL_R_OVERVIEW:return (struct xz_shell_rect){sx+S->pad,S->y+S->overview_dy,S->w-2*S->pad,S->overview_h};
 case XZ_SHELL_R_ZOOM:return (struct xz_shell_rect){XZ_SHELL_WIDTH-84,lane_y(L,m,last)+L->lane_h-17,82,15};
 case XZ_SHELL_R_INFO_BUTTON:return (struct xz_shell_rect){INFO_X,0,INFO_W,TOP_H};
 case XZ_SHELL_R_FX:return (struct xz_shell_rect){FX_X,FX_Y,fx_right(m)-FX_X,FX_H};
 case XZ_SHELL_R_PAD_ROW:return L->pad_row_h?(struct xz_shell_rect){sx,L->pad_row_y,S->w,L->pad_row_h}:(struct xz_shell_rect){0,0,0,0};
 case XZ_SHELL_R_ALERT_BUTTON:return (struct xz_shell_rect){XZ_SHELL_WIDTH-2-ALERT_BTN_W-6,L==&four_panel?ly+1:ly+L->lane_h/2-22,ALERT_BTN_W,HIT_H}; /* clear of ZOOM at the foot */
 case XZ_SHELL_R_GRID_RESET:case XZ_SHELL_R_GRID_SNAP:case XZ_SHELL_R_GRID_SHIFT:{
  int i=(int)r-(int)XZ_SHELL_R_GRID_RESET,x0=L->grid_right-3*GRID_BTN_W-2*GRID_BTN_GAP;
  return hit_up((struct xz_shell_rect){x0+i*(GRID_BTN_W+GRID_BTN_GAP),ly+L->grid_dy,GRID_BTN_W,L->grid_h});
 }
 }
 return (struct xz_shell_rect){0,0,0,0};
}
static uint32_t key_projection(const struct xz_shell *u,const struct xz_shell_model *m){
 if(xz_shell_screen(u)!=XZ_SHELL_PLAY)return 0;
 struct xz_shell_model view;xz_shell_play_projection(u,m,&view);
 /* Bit 0 valid, bit 1 four available, bit 2 four visible, bit 3 mixer order,
  * bits 4/5 selected sides. Unused geometry values are normalized. */
 int four=sh_deck_count(&view)==4,lanes=sh_play_deck_count(&view)==4;
 return 1u|(four?2u:0u)|(lanes?4u:0u)|((four&&lanes&&view.wave_order==1)?8u:0u)|
  (four?((uint32_t)view.sides_extra&3u)<<4:0u);
}
void sh_play_key_publish(struct xz_shell *u,const struct xz_shell_model *m){
 struct xz_shell_model view;xz_shell_play_projection(u,m,&view);
 memset(&u->key_frame,0,sizeof u->key_frame);u->key_frame.projection=key_projection(u,m);
 if(!u->key_frame.projection)return;
 for(int d=0;d<XZ_SHELL_DECKS;d++){
  struct xz_shell_rect r=xz_shell_play_rect(&view,XZ_SHELL_R_KEY,d);
  u->key_frame.key[d].x=r.x;u->key_frame.key[d].y=r.y;u->key_frame.key[d].w=r.w;u->key_frame.key[d].h=r.h;
 }
}
uint32_t xz_shell_play_key_frame(const struct xz_shell *u,const struct xz_shell_model *m){
 uint32_t current=key_projection(u,m);
 return current&&u->key_frame.projection==current?current:0;
}
int xz_shell_play_key_deck(const struct xz_shell *u,const struct xz_shell_model *m,int x,int y){
 if(xz_shell_screen(u)!=XZ_SHELL_PLAY||!u->key_frame.projection)return -1;
 for(int d=0;d<XZ_SHELL_DECKS;d++){
  const struct xz_shell_rect r={u->key_frame.key[d].x,u->key_frame.key[d].y,u->key_frame.key[d].w,u->key_frame.key[d].h};
  if(r.w&&sh_inside(r,x,y))return xz_shell_play_key_frame(u,m)?d:-2;
 }
 return -1;
}
int32_t xz_shell_overview_ms(const struct xz_shell_model *m, int32_t total_ms, int x, int deck) {
 struct xz_shell_rect ov=xz_shell_play_rect(m,XZ_SHELL_R_OVERVIEW,deck);
 int rel=x-ov.x;
 if(total_ms<=0)return 0;
 if(rel<0)rel=0;if(rel>ov.w-1)rel=ov.w-1;
 return (int32_t)((int64_t)rel*total_ms/(ov.w-1));
}
static int overview_x(struct xz_shell_rect ov, int32_t ms, int32_t total) {
 if(total<=0)return ov.x;
 if(ms<0)ms=0;if(ms>total)ms=total;
 return ov.x+(int)((int64_t)ms*(ov.w-1)/total);
}

/* ---- DECK VIEW: the top-bar button, its picker and the decks 3 and 4 card (ui/deck_view.h, ui/route_card.h) ----
   All three read the PLAY projection. The picker and the encoder focus are shell state; the card is the
   model's route observation. A touch acts only on the overlay last painted (deck_view.painted). */
static int view_of(const struct xz_shell_model *m) {
 return sh_play_deck_count(m)==2?XZ_LAYOUT_TWO:m->wave_order==1?XZ_LAYOUT_MIXER:XZ_LAYOUT_FOUR;
}
static int recent(const struct xz_shell *u, const struct xz_shell_model *m) {
 return m->clock_ms-u->deck_view.input_at<(uint32_t)XZ_DECK_VIEW_PICKER_TIMEOUT_MS;
}
/* The picker the loopback cable opened stays up longer: the DJ was looking at the cable, not the screen. */
static int picker_live(const struct xz_shell *u, const struct xz_shell_model *m) {
 uint32_t timeout=u->deck_view.cable?(uint32_t)XZ_DECK_VIEW_CABLE_TIMEOUT_MS:(uint32_t)XZ_DECK_VIEW_PICKER_TIMEOUT_MS;
 return xz_shell_screen(u)==XZ_SHELL_PLAY&&u->deck_view.open&&m->clock_ms-u->deck_view.input_at<timeout;
}
static int focus_live(const struct xz_shell *u, const struct xz_shell_model *m) {
 return xz_shell_screen(u)==XZ_SHELL_PLAY&&!u->deck_view.open&&u->deck_view.focus!=XZ_SHELL_FOCUS_NONE&&recent(u,m);
}
static int card_shown(const struct xz_shell_model *m) { return sh_play_deck_count(m)==4&&(m->play_placeholders&0xc)==0xc; }
/* The card's input: the route as the runtime reports it. A READY report the deck count has not caught
   up with yet reads as starting; the success hold only ever follows a real route-up. */
static struct xz_route_card_input card_input(const struct xz_shell *u, const struct xz_shell_model *m) {
 struct xz_route_card_input in={0};
 int up=sh_deck_count(m)==4;
 in.state=up?XZ_EXTRA_ROUTE_READY:m->route_state==XZ_EXTRA_ROUTE_READY?XZ_EXTRA_ROUTE_STARTING:m->route_state;
 in.fail_part=m->route_fail_part;in.reason=m->route_reason;in.now_ms=m->clock_ms;
 uint32_t input=u->deck_view.input_at,since=m->route_card_since_ms;
 in.rest_from_ms=!input?since:!since?input:(int32_t)(input-since)>0?input:since;
 in.ready_at_ms=up?m->route_card_ready_at_ms:0;
 in.focus=!focus_live(u,m)?-1:u->deck_view.focus==XZ_SHELL_FOCUS_CARD_PRIMARY?XZ_ROUTE_CARD_HIT_PRIMARY:
  u->deck_view.focus==XZ_SHELL_FOCUS_CARD_TWO?XZ_ROUTE_CARD_HIT_TWO:-1;
 in.step_ms=sh_picture_step_ms(m);
 return in;
}
uint32_t sh_picture_step_ms(const struct xz_shell_model *m) {
 if(m->frame_late)return 66u;
 for(int d=0;d<2;d++)if(m->deck[d].playing)return 33u;   /* the native decks 1 and 2 */
 return XZ_ROUTE_CARD_FRAME_MS;
}
static int card_lane(const struct xz_shell_model *m, int deck);
static int card_hit(const struct xz_shell *u, const struct xz_shell_model *m, int x, int y) {
 if(!card_shown(m))return XZ_ROUTE_CARD_HIT_NONE;
 struct xz_route_card_input in=card_input(u,m);
 return xz_route_card_hit(&xz_route_card_modern,card_lane(m,2),card_lane(m,3),&in,x,y);
}
/* What a touch must match: view, readiness, the picker, and the card's state and buttons. */
static uint32_t overlay_token(const struct xz_shell *u, const struct xz_shell_model *m) {
 if(xz_shell_screen(u)!=XZ_SHELL_PLAY)return 0;
 uint32_t t=1u|(uint32_t)view_of(m)<<1|(uint32_t)(sh_deck_count(m)==4)<<3|(uint32_t)picker_live(u,m)<<4|1u<<12;
 if(card_shown(m)){
  struct xz_route_card_input in=card_input(u,m);
  if(xz_route_card_visible(&in))t|=1u<<5|(uint32_t)xz_route_card_kind(in.state)<<6|
   (uint32_t)xz_route_card_offers(&in,XZ_ROUTE_CARD_HIT_PRIMARY)<<10|(uint32_t)xz_route_card_offers(&in,XZ_ROUTE_CARD_HIT_TWO)<<11;
 }
 return t;
}
uint32_t xz_shell_motion_ms(const struct xz_shell *u, const struct xz_shell_model *m) {
 return u&&m?xz_shell_play_motion_ms(u,m):0;
}
static int live_moving(const struct xz_shell_model *m, int deck);
uint32_t xz_shell_play_motion_ms(const struct xz_shell *u, const struct xz_shell_model *m) {
 if(!u||!m||xz_shell_screen(u)!=XZ_SHELL_PLAY)return 0;
 struct xz_shell_model view;xz_shell_play_projection(u,m,&view);
 /* A live stems bar that sweeps (amount unknown) moves at 10 frames a second. */
 uint32_t live=0;
 for(int d=0;d<2;d++)if(live_moving(&view,d))live=100;
 if(!card_shown(&view))return live;
 struct xz_route_card_input in=card_input(u,&view);
 uint32_t card=xz_route_card_motion_ms(&in);
 return live&&(!card||live<card)?live:card;
}

/* Readout text. Unknown values take the flagship's dash conventions. */
static void fmt_time(char *out, size_t cap, int32_t ms, char *frac, size_t frac_cap) {
 int negative=ms<0;if(negative)ms=-ms;
 int32_t s=ms/1000,m=s/60;if(m>99){m=99;s=99*60+59;}
 snprintf(out,cap,"%s%02d:%02d",negative?"-":"",(int)m,(int)(s%60));
 snprintf(frac,frac_cap,".%03d",(int)(ms%1000));
}
static void fmt_fraction(char *out, size_t cap, int num, int den) {
 if(den<=1||num<=0)snprintf(out,cap,"%d",num<=0?0:num);
 else snprintf(out,cap,"%d/%d",num,den);
}
static enum xz_shell_time_mode time_mode_of(const struct xz_shell_model *m, const struct xz_shell_deck *d, int *known) {
 if(sh_has(d,XZ_SHELL_F_TIME_MODE)){*known=1;return d->time_mode;}
 if(sh_setting(m,XZ_SHELL_SET_TIME_MODE)){*known=1;return m->settings.time_mode;}
 *known=0;return XZ_SHELL_TIME_REMAIN;
}
static int playhead_x(const struct xz_shell *u) {
 return WAVE_X+(sh_wave_position(u)==XZ_SHELL_POSITION_LEFT?WAVE_W*27/100:WAVE_W/2);
}
/* A four-deck lane's or strip's deck number in its badge (deck_colour.h), dimmed while the deck is not live
   (bg is what it sits on); a black column parts it from the rest of the tag. */
enum { NUMBER_BOX_W=24 };
/* 2 DECKS shows the decks the sides control: DECK 3 or 4 there carries its badge like on a four-deck screen,
   so "3 2" reads as decks 3 and 2 at a glance; DECK 1 and 2 keep the plain number (FOUR_DECK.md). */
static int two_deck_box(const struct play_layout *L, int deck) { return L==&two_deck&&deck>=2; }
static void number_box(struct xz_canvas c, int x, int y, int h, int deck, int live, uint32_t bg) {
 char text[4];snprintf(text,sizeof text,"%d",deck+1);
 xz_rect(c,x,y,NUMBER_BOX_W,h,xz_deck_box_fill(deck,live,bg));xz_rect(c,x+NUMBER_BOX_W,y,1,h,SH_BLACK);
 if(h<sh_num_cap(SH_NUM_MID)+2){sh_text_center(c,x+NUMBER_BOX_W/2+1,y+(h-SH_CAP_TEXT)/2,text,SH_TEXT,xz_deck_box_ink(deck,live,bg));return;}
 sh_num(c,x+(NUMBER_BOX_W-sh_num_width(SH_NUM_MID,text))/2,y+(h-sh_num_cap(SH_NUM_MID))/2,text,SH_NUM_MID,xz_deck_box_ink(deck,live,bg));
}
static uint32_t cue_color(const struct xz_shell_cue *q) { return q->is_loop?SH_LOOP:q->rgb&0xffffff; }
static uint32_t memory_cue_color(const struct xz_shell_cue *q) {
 uint32_t rgb=q->rgb&0xffffff;
 return rgb?rgb:q->is_loop?SH_LOOP:SH_MEMORY;
}
static uint32_t ink_on(uint32_t fill) { return xz_theme_luma(fill)>150?SH_BLACK:SH_WHITE; }

/* ---- ABLETON LINK ----
   The setting and the session at a glance, in the top bar between A. CUE and the BEAT FX strip (shell.h
   xz_shell_ableton_rect). One line: LINK in the small face, as the chips beside it, and the count in the large face
   at the right end. The owner chose the bare word (2026-11-17) knowing it can be read as PRO DJ LINK; the blue fill
   and the count tell it apart. The control keeps one rectangle in every state, so nothing moves when Link changes.
   The state is carried by fill, not by words, so it reads from a distance and never looks like SYNC or MASTER:
     DISABLED  LINK in grey in a grey outline; nothing else (the one state the manual's pictures show)
     STARTING  a blue outline, LINK in white, a dash for the count
     ON        filled blue; the count is the other apps in the session, in a white badge from the first one
               on, so "something is listening" shows as a white square
     FAILED    dark red with a red edge and "!" (helper not staged, or it could not start)
   The touch sets the setting as MODS > CONNECT > NETWORK's row does; that row also says what failed. */
enum { LINK_PAD=6, LINK_BADGE_W=22, LINK_BADGE_H=18, LINK_BADGE_RIGHT=3,
 LINK_FAILED_FILL=0x5a0c0c, LINK_OFF_EDGE=0x5a5a5a, LINK_OFF_INK=0x8c8c8c };
_Static_assert(XZ_SHELL_ABLETON_Y+XZ_SHELL_ABLETON_H<TOP_H, "the control sits inside the top bar, above its rule");
_Static_assert((int)XZ_SHELL_ABLETON_Y==(int)CHIP_Y&&(int)XZ_SHELL_ABLETON_H==(int)CHIP_H, "the control stands as tall as the chips");
_Static_assert(CHIP_LINE2+SH_CAP_SMALL<CHIP_H-1, "a chip's two lines clear its edge");
static struct xz_shell_rect link_rect(const struct xz_shell *u, const struct xz_shell_model *m) {
 if(!link_known(m))return (struct xz_shell_rect){0,0,0,0};
 int x=u&&!mode_lamps(u)?PAD:chips_end()+XZ_SHELL_ABLETON_GAP;
 return (struct xz_shell_rect){x,XZ_SHELL_ABLETON_Y,XZ_SHELL_ABLETON_W,XZ_SHELL_ABLETON_H};
}
/* The top bar is the same in every PLAY view, so the runtime's model and PLAY's projection give one answer. */
struct xz_shell_rect xz_shell_ableton_rect(const struct xz_shell *u, const struct xz_shell_model *m) {
 struct xz_shell u0;
 if(!u){xz_shell_init(&u0);u=&u0;}
 return link_rect(u,m);
}
static void render_ableton(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c) {
 struct xz_shell_rect r=link_rect(u,m);
 if(!r.w)return;
 enum xz_shell_ableton_state s=m->ableton.state;
 uint32_t fill=s==XZ_SHELL_ABLETON_ON?SH_BLUE:s==XZ_SHELL_ABLETON_FAILED?LINK_FAILED_FILL:SH_BLACK;
 uint32_t edge=s==XZ_SHELL_ABLETON_OFF?LINK_OFF_EDGE:s==XZ_SHELL_ABLETON_FAILED?SH_RED:SH_BLUE;
 uint32_t name=s==XZ_SHELL_ABLETON_OFF?LINK_OFF_INK:SH_WHITE;
 xz_rect(c,r.x,r.y,r.w,r.h,fill);
 xz_border(c,r.x,r.y,r.w,r.h,edge);
 sh_text(c,r.x+LINK_PAD,r.y+(r.h-SH_CAP_SMALL)/2,"LINK",SH_SMALL,name);
 if(s==XZ_SHELL_ABLETON_OFF)return;
 /* The count at the right end, in the large face; up to 99 fits its badge. */
 struct xz_shell_rect k={r.x+r.w-LINK_BADGE_RIGHT-LINK_BADGE_W,r.y+(r.h-LINK_BADGE_H)/2,LINK_BADGE_W,LINK_BADGE_H};
 char text[4]="-";uint32_t ink=SH_DIM;
 if(s==XZ_SHELL_ABLETON_FAILED){snprintf(text,sizeof text,"!");ink=SH_WHITE;}
 else if(s==XZ_SHELL_ABLETON_ON){
  unsigned n=m->ableton.peers>99u?99u:m->ableton.peers;
  snprintf(text,sizeof text,"%u",n);ink=SH_WHITE;
  if(n){xz_rect(c,k.x,k.y,k.w,k.h,SH_WHITE);ink=SH_BLUE;}
 }
 sh_text_center(c,k.x+(k.w+1)/2,k.y+(k.h-SH_CAP_TEXT)/2,text,SH_TEXT,ink);
}

/* ---- top bar ---- */
static void render_fx(const struct xz_shell_model *m, struct xz_canvas c, struct xz_shell_rect r);
static int alert_on(const struct xz_shell_deck *d);
static int ram_card_on(const struct xz_shell_deck *d);
static void render_alert(const struct play_layout *L, const struct xz_shell_model *m, struct xz_canvas c, const struct xz_shell_deck *d, int deck);
static int grid_edit_shown(const struct xz_shell *u, const struct xz_shell_model *m, int deck);
static void render_grid_buttons(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck);
static void render_stem_row(const struct xz_shell *, const struct xz_shell_model *m, struct xz_canvas c, int deck);
static struct xz_shell_rect grid_button(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, int deck, int i);
static void render_top(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c) {
 struct chip chips[3];top_chips(chips);
 xz_rect(c,0,0,c.width,TOP_H,SH_CHROME);
 xz_rect(c,0,TOP_H-1,c.width,1,SH_BLACK);
 render_fx(m,c,fx_rect(u,m));
 render_ableton(u,m,c);
 {struct xz_rec_view rv=rec_view(m);xz_rec_draw(c,REC_RIGHT,REC_Y,XZ_REC_SHELL_H,REC_ROOM,&rv);}
 /* DECK VIEW, always on PLAY: 2 DECKS names the pair the sides drive. */
 xz_deck_view_button_draw(c,&xz_deck_view_modern,view_of(m),sh_deck_count(m)==4,sh_deck_count(m)==4?m->sides_extra&3:0,
  picker_live(u,m),focus_live(u,m)&&u->deck_view.focus==XZ_SHELL_FOCUS_DECK_VIEW);
 sh_info_icon(c,INFO_X+INFO_W/2,TOP_H/2,SH_WHITE);
 if(!mode_lamps(u))return;
 int mode_known=sh_setting(m,XZ_SHELL_SET_PLAY_MODE);
 /* PLAY MODE: SINGLE over CONTINUE, the one in force lit. */
 struct xz_shell_rect r=chips[0].r;
 xz_border(c,r.x,r.y,r.w,r.h,SH_DIM);
 uint32_t mode_ink=sh_writable(m,XZ_SHELL_SET_PLAY_MODE)?SH_WHITE:0x8c8c8c;
 sh_text_center(c,r.x+(r.w+1)/2,r.y+CHIP_LINE1,"SINGLE",SH_SMALL,mode_known&&m->settings.play_mode==XZ_SHELL_PLAY_SINGLE?mode_ink:0x5a5a5a);
 sh_text_center(c,r.x+(r.w+1)/2,r.y+CHIP_LINE2,"CONTINUE",SH_SMALL,mode_known&&m->settings.play_mode==XZ_SHELL_PLAY_CONTINUE?mode_ink:0x5a5a5a);
 for(int i=1;i<3;i++){
  enum xz_shell_setting s=chips[i].setting;
  int on=sh_setting(m,s)&&(s==XZ_SHELL_SET_AUTO_CUE?m->settings.auto_cue:m->settings.hot_cue_auto_load);
  uint32_t ink=on?(sh_writable(m,s)?SH_WHITE:0x8c8c8c):0x5a5a5a;
  /* HOT CUE AUTO LOAD ON lights red and the library's own setting white, as the XZ lamp does (manual p.55). */
  if(on&&ink==SH_WHITE&&s==XZ_SHELL_SET_HOT_CUE_AUTO_LOAD&&m->settings.hot_cue_auto_load==XZ_SHELL_HCAL_ON)ink=SH_RED;
  struct xz_shell_rect k=chips[i].r;
  xz_border(c,k.x,k.y,k.w,k.h,on?SH_DIM:0x5a5a5a);
  sh_text(c,k.x+CHIP_PAD,k.y+(k.h-SH_CAP_SMALL)/2,i==1?"A. HOT CUE":"A. CUE",SH_SMALL,ink);
 }
}

/* ---- BEAT FX readout ----
   Effect, beat, time and the FX BPM in one strip of the top bar. Off it is a
   quiet outline; on it fills with the flagship's FX red, as the mixer's lit FX
   ON button does. Name, beat and time draw their blank on a clear bit; the
   optional readouts (channel, level, BPM) take no room until they are read. */
static int fx_has(const struct xz_shell_fx *f, enum xz_shell_fx_field b) { return (f->known>>b)&1; }
static int fx_on(const struct xz_shell_fx *f) { return fx_has(f,XZ_SHELL_FX_F_ON)&&f->on; }
static const char *fx_channel_text(enum xz_shell_fx_channel ch) {
 static const char *const names[]={[XZ_SHELL_FX_CH_MASTER]="MST",[XZ_SHELL_FX_CH_1]="CH1",[XZ_SHELL_FX_CH_2]="CH2",
  [XZ_SHELL_FX_CH_MIC]="MIC",[XZ_SHELL_FX_CH_3]="CH3",[XZ_SHELL_FX_CH_4]="CH4",[XZ_SHELL_FX_CH_XF_A]="XF-A",[XZ_SHELL_FX_CH_XF_B]="XF-B"};
 return (unsigned)ch<sizeof names/sizeof *names?names[ch]:NULL;
}
static void render_fx(const struct xz_shell_model *m, struct xz_canvas c, struct xz_shell_rect r) {
 const struct xz_shell_fx *f=&m->fx;
 int on=fx_on(f),off=fx_has(f,XZ_SHELL_FX_F_ON)&&!f->on;
 uint32_t ink=off?0xb4b4b4:SH_WHITE,dim=on?0xffc8b4:0x5a5a5a;
 char text[24];
 xz_rect(c,r.x,r.y,r.w,r.h,on?SH_RED:SH_BLACK);
 if(!on)xz_border(c,r.x,r.y,r.w,r.h,SH_RAIL);
 int x=r.x+6,right=r.x+r.w-6,ty=r.y+6,vy=r.y+3;
 /* right end, packed leftwards: BPM, level, channel, each only once read */
 if(fx_has(f,XZ_SHELL_FX_F_BPM)&&f->bpm_x10>0){
  int32_t b=f->bpm_x10>9999?9999:f->bpm_x10;
  if(fx_has(f,XZ_SHELL_FX_F_TAP)){
   const char *src=f->tap?"TAP":"AUTO";
   sh_text_right(c,right,ty,src,SH_SMALL,f->tap?(on?SH_WHITE:SH_RED):dim);
   right-=sh_text_width(c,src,SH_SMALL)+4;
  }
  snprintf(text,sizeof text,"%d.%d",(int)(b/10),(int)(b%10));
  sh_text_right(c,right,ty,text,SH_SMALL,ink);
  right-=sh_text_width(c,"000.0",SH_SMALL)+8;
 }
 if(fx_has(f,XZ_SHELL_FX_F_LEVEL)){
  int pct=f->level_pct<0?0:f->level_pct>100?100:f->level_pct,lw=30;
  xz_rect(c,right-lw,r.y+9,lw,5,on?0xa02a0e:0x2a2a2a);
  xz_rect(c,right-lw,r.y+9,lw*pct/100,5,ink);
  right-=lw+8;
 }
 const char *ch=fx_has(f,XZ_SHELL_FX_F_CHANNEL)?fx_channel_text(f->channel):NULL;
 if(ch){
  int cw=sh_text_width(c,"XF-A",SH_SMALL)+8;
  xz_border(c,right-cw,r.y+4,cw,14,on?SH_WHITE:SH_DIM);
  sh_text_center(c,right-cw/2,ty,ch,SH_SMALL,ink);
  right-=cw+8;
 }
 /* BEAT FX QUANTIZE, its own lamp beside the target (XDJ-AZ manual p.41) */
 if(fx_has(f,XZ_SHELL_FX_F_QUANTIZE)){
  int qw=sh_text_width(c,"Q",SH_SMALL)+8;
  if(f->quantize)xz_rect(c,right-qw,r.y+4,qw,14,on?SH_WHITE:SH_RED);
  else xz_border(c,right-qw,r.y+4,qw,14,on?0xffc8b4:SH_RAIL);
  sh_text_center(c,right-qw/2,ty,"Q",SH_SMALL,f->quantize?(on?SH_RED:SH_WHITE):dim);
  right-=qw+8;
 }
 /* left end: the FX tag, then name, beat and time */
 sh_text(c,x,ty,"FX",SH_SMALL,on?SH_WHITE:SH_DIM);
 x+=sh_text_width(c,"FX",SH_SMALL)+8;
 char beat[12],time[12];
 int has_beat=fx_has(f,XZ_SHELL_FX_F_BEAT)&&f->beat_num>0,has_time=fx_has(f,XZ_SHELL_FX_F_TIME)&&f->time_ms>=0;
 if(has_beat)fmt_fraction(beat,sizeof beat,f->beat_num,f->beat_den);else snprintf(beat,sizeof beat,"-");
 /* REVERB and PITCH: their parameter in percent where the others show their time (XZ manual pp.104, 106). */
 int has_pct=!has_time&&fx_has(f,XZ_SHELL_FX_F_PERCENT);
 if(has_time)snprintf(time,sizeof time,"%dms",(int)(f->time_ms>99999?99999:f->time_ms));
 /* Stock prints the same integer, held to -100..100 (ui_PLAYMODE_Set 0x1fcef4-0x1fd740, firmware 1.26). */
 else if(has_pct)snprintf(time,sizeof time,"%d%%",f->percent<-100?-100:f->percent>100?100:f->percent);
 else snprintf(time,sizeof time,"---ms");
 /* An effect without beats (REVERB, PITCH) reads its name and its percent. */
 int name_known=fx_has(f,XZ_SHELL_FX_F_NAME)&&f->name&&*f->name;
 int show_beat=has_beat||!name_known,show_time=has_time||has_pct||!name_known;
 has_time=has_time||has_pct;
 int tw=show_time?sh_text_width(c,time,SH_SMALL):0,bw=show_beat?sh_text_width(c,beat,SH_TEXT):0;
 /* The time gives way to the name: where both do not fit (a long name at a short beat and a long time), the
    name shows in full and the time is left out, rather than the name being cut to "...". */
 if(show_time&&name_known&&sh_text_width(c,f->name,SH_TEXT)>right-x-(show_beat?bw+10:0)-tw-8)show_time=0;
 int tail=(show_beat?bw+10:0)+(show_time?tw+8:0);
 int name_w=right-x-tail;
 int nx=x;
 if(name_known){sh_text_fit(c,x,vy,name_w,f->name,SH_TEXT,ink);nx+=sh_min(name_w,sh_text_width(c,f->name,SH_TEXT));}
 else{sh_text(c,x,vy,"---",SH_TEXT,dim);nx+=sh_text_width(c,"---",SH_TEXT);}
 nx+=10;
 if(show_beat){sh_text(c,nx,vy,beat,SH_TEXT,has_beat?ink:dim);nx+=bw+8;}
 if(show_time)sh_text(c,nx,ty,time,SH_SMALL,has_time?ink:dim);
}

/* ---- deck info column ----
   DECK tag (touch: active deck; the bar phase), the track's source, and the
   deck's live key. The key it plays now is the large one, in the traffic-light
   colour against the master deck, with its tuning in cents while it sits off
   the semitone: tempo with MASTER TEMPO off, key shift and KEY SYNC all move
   it, and matching keys by hand means reading exactly this. Under it the
   analysed key, once the playing key has left it. KEY SYNC takes the place of
   the KEY caption. Without the analysed key (an older runtime, no
   XZ_SHELL_F_KEY_ORIGINAL) the key and its key-shift step draw as before.
   The XZ has a pad bank for beat jumps and its QUANTIZE lamp sits in the deck
   strip (in the four-deck view, at the end of the source row), so neither
   takes a row here. */
enum { KEY_RIGHT=COL_W-6, Q_LAMP=15, TEMPO_PCT_GAP=2 };
/* The side mark in a four-deck lane tile: the unit box at x 30..61, clear of the number box with its USB
   stripe (..28) and of the beat dots (66..). Its size in the tile and the strip badge. */
enum { TILE_MARK_X=46, MARK_W=32, MARK_H=16, MARK_R=5, BADGE_MARK_W=28 };
static int same_key(const char *a, const char *b) {
 char x[8],y[8];
 a=sh_key_text(a,XZ_SHELL_KEY_CLASSIC,x,sizeof x);b=sh_key_text(b,XZ_SHELL_KEY_CLASSIC,y,sizeof y);
 return a&&b&&!strcmp(a,b);
}
static int render_key(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, const struct xz_shell_deck *d, int ly, int vinyl_col) {
 struct xz_shell_deck original;
 if(m->mods_settings_known&&!m->key_feedback){
  original=*d;
  if(sh_has(d,XZ_SHELL_F_KEY_ORIGINAL)&&d->key_original&&*d->key_original)original.key=d->key_original;
  original.key_cents=original.key_shift=original.key_synced=0;d=&original;
 }
 int y=ly+L->key_caption_y,ny=ly+L->key_name_y;
 char text[16],key[8],from[8];
 if(L->key_caption_y>=0){
  if(sh_has(d,XZ_SHELL_F_KEY_SYNC)&&d->key_synced)sh_chip(c,6,y+2,"KEY SYNC",SH_BLUE,SH_WHITE,0);
  else sh_text(c,6,y+5,(sh_has(d,XZ_SHELL_F_KEY_PROOF)&&d->key_proof<0)?"TRACK KEY":"KEY",SH_SMALL,SH_DIM);
 }
 if(!sh_has(d,XZ_SHELL_F_KEY)||!d->key||!*d->key){if(L->key_text)sh_text(c,6,ny,"--",SH_TEXT,0x5a5a5a);else sh_num(c,6,ny,"--",SH_NUM_MID,0x5a5a5a);return 0;}
 /* The master's own key is the reference, so plain. */
 int is_master=sh_has(d,XZ_SHELL_F_MASTER)&&d->master;
 uint32_t ink=is_master||(sh_has(d,XZ_SHELL_F_KEY_PROOF)&&d->key_proof<0)?SH_WHITE:sh_key_ink_cents(m,d->key,sh_has(d,XZ_SHELL_F_KEY_ORIGINAL)?d->key_cents:0,d->key_matches_master,SH_WHITE);
 const char *shown=sh_key_text(d->key,sh_key_display(u,m),key,sizeof key);
 int analysed=sh_has(d,XZ_SHELL_F_KEY_ORIGINAL);
 /* Right of the name: the tuning in cents, or (older runtime) the key-shift step. */
 int tail=0;
 if(analysed&&d->key_cents){
  int cents=d->key_cents<-50?-50:d->key_cents>50?50:d->key_cents;
  snprintf(text,sizeof text,"%+d\xc2\xa2",cents);
  tail=sh_text_width(c,text,SH_SMALL);
  sh_text(c,KEY_RIGHT-tail,ny,text,SH_SMALL,SH_WHITE);
 }else if(!analysed&&sh_has(d,XZ_SHELL_F_KEY_SHIFT)&&d->key_shift){
  int steps=d->key_shift<-99?99:d->key_shift>99?99:d->key_shift<0?-d->key_shift:d->key_shift;
  snprintf(text,sizeof text,"%d",steps);
  tail=sh_text_width(c,text,SH_SMALL)+9;
  sh_triangle(c,KEY_RIGHT-tail+3,ny+2,4,d->key_shift<0,SH_WHITE);
  sh_text(c,KEY_RIGHT-tail+9,ny,text,SH_SMALL,SH_WHITE);
 }
 int room=KEY_RIGHT-6-(tail?tail+4:0);
 if(L->key_text)sh_text_fit(c,6,ny,room,shown,SH_TEXT,ink);
 else if(sh_num_drawable(SH_NUM_KEY,shown)&&sh_num_width(SH_NUM_KEY,shown)<=room)sh_num(c,6,ny,shown,SH_NUM_KEY,ink);
 else sh_text_fit(c,6,ny+(sh_num_cap(SH_NUM_KEY)-SH_CAP_TEXT)/2,room,shown,SH_TEXT,ink);
 if(L->key_original_y>=0&&analysed&&d->key_original&&*d->key_original&&!same_key(d->key,d->key_original)){
  const char *orig=sh_key_text(d->key_original,sh_key_display(u,m),from,sizeof from);
  int right=KEY_RIGHT;
  if(vinyl_col){
   const char *vtag="VINYL";
   sh_text_right(c,KEY_RIGHT,ly+L->key_original_y,vtag,SH_SMALL,d->vinyl?SH_WHITE:SH_DIM);
   right-=sh_text_width(c,vtag,SH_SMALL)+4;
  }
  const char *cap=vinyl_col?"ORIG":"ORIGINAL";
  int w=sh_text_width(c,cap,SH_SMALL)+(vinyl_col?4:5);
  sh_text(c,6,ly+L->key_original_y,cap,SH_SMALL,SH_DIM);
  sh_text_fit(c,6+w,ly+L->key_original_y,sh_max(0,right-6-w),orig,SH_SMALL,SH_WHITE);
  return 1;
 }
 return 0;
}
static void render_stem_dots(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck, int vinyl);
static void render_column(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 const struct xz_shell_deck *d=&m->deck[deck];
 int ly=lane_y(L,m,deck),active=u->deck==deck;
 char text[32];
 xz_rect(c,0,ly,COL_W,L->lane_h,SH_CHROME);
 /* The deck tile takes the colour of the stick its track came from (USB COLORS); inactive, a stripe. In the
    four-deck look the colour marks the decks the two sides drive and a white border the shell's focus; four
    lanes add the side mark between the number and the beat dots. 2 DECKS shows the decks the sides drive,
    upper lane left and lower lane right, so it has no mark: there it could only ever be solid. */
 enum sh_side side=sh_side_of(m,deck);
 int filled=sh_four_view(m)?side==SH_SIDE_DRIVES:active;
 uint32_t accent=sh_deck_accent(u,d,SH_BLUE),tile=filled?accent:SH_RAIL,ink=sh_ink_on(tile);
 xz_rect(c,0,ly,COL_W,L->tag_h,tile);
 /* Four lanes: the number in its badge; the USB colour stripe moves to the badge's right. */
 if(L!=&two_deck||two_deck_box(L,deck)){number_box(c,0,ly,L->tag_h,deck,1,tile);if(!filled&&accent!=SH_BLUE)xz_rect(c,NUMBER_BOX_W+1,ly,4,L->tag_h,accent);}
 else if(!filled&&accent!=SH_BLUE)xz_rect(c,0,ly,4,L->tag_h,accent);
 snprintf(text,sizeof text,"DECK %d",deck+1);
 if(sh_four_view(m)){
  if(L==&two_deck&&!two_deck_box(L,deck)){snprintf(text,sizeof text,"%d",deck+1);sh_num(c,6,ly+1,text,SH_NUM_MID,ink);}
  if(L!=&two_deck)sh_side_mark(c,TILE_MARK_X,ly+L->tag_h/2,MARK_W,MARK_H,MARK_R,deck,side);
 }else sh_text(c,6+(!filled&&accent!=SH_BLUE?2:0),ly+L->tag_text_dy,text,SH_TEXT,ink);
 if(sh_has(d,XZ_SHELL_F_BAR_PHASE))for(int b=0;b<4;b++)
  xz_rect(c,COL_W-30+b*7,ly+L->phase_dy,5,4,d->bar_phase==b+1?ink:xz_blend(tile,ink,80));
 if(sh_four_view(m)&&active)xz_border(c,0,ly,COL_W,L->tag_h,SH_WHITE);
 xz_rect(c,0,ly+L->tag_h,COL_W,1,SH_BLACK);xz_rect(c,0,ly+L->key_rule_y,COL_W,1,SH_BLACK);
 /* source */
 const char *source=sh_has(d,XZ_SHELL_F_SOURCE)?
  (d->source==XZ_SHELL_SRC_USB1?"USB1":d->source==XZ_SHELL_SRC_USB2?"USB2":d->source==XZ_SHELL_SRC_LINK?"LINK":
   d->source==XZ_SHELL_SRC_COMPUTER?"PC":"NONE"):"---";
 uint32_t source_ink=sh_has(d,XZ_SHELL_F_SOURCE)&&d->source!=XZ_SHELL_SRC_NONE?SH_WHITE:SH_DIM;
 /* Where the strip has no room for QUANTIZE, its lamp ends the source row: red on, grey off. The beat
    value is one device setting, read on SHORTCUT and UTILITY. */
 int q_w=0;
 if(L->column_q&&sh_has(d,XZ_SHELL_F_QUANTIZE)&&sh_indicator_shown(u,XZ_SHELL_IND_QUANTIZE)){
  int y=ly+L->source_y+1,x=KEY_RIGHT-Q_LAMP;
  if(d->quantize_on)xz_rect(c,x,y,Q_LAMP,Q_LAMP,SH_RED);else xz_border(c,x,y,Q_LAMP,Q_LAMP,0x5a5a5a);
  sh_text_center(c,x+Q_LAMP/2+1,y+3,"Q",SH_SMALL,d->quantize_on?SH_WHITE:0x5a5a5a);
  q_w=Q_LAMP+4;
 }
 sh_usb_icon(c,7,ly+L->source_y+1,source_ink);
 sh_text_fit(c,24,ly+L->source_y,KEY_RIGHT-24-q_w,source,SH_TEXT,source_ink);
 int vinyl_col=sh_deck_count(m)==4&&deck>=2&&sh_has(d,XZ_SHELL_F_VINYL);
 if(L==&four_panel){render_key(L,u,m,c,d,ly,0);render_stem_dots(L,u,m,c,deck,vinyl_col);return;}
 if(!render_key(L,u,m,c,d,ly,vinyl_col)&&vinyl_col)
  sh_text(c,6,ly+L->key_original_y,d->vinyl?"VINYL ON":"VINYL OFF",SH_SMALL,d->vinyl?SH_WHITE:SH_DIM);
}

/* ---- scrolling lane ----
   Everything in a lane is placed by absolute track pixel, the same mapping the
   waveform samples by, so markers never slide against the audio. */
struct lane_view { int64_t head_px; struct sh_wave_axis axis; int ph_x; };
/* Rounded, not floored: a time lands on its nearest track pixel, the playhead included, so the
   picture is never up to a whole pixel late. */
static int64_t track_px(struct sh_wave_axis axis, int32_t ms) { return sh_axis_px(axis,ms); }
static int lane_x(const struct lane_view *v, int32_t ms) {
 int64_t x=v->ph_x+track_px(v->axis,ms)-v->head_px;
 return x<-4096?-4096:x>4096?4096:(int)x;
}
static int32_t lane_ms(const struct lane_view *v, int x) { return sh_axis_ms(v->axis,v->head_px+x-v->ph_x); }
/* Small lane captions sit over the waveform, so they carry a black backing. */
static void lane_caption(struct xz_canvas c, int x, int y, const char *text, uint32_t ink) {
 xz_rect(c,x-2,y-1,sh_text_width(c,text,SH_SMALL)+4,SH_CAP_SMALL+3,SH_BLACK);
 sh_text(c,x,y,text,SH_SMALL,ink);
}
static uint32_t cue_utf8_decode(const unsigned char *s, size_t step) {
 if(step==1)return s[0];
 if(step==2)return ((uint32_t)(s[0]&0x1fu)<<6)|(s[1]&0x3fu);
 if(step==3)return ((uint32_t)(s[0]&0x0fu)<<12)|((uint32_t)(s[1]&0x3fu)<<6)|(s[2]&0x3fu);
 return ((uint32_t)(s[0]&0x07u)<<18)|((uint32_t)(s[1]&0x3fu)<<12)|((uint32_t)(s[2]&0x3fu)<<6)|(s[3]&0x3fu);
}
static int cue_cp_skip(uint32_t cp) {
 return cp==0x00adu||cp==0xfeffu||(cp>=0x200bu&&cp<=0x200fu)||(cp>=0x202au&&cp<=0x202eu)||(cp>=0x2060u&&cp<=0x2064u);
}
static int cue_cp_space(uint32_t cp) {
 return cp<=0x20u||(cp>=0x7fu&&cp<=0xa0u)||cp==0x1680u||(cp>=0x2000u&&cp<=0x200au)||
  cp==0x2028u||cp==0x2029u||cp==0x202fu||cp==0x205fu||cp==0x3000u;
}
/* Fits a cue comment into max_w pixels in SH_SMALL, stripping invisible/BOM chars, collapsing controls/NBSP/spaces,
   normalizing common smart punctuation, and truncating cleanly at UTF-8 boundaries with "...".
   Returns the drawn pixel width, or 0 when empty or nothing fits. */
static int fit_cue_comment(struct xz_canvas c, const char *raw, size_t raw_cap, int max_w, char *out, size_t out_cap) {
 if(!raw||!raw_cap||max_w<=0||!out||out_cap<5)return 0;
 char clean[XZ_SHELL_CUE_COMMENT*2];
 size_t n=0;
 for(size_t i=0;i<raw_cap&&raw[i];){
  size_t step=xz_shell_cue_utf8_step((const unsigned char *)raw+i,raw_cap-i);
  if(!step)break;
  uint32_t cp=cue_utf8_decode((const unsigned char *)raw+i,step);
  i+=step;
  if(cue_cp_skip(cp))continue;
  if(cue_cp_space(cp)){
   if(n&&clean[n-1]!=' '&&n+1<sizeof clean)clean[n++]=' ';
   continue;
  }
  const char *rep=NULL;size_t rlen=0;
  if(cp==0x2018u||cp==0x2019u||cp==0x201au||cp==0x2032u){rep="'";rlen=1;}
  else if(cp==0x201cu||cp==0x201du||cp==0x201eu||cp==0x2033u){rep="\"";rlen=1;}
  else if((cp>=0x2010u&&cp<=0x2015u)||cp==0x2212u){rep="-";rlen=1;}
  else if(cp==0x2026u){rep="...";rlen=3;}
  if(rep){
   if(n+rlen>=sizeof clean)break;
   memcpy(clean+n,rep,rlen);n+=rlen;
  }else{
   if(n+step>=sizeof clean)break;
   memcpy(clean+n,raw+i-step,step);n+=step;
  }
 }
 while(n&&clean[n-1]==' ')n--;
 if(!n)return 0;
 if(n>=out_cap){
  size_t cut=0;
  while(cut<n){
   size_t step=xz_shell_cue_utf8_step((const unsigned char *)clean+cut,n-cut);
   if(!step||cut+step>=out_cap)break;
   cut+=step;
  }
  n=cut;
  while(n&&clean[n-1]==' ')n--;
  if(!n)return 0;
 }
 clean[n]=0;
 int full_w=sh_text_width(c,clean,SH_SMALL);
 if(full_w<=max_w){memcpy(out,clean,n+1);return full_w;}
 int dots_w=sh_text_width(c,"...",SH_SMALL),room=max_w-dots_w;
 if(room<=0)return 0;
 size_t used=0;
 for(size_t i=0;i<n;){
  size_t step=xz_shell_cue_utf8_step((const unsigned char *)clean+i,n-i);
  if(!step||used+step+4>out_cap)break;
  memcpy(out+used,clean+i,step);out[used+step]=0;
  if(sh_text_width(c,out,SH_SMALL)>room){out[used]=0;break;}
  used+=step;i+=step;
 }
 while(used&&(out[used-1]==' '||out[used-1]=='.'))used--;
 if(!used)return 0;
 memcpy(out+used,"...",4);
 return sh_text_width(c,out,SH_SMALL);
}
/* LOOP IN / OUT ADJUST (XZ manual pp.47-48), the same on all four decks: the edge the jog moves is a 3 px
   yellow column (the adjust colour of CLASSIC's DECK 3 / 4 lanes) and a yellow chip on the loop's side of it
   names the edge by its button as printed on the unit (IN, OUT) with the point's time. The chip flips to the
   other side where the loop is too short or the lane ends; an edge out of view pins the chip to that end of
   the lane with an arrow toward it. IN and OUT are the buttons' names, so no word needs a translation. */
static void render_loop_edit(struct xz_canvas c, const struct lane_view *v, const struct xz_shell_deck *d, int ly, int lh, int tick_h) {
 int out=d->loop_edit.endpoint!=0,ex=lane_x(v,d->loop_edit.ms);
 char t[32],clock[16],frac[8];
 fmt_time(clock,sizeof clock,d->loop_edit.ms,frac,sizeof frac);
 snprintf(t,sizeof t,"%s %s%s",out?"OUT":"IN",clock,frac);
 int lo=WAVE_X,hi=WAVE_X+WAVE_W,arrow=ex<lo?-1:ex>=hi?1:0;
 int tw=sh_text_width(c,t,SH_SMALL)+12+(arrow?8:0),th=SH_CAP_SMALL+7,by=ly+lh-tick_h-th-3,bx;
 if(!arrow){
  int x0=sh_max(lo,ex-1),x1=sh_min(hi,ex+2);
  if(x1>x0)xz_rect(c,x0,ly,x1-x0,lh,SH_ADJUST);
  bx=out?ex-4-tw:ex+4;
  if(bx<lo+2||bx+tw>hi-2)bx=out?ex+4:ex-4-tw;
  bx=sh_max(lo+2,sh_min(bx,hi-2-tw));
 }else bx=arrow<0?lo+2:hi-2-tw;
 xz_border(c,bx-1,by-1,tw+2,th+2,SH_BLACK);xz_rect(c,bx,by,tw,th,SH_ADJUST);
 if(arrow){
  int ax=arrow<0?bx+4:bx+tw-8,cy=by+th/2;
  for(int i=0;i<4;i++)xz_rect(c,arrow<0?ax+i:ax+3-i,cy-i,1,2*i+1,SH_BLACK);
 }
 sh_text(c,bx+6+(arrow<0?8:0),by+4,t,SH_SMALL,SH_BLACK);
}
static int fx_on_deck(const struct xz_shell_model *m, int deck) {
 const struct xz_shell_fx *f=&m->fx;
 if(!fx_on(f)||!fx_has(f,XZ_SHELL_FX_F_CHANNEL))return 0;
 return f->channel==XZ_SHELL_FX_CH_MASTER||(f->channel==XZ_SHELL_FX_CH_1&&deck==0)||(f->channel==XZ_SHELL_FX_CH_2&&deck==1)||
  (sh_deck_count(m)==4&&((f->channel==XZ_SHELL_FX_CH_3&&deck==2)||(f->channel==XZ_SHELL_FX_CH_4&&deck==3)));
}
static struct xz_shell_rect zoom_box_for(const struct xz_shell *u, const struct xz_shell_model *m);
static struct xz_shell_rect on_air_rect(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, int deck) {
 const struct xz_shell_deck *d=&m->deck[deck];
 if(!sh_has(d,XZ_SHELL_F_ON_AIR)||!d->on_air)return (struct xz_shell_rect){0,0,0,0};
 struct xz_shell_rect band=wave_band(L,u,m,deck);
 int w=sh_text_width(measure,"ON AIR",SH_SMALL)+12;
 struct xz_shell_rect r={WAVE_X+WAVE_W-w-4,band.y+3,w,16};
 if(deck==zoom_deck(m)){
  struct xz_shell_rect zb=zoom_box_for(u,m);
  if(r.x<zb.x+zb.w&&r.x+r.w>zb.x&&r.y<zb.y+zb.h&&r.y+r.h>zb.y)r.x=zb.x-w-4;
 }
 return r;
}
/* Where the track would be without the slip move, advanced like elapsed; -1 when not shown. */
static int32_t slip_now(const struct xz_shell_model *m, const struct xz_shell_deck *d) {
 if(!sh_has(d,XZ_SHELL_F_SLIP)||!d->slip||!sh_has(d,XZ_SHELL_F_SLIP_POSITION))return -1;
 int64_t e=d->slip_ms;
 if(d->slip_at_ms&&sh_has(d,XZ_SHELL_F_PLAYING)&&d->playing){
  uint32_t dt=m->clock_ms-d->slip_at_ms;
  if(dt<=0x7fffffffu){
   if(dt>XZ_SHELL_EXTRAPOLATE_MAX_MS)dt=XZ_SHELL_EXTRAPOLATE_MAX_MS;
   int64_t rate=10000+(sh_has(d,XZ_SHELL_F_TEMPO)?d->tempo_x100:0);
   e+=(int64_t)dt*(rate<0?0:rate)/10000;
  }
 }
 if(e<0)e=0;
 if(sh_has(d,XZ_SHELL_F_TOTAL)&&d->total_ms>0&&e>d->total_ms)e=d->total_ms;
 return (int32_t)e;
}
/* Looking ahead (shell_deck_extras.h): a blue frame round the lane and one chip beside the place under the finger, with
   the bars to it from the playhead and its time. The frame, the white line and the word tell it from the playing view. */
static void render_look(struct xz_canvas c, const struct lane_view *v, const struct xz_shell_deck *d, struct xz_shell_rect band, int tick_h, int32_t from, int32_t ms) {
 char t[48],clock[16],frac[8];int32_t beats=0;
 fmt_time(clock,sizeof clock,ms,frac,sizeof frac);
 if(sh_look_beats(d,from,ms,&beats)){
  uint32_t n=(uint32_t)(beats<0?-(int64_t)beats:beats);
  snprintf(t,sizeof t,"%s %u.%u BARS \xc2\xb7 %s",beats<0?"BACK":"AHEAD",(unsigned)(n/4u),(unsigned)(n%4u),clock);
 }else snprintf(t,sizeof t,"%s \xc2\xb7 %s",ms<from?"BACK":"AHEAD",clock);
 int now=lane_x(v,from);
 if(now>=band.x&&now<band.x+band.w)xz_rect(c,now,band.y,1,band.h,SH_PLAYHEAD);
 xz_rect(c,v->ph_x-1,band.y,3,band.h,SH_BLUE);xz_rect(c,v->ph_x,band.y,1,band.h,SH_WHITE);
 xz_border(c,band.x,band.y,band.w,band.h,SH_METER_DECK);
 int w=sh_text_width(c,t,SH_SMALL)+12;
 xz_rect(c,v->ph_x+5,band.y+tick_h+1,w,SH_CAP_SMALL+7,SH_BLUE);
 sh_text(c,v->ph_x+11,band.y+tick_h+5,t,SH_SMALL,SH_WHITE);
}
/* The hot cues' names, right of their letters (shell_deck_extras.h). keep: the readout beside the playhead, which a
   name never runs under. Drawn on the lane alone, so a name scrolls in and out at its edges. */
static int fit_cue_comment(struct xz_canvas c, const char *raw, size_t raw_cap, int max_w, char *out, size_t out_cap);
static void render_cue_names(struct xz_canvas lane, const struct lane_view *v, const struct xz_shell_deck *d, int y, int keep_x, int keep_w) {
 if(sh_has(d,XZ_SHELL_F_HOT_CUES))for(int i=0;i<XZ_SHELL_HOT_CUES;i++){
  const struct xz_shell_cue *q=&d->hot_cue[i];
  if(!q->set||!q->comment[0])continue;
  int x=lane_x(v,q->ms)-WAVE_X;
  if(x>=lane.width||x<-(SH_LABEL_DX+SH_LABEL_MAX+4))continue;
  int32_t next_ms=INT32_MAX;
  for(int j=0;j<XZ_SHELL_HOT_CUES;j++)if(d->hot_cue[j].set&&d->hot_cue[j].ms>q->ms&&d->hot_cue[j].ms<next_ms)next_ms=d->hot_cue[j].ms;
  if(sh_has(d,XZ_SHELL_F_MEMORY_CUES))for(int j=0;j<d->memory_count&&j<XZ_SHELL_MEMORY_CUES;j++)
   if(d->memory_cue[j].set&&d->memory_cue[j].ms>q->ms&&d->memory_cue[j].ms<next_ms)next_ms=d->memory_cue[j].ms;
  int64_t next=next_ms==INT32_MAX?INT_MAX:track_px(v->axis,next_ms)-track_px(v->axis,q->ms)+x;
  int room=sh_label_room(x,next>INT_MAX?INT_MAX:(int)next);
  char label[XZ_SHELL_CUE_COMMENT+4];
  int w=room?fit_cue_comment(lane,q->comment,sizeof q->comment,room,label,sizeof label):0;
  if(!w||sh_label_blocked(x,SH_LABEL_DX+w+4,keep_x,keep_w))continue;
  xz_rect(lane,x+12,y,w+5,12,SH_BLACK);
  sh_text(lane,x+SH_LABEL_DX,y+1,label,SH_SMALL,xz_blend(cue_color(q),SH_WHITE,150));
 }
}
static void render_lane(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 const struct xz_shell_deck *d=&m->deck[deck];
 struct xz_shell_rect band=wave_band(L,u,m,deck);
 int ly=band.y,lh=band.h,tick_h=L->tick_h;
 int title_h=wave_title_h(u,m),ruler_top=ly-title_h;
 char text[32];
 xz_rect(c,COL_W,lane_y(L,m,deck),c.width-COL_W,L->lane_h,SH_BLACK);
 /* The deck the Beat FX is applied to carries the FX red on its lane edge. */
 if(fx_on_deck(m,deck))xz_rect(c,COL_W,lane_y(L,m,deck),2,L->lane_h,SH_RED);
 int loaded=sh_has(d,XZ_SHELL_F_LOADED)&&d->loaded;
 int32_t elapsed=loaded?xz_shell_elapsed_now(m,deck):-1;
 int looking=sh_looking(u,m,deck),keep_x=0,keep_w=0; /* looking: the lane shows u->look.ms, not the playhead */
 struct lane_view v={0,sh_axis(zoom_pps[u->zoom<0?0:u->zoom>XZ_SHELL_ZOOM_MAX?XZ_SHELL_ZOOM_MAX:u->zoom],d),playhead_x(u)};
 if(loaded&&sh_has(d,XZ_SHELL_F_ELAPSED)){
  /* Every deck at its microsecond: DECK 3/4 come projected to the frame's instant too (ledger 1e). */
  {v.head_px=sh_axis_px_us(v.axis,looking?(int64_t)u->look.ms*1000:sh_elapsed_us(m,deck));}
  int32_t first=lane_ms(&v,WAVE_X),last=lane_ms(&v,WAVE_X+WAVE_W);
  first=first<INT32_MIN+50?INT32_MIN:first-50;last=last>INT32_MAX-50?INT32_MAX:last+50;
  struct xz_canvas lane=xz_sub(c,WAVE_X,ly,WAVE_W,lh);
  if(sh_has(d,XZ_SHELL_F_LOOP)&&d->loop.active&&d->loop.out_ms>d->loop.in_ms){
   int x0=sh_max(WAVE_X,lane_x(&v,d->loop.in_ms)),x1=sh_min(WAVE_X+WAVE_W,lane_x(&v,d->loop.out_ms));
   if(x1>x0)xz_rect(c,x0,ly,x1-x0,lh,xz_blend(SH_BLACK,SH_LOOP,48));
  }
  sh_deck_lane_axis(c,(struct xz_shell_rect){WAVE_X,ly,WAVE_W,lh},lh/2-L->edge,u,m,d,v.head_px-(v.ph_x-WAVE_X),v.axis);
  /* STEMS with no stem layer draws 3BAND, and says whether stems are still loading or absent.
     On decks 3 and 4 the stems can play before their waveform is ready: no "NO STEMS" once they are active. */
  if(sh_deck_wave_color(u,d)==XZ_SHELL_WAVE_STEMS&&!sh_stem_wave_ready(d)){
   int state=sh_has(d,XZ_SHELL_F_STEM_STATE)?d->stem_state:XZ_SHELL_STEMS_NONE;
   int loading=state==XZ_SHELL_STEMS_LOADING||live_note_level(d)==1;
   if(loading||!(deck>=2&&sh_has(d,XZ_SHELL_F_STEM_MUTE))){
    const char *hint=loading?"LOADING STEMS...":"NO STEMS";
    int hy=ly+lh-tick_h-SH_CAP_SMALL-6,right_x=WAVE_X+WAVE_W-6;
    if(deck==zoom_deck(m)){
     struct xz_shell_rect zb=zoom_box_for(u,m);
     if(hy+SH_CAP_SMALL+3>=zb.y&&hy-1<zb.y+zb.h)right_x=sh_min(right_x,zb.x-6);
    }
    struct xz_shell_rect oa=on_air_rect(L,u,m,deck);
    if(oa.w&&hy+SH_CAP_SMALL+3>=oa.y&&hy-1<oa.y+oa.h)right_x=sh_min(right_x,oa.x-6);
    lane_caption(c,right_x-sh_text_width(c,hint,SH_SMALL),hy,hint,SH_DIM);
   }
  }
  if(sh_has(d,XZ_SHELL_F_GRID)&&d->grid&&d->grid_count){
   uint32_t begin=sh_axis_lower(d->grid,d->grid_count,first);
   uint32_t end=d->grid_count;
   if((uint64_t)begin+256<end)end=begin+256;
   uint32_t b0=(d->grid[0].beat_in_bar>=1&&d->grid[0].beat_in_bar<=4)?d->grid[0].beat_in_bar:1u;
   uint32_t first_down=(5u-b0)%4u;
   for(uint32_t i=begin;i<end;i++){
    const struct xz_shell_beat *b=&d->grid[i];
    uint32_t bar=i>=first_down?1u+(i-first_down)/4u:0;
    if(b->ms<first)continue;
    if(b->ms>last)break;
    /* The beat ruler on both edges: beats white, each bar's downbeat taller and red, as the stock lane marks them. */
    int down=b->beat_in_bar==1,x=lane_x(&v,b->ms),h=down?tick_h:tick_h/2;
    if(x<WAVE_X||x>=WAVE_X+WAVE_W)continue;
    uint32_t ink=down?SH_RED:SH_WHITE;
    /* Continue the same beat coordinate behind the title; text is painted last. */
    if(title_h)xz_rect(c,x,ruler_top,1+down,title_h,xz_blend(SH_BLACK,ink,112));
    xz_rect(c,x,ly,1+down,h,ink);xz_rect(c,x,ly+lh-h,1+down,h,ink);
    if(b->beat_in_bar==1&&bar%4==0){snprintf(text,sizeof text,"%u",bar);lane_caption(lane,x-WAVE_X+3,lh-tick_h-2,text,SH_DIM);}
   }
  }
  if(sh_has(d,XZ_SHELL_F_MEMORY_CUES))for(int i=0;i<d->memory_count&&i<XZ_SHELL_MEMORY_CUES;i++){
   const struct xz_shell_cue *q=&d->memory_cue[i];
   if(!q->set||q->ms<first||q->ms>last)continue;
   int x=lane_x(&v,q->ms);uint32_t col=memory_cue_color(q);
   sh_triangle(lane,x-WAVE_X,0,5,1,col);
   xz_rect(lane,x-WAVE_X,0,1,tick_h+2,col);xz_rect(lane,x-WAVE_X,lh-tick_h-2,1,tick_h+2,col);
  }
  if(sh_has(d,XZ_SHELL_F_CUE_POINT)&&d->cue_ms>=first&&d->cue_ms<=last)
   sh_triangle(c,lane_x(&v,d->cue_ms),ly+lh-7,5,0,SH_LOOP);
  if(sh_has(d,XZ_SHELL_F_HOT_CUES))for(int i=0;i<XZ_SHELL_HOT_CUES;i++){
   const struct xz_shell_cue *q=&d->hot_cue[i];
   if(!q->set||q->ms<first||q->ms>last)continue;
   int x=lane_x(&v,q->ms);uint32_t fill=cue_color(q);
   xz_rect(c,x,ly,1,lh,xz_blend(SH_BLACK,fill,140));
   xz_rect(lane,x-WAVE_X,tick_h+1,12,12,fill);
   sh_text(lane,x-WAVE_X+3,tick_h+2,cue_letters[i],SH_SMALL,ink_on(fill));
  }
  if(sh_has(d,XZ_SHELL_F_LOOP)&&d->loop.active){
   int x0=lane_x(&v,d->loop.in_ms),x1=lane_x(&v,d->loop.out_ms);
   if(x0>=WAVE_X&&x0<WAVE_X+WAVE_W)xz_rect(c,x0,ly,1,lh,SH_LOOP);
   if(x1>=WAVE_X&&x1<WAVE_X+WAVE_W)xz_rect(c,x1,ly,1,lh,SH_LOOP);
   char beats[16];fmt_fraction(beats,sizeof beats,d->loop.beats_num,d->loop.beats_den);
   if(d->loop.beats_num>0)snprintf(text,sizeof text,"%s BEAT LOOP",beats);else snprintf(text,sizeof text,"LOOP");
   lane_caption(c,WAVE_X+6,ly+tick_h+3,text,SH_LOOP);
  }
  /* beat countdown to the next cue ahead of the playhead (up to 32 bars / 128 beats), in bars.beats */
  if(!looking&&sh_has(d,XZ_SHELL_F_GRID)&&d->grid&&d->grid_count){
   int32_t next=INT32_MAX;uint32_t next_color=SH_MEMORY;const char *next_comment=NULL;
   if(sh_has(d,XZ_SHELL_F_HOT_CUES))for(int i=0;i<XZ_SHELL_HOT_CUES;i++)if(d->hot_cue[i].set&&d->hot_cue[i].ms>elapsed&&d->hot_cue[i].ms<next){
    next=d->hot_cue[i].ms;next_color=cue_color(&d->hot_cue[i]);if(!next_color)next_color=SH_GREEN;
    next_comment=d->hot_cue[i].comment[0]?d->hot_cue[i].comment:NULL;
   }
   if(sh_has(d,XZ_SHELL_F_MEMORY_CUES))for(int i=0;i<d->memory_count&&i<XZ_SHELL_MEMORY_CUES;i++)if(d->memory_cue[i].set&&d->memory_cue[i].ms>elapsed){
    if(d->memory_cue[i].ms<next){
     next=d->memory_cue[i].ms;next_color=memory_cue_color(&d->memory_cue[i]);
     next_comment=d->memory_cue[i].comment[0]?d->memory_cue[i].comment:NULL;
    }else if(d->memory_cue[i].ms==next&&!next_comment&&d->memory_cue[i].comment[0]){
     next_comment=d->memory_cue[i].comment;
    }
   }
   if(sh_has(d,XZ_SHELL_F_CUE_POINT)&&d->cue_ms>elapsed&&d->cue_ms<next){next=d->cue_ms;next_color=SH_LOOP;next_comment=NULL;}
   if(next!=INT32_MAX){
    uint32_t a=sh_axis_lower(d->grid,d->grid_count,elapsed),b=sh_axis_lower(d->grid,d->grid_count,next);
    if(a<d->grid_count&&d->grid[a].ms==elapsed)a++;
    if(b<d->grid_count&&d->grid[b].ms==next)b++;
    unsigned beats=b>=a?b-a:129;
    if(beats<=128){
     snprintf(text,sizeof text,"%u.%u",beats/4,beats%4);
     int tw=sh_text_width(c,text,SH_SMALL),cx=v.ph_x+5,cy=ly+tick_h+3;
     xz_rect(c,cx-2,cy-1,tw+13,SH_CAP_SMALL+3,SH_BLACK);
     sh_triangle(c,cx+3,cy+3,4,1,next_color);
     sh_text(c,cx+9,cy,text,SH_SMALL,SH_WHITE);
     keep_x=v.ph_x-WAVE_X;keep_w=tw+18;
     if(next_comment){
      int lx=cx+tw+13,right_edge=WAVE_X+WAVE_W-4;
      struct xz_shell_rect oa=on_air_rect(L,u,m,deck);
      if(oa.w&&cy+SH_CAP_SMALL+3>=oa.y&&cy-1<oa.y+oa.h)right_edge=sh_min(right_edge,oa.x-4);
      if(deck==zoom_deck(m)){
       struct xz_shell_rect zb=zoom_box_for(u,m);
       if(cy+SH_CAP_SMALL+3>=zb.y&&cy-1<zb.y+zb.h)right_edge=sh_min(right_edge,zb.x-4);
      }
      int max_w=sh_min(160,right_edge-lx-4);
      char label[XZ_SHELL_CUE_COMMENT+4];
      int lw=fit_cue_comment(c,next_comment,XZ_SHELL_CUE_COMMENT,max_w,label,sizeof label);
      if(lw>0){
       xz_rect(c,lx-2,cy-1,lw+6,SH_CAP_SMALL+3,SH_BLACK);
       xz_rect(c,lx-1,cy+1,1,SH_CAP_SMALL-1,xz_blend(SH_BLACK,next_color,180));
       sh_text(c,lx+2,cy,label,SH_SMALL,SH_WHITE);
       keep_w+=lw+6;
      }
     }
    }
   }
  }
  if(looking){keep_x=v.ph_x-WAVE_X-2;keep_w=230;}
  render_cue_names(lane,&v,d,tick_h+1,keep_x,keep_w);
  /* The slip ghost: a dashed amber line where the track will land when SLIP lets go. */
  int32_t ghost=slip_now(m,d);
  if(ghost>=0){
   int gx=lane_x(&v,ghost);
   if(gx>=WAVE_X&&gx<WAVE_X+WAVE_W){
    for(int y=ly;y<ly+lh;y+=6)xz_rect(c,gx,y,1,3,SH_KEY_AMBER);
    lane_caption(c,sh_min(gx+4,WAVE_X+WAVE_W-34),ly+lh/2-6,"SLIP",SH_KEY_AMBER);
   }
  }
  if(sh_has(d,XZ_SHELL_F_LOOP_EDIT))render_loop_edit(c,&v,d,ly,lh,tick_h);
 }else if(sh_has(d,XZ_SHELL_F_LOADED)&&!d->loaded)
  sh_text_center(c,WAVE_X+WAVE_W/2,ly+lh/2-7,"Not Loaded.",SH_TEXT,0x5a5a5a);
 if(looking)render_look(c,&v,d,band,tick_h,elapsed,u->look.ms);
 else xz_rect(c,v.ph_x,ruler_top,1,lh+title_h,SH_PLAYHEAD);
 /* The phase meter: right of the playhead in the title's band. A lane without a title has it left of the playhead on the
    beat ruler, over what has been played, so it never hides the mark of a cue still to come (the ruler along the
    lane's foot stays). */
 if(!looking&&!alert_on(d)){
  struct sh_phase phase=sh_phase_read(m,deck);
  sh_meter_draw(c,title_h?sh_meter_rect(v.ph_x+10,ruler_top+2):sh_meter_rect(v.ph_x-10-SH_METER_FULL_W,ruler_top),&phase);
 }
 /* Whole track in RAM with no waveform (USB out): one calm card across the lane, in the alert's place. */
 if(!alert_on(d)&&ram_card_on(d)){
  int h=xz_ram_notice_height(lh,tick_h);
  xz_ram_notice_draw(c,WAVE_X,ly+(lh-h)/2,WAVE_W,h);
 }
 /* ON AIR: the channel is live on the master (XZ manual p.70), red on the lane's top right (shifted left of ZOOM/GRID when needed). */
 {
  struct xz_shell_rect oa=on_air_rect(L,u,m,deck);
  if(oa.w){
   xz_rect(c,oa.x,oa.y,oa.w,oa.h,SH_RED);
   sh_text(c,oa.x+6,oa.y+3,"ON AIR",SH_SMALL,SH_WHITE);
  }
 }
 if(title_h){
  const char *title=sh_has(d,XZ_SHELL_F_TITLE)&&d->title?d->title:"---";
  int title_x=WAVE_X+6,title_right=v.ph_x-10;
  sh_text_fit(c,title_x,ruler_top+2,sh_max(0,title_right-title_x),title,L->title_h?SH_SMALL:SH_TEXT,SH_WHITE);
 }
 if(alert_on(d))render_alert(L,m,c,d,deck);
 int grid=grid_edit_shown(u,m,deck);
 if(grid)render_grid_buttons(L,u,m,c,deck);
 if(L!=&four_panel&&!alert_on(d)&&(!grid||!L->grid_in_stem_row))render_stem_row(u,m,c,deck);
}
/* ---- persistent deck conditions and GRID mode buttons ---- */
static int ram_card_on(const struct xz_shell_deck *d) {
 return sh_has(d,XZ_SHELL_F_RAM_ONLY)&&d->ram_only&&sh_has(d,XZ_SHELL_F_LOADED)&&d->loaded&&
  !(sh_has(d,XZ_SHELL_F_WAVE)&&d->wave.columns&&d->wave.count);
}
static int alert_on(const struct xz_shell_deck *d) {
 return sh_has(d,XZ_SHELL_F_ALERT)&&d->alert.kind>XZ_SHELL_ALERT_NONE&&d->alert.kind<=XZ_SHELL_ALERT_DEVICE_ERROR;
}
static void render_alert(const struct play_layout *L, const struct xz_shell_model *m, struct xz_canvas c, const struct xz_shell_deck *d, int deck) {
 static const char *const title[]={"","EMERGENCY LOOP","CANNOT READ THE TRACK","UNSUPPORTED FILE","DEVICE ERROR"};
 static const char *const line[]={"","THE DECK LOOPS UNTIL YOU LOAD A TRACK","THE MEDIUM DID NOT ANSWER","THIS FILE CANNOT PLAY HERE",""};
 int ly=lane_y(L,m,deck),y=ly+(L->lane_h-L->alert_h)/2;
 struct xz_shell_rect b=xz_shell_play_rect(m,XZ_SHELL_R_ALERT_BUTTON,deck);
 xz_rect(c,WAVE_X,y,WAVE_W,L->alert_h,0x5a0c0c);
 xz_rect(c,WAVE_X,y,4,L->alert_h,SH_RED);
 int x=WAVE_X+14,room=b.x-x-10;
 char head[64];
 if(d->alert.text)snprintf(head,sizeof head,"%s",d->alert.code?d->alert.code:title[d->alert.kind]);
 else snprintf(head,sizeof head,"%s%s%s",title[d->alert.kind],d->alert.code?" \xc2\xb7 ":"",d->alert.code?d->alert.code:"");
 sh_text_fit(c,x,y+8,room,head,SH_TEXT,SH_WHITE);
 sh_text_fit(c,x,y+30,room,d->alert.text?d->alert.text:line[d->alert.kind],SH_SMALL,0xffc8b4);
 xz_rect(c,b.x,b.y,b.w,b.h,SH_WHITE);
 sh_text_center(c,b.x+b.w/2,b.y+(b.h-SH_CAP_TEXT)/2,"CHOOSE TRACK",SH_TEXT,0x5a0c0c);
}
static int grid_edit_shown(const struct xz_shell *u, const struct xz_shell_model *m, int deck) {
 const struct xz_shell_deck *d=&m->deck[deck];
 uint32_t caps=sh_deck_caps(m,deck);
 return u->grid_mode&&sh_play_active_deck(u,m)==deck&&(caps&XZ_SHELL_CAP_GRID_EDIT)&&(caps&XZ_SHELL_CAP_GRID)
  &&sh_has(d,XZ_SHELL_F_LOADED)&&d->loaded&&!alert_on(d);
}
/* A GRID button's touch target, clamped inside the waveform band in 2-deck view so it never overlaps a stem row or title. */
static struct xz_shell_rect grid_button(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, int deck, int i) {
 struct xz_shell_rect r=xz_shell_play_rect(m,(enum xz_shell_play_region)(XZ_SHELL_R_GRID_RESET+i),deck),row=xz_shell_stem_row(m,deck);
 if(L->grid_in_stem_row){
  if(row.h&&row.y==lane_y(L,m,deck))r.y+=row.h;
  return r;
 }
 struct xz_shell_rect band=wave_band(L,u,m,deck);
 if(r.y<band.y)r.y=band.y;
 if(band.h>=r.h&&r.y+r.h>band.y+band.h)r.y=band.y+band.h-r.h;
 else if(r.y+r.h>lane_y(L,m,deck)+L->lane_h)r.y=lane_y(L,m,deck)+L->lane_h-r.h;
 return r;
}
static void render_grid_buttons(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 static const char *const label[3]={"RESET","SNAP","SHIFT"};
 for(int i=0;i<3;i++){
  struct xz_shell_rect r=grid_button(L,u,m,deck,i);
  r.y+=r.h-L->grid_h;r.h=L->grid_h;
  xz_rect(c,r.x,r.y,r.w,r.h,0x1c1c1c);
  xz_border(c,r.x,r.y,r.w,r.h,SH_BLUE);
  sh_text_center(c,r.x+r.w/2,r.y+(r.h-SH_CAP_SMALL)/2,label[i],SH_SMALL,SH_WHITE);
 }
}
/* The ZOOM/GRID box sits at the foot of the lowest deck's waveform, above a stem row's 44 px target there. */
static struct xz_shell_rect zoom_box_for(const struct xz_shell *u, const struct xz_shell_model *m) {
 const struct play_layout *L=layout_of(m);
 int zdeck=zoom_deck(m);
 struct xz_shell_rect r=xz_shell_play_rect(m,XZ_SHELL_R_ZOOM,0),row=xz_shell_stem_row(m,zdeck);
 if(L->grid_in_stem_row&&u&&grid_edit_shown(u,m,zdeck))row.h=0;
 if(row.h&&!alert_on(&m->deck[zdeck]))r.y-=stem_buttons(m,zdeck)?sh_max(row.h,HIT_H):row.h;
 return r;
}
static void render_zoom(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c) {
 struct xz_shell_rect r=zoom_box_for(u,m);
 int grid=(sh_deck_caps(m,sh_play_active_deck(u,m))&XZ_SHELL_CAP_GRID)!=0;
 int zw=sh_text_width(c,"ZOOM",SH_SMALL)+8,gw=sh_text_width(c,"GRID",SH_SMALL)+8;
 int x=grid?r.x:r.x+r.w-zw;
 xz_rect(c,r.x,r.y,r.w,r.h,SH_BLACK);
 if(!u->grid_mode||!grid)xz_border(c,x,r.y,zw,r.h,SH_BLUE);
 sh_text(c,x+4,r.y+3,"ZOOM",SH_SMALL,!u->grid_mode||!grid?SH_WHITE:SH_DIM);
 if(grid){
  int gx=r.x+r.w-gw;
  if(u->grid_mode)xz_border(c,gx,r.y,gw,r.h,SH_BLUE);
  sh_text(c,gx+4,r.y+3,"GRID",SH_SMALL,u->grid_mode?SH_WHITE:SH_DIM);
 }
}

/* ---- bottom deck strip ---- */
void sh_play_prepare(void) { sh_wave_prepare(); }
static void render_overview(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, const struct xz_shell_deck *d, int deck, int32_t elapsed) {
 struct xz_shell_rect ov=xz_shell_play_rect(m,XZ_SHELL_R_OVERVIEW,deck);
 int chip_y=L->strip.y+L->strip.chip_dy;
 int loaded=sh_has(d,XZ_SHELL_F_LOADED)&&d->loaded;
 int timed=loaded&&sh_has(d,XZ_SHELL_F_ELAPSED)&&sh_has(d,XZ_SHELL_F_TOTAL)&&d->total_ms>0;
 int tm_known;enum xz_shell_time_mode mode=time_mode_of(m,d,&tm_known);
 int ph=timed?overview_x(ov,elapsed,d->total_ms):-1;
 if(timed&&deck<2){int64_t us=sh_elapsed_us_pos(m,deck);ph=ov.x+(int)(us*(ov.w-1)/((int64_t)d->total_ms*1000));}
 char text[16];
 int phrase_h=sh_phrase_h(d); /* the phrase bar's rows at the overview's foot (shell_phrase.h), 0 without one */
 sh_deck_overview_box(c,(struct xz_shell_rect){ov.x,ov.y,ov.w,ov.h-phrase_h},1,0,u,m,deck,loaded,ph);
 if(phrase_h)sh_phrase_bar(c,(struct xz_shell_rect){ov.x,ov.y+ov.h-phrase_h,ov.w,phrase_h},d);
 /* marker row above: hot cue letter chips and memory cue marks */
 if(timed&&sh_has(d,XZ_SHELL_F_MEMORY_CUES))for(int i=0;i<d->memory_count&&i<XZ_SHELL_MEMORY_CUES;i++){
  const struct xz_shell_cue *q=&d->memory_cue[i];
  if(q->set)sh_triangle(c,overview_x(ov,q->ms,d->total_ms),chip_y+7,4,1,memory_cue_color(q));
 }
 if(timed&&sh_has(d,XZ_SHELL_F_HOT_CUES))for(int i=0;i<XZ_SHELL_HOT_CUES;i++){
  const struct xz_shell_cue *q=&d->hot_cue[i];
  if(!q->set)continue;
  int x=overview_x(ov,q->ms,d->total_ms)-6;uint32_t fill=cue_color(q);
  if(x<ov.x)x=ov.x;if(x>ov.x+ov.w-12)x=ov.x+ov.w-12;
  xz_rect(c,x,chip_y,12,12,fill);
  sh_text(c,x+3,chip_y+1,cue_letters[i],SH_SMALL,ink_on(fill));
 }
 /* playing address bar and position */
 int bar_y=ov.y+ov.h+1;
 if(timed){
  /* The end warning (XZ manual p.71): slow flash in the last 30 seconds, fast in the last 15, in either time mode. */
  int32_t left_ms=d->total_ms-elapsed;
  int flash=left_ms<30000&&((m->clock_ms/(left_ms<15000?125u:250u))&1);
  uint32_t left=mode==XZ_SHELL_TIME_REMAIN?SH_RED:SH_WHITE,right=mode==XZ_SHELL_TIME_REMAIN?SH_WHITE:SH_RAIL;
  if(flash)left=right=SH_RED;
  xz_rect(c,ov.x,bar_y,ph-ov.x,3,left);xz_rect(c,ph,bar_y,ov.x+ov.w-ph,3,right);
  xz_rect(c,ph,ov.y,1,ov.h,SH_PLAYHEAD);
  int32_t ghost=slip_now(m,d);
  if(ghost>=0)xz_rect(c,overview_x(ov,ghost,d->total_ms),ov.y,1,ov.h,SH_KEY_AMBER);
 }else xz_rect(c,ov.x,bar_y,ov.w,3,SH_RAIL);
 /* NEEDLE LOCK holds while the deck plays: the overview says so where a finger would search. A touch it refused
    lights this mark for the notice's time instead of a sentence over the lanes (shell_draw.c). */
 if(timed&&sh_needle_locked(m,d)){
  const char *said=sh_notice_live(u,m);
  int lit=u&&u->notice_deck==deck&&said&&!strcmp(said,SH_NEEDLE_NOTICE);
  int w=sh_text_width(c,"NEEDLE LOCK",SH_SMALL)+10;
  xz_rect(c,ov.x+ov.w-w-2,ov.y+2,w,14,lit?SH_KEY_AMBER:0x2a2a2a);
  sh_text(c,ov.x+ov.w-w+3,ov.y+4,"NEEDLE LOCK",SH_SMALL,lit?SH_BLACK:SH_DIM);
 }
 /* Looking ahead: the place under the finger. */
 if(timed&&sh_looking(u,m,deck)){
  int lx=overview_x(ov,u->look.ms,d->total_ms);
  xz_rect(c,sh_max(ov.x,lx-1),ov.y,3,ov.h,SH_BLUE);xz_rect(c,lx,ov.y,1,ov.h,SH_WHITE);
 }
 /* minute scale */
 if(!L->strip.scale)return;
 int scale_y=bar_y+5;
 if(timed){
  int step=1;
  while((int64_t)60000*step*(ov.w-1)/d->total_ms<44&&step<512)step*=2;
  int32_t tick_step=step>=64?(int32_t)step*30000:30000;
  for(int32_t t=0;t<=d->total_ms;t+=tick_step){
   int32_t at=mode==XZ_SHELL_TIME_REMAIN?d->total_ms-t:t;
   int x=overview_x(ov,at,d->total_ms),minute=(t/60000);
   int label=t%60000==0&&minute>0&&minute%step==0;
   xz_rect(c,x,scale_y,1,label?5:3,SH_DIM);
   if(label){
    snprintf(text,sizeof text,mode==XZ_SHELL_TIME_REMAIN?"-%d:00":"%d:00",minute);
    int w=sh_text_width(c,text,SH_SMALL);
    if(x-w/2>=ov.x&&x+w/2<=ov.x+ov.w)sh_text(c,x-w/2,scale_y+6,text,SH_SMALL,SH_DIM);
   }
  }
  if(sh_has(d,XZ_SHELL_F_CUE_POINT))sh_triangle(c,overview_x(ov,d->cue_ms,d->total_ms),scale_y+7,5,0,SH_LOOP);
 }else xz_rect(c,ov.x,scale_y,ov.w,1,SH_RAIL);
}
static void render_artwork(struct xz_canvas c, const struct xz_shell_deck *d, int x, int y, int side) {
 sh_blit_rgb565_scaled(c,d->artwork,d->artwork_side,x,y,side,side);
}
static void render_strip(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 const struct strip_layout *S=&L->strip;
 const struct xz_shell_deck *d=&m->deck[deck];
 struct xz_shell_rect s=xz_shell_play_rect(m,XZ_SHELL_R_STRIP,deck);
 int sx=s.x+S->pad,right=s.x+s.w-S->pad,num_y=s.y+S->num_y;
 int loaded_known=sh_has(d,XZ_SHELL_F_LOADED),loaded=loaded_known&&d->loaded;
 int32_t elapsed=loaded?xz_shell_elapsed_now(m,deck):-1;
 char text[48],frac[16];
 xz_rect(c,s.x,s.y,s.w,s.h,SH_CHROME);
 /* title row */
 enum sh_side side=sh_side_of(m,deck);
 uint32_t accent=sh_deck_accent(u,d,SH_BLUE),tile=(sh_four_view(m)?side==SH_SIDE_DRIVES:u->deck==deck)?accent:SH_RAIL;
 int badge_w=S->badge_w;
 int badge_h=sh_four_view(m)?22:S->badge_h;
 int by0=s.y+S->badge_y,ty=s.y+S->title_y;
 xz_rect(c,sx,by0,badge_w,badge_h,tile);
 if(L!=&two_deck){
  /* The lane tag's number and side mark (the unit box at seg+2..seg+29, clear of the USB stripe and the
     focus border). */
  int seg=sx+NUMBER_BOX_W+1;
  number_box(c,sx,by0,badge_h,deck,1,tile);
  if(tile!=accent&&accent!=SH_BLUE)xz_rect(c,seg,by0,3,badge_h,accent);
  sh_side_mark(c,seg+16,by0+badge_h/2,BADGE_MARK_W,MARK_H,MARK_R,deck,side);
  if(u->deck==deck)xz_border(c,sx,by0,badge_w,badge_h,SH_WHITE);
 }else{
  if(tile!=accent&&accent!=SH_BLUE)xz_rect(c,two_deck_box(L,deck)?sx+NUMBER_BOX_W+1:sx,by0,3,badge_h,accent);
  if(sh_four_view(m)){
   snprintf(text,sizeof text,"%d",deck+1);
   if(two_deck_box(L,deck))number_box(c,sx,by0,badge_h,deck,1,tile);
   else sh_num(c,sx+(badge_w-sh_num_width(SH_NUM_MID,text))/2,by0+1,text,SH_NUM_MID,sh_ink_on(tile));
   if(u->deck==deck)xz_border(c,sx,by0,badge_w,badge_h,SH_WHITE);
  }else{snprintf(text,sizeof text,"DECK %d",deck+1);sh_text(c,sx+5,by0+3,text,SH_SMALL,sh_ink_on(tile));}
 }
 int tx=sx+badge_w+8;
 enum sh_face title_face=L!=&two_deck?SH_SMALL:SH_TEXT;
 if(loaded_known&&!loaded)sh_text(c,tx,ty,"Not Loaded.",title_face,SH_RED);
 else if(loaded){
  if(S->artwork&&sh_has(d,XZ_SHELL_F_ARTWORK)&&d->artwork&&d->artwork_side>0){render_artwork(c,d,tx,by0,20);tx+=26;}
  else if(S->artwork){sh_note(c,tx,by0+2,SH_WHITE);tx+=16;}
  int artist=S->artist_y>=0&&sh_has(d,XZ_SHELL_F_ARTIST)&&d->artist&&*d->artist;
  if(artist)ty=s.y+S->title_artist_y;
  if(sh_has(d,XZ_SHELL_F_TITLE)&&d->title)sh_text_fit(c,tx,ty,right-tx-22,d->title,title_face,SH_WHITE);
  else sh_text(c,tx,ty,"---",title_face,SH_DIM);
  if(artist)sh_text_fit(c,tx,s.y+S->artist_y,right-tx-22,d->artist,SH_SMALL,SH_DIM);
 }else sh_text(c,tx,ty,"---",title_face,SH_DIM);
 if(loaded&&sh_has(d,XZ_SHELL_F_PLAYING)){
  if(d->playing)sh_triangle(c,right-6,by0+3,7,0,SH_WHITE);
  else{xz_rect(c,right-11,by0+3,3,12,SH_DIM);xz_rect(c,right-5,by0+3,3,12,SH_DIM);}
 }
 xz_rect(c,s.x,s.y+S->rule_y,s.w,1,SH_BLACK);
 /* TRACK */
 if(S->track){
  sh_text(c,sx,num_y,"TRACK",SH_SMALL,SH_DIM);
  if(loaded&&sh_has(d,XZ_SHELL_F_TRACK_NO)){snprintf(text,sizeof text,"%02d",d->track_no%1000);sh_num(c,sx,num_y+13,text,SH_NUM_MID,SH_WHITE);}
  else sh_num(c,sx,num_y+13,"--",SH_NUM_MID,SH_DIM);
 }
 /* time */
 int tm_known;enum xz_shell_time_mode mode=time_mode_of(m,d,&tm_known);
 int cx=sx+S->time_dx;
 uint32_t mode_ink=sh_writable(m,XZ_SHELL_SET_TIME_MODE)?SH_WHITE:0x8c8c8c;
 sh_text(c,cx,num_y,"REMAIN",SH_SMALL,tm_known&&mode==XZ_SHELL_TIME_REMAIN?mode_ink:0x5a5a5a);
 int sep=cx+sh_text_width(c,"REMAIN",SH_SMALL)+4;
 sh_text(c,sep,num_y,"/",SH_SMALL,0x5a5a5a);
 sh_text(c,sep+8,num_y,"TIME",SH_SMALL,tm_known&&mode==XZ_SHELL_TIME_ELAPSED?mode_ink:0x5a5a5a);
 /* QUANTIZE and its beat value between the time and tempo captions, where the stock screen has them
   (XZ manual pp.71-72, elements 24-25): red on, grey off. */
 if(S->quantize_right&&sh_has(d,XZ_SHELL_F_QUANTIZE)&&sh_indicator_shown(u,XZ_SHELL_IND_QUANTIZE)){
  char beat[12];
  if(d->quantize_num<=0||d->quantize_den<=0)snprintf(beat,sizeof beat,"?");
  else fmt_fraction(beat,sizeof beat,d->quantize_num>99?99:d->quantize_num,d->quantize_den>99?99:d->quantize_den);
  uint32_t q_ink=d->quantize_on?SH_RED:0x5a5a5a;
  int bw=sh_text_width(c,beat,SH_SMALL),qx=sx+S->quantize_right-bw-4-sh_text_width(c,"QUANTIZE",SH_SMALL);
  sh_text(c,qx,num_y,"QUANTIZE",SH_SMALL,q_ink);
  sh_text(c,sx+S->quantize_right-bw,num_y,beat,SH_SMALL,q_ink);
 }
 int have_total=loaded&&sh_has(d,XZ_SHELL_F_TOTAL);
 int32_t shown=-1;
 if(loaded_known&&!loaded)shown=0;
 else if(mode==XZ_SHELL_TIME_REMAIN&&sh_has(d,XZ_SHELL_F_ELAPSED)&&have_total)shown=((int64_t)d->total_ms-elapsed>INT32_MAX?INT32_MAX:d->total_ms-elapsed);
 else if(mode==XZ_SHELL_TIME_ELAPSED&&sh_has(d,XZ_SHELL_F_ELAPSED))shown=elapsed;
 int time_known=(loaded_known&&!loaded)||(loaded&&sh_has(d,XZ_SHELL_F_ELAPSED)&&(mode==XZ_SHELL_TIME_ELAPSED||have_total));
 if(time_known)fmt_time(text,sizeof text,shown,frac,sizeof frac);
 else{snprintf(text,sizeof text,"--:--");snprintf(frac,sizeof frac,".---");}
 uint32_t time_ink=time_known?SH_WHITE:SH_DIM;
 enum sh_num_face time_face=(enum sh_num_face)S->time_face;
 sh_num(c,cx,num_y+S->time_value_dy,text,time_face,time_ink);
 if(S->time_frac)sh_num(c,cx+sh_num_width(time_face,text)+2,num_y+20,frac,SH_NUM_MID,time_ink);
 /* tempo */
 int px=sx+S->tempo_dx,tempo_y=s.y+S->tempo_dy,value_y=tempo_y+S->tempo_value_dy;
 sh_text(c,px,tempo_y,"TEMPO",SH_SMALL,SH_WHITE);
 int rx=px+sh_text_width(c,"TEMPO",SH_SMALL)+6;
 if(sh_has(d,XZ_SHELL_F_TEMPO_RANGE)){
  if(d->tempo_range>=100)snprintf(text,sizeof text,"WIDE");else snprintf(text,sizeof text,"\xb1%d",d->tempo_range);
  int w=sh_text_width(c,text,SH_SMALL)+10;
  xz_rect(c,rx,tempo_y-2,w,13,SH_RED);sh_text(c,rx+5,tempo_y,text,SH_SMALL,SH_WHITE);
 }else{xz_border(c,rx,tempo_y-2,30,13,0x5a5a5a);sh_text(c,rx+5,tempo_y,"\xb1--",SH_SMALL,SH_DIM);}
 /* The value in the unit's own steps (ui/tempo_text.h): at most six glyphs, "+16.00" or "-100.0", then the %.
    The strip layouts leave that widest value 4 px or more clear of the BPM box (two decks) and of the MT and
    SYNC chips (four decks); test_tempo_fit.c holds them to it. */
 uint32_t tempo_ink=sh_has(d,XZ_SHELL_F_TEMPO)?SH_WHITE:SH_DIM;
 if(sh_has(d,XZ_SHELL_F_TEMPO))xz_tempo_text(text,sizeof text,d->tempo_x100,sh_has(d,XZ_SHELL_F_TEMPO_RANGE),d->tempo_range);
 else snprintf(text,sizeof text,"--.--");
 sh_num(c,px,value_y,text,SH_NUM_MID,tempo_ink);
 sh_text(c,px+sh_num_width(SH_NUM_MID,text)+TEMPO_PCT_GAP,value_y+11,"%",SH_SMALL,tempo_ink);
 int mx=sx+S->lamps_dx,my=s.y+S->lamps_dy;
 /* While KEY SYNC holds the key, MASTER TEMPO blinks on the model clock, half a second lit, half dark. */
 int key_sync=sh_has(d,XZ_SHELL_F_KEY_SYNC)&&d->key_synced;
 if(sh_has(d,XZ_SHELL_F_MASTER_TEMPO)||key_sync){
  int lit=key_sync?sh_key_sync_lit(m->clock_ms):d->master_tempo;
  uint32_t ink=lit?SH_RED:0x5a5a5a;
  mx+=sh_chip(c,mx,my,"MT",ink,ink,0)+4;
 }
 if(sh_has(d,XZ_SHELL_F_SYNC)&&d->sync){
  if(sh_has(d,XZ_SHELL_F_SYNC_STATUS)){
   if(d->sync_status!=XZ_SHELL_SYNC_MASTER){
    const char *label=xz_shell_sync_label(d->sync_status,d->sync_master_deck);
    int limited=d->sync_status==XZ_SHELL_SYNC_RATE_LIMIT||d->sync_status==XZ_SHELL_SYNC_EXTERNAL_MASTER||d->sync_status==XZ_SHELL_SYNC_NO_BPM;
    if(L==&two_deck&&mx+sh_text_width(c,label,SH_SMALL)+10>sx+S->bpm_dx-2&&d->sync_status==XZ_SHELL_SYNC_EXTERNAL_MASTER)label="EXT";
    sh_chip(c,mx,my,label,limited?SH_LOOP:SH_BLUE,SH_WHITE,0);
   }
  }else sh_chip(c,mx,my,"SYNC",SH_BLUE,SH_WHITE,0);
 }
 /* What the deck's buttons are set to (shell_deck_extras.h): boxed chips under the time where the strip is wide, one
    line of words under the title in a quarter strip. */
 {
  struct sh_status status[SH_CHIPS];int brief=S->artist_y<0,n=sh_deck_status(m,deck,brief,status);
  if(brief)sh_status_draw(c,sx+badge_w+8,right-16,s.y+13,0,status,n);
  else sh_status_draw(c,sx,sx+S->lamps_dx-6,s.y+STATUS_DY,1,status,n);
 }
 /* BPM box */
 int bx=sx+S->bpm_dx,bw=right-bx,by=s.y+S->bpm_dy,bh=S->bpm_h;
 int master=sh_has(d,XZ_SHELL_F_MASTER)&&d->master;
 xz_border(c,bx,by,bw,bh,master?SH_RED:SH_WHITE);
 sh_text(c,bx+5,by+3,"BPM",SH_SMALL,SH_WHITE);
 if(master){
  const char *label=d->master_scope==12u?"3/4 MASTER":"MASTER";
  int w=sh_text_width(c,label,SH_SMALL)+8;
  xz_rect(c,bx+bw-1-w,by+1,w,12,SH_RED);sh_text(c,bx+bw-1-w+4,by+3,label,SH_SMALL,SH_WHITE);
 }
 if(loaded&&sh_has(d,XZ_SHELL_F_BPM)){
  int32_t b=d->bpm_x100<0?0:d->bpm_x100>99999?99999:d->bpm_x100;
  snprintf(text,sizeof text,"%d",(int)(b/100));snprintf(frac,sizeof frac,".%d",(int)((b/10)%10));
  uint32_t ink=master?SH_RED:SH_WHITE;
  int fw=sh_num_width(SH_NUM_MID,frac),vw=sh_num_width(SH_NUM_BPM,text);
  int vx=bx+bw-5-fw-vw;
  sh_num(c,vx,by+22,text,SH_NUM_BPM,ink);sh_num(c,vx+vw,by+26,frac,SH_NUM_MID,ink);
 }else{
  int fw=sh_num_width(SH_NUM_MID,".-"),vw=sh_num_width(SH_NUM_BPM,"---");
  int vx=bx+bw-5-fw-vw;
  sh_num(c,vx,by+22,"---",SH_NUM_BPM,SH_DIM);sh_num(c,vx+vw,by+26,".-",SH_NUM_MID,SH_DIM);
 }
 render_overview(L,u,m,c,d,deck,elapsed);
}

/* ---- pad row: stem mute buttons, BYPASS and hot-cue lamps ----
   The stems follow the reference DJ software's look: a dark button with the
   stem's colour as outline and label. A stem that plays is lit: tinted fill,
   full-colour outline and label. A muted stem goes dark, its outline and label
   dimmed, and the MUTE caption turns red while any stem is muted. BYPASS sits
   after the stems, white like its pad: lit, the original track plays and every
   stem button goes dark, as the pads do; the mutes come back on its release.
   A four-stem set has a fourth button, BASS, after the three; BYPASS keeps its place at the end. */
static int stem_at(const struct xz_shell_model *m,int slot){
 int order=m->mods_settings_known&&((unsigned)m->stem_order<XZ_STEM_ORDER_COUNT)?m->stem_order:4;
 return xz_stem_pad_role(order,4,slot);
}
enum { BASS_SLOT=3, BYPASS_SLOT=4 };
/* The panel's stems from the left. Three stems: the saved order. Four: the same with BASS beside INST, so the usual order
   reads VOCAL INST BASS DRUMS, as each deck's dots do. The rows and pads keep BASS last, where pad D is. */
static int panel_stem(const struct xz_shell_model *m, int stems, int slot) {
 for(int k=0,at=0;k<3;k++){
  int stem=stem_at(m,k);
  if(at++==slot)return stem;
  if(stems==4&&stem==1&&at++==slot)return XZ_STEM_BASS;
 }
 return -1;
}
/* The stem of a deck's button slot, and back. Both places of the 4 DECKS view, the panel and the rows on the waveforms,
   keep one order; 2 DECKS keeps the pads'. */
static int four_order(const struct xz_shell_model *m) { return sh_play_deck_count(m)==4; }
static int slot_stem(const struct xz_shell_model *m, int deck, int slot) {
 return four_order(m)?panel_stem(m,sh_stem_count(&m->deck[deck]),slot):stem_at(m,slot);
}
static int stem_slot_of(const struct xz_shell_model *m,int deck,int stem){
 if(four_order(m)){for(int slot=0;slot<4;slot++)if(slot_stem(m,deck,slot)==stem)return slot;return -1;}
 if(stem==XZ_STEM_BASS)return BASS_SLOT;
 for(int slot=0;slot<3;slot++)if(stem_at(m,slot)==stem)return slot;
 return -1;
}
static const char *const stem_name[4]={"DRUMS","INST","VOCAL","BASS"};
enum { HALF_INK=128, BYPASS_ROW_W=96, PAD_STEM_W=54, PAD_STEM_GAP=5, PAD_BYPASS_GAP=8,
 PAD4_STEM_W=48, PAD4_STEM_GAP=4, PAD4_NARROW_W=43, PAD4_BYPASS_W=50, PAD4_BYPASS_GAP=6 };
static int live_note_level(const struct xz_shell_deck *d);
/* A deck on its way to live stems shows its bar in the buttons' place until the stems play at the playhead: a mute
   pressed before would do nothing audible and then cut a stem by surprise when the store reached the playhead. */
static int stem_buttons(const struct xz_shell_model *m, int deck) {
 const struct xz_shell_deck *d=&m->deck[deck];
 return (sh_deck_caps(m,deck)&XZ_SHELL_CAP_STEM_MUTE)&&sh_has(d,XZ_SHELL_F_STEM_MUTE)&&(!sh_has(d,XZ_SHELL_F_LOADED)||d->loaded)&&
  !live_note_level(d);
}
/* No shell (the geometry queries' NULL) counts as the default: shown. */
static int bypass_shown(const struct xz_shell *u, const struct xz_shell_model *m, int deck) {
 return stem_buttons(m,deck)&&(sh_deck_caps(m,deck)&XZ_SHELL_CAP_STEM_BYPASS)&&sh_has(&m->deck[deck],XZ_SHELL_F_STEM_BYPASS)&&
  (!u||sh_indicator_shown(u,XZ_SHELL_IND_BYPASS));
}
static int bypassed(const struct xz_shell *u, const struct xz_shell_model *m, int deck) { return bypass_shown(u,m,deck)&&m->deck[deck].stem_bypass; }
static uint32_t stem_rgb(const struct xz_shell_model *m, int stem) { return sh_stem_bright(m,stem); }
/* A row button as drawn: the stems share the row, less BYPASS at its right end when shown; the row's
   height less a 2 px margin (1 on half rows). */
static struct xz_shell_rect row_button(const struct xz_shell *u, const struct xz_shell_model *m, int deck, int slot) {
 struct xz_shell_rect row=stem_area(m,deck);
 if(!row.h)return row;
 int inset=row.h>=STEM_ROW_FULL?2:1,by=bypass_shown(u,m,deck),stems=sh_stem_count(&m->deck[deck]);
 int by_w=is_panel(m)?PANEL_BYPASS_W:BYPASS_ROW_W;
 if(slot==BYPASS_SLOT)return by?(struct xz_shell_rect){row.x+row.w-by_w,row.y+inset,by_w,row.h-2*inset}:(struct xz_shell_rect){0,0,0,0};
 int span=by?row.w-by_w-STEM_ROW_GAP:row.w,w=(span-(stems-1)*STEM_ROW_GAP)/stems;
 return (struct xz_shell_rect){row.x+slot*(w+STEM_ROW_GAP),row.y+inset,slot==stems-1?span-slot*(w+STEM_ROW_GAP):w,row.h-2*inset};
}
/* The pad row's small buttons (stem layout not read): with BYPASS shown the MUTE caption gives way so the
   buttons clear the hot-cue lamps. A four-stem set's are narrower. */
static struct xz_shell_rect pad_button(const struct xz_shell *u, const struct xz_shell_model *m, int deck, int slot) {
 struct xz_shell_rect r=xz_shell_play_rect(m,XZ_SHELL_R_PAD_ROW,deck);
 int y=r.y+(r.h-STEM_H)/2;
 if(sh_stem_count(&m->deck[deck])==4){
  if(!bypass_shown(u,m,deck))return slot==BYPASS_SLOT?(struct xz_shell_rect){0,0,0,0}:
   (struct xz_shell_rect){r.x+STEM_X+slot*(PAD4_STEM_W+PAD4_STEM_GAP),y,PAD4_STEM_W,STEM_H};
  if(slot==BYPASS_SLOT)return (struct xz_shell_rect){r.x+PAD+4*(PAD4_NARROW_W+PAD4_STEM_GAP)-PAD4_STEM_GAP+PAD4_BYPASS_GAP,y,PAD4_BYPASS_W,STEM_H};
  return (struct xz_shell_rect){r.x+PAD+slot*(PAD4_NARROW_W+PAD4_STEM_GAP),y,PAD4_NARROW_W,STEM_H};
 }
 if(!bypass_shown(u,m,deck))return slot==BYPASS_SLOT?(struct xz_shell_rect){0,0,0,0}:(struct xz_shell_rect){r.x+STEM_X+slot*(STEM_W+STEM_GAP),y,STEM_W,STEM_H};
 int x=r.x+PAD+(slot==BYPASS_SLOT?3*(PAD_STEM_W+PAD_STEM_GAP)-PAD_STEM_GAP+PAD_BYPASS_GAP:slot*(PAD_STEM_W+PAD_STEM_GAP));
 return (struct xz_shell_rect){x,y,PAD_STEM_W,STEM_H};
}
/* A drawn button's touch target: 44 px tall, a half row's 22 px reaching into the waveform beside it. */
static struct xz_shell_rect button_target(const struct xz_shell_model *m, int deck, struct xz_shell_rect b) {
 if(b.h&&is_panel(m))return (struct xz_shell_rect){b.x,PANEL_Y,b.w,PANEL_H};
 if(!b.h||b.h>=44)return b;
 const struct play_layout *L=layout_of(m);
 if(pad_row(m))return (struct xz_shell_rect){b.x,L->pad_row_y+L->pad_row_h/2-22,b.w,44};
 struct xz_shell_rect row=xz_shell_stem_row(m,deck);
 int top=row.y==lane_y(L,m,deck);b.y=top?row.y:row.y+row.h-44;b.h=44;
 return b;
}
static struct xz_shell_rect drawn_button(const struct xz_shell *u, const struct xz_shell_model *m, int deck, int slot) {
 return pad_row(m)?pad_button(u,m,deck,slot):row_button(u,m,deck,slot);
}
struct xz_shell_rect xz_shell_stem_button(const struct xz_shell *u, const struct xz_shell_model *m, int deck, int stem) {
 if(!m||!sh_play_visible(m,deck)||stem<0||!stem_buttons(m,deck)||stem>=sh_stem_count(&m->deck[deck])||
    (u&&is_panel(m)&&xz_shell_stem_panel_deck(u,m)!=deck))return (struct xz_shell_rect){0,0,0,0};
 int slot=stem_slot_of(m,deck,stem);
 return button_target(m,deck,drawn_button(u,m,deck,slot));
}
struct xz_shell_rect xz_shell_bypass_button(const struct xz_shell *u, const struct xz_shell_model *m, int deck) {
 if(!m||!sh_play_visible(m,deck)||!bypass_shown(u,m,deck)||(u&&is_panel(m)&&xz_shell_stem_panel_deck(u,m)!=deck))return (struct xz_shell_rect){0,0,0,0};
 return button_target(m,deck,drawn_button(u,m,deck,BYPASS_SLOT));
}
/* Row buttons are faders, at full and half height: a stem's level fills its button from the left. The pad row's small
   buttons only mute, and a row that shows no buttons (live stems on their way) has nothing to slide. */
static int stem_fader(const struct xz_shell_model *m, int deck) {
 return stem_area(m,deck).h>0&&stem_buttons(m,deck)&&(sh_deck_caps(m,deck)&XZ_SHELL_CAP_STEM_GAIN)&&sh_has(&m->deck[deck],XZ_SHELL_F_STEM_GAIN);
}
/* BYPASS: grey outline and label while the stems play; lit white with a black label while it holds. */
static void render_bypass(struct xz_canvas c, struct xz_shell_rect b, int on, int full) {
 const char *word=full&&sh_text_width(c,"BYPASS",SH_TEXT)>b.w-8?"BYP":"BYPASS";
 if(!b.h)return;
 uint32_t edge=on?SH_WHITE:0x6e6e6e;
 xz_rect(c,b.x,b.y,b.w,b.h,on?0xe6e6e6:0x161616);
 xz_border(c,b.x,b.y,b.w,b.h,edge);
 if(full)xz_border(c,b.x+1,b.y+1,b.w-2,b.h-2,edge);
 sh_text_center(c,b.x+b.w/2,b.y+(b.h-(full?SH_CAP_TEXT:SH_CAP_SMALL))/2,word,full?SH_TEXT:SH_SMALL,on?SH_BLACK:0xa4a4a4);
}
/* The deck's live stems words (shell.h live_note), 0 when there are none to show. */
static int live_note_level(const struct xz_shell_deck *d) {
 return sh_has(d,XZ_SHELL_F_LIVE_NOTE)&&d->live_note[0]&&(!sh_has(d,XZ_SHELL_F_LOADED)||d->loaded)?d->live_note_level:0;
}
/* Live stems' bar (shell.h live): three stripes in the stem colours, as the buttons that will take its place. Dim
   for the way still to go, bright for the part done; while the amount is unknown a bright piece sweeps along
   (xz_shell_play_motion_ms asks for the frames). Stages without a bar (waiting for the other deck, queued, no
   server, failures) draw nothing here: their words say it. */
enum { LIVE_BAR_H=9, LIVE_SWEEP_MS=1600, LIVE_FRAME_MS=100 };
enum { LIVE_ST_NO_SERVER=1, LIVE_ST_WAIT_TURN=2, LIVE_ST_QUEUED=4, LIVE_ST_USABLE=8 }; /* live_progress.h */
static int live_has_bar(const struct xz_shell_deck *d) {
 int s=d->live.stage;
 return live_note_level(d)==1&&s!=LIVE_ST_NO_SERVER&&s!=LIVE_ST_WAIT_TURN&&s!=LIVE_ST_QUEUED&&s<LIVE_ST_USABLE;
}
static int live_moving(const struct xz_shell_model *m, int deck) {
 return sh_play_visible(m,deck)&&live_has_bar(&m->deck[deck])&&m->deck[deck].live.moving;
}
static void live_bar(const struct xz_shell_model *m, struct xz_canvas c, int x, int y, int w, const struct xz_shell_live *l) {
 if(w<8)return;
 int done=l->moving?0:(int)((int64_t)w*sh_min(l->fill,1000)/1000),sx=0,sw=0;
 if(l->moving){sw=w/4;int span=w+sw;sx=(int)((uint64_t)(m->clock_ms%LIVE_SWEEP_MS)*(uint32_t)span/LIVE_SWEEP_MS)-sw;}
 for(int i=0;i<3;i++){
  uint32_t bright=stem_rgb(m,stem_at(m,i));
  int sy=y+i*3;
  xz_rect(c,x,sy,w,3,xz_blend(0,bright,92));
  if(done>0)xz_rect(c,x,sy,done,3,bright);
  if(sw){int a=sh_max(sx,0),b=sh_min(sx+sw,w);if(b>a)xz_rect(c,x+a,sy,b-a,3,bright);}
 }
}
/* "0:40 LEFT": the measured time until every stem page is in, the upper bound of the wait (live_progress.h). */
static int live_eta(const struct xz_shell_deck *d, char *out, size_t cap) {
 if(d->live.eta_s<0||!live_has_bar(d)){out[0]=0;return 0;}
 snprintf(out,cap,"%d:%02d LEFT",(int)(d->live.eta_s/60),(int)(d->live.eta_s%60));
 return 1;
}
/* The words, the bar and the time in a slot [x, x+w): words first, the time at the right, the bar between.
   Words alone (no bar) for the stages that have none and for failures (red). */
static void live_slot(const struct xz_shell_model *m, struct xz_canvas c, int x, int y, int w, int h, const struct xz_shell_deck *d, int prefix) {
 const char *line=d->live_note,*dot=strstr(line,"\xc2\xb7 ");
 if(!prefix&&dot)line=dot+3;
 int level=live_note_level(d),ty=y+(h-SH_CAP_SMALL)/2;
 if(!live_has_bar(d)){
  if(sh_text_width(c,line,SH_SMALL)>w&&dot)line=dot+3;
  /* In a stem row (prefix) the words stand in the middle, as the row's other hints do. */
  if(prefix&&sh_text_width(c,line,SH_SMALL)<=w)sh_text_center(c,x+w/2,ty,line,SH_SMALL,level==2?SH_RED:0x9a9a9a);
  else sh_text_fit(c,x,ty,w,line,SH_SMALL,level==2?SH_RED:0x9a9a9a);
  return;
 }
 char eta[24];live_eta(d,eta,sizeof eta);
 int tw=sh_text_width(c,line,SH_SMALL),ew=eta[0]?sh_text_width(c,eta,SH_SMALL):0;
 int bar=w-tw-10-(ew?ew+10:0);
 if(bar<48&&dot&&line!=dot+3){line=dot+3;tw=sh_text_width(c,line,SH_SMALL);bar=w-tw-10-(ew?ew+10:0);}
 if(bar<48){ew=0;bar=w-tw-10;}
 sh_text(c,x,ty,line,SH_SMALL,0xb4b4b4);
 live_bar(m,c,x+tw+10,y+(h-LIVE_BAR_H)/2,bar,&d->live);
 if(ew)sh_text_right(c,x+w,ty,eta,SH_SMALL,0xb4b4b4);
}
/* Usable once, and the store no longer covers the playhead (shell.h live.behind): the full mix plays there, so the
   stem buttons keep their place and touch but are drawn at about 45 % with no level fill, and a word says why:
   "WAIT D<n>" while another deck has the stems server first, else "BUILDING" (2026-11-28, the owner: "they
   appeared but they aren't cutting out the parts of the song"). */
enum { LIVE_BEHIND_DIM=115 };
static int live_behind(const struct xz_shell_deck *d) {
 return sh_has(d,XZ_SHELL_F_LIVE_NOTE)&&d->live.stage==LIVE_ST_USABLE&&d->live.behind;
}
static const char *live_behind_word(const struct xz_shell_deck *d, char *out, size_t cap) {
 if(d->live.turn)snprintf(out,cap,"WAIT D%u",(unsigned)d->live.turn);else snprintf(out,cap,"BUILDING");
 return out;
}
/* Once the stems play at the playhead, while the rest of the track still comes: a thin line along the foot of
   the stem buttons, filled as far as the track is built. */
static void live_whole(struct xz_canvas c, const struct xz_shell_deck *d, int x0, int x1, int y) {
 if(!sh_has(d,XZ_SHELL_F_LIVE_NOTE)||d->live.stage!=LIVE_ST_USABLE||x1<=x0)return;
 int w=x1-x0,done=(int)((int64_t)w*sh_min(d->live.whole,1000)/1000);
 xz_rect(c,x0,y,w,2,0x343434);
 if(done>0)xz_rect(c,x0,y,done,2,0xd2d2d2);
}
static void render_stem_row(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 struct xz_shell_rect row=stem_area(m,deck);
 if(!row.h)return;
 const struct xz_shell_deck *d=&m->deck[deck];
 xz_rect(c,row.x,row.y,row.w,row.h,SH_BLACK);
 if(!stem_buttons(m,deck)){
  if(live_note_level(d)){
   /* Live stems on their way: words, bar and time in the middle of the row, where the buttons will be. */
   int w=sh_min(row.w-24,560);
   live_slot(m,c,row.x+(row.w-w)/2,row.y,w,row.h,d,1);
   return;
  }
  /* "NO STEMS" only once the look for them has finished. */
  int state=sh_has(d,XZ_SHELL_F_STEM_STATE)?d->stem_state:XZ_SHELL_STEMS_NONE;
  const char *why=m->stems_known&&!m->stems_on?"STEMS ARE OFF":sh_has(d,XZ_SHELL_F_LOADED)&&!d->loaded?"":
   state==XZ_SHELL_STEMS_LOADING?"LOADING STEMS...":state==XZ_SHELL_STEMS_FAILED?"STEM SET ERROR":"NO STEMS ON THIS TRACK";
  if(*why)sh_text_center(c,row.x+row.w/2,row.y+(row.h-SH_CAP_SMALL)/2,why,SH_SMALL,0x5a5a5a);
  return;
 }
 int full=row.h>=STEM_ROW_FULL,gain_known=sh_has(d,XZ_SHELL_F_STEM_GAIN),by=bypassed(u,m,deck),behind=live_behind(d),stems=sh_stem_count(d);
 for(int slot=0;slot<stems;slot++){
  int stem=slot_stem(m,deck,slot),muted=by||((d->stem_muted>>stem)&1);
  struct xz_shell_rect b=row_button(u,m,deck,slot);
  uint32_t bright=stem_rgb(m,stem),dark=sh_stem_dark(bright);
  int gain=gain_known?sh_min(d->stem_gain[stem],XZ_SHELL_STEM_GAIN_MAX):XZ_SHELL_STEM_GAIN_MAX;
  /* Two tones as the reference stem buttons: dark inside, bright outline and label. The level is a
     lighter fill from the left; muted, the button goes grey and keeps its level only in the label. */
  uint32_t edge=muted?0x4a4a4a:bright,ink=muted?0x6e6e6e:bright;
  /* A half row's small letters are lifted towards white, as in the pad row: in the stem's own colour they drown in
     its fill. */
  if(!full&&!muted)ink=xz_blend(bright,SH_WHITE,HALF_INK);
  if(behind){edge=xz_blend(0,edge,LIVE_BEHIND_DIM);ink=xz_blend(0,ink,LIVE_BEHIND_DIM);dark=xz_blend(0,dark,LIVE_BEHIND_DIM);}
  xz_rect(c,b.x,b.y,b.w,b.h,muted?0x161616:dark);
  int line=full?2:1; /* the outline's width: the fill sits inside it */
  if(!muted&&!behind&&gain_known)xz_rect(c,b.x+line,b.y+line,(b.w-2*line)*gain/XZ_SHELL_STEM_GAIN_MAX,b.h-2*line,xz_blend(dark,bright,90));
  xz_border(c,b.x,b.y,b.w,b.h,edge);
  if(full)xz_border(c,b.x+1,b.y+1,b.w-2,b.h-2,edge);
  /* Behind: the word right-aligned in the middle button, where the level is printed; left out where it does not clear
     the button's own name. */
  char word[16];const char *why=behind&&slot==1?live_behind_word(d,word,sizeof word):NULL;
  if(full){
   sh_text(c,b.x+12,b.y+(b.h-SH_CAP_TEXT)/2,stem_name[stem],SH_TEXT,ink);
   if(why&&b.w-24-sh_text_width(c,stem_name[stem],SH_TEXT)>=sh_text_width(c,why,SH_SMALL)+12)
    sh_text_right(c,b.x+b.w-12,b.y+(b.h-SH_CAP_SMALL)/2,why,SH_SMALL,0xb4b4b4);
   else if(gain_known&&!why){char pct[8];snprintf(pct,sizeof pct,"%d%%",gain);sh_text_right(c,b.x+b.w-12,b.y+(b.h-SH_CAP_SMALL)/2,pct,SH_SMALL,ink);}
  }else{
   sh_text_center(c,b.x+b.w/2,b.y+(b.h-SH_CAP_SMALL)/2,stem_name[stem],SH_SMALL,ink);
   if(why&&(b.w-sh_text_width(c,stem_name[stem],SH_SMALL))/2>=sh_text_width(c,why,SH_SMALL)+16)
    sh_text_right(c,b.x+b.w-8,b.y+(b.h-SH_CAP_SMALL)/2,why,SH_SMALL,0xb4b4b4);
   else if(gain_known&&!why){char pct[8];snprintf(pct,sizeof pct,"%d%%",gain);sh_text_right(c,b.x+b.w-8,b.y+(b.h-SH_CAP_SMALL)/2,pct,SH_SMALL,ink);}
  }
 }
 render_bypass(c,row_button(u,m,deck,BYPASS_SLOT),by,full);
 {struct xz_shell_rect a=row_button(u,m,deck,0),b=row_button(u,m,deck,stems-1);live_whole(c,d,a.x,b.x+b.w,row.y+row.h-2);}
}
/* One dot per stem in a deck's column, in the panel's order: a letter on the stem's colour, filled from the foot as far
   as its level; an empty grey box while it is muted or the deck is on BYPASS. DECK 3 and 4 have VINYL beside them. */
static void render_stem_dots(const struct play_layout *L, const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck, int vinyl) {
 static const char *const letter[4]={"D","I","V","B"};
 const struct xz_shell_deck *d=&m->deck[deck];
 int y=lane_y(L,m,deck)+PANEL_LANE_H-STEM_DOT-1;
 if(vinyl)sh_text_right(c,KEY_RIGHT,y+1,"VINYL",SH_SMALL,d->vinyl?SH_WHITE:0x5a5a5a);
 if(!stem_buttons(m,deck)||m->four_stems_hidden)return;
 int by=bypassed(u,m,deck),gain_known=sh_has(d,XZ_SHELL_F_STEM_GAIN);
 for(int slot=0;slot<sh_stem_count(d);slot++){
  int stem=slot_stem(m,deck,slot),x=4+slot*(STEM_DOT+STEM_DOT_GAP),off=by||((d->stem_muted>>stem)&1);
  uint32_t bright=stem_rgb(m,stem);
  int gain=gain_known?sh_min(d->stem_gain[stem],XZ_SHELL_STEM_GAIN_MAX):XZ_SHELL_STEM_GAIN_MAX;
  xz_rect(c,x,y,STEM_DOT,STEM_DOT,off?0x101010:sh_stem_dark(bright));
  if(!off){int h=(STEM_DOT*gain+XZ_SHELL_STEM_GAIN_MAX/2)/XZ_SHELL_STEM_GAIN_MAX;xz_rect(c,x,y+STEM_DOT-h,STEM_DOT,h,bright);}
  else xz_border(c,x,y,STEM_DOT,STEM_DOT,0x4a4a4a);
  sh_text_center(c,x+STEM_DOT/2+1,y+1,letter[stem],SH_SMALL,off?0x6e6e6e:SH_WHITE);
 }
}
/* The panel under four flush waveforms: the tabs, then the shown deck's stems. A tab is white while its deck is shown,
   its number dim when the deck has no stems, with a red foot while one of its stems is muted; a deck on its way to
   live stems fills the foot instead. */
static void render_stem_panel(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c) {
 if(!is_panel(m))return;
 int shown=xz_shell_stem_panel_deck(u,m);
 for(int d=0;d<4;d++){
  const struct xz_shell_deck *k=&m->deck[d];
  struct xz_shell_rect t=xz_shell_stem_tab(m,d);
  t.y+=PANEL_INSET+2;t.h-=2*(PANEL_INSET+2);t.w=PANEL_TAB_W;
  int have=stem_buttons(m,d);
  char text[4];snprintf(text,sizeof text,"D%d",d+1);
  xz_rect(c,t.x,t.y,t.w,t.h,d==shown?0xe6e6e6:0x1c1c1c);
  xz_border(c,t.x,t.y,t.w,t.h,d==shown?SH_WHITE:0x4a4a4a);
  sh_text_center(c,t.x+t.w/2,t.y+(t.h-SH_CAP_TEXT)/2,text,SH_TEXT,d==shown?SH_BLACK:have?SH_WHITE:0x6e6e6e);
  int w=t.w-8;
  if(live_note_level(k)==1){xz_rect(c,t.x+4,t.y+t.h-7,w,3,0x343434);if(!k->live.moving)xz_rect(c,t.x+4,t.y+t.h-7,(int)((int64_t)w*sh_min(k->live.fill,1000)/1000),3,SH_BLUE);}
  else if(have&&k->stem_muted&(sh_stem_count(k)==4?15:7))xz_rect(c,t.x+4,t.y+t.h-7,w,3,SH_RED);
 }
 render_stem_row(u,m,c,shown);
}
static void render_pad_row(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 const struct xz_shell_deck *d=&m->deck[deck];
 struct xz_shell_rect r=xz_shell_play_rect(m,XZ_SHELL_R_PAD_ROW,deck);
 if(!r.h)return;
 xz_rect(c,r.x,r.y,r.w,r.h,SH_BLACK);
 int ty=r.y+(r.h-SH_CAP_SMALL)/2;
 if(pad_row(m)&&stem_buttons(m,deck)){
  int by=bypassed(u,m,deck),behind=live_behind(d),stems=sh_stem_count(d);
  if(!bypass_shown(u,m,deck))sh_text(c,r.x+8,ty,"MUTE",SH_SMALL,d->stem_muted&(stems==4?15:7)?SH_RED:SH_DIM);
  for(int slot=0;slot<stems;slot++){
   int stem=stem_at(m,slot),muted=by||((d->stem_muted>>stem)&1);
   uint32_t rgb=stem_rgb(m,stem);
   if(behind)rgb=xz_blend(0,rgb,LIVE_BEHIND_DIM);
   struct xz_shell_rect b=pad_button(u,m,deck,slot);
   if(muted){
    xz_rect(c,b.x,b.y,b.w,b.h,0x101010);
    xz_border(c,b.x,b.y,b.w,b.h,xz_blend(0,rgb,90));
    sh_text_center(c,b.x+b.w/2,b.y+(b.h-SH_CAP_SMALL)/2,stem_name[stem],SH_SMALL,xz_blend(0,rgb,110));
   }else{
    xz_rect(c,b.x,b.y,b.w,b.h,xz_blend(0,rgb,70));
    xz_border(c,b.x,b.y,b.w,b.h,rgb);xz_border(c,b.x+1,b.y+1,b.w-2,b.h-2,rgb);
    sh_text_center(c,b.x+b.w/2,b.y+(b.h-SH_CAP_SMALL)/2,stem_name[stem],SH_SMALL,xz_blend(rgb,SH_WHITE,90));
   }
  }
  render_bypass(c,pad_button(u,m,deck,BYPASS_SLOT),by,0);
  {struct xz_shell_rect a=pad_button(u,m,deck,0),b=pad_button(u,m,deck,stems-1);live_whole(c,d,a.x,b.x+b.w,a.y+a.h+1);}
  if(behind){
   /* Just right of the buttons, clear of the hot-cue lamps. */
   struct xz_shell_rect last=pad_button(u,m,deck,bypass_shown(u,m,deck)?BYPASS_SLOT:stems-1);
   char word[16];live_behind_word(d,word,sizeof word);
   int wx=last.x+last.w+10,lamps=r.x+r.w-8-8*LAMP_W-7*LAMP_GAP;
   if(wx+sh_text_width(c,word,SH_SMALL)<=lamps-10)sh_text(c,wx,ty,word,SH_SMALL,0xb4b4b4);
  }
 }else if(pad_row(m)&&live_note_level(d)){
  /* Live stems on their way: words, bar and time where the stem buttons will appear, left of the lamps. */
  int room=r.w-16-8*LAMP_W-7*LAMP_GAP-10;
  live_slot(m,c,r.x+8,r.y,room,r.h,d,0);
 }
 /* Hot-cue lamps A-H, as the pads show them. */
 int lx=r.x+r.w-8-8*LAMP_W-7*LAMP_GAP,ly=r.y+(r.h-LAMP_W)/2;
 int known=sh_has(d,XZ_SHELL_F_HOT_CUES)&&(!sh_has(d,XZ_SHELL_F_LOADED)||d->loaded);
 for(int i=0;i<XZ_SHELL_HOT_CUES;i++){
  int x=lx+i*(LAMP_W+LAMP_GAP),set=known&&d->hot_cue[i].set;
  uint32_t fill=set?cue_color(&d->hot_cue[i]):0x1c1c1c;
  /* A stored cue not yet called onto its pad (manual call, XZ manual pp.54-55): an outline in its colour. */
  int waiting=set&&sh_has(d,XZ_SHELL_F_HOT_CUE_CALL)&&!((d->hot_cue_called>>i)&1);
  if(waiting){
   xz_rect(c,x,ly,LAMP_W,LAMP_W,0x1c1c1c);
   xz_border(c,x,ly,LAMP_W,LAMP_W,fill);
   sh_text_center(c,x+LAMP_W/2+1,ly+2,cue_letters[i],SH_SMALL,fill);
   continue;
  }
  xz_rect(c,x,ly,LAMP_W,LAMP_W,fill);
  if(!set)xz_border(c,x,ly,LAMP_W,LAMP_W,0x3c3c3c);
  sh_text_center(c,x+LAMP_W/2+1,ly+2,cue_letters[i],SH_SMALL,set?ink_on(fill):0x5a5a5a);
 }
}

/* ---- decks 3 and 4 not connected: placeholders and the card (design 5.1) ----
   A placeholder is drawn from fixed words, never from deck data: the column and the strip say NOT
   CONNECTED, the lane is covered by the card. */
enum { HOLD_INK=0x6a6a6a, HOLD_FILL=0x101010, HOLD_AMBER=0xffa82e };
static int card_lane(const struct xz_shell_model *m, int deck) { return lane_y(&four_deck,m,deck); }
static void render_placeholder_column(const struct play_layout *L, const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 int ly=lane_y(L,m,deck);
 xz_rect(c,0,ly,COL_W,L->lane_h,HOLD_FILL);
 number_box(c,0,ly,L->tag_h,deck,0,HOLD_FILL);
 xz_rect(c,30,ly+3,40,14,0x262626);sh_text(c,36,ly+5,"DECK",SH_SMALL,HOLD_INK);
 sh_text(c,6,ly+L->lane_h-34,"NOT",SH_SMALL,HOLD_AMBER);sh_text(c,6,ly+L->lane_h-20,"CONNECTED",SH_SMALL,HOLD_AMBER);
}
static void render_placeholder_lane(const struct play_layout *L, const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 int ly=lane_y(L,m,deck);
 xz_rect(c,COL_W,ly,c.width-COL_W,L->lane_h,0x0a0a0a);
 xz_rect(c,WAVE_X,ly+L->lane_h/2,WAVE_W,1,0x2e2e2e);
}
static void render_placeholder_strip(const struct xz_shell_model *m, struct xz_canvas c, int deck) {
 struct xz_shell_rect s=xz_shell_play_rect(m,XZ_SHELL_R_STRIP,deck);
 const struct strip_layout *S=&four_deck.strip;
 xz_rect(c,s.x,s.y,s.w,s.h,0x0e0e0e);
 /* Where the live strip's number box sits, dimmed: it lights in place when the deck comes up. */
 number_box(c,s.x+S->pad,s.y+S->badge_y,S->badge_h,deck,0,0x0e0e0e);
 sh_text(c,s.x+52,s.y+10,"NOT CONNECTED",SH_SMALL,HOLD_AMBER);
 sh_text(c,s.x+10,s.y+53,"Waiting for the",SH_SMALL,0x8c8c8c);
 sh_text(c,s.x+10,s.y+69,"loopback cable.",SH_SMALL,0x8c8c8c);
 xz_rect(c,s.x+10,s.y+113,s.w-20,1,0x2a2a2a);
}
/* The route picture's still, drawn once per state. PLAY renders on one thread at a time. */
static struct xz_route_card_cache card_cache;
static void render_card(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c) {
 if(!card_shown(m))return;
 struct xz_route_card_input in=card_input(u,m);
 xz_route_card_draw(c,&xz_route_card_modern,card_lane(m,2),card_lane(m,3),&in,&card_cache);
}
static void render_picker(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c) {
 if(picker_live(u,m))xz_deck_view_picker_draw_line(c,&xz_deck_view_modern,view_of(m),sh_deck_count(m)==4,u->deck_view.tile,
  u->deck_view.cable?XZ_DECK_VIEW_CABLE_LINE:NULL);
}
static int all_decks_empty(const struct xz_shell_model *m){
 int unknown=0;
 for(int d=0;d<sh_deck_count(m);d++){
  if(!sh_has(&m->deck[d],XZ_SHELL_F_LOADED))unknown=1;
  else if(m->deck[d].loaded)return 0;
 }
 return m->startup_idle||!unknown;
}
static void play_render_model(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c) {
 if(all_decks_empty(m)){
  xz_rect(c,0,0,c.width,c.height,SH_BLACK);render_top(u,m,c);
  xz_ui_logo_draw(c,m->idle_logo,160,(c.width-160)/2,132,160);
  if(m->idle_logo&&m->idle_dj_name)sh_text_center(c,c.width/2,316,m->idle_dj_name,SH_TEXT,SH_WHITE);
  sh_text_center(c,c.width/2,364,"PRESS BROWSE TO CHOOSE MUSIC",SH_TEXT,SH_DIM);
  render_picker(u,m,c);return;
 }
 const struct play_layout *L=layout_of(m);
 int decks=sh_play_deck_count(m),last=lane_y(L,m,sh_play_deck(m,decks-1))+L->lane_h,below=L->pad_row_h?L->pad_row_y:L->strip.y;
 /* Regions tile the frame; only the seams between them are cleared here. */
 for(int deck=0;deck+1<decks;deck++)xz_rect(c,0,lane_y(L,NULL,deck)+L->lane_h,c.width,L->lane_gap,SH_BLACK);
 xz_rect(c,0,last,c.width,below-last,SH_BLACK);
 xz_rect(c,0,below,2,c.height-below,SH_BLACK);
 for(int deck=1;deck<decks;deck++)xz_rect(c,deck*L->strip.pitch-2,below,4,c.height-below,SH_BLACK);
 xz_rect(c,c.width-2,below,2,c.height-below,SH_BLACK);
 render_top(u,m,c);
 for(int slot=0;slot<decks;slot++){
  int deck=sh_play_deck(m,slot);
  if(sh_play_placeholder(m,deck)){
   /* While the card wipes away the live lane shows beside it; the column and strip go live after. */
   render_placeholder_column(L,m,c,deck);
   if(sh_deck_count(m)==4)render_lane(L,u,m,c,deck);else render_placeholder_lane(L,m,c,deck);
   render_placeholder_strip(m,c,deck);
   continue;
  }
  render_column(L,u,m,c,deck);
  render_lane(L,u,m,c,deck);
  render_pad_row(u,m,c,deck);
  render_strip(L,u,m,c,deck);
 }
 render_stem_panel(u,m,c);
 render_card(u,m,c);
 render_zoom(u,m,c);
 render_picker(u,m,c);
}

/* ---- input ---- */
static size_t emit(struct xz_shell_action out[XZ_SHELL_ACTIONS], size_t n, struct xz_shell_action a) {
 if(n<XZ_SHELL_ACTIONS)out[n++]=a;
 return n;
}
static size_t activate(struct xz_shell *u, int deck, struct xz_shell_action out[XZ_SHELL_ACTIONS], size_t n) {
 if(u->deck==deck)return n;
 u->deck=deck;
 return emit(out,n,(struct xz_shell_action){XZ_SHELL_ACT_ACTIVE_DECK,deck,0,0});
}
/* NEEDLE LOCK (XZ manual pp.63, 123): while LOCK is set the overview searches only on a paused deck, or on one held
   by the platter in VINYL mode, as stock's own handler does. */
int sh_needle_locked(const struct xz_shell_model *m, const struct xz_shell_deck *d) {
 return m->settings.needle_lock_known&&m->settings.needle_lock&&
  (d->needle_locked||(sh_has(d,XZ_SHELL_F_PLAYING)&&d->playing&&!d->platter_held));
}
/* The overview under the finger while it may not search: the lane looks there (shell_deck_extras.h). */
static void look(struct xz_shell *u, const struct xz_shell_model *m, int deck, int x) {
 if(sh_look_allowed(m,deck))sh_look_at(u,m,deck,xz_shell_overview_ms(m,m->deck[deck].total_ms,x,deck));
}
static size_t seek(struct xz_shell *u, const struct xz_shell_model *m, int deck, int x, struct xz_shell_action out[XZ_SHELL_ACTIONS], size_t n) {
 const struct xz_shell_deck *d=&m->deck[deck];
 if(!(sh_deck_caps(m,deck)&XZ_SHELL_CAP_SEEK)||!sh_has(d,XZ_SHELL_F_TOTAL)||d->total_ms<=0)return n;
 if(!sh_has(d,XZ_SHELL_F_LOADED)||!d->loaded)return n;
 if(sh_needle_locked(m,d)){u->notice=SH_NEEDLE_NOTICE;u->notice_at_ms=m->clock_ms;u->notice_deck=deck;return n;}
 return emit(out,n,(struct xz_shell_action){XZ_SHELL_ACT_SEEK,deck,xz_shell_overview_ms(m,d->total_ms,x,deck),0});
}
/* Top-bar controls answer in their own column from y 0 down to XZ_SHELL_HEADER_HIT_H, so each is 44 px
   tall; below the bar that band is the top of deck 1's lane, which only activates the deck. */
static int header_band(int x, int y, struct xz_shell_rect r) { return x>=r.x&&x<r.x+r.w&&y>=0&&y<XZ_SHELL_HEADER_HIT_H; }
/* ---- DECK VIEW input: the picker, the button and the card answer before anything under them ---- */
/* Any PLAY input also makes the cable's picker an ordinary one. */
static void note_input(struct xz_shell *u, const struct xz_shell_model *m) { u->deck_view.input_at=m->clock_ms?m->clock_ms:1;u->deck_view.cable=0; }
/* Choosing a view: one action; the runtime applies it through its one DECK VIEW entry point. */
static size_t choose_view(struct xz_shell *u, int view, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 u->deck_view.open=0;u->deck_view.focus=XZ_SHELL_FOCUS_NONE;u->deck_view.cable=0;
 return emit(out,0,(struct xz_shell_action){XZ_SHELL_ACT_DECK_LAYOUT,-1,xz_deck_view_valid(view),0});
}
static void open_picker(struct xz_shell *u, const struct xz_shell_model *m) {
 u->deck_view.open=1;u->deck_view.tile=view_of(m);u->deck_view.focus=XZ_SHELL_FOCUS_NONE;u->deck_view.cable=0;
}
/* ---- DECK VIEW and the loopback cable (shell.h; the runtime decides when) ---- */
int xz_shell_deck_view_quiet(const struct xz_shell *u, const struct xz_shell_model *m) {
 if(!u||!m||xz_shell_screen(u)!=XZ_SHELL_PLAY)return 0;
 if(u->popup.kind!=XZ_SHELL_POPUP_NONE||u->panel.kind!=XZ_SHELL_PANEL_NONE||u->load_choice.mode)return 0;
 if(u->down||u->deck_view.contact||picker_live(u,m)||focus_live(u,m))return 0;
 return !u->deck_view.input_at||m->clock_ms-u->deck_view.input_at>=(uint32_t)XZ_DECK_VIEW_CABLE_QUIET_MS;
}
void xz_shell_deck_view_cable_open(struct xz_shell *u, const struct xz_shell_model *m, int view) {
 if(!u||!m)return;
 u->deck_view.open=1;u->deck_view.tile=xz_deck_view_valid(view);u->deck_view.focus=XZ_SHELL_FOCUS_NONE;
 u->deck_view.input_at=m->clock_ms?m->clock_ms:1;u->deck_view.cable=1;
}
int xz_shell_deck_view_cable_close(struct xz_shell *u) {
 if(!u||!u->deck_view.open||!u->deck_view.cable)return 0;
 u->deck_view.open=0;u->deck_view.cable=0;return 1;
}
static size_t card_press(struct xz_shell *u, int hit, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 u->deck_view.focus=XZ_SHELL_FOCUS_NONE;
 if(hit==XZ_ROUTE_CARD_HIT_PRIMARY)return emit(out,0,(struct xz_shell_action){XZ_SHELL_ACT_ROUTE_RESCAN,-1,0,0});
 if(hit==XZ_ROUTE_CARD_HIT_TWO)return choose_view(u,XZ_LAYOUT_TWO,out);
 return 0;
}
/* 1 when the overlay owns this contact (it keeps it until release); *n actions in out. */
static int overlay_touch_down(struct xz_shell *u, const struct xz_shell_model *m, int x, int y, struct xz_shell_action out[XZ_SHELL_ACTIONS], size_t *n) {
 *n=0;
 int open=picker_live(u,m),button=xz_deck_view_button_hit(&xz_deck_view_modern,x,y),card=card_hit(u,m,x,y);
 /* The cable's picker gives way during a set: a touch outside it closes it and acts on what is under it. */
 if(open&&u->deck_view.cable&&!button&&xz_deck_view_picker_hit(&xz_deck_view_modern,x,y)==XZ_DECK_VIEW_HIT_OUTSIDE){
  u->deck_view.open=0;u->deck_view.cable=0;open=0;
 }
 if(!open&&!button&&card==XZ_ROUTE_CARD_HIT_NONE)return 0;
 u->deck_view.contact=1;u->deck_view.focus=XZ_SHELL_FOCUS_NONE;
 /* The overlay under the finger must be the one on screen. */
 if(overlay_token(u,m)!=u->deck_view.painted)return 1;
 note_input(u,m);
 if(open){
  int hit=xz_deck_view_picker_hit(&xz_deck_view_modern,x,y);
  if(hit>=0)*n=choose_view(u,hit,out);
  else if(hit==XZ_DECK_VIEW_HIT_OUTSIDE)u->deck_view.open=0;
  return 1;
 }
 if(button){open_picker(u,m);return 1;}
 *n=card_press(u,card,out);
 return 1;
}
/* The encoder on PLAY. Open picker: turn moves, push picks. Otherwise the first push puts a focus ring on
   the card's buttons (RESCAN first) and the DECK VIEW button; turn moves it, push presses it. A hold, or
   six seconds without input, gives the encoder back to zoom and GRID. */
static int focus_list(const struct xz_shell *u, const struct xz_shell_model *m, int out[3]) {
 int n=0;
 if(card_shown(m)){
  struct xz_route_card_input in=card_input(u,m);int order[2],k=xz_route_card_visible(&in)?xz_route_card_focus_order(&in,order):0;
  for(int i=0;i<k;i++)out[n++]=order[i]==XZ_ROUTE_CARD_HIT_PRIMARY?XZ_SHELL_FOCUS_CARD_PRIMARY:XZ_SHELL_FOCUS_CARD_TWO;
 }
 out[n++]=XZ_SHELL_FOCUS_DECK_VIEW;
 return n;
}
static int overlay_encoder(struct xz_shell *u, const struct xz_shell_model *m, const struct xz_shell_event *e, struct xz_shell_action out[XZ_SHELL_ACTIONS], size_t *n) {
 *n=0;
 if(picker_live(u,m)){
  if(e->kind==XZ_SHELL_ENCODER_TURN)u->deck_view.tile=xz_deck_view_focus_step(u->deck_view.tile,e->delta);
  else if(e->kind==XZ_SHELL_ENCODER_PUSH)*n=choose_view(u,u->deck_view.tile,out);
  note_input(u,m);return 1;
 }
 if(e->kind==XZ_SHELL_ENCODER_HOLD){u->deck_view.focus=XZ_SHELL_FOCUS_NONE;return 0;}
 int list[3],count=focus_list(u,m,list),at=-1;
 if(!count){u->deck_view.focus=XZ_SHELL_FOCUS_NONE;return 0;} /* nothing to focus: the push stays the player's */
 if(focus_live(u,m))for(int i=0;i<count;i++)if(list[i]==u->deck_view.focus)at=i;
 if(e->kind==XZ_SHELL_ENCODER_TURN){
  if(at<0){u->deck_view.focus=XZ_SHELL_FOCUS_NONE;return 0;}
  at+=e->delta<-3?-3:e->delta>3?3:e->delta;at=at<0?0:at>=count?count-1:at;
  u->deck_view.focus=list[at];note_input(u,m);return 1;
 }
 if(e->kind!=XZ_SHELL_ENCODER_PUSH)return 0;
 note_input(u,m);
 if(at<0){u->deck_view.focus=list[0];return 1;}
 int focus=list[at];
 if(focus==XZ_SHELL_FOCUS_DECK_VIEW){open_picker(u,m);return 1;}
 *n=card_press(u,focus==XZ_SHELL_FOCUS_CARD_PRIMARY?XZ_ROUTE_CARD_HIT_PRIMARY:XZ_ROUTE_CARD_HIT_TWO,out);
 return 1;
}
int sh_play_overlay_owns(const struct xz_shell *u, const struct xz_shell_model *m, int x, int y) {
 if(!u||!m||xz_shell_screen(u)!=XZ_SHELL_PLAY)return 0;
 struct xz_shell_model view;xz_shell_play_projection(u,m,&view);
 return picker_live(u,&view)&&xz_deck_view_picker_hit(&xz_deck_view_modern,x,y)!=XZ_DECK_VIEW_HIT_OUTSIDE;
}
int sh_play_dismiss(struct xz_shell *u, int back) {
 int had=u->deck_view.open||u->deck_view.focus!=XZ_SHELL_FOCUS_NONE;
 u->deck_view.open=0;u->deck_view.focus=XZ_SHELL_FOCUS_NONE;u->deck_view.cable=0;
 return back&&had;
}
void sh_play_overlay_publish(struct xz_shell *u, const struct xz_shell_model *m) {
 struct xz_shell_model view;xz_shell_play_projection(u,m,&view);
 if(!picker_live(u,&view)){u->deck_view.open=0;u->deck_view.cable=0;}
 if(!focus_live(u,&view))u->deck_view.focus=XZ_SHELL_FOCUS_NONE;
 u->deck_view.painted=overlay_token(u,&view);
}

/* A stem or BYPASS button answers at (x, y), as touch_down tries them. */
static int stem_button_at(const struct xz_shell *u, const struct xz_shell_model *m, int x, int y) {
 const struct play_layout *L=layout_of(m);
 for(int slot=0;slot<sh_play_deck_count(m);slot++){
  int deck=sh_play_deck(m,slot);
  if(alert_on(&m->deck[deck])&&!is_panel(m))continue;
  if(L->grid_in_stem_row&&grid_edit_shown(u,m,deck))continue;
  if(sh_inside(xz_shell_bypass_button(u,m,deck),x,y))return 1;
  for(int stem=0;stem<4;stem++)if(sh_inside(xz_shell_stem_button(u,m,deck,stem),x,y))return 1;
 }
 return 0;
}
static size_t touch_down(struct xz_shell *u, const struct xz_shell_model *m, int x, int y, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 const struct play_layout *L=layout_of(m);
 size_t n=0;
 u->down=1;u->down_region=XZ_SHELL_TOUCH_OTHER;u->down_deck=u->deck;u->look.on=0;
 if(overlay_touch_down(u,m,x,y,out,&n))return n;
 note_input(u,m);u->deck_view.focus=XZ_SHELL_FOCUS_NONE;
 /* A placeholder's column, lane and strip take the touch and do nothing. */
 for(int slot=0;slot<sh_play_deck_count(m);slot++){
  int deck=sh_play_deck(m,slot);
  if(sh_play_placeholder(m,deck)&&(sh_inside(xz_shell_play_rect(m,XZ_SHELL_R_INFO_COLUMN,deck),x,y)||
     sh_inside(xz_shell_play_rect(m,XZ_SHELL_R_LANE,deck),x,y)||sh_inside(xz_shell_play_rect(m,XZ_SHELL_R_STRIP,deck),x,y)))return 0;
 }
 for(int slot=0;slot<sh_play_deck_count(m);slot++)
  if(sh_inside(xz_shell_play_rect(m,XZ_SHELL_R_INFO_COLUMN,sh_play_deck(m,slot)),x,y))return activate(u,sh_play_deck(m,slot),out,n);
 if(header_band(x,y,xz_shell_play_rect(m,XZ_SHELL_R_INFO_BUTTON,0)))return sh_key(u,m,XZ_SHELL_KEY_INFO,-1,out);
 struct chip chips[3];top_chips(chips);
 for(int i=0;i<3&&mode_lamps(u);i++)if(header_band(x,y,chips[i].r)){
  if(!sh_writable(m,chips[i].setting)||!sh_setting(m,chips[i].setting))return 0;
  int value=chips[i].setting==XZ_SHELL_SET_PLAY_MODE?(m->settings.play_mode==XZ_SHELL_PLAY_SINGLE?XZ_SHELL_PLAY_CONTINUE:XZ_SHELL_PLAY_SINGLE):
   chips[i].setting==XZ_SHELL_SET_AUTO_CUE?!m->settings.auto_cue:(m->settings.hot_cue_auto_load+1)%3;
  return emit(out,n,(struct xz_shell_action){XZ_SHELL_ACT_SET_SETTING,-1,value,(int)chips[i].setting});
 }
 /* ABLETON LINK: its own columns, from the top down to the header band's foot like its neighbours; below the bar
    a stem button of the top lane (2 DECKS OUTSIDE layouts) wins. The setting's other value, as the NETWORK row
    computes it from what it shows. Between it and A. CUE, and between it and the BEAT FX strip (which answers
    no touch), are XZ_SHELL_ABLETON_GAP dead columns. */
 if(header_band(x,y,link_rect(u,m))&&(y<TOP_H||!stem_button_at(u,m,x,y)))
  return emit(out,n,(struct xz_shell_action){XZ_SHELL_ACT_ABLETON_LINK,-1,!m->ableton.enabled,0});
 if(y<TOP_H)return 0;
 for(int slot=0;slot<sh_play_deck_count(m);slot++){
  int deck=sh_play_deck(m,slot);
  if(alert_on(&m->deck[deck])&&sh_inside(xz_shell_play_rect(m,XZ_SHELL_R_ALERT_BUTTON,deck),x,y)){
   n=activate(u,deck,out,n);
   return n+sh_key(u,m,XZ_SHELL_KEY_BROWSE,deck,out+n);
  }
  if(grid_edit_shown(u,m,deck))for(int i=0;i<3;i++)
   if(sh_inside(grid_button(L,u,m,deck,i),x,y))
    return emit(out,n,(struct xz_shell_action){XZ_SHELL_ACT_GRID_EDIT,deck,0,i});
 }
 if(sh_inside(zoom_box_for(u,m),x,y)){
  if(sh_deck_caps(m,sh_play_active_deck(u,m))&XZ_SHELL_CAP_GRID)u->grid_mode=!u->grid_mode;
  return 0;
 }
 for(int d=0;d<4;d++)if(sh_inside(xz_shell_stem_tab(m,d),x,y)){
  /* A tab only chooses whose stems the panel shows; the active deck stays. */
  u->stem_tab.deck=d+1;u->stem_tab.active=sh_play_active_deck(u,m);return n;
 }
 for(int slot=0;slot<sh_play_deck_count(m);slot++){
  int deck=sh_play_deck(m,slot);
  if(alert_on(&m->deck[deck])&&!is_panel(m))continue;
  if(L->grid_in_stem_row&&grid_edit_shown(u,m,deck))continue;
  if(sh_inside(xz_shell_bypass_button(u,m,deck),x,y))
   return emit(out,n,(struct xz_shell_action){XZ_SHELL_ACT_STEM_BYPASS,deck,!m->deck[deck].stem_bypass,0});
 }
 for(int slot=0;slot<sh_play_deck_count(m);slot++)for(int stem=0;stem<4;stem++){
  int deck=sh_play_deck(m,slot);
  if(alert_on(&m->deck[deck])&&!is_panel(m))break;
  if(L->grid_in_stem_row&&grid_edit_shown(u,m,deck))break;
  if(!sh_inside(xz_shell_stem_button(u,m,deck,stem),x,y))continue;
  if(!pad_row(m)){
   /* A row button decides on release: a slide set the level, a tap toggles the mute. */
   const struct xz_shell_deck *d=&m->deck[deck];
   u->down_region=XZ_SHELL_TOUCH_STEM;u->down_deck=deck;
   u->stem_touch.stem=stem;u->stem_touch.x0=x;u->stem_touch.slid=0;
   u->stem_touch.gain0=sh_has(d,XZ_SHELL_F_STEM_GAIN)?sh_min(d->stem_gain[stem],XZ_SHELL_STEM_GAIN_MAX):XZ_SHELL_STEM_GAIN_MAX;
   return n;
  }
  int muted=(m->deck[deck].stem_muted>>stem)&1;
  return emit(out,n,(struct xz_shell_action){XZ_SHELL_ACT_STEM_MUTE,deck,!muted,stem});
 }
 for(int slot=0;slot<sh_play_deck_count(m);slot++){
  int deck=sh_play_deck(m,slot);
  if(sh_inside(xz_shell_play_rect(m,XZ_SHELL_R_LANE,deck),x,y))return activate(u,deck,out,n);
  if(sh_inside(hit_up(xz_shell_play_rect(m,XZ_SHELL_R_OVERVIEW,deck)),x,y)){
   u->down_region=XZ_SHELL_TOUCH_OVERVIEW;u->down_deck=deck;
   if(sh_needle_locked(m,&m->deck[deck]))look(u,m,deck,x);
   return seek(u,m,deck,x,out,n);
  }
  if(sh_inside(xz_shell_play_rect(m,XZ_SHELL_R_TIME,deck),x,y)){
   if(!sh_writable(m,XZ_SHELL_SET_TIME_MODE)||!(sh_deck_caps(m,deck)&XZ_SHELL_CAP_SET_SETTING))return 0;
   int known;enum xz_shell_time_mode mode=time_mode_of(m,&m->deck[deck],&known);
   return emit(out,n,(struct xz_shell_action){XZ_SHELL_ACT_SET_SETTING,deck,mode==XZ_SHELL_TIME_REMAIN?XZ_SHELL_TIME_ELAPSED:XZ_SHELL_TIME_REMAIN,XZ_SHELL_SET_TIME_MODE});
  }
 }
 return n;
}
/* Sliding a stem row button, full or half height: the level follows the finger, a button's width for the whole range. */
static size_t stem_slide(struct xz_shell *u, const struct xz_shell_model *m, int x, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 int deck=u->down_deck,stem=u->stem_touch.stem;
 if(deck<0||deck>=sh_deck_count(m)||stem<0||!stem_fader(m,deck)||stem>=sh_stem_count(&m->deck[deck]))return 0;
 int dx=x-u->stem_touch.x0;
 if(!u->stem_touch.slid&&dx<STEM_SLIDE&&dx>-STEM_SLIDE)return 0;
 u->stem_touch.slid=1;
 int slot=stem_slot_of(m,deck,stem);
 int w=sh_max(1,row_button(u,m,deck,slot).w);
 int gain=sh_max(0,sh_min(XZ_SHELL_STEM_GAIN_MAX,u->stem_touch.gain0+dx*XZ_SHELL_STEM_GAIN_MAX/w));
 if(gain==m->deck[deck].stem_gain[stem])return 0;
 return emit(out,0,(struct xz_shell_action){XZ_SHELL_ACT_STEM_GAIN,deck,gain,stem});
}
static size_t play_input_model(struct xz_shell *u, const struct xz_shell_model *m, const struct xz_shell_event *e, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 if(e->kind==XZ_SHELL_ENCODER_TURN||e->kind==XZ_SHELL_ENCODER_PUSH||e->kind==XZ_SHELL_ENCODER_HOLD){
  size_t n;if(overlay_encoder(u,m,e,out,&n))return n;
  note_input(u,m);
 }
 /* A contact the overlay took stays with it until release. */
 if((e->kind==XZ_SHELL_TOUCH_MOVE||e->kind==XZ_SHELL_TOUCH_UP)&&u->deck_view.contact){
  if(e->kind==XZ_SHELL_TOUCH_UP){u->deck_view.contact=0;u->down=0;u->down_region=XZ_SHELL_TOUCH_NONE;}
  return 0;
 }
 switch(e->kind){
 case XZ_SHELL_TOUCH_DOWN:u->deck_view.contact=0;return touch_down(u,m,e->x,e->y,out);
 case XZ_SHELL_TOUCH_MOVE:
  if(u->down&&u->down_region==XZ_SHELL_TOUCH_STEM)return stem_slide(u,m,e->x,out);
  /* A touch that began by looking never turns into a search, whatever the lock does under it. */
  if(u->down&&u->down_region==XZ_SHELL_TOUCH_OVERVIEW&&u->look.on){look(u,m,u->down_deck,e->x);return 0;}
  if(u->down&&u->down_region==XZ_SHELL_TOUCH_OVERVIEW&&!sh_needle_locked(m,&m->deck[u->down_deck]))return seek(u,m,u->down_deck,e->x,out,0);
  return 0;
 case XZ_SHELL_TOUCH_UP:{
  size_t n=0;
  if(u->down&&u->down_region==XZ_SHELL_TOUCH_STEM&&!u->stem_touch.slid){
   int deck=u->down_deck,stem=u->stem_touch.stem;
   if(deck>=0&&deck<sh_deck_count(m)&&stem>=0&&stem_buttons(m,deck)&&stem<sh_stem_count(&m->deck[deck])){
    int muted=(m->deck[deck].stem_muted>>stem)&1;
    n=emit(out,0,(struct xz_shell_action){XZ_SHELL_ACT_STEM_MUTE,deck,!muted,stem});
   }
  }
  u->down=0;u->down_region=XZ_SHELL_TOUCH_NONE;u->look.on=0;
  return n;
 }
 case XZ_SHELL_ENCODER_TURN:{
  if(u->grid_mode&&(sh_deck_caps(m,sh_play_active_deck(u,m))&XZ_SHELL_CAP_GRID))
   return emit(out,0,(struct xz_shell_action){XZ_SHELL_ACT_GRID_ADJUST,sh_play_active_deck(u,m),e->delta,0});
  int zoom=u->zoom+e->delta;
  if(zoom<0)zoom=0;if(zoom>XZ_SHELL_ZOOM_MAX)zoom=XZ_SHELL_ZOOM_MAX;
  if(zoom==u->zoom)return 0;
  u->zoom=zoom;
  return emit(out,0,(struct xz_shell_action){XZ_SHELL_ACT_ZOOM,-1,zoom,0});
 }
 case XZ_SHELL_ENCODER_HOLD:
  if(sh_deck_caps(m,sh_play_active_deck(u,m))&XZ_SHELL_CAP_GRID)u->grid_mode=!u->grid_mode;
  return 0;
 default:return 0;
 }
}
static void play_render(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c) {
 struct xz_shell_model view;xz_shell_play_projection(u,m,&view);play_render_model(u,&view,c);
}
static size_t play_input(struct xz_shell *u, const struct xz_shell_model *m, const struct xz_shell_event *e, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 struct xz_shell_model view;xz_shell_play_projection(u,m,&view);return play_input_model(u,&view,e,out);
}
const struct sh_screen xz_shell_play_screen={play_render,play_input};
