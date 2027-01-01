#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
#include "four_deck_fixtures.h"
#include "shell_axis.h"
#include "shell_deck_extras.h"
#include "shell_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { STRIDE=804, BEATS=256, COLS=90000 };
static struct fx_track track;
static struct xz_shell_beat grid[4][BEATS];
static struct xz_shell_column wave[4][COLS];
static uint16_t frame_a[STRIDE*480], frame_b[STRIDE*480];
static unsigned cases, failures;

static uint16_t rgb565(uint32_t c){return (uint16_t)(((c>>8)&0xf800)|((c>>5)&0x7e0)|((c>>3)&31));}
static void render(const struct xz_shell *u,const struct xz_shell_model *m,uint16_t *pixels){
 struct xz_shell old=*u;struct xz_shell_model original=*m;
 for(int i=0;i<STRIDE*480;i++)pixels[i]=0xa55a;
 assert(xz_shell_render(u,m,pixels,STRIDE));
 assert(!memcmp(u,&old,sizeof old)&&!memcmp(m,&original,sizeof original));
 for(int y=0;y<480;y++)for(int x=800;x<STRIDE;x++)assert(pixels[y*STRIDE+x]==0xa55a);
}
static int32_t beat_ms(int bpm_x100,int beat){
 return (int32_t)(((int64_t)beat*6000000+bpm_x100/2)/bpm_x100);
}
static void setup_deck(struct xz_shell_deck *k,int d,int bpm_x100,int tempo_x100,int head_beat){
 memset(wave[d],0,sizeof wave[d]);
 for(int i=0;i<BEATS;i++){
  int32_t ms=beat_ms(bpm_x100,i);
  grid[d][i]=(struct xz_shell_beat){ms,(uint8_t)(1+i%4)};
  if(ms>=0&&ms<COLS)wave[d][ms]=(struct xz_shell_column){255,255,255};
 }
 k->known=XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED)|XZ_SHELL_KNOWN(XZ_SHELL_F_ELAPSED)|
  XZ_SHELL_KNOWN(XZ_SHELL_F_TOTAL)|XZ_SHELL_KNOWN(XZ_SHELL_F_PLAYING)|
  XZ_SHELL_KNOWN(XZ_SHELL_F_TRACK_BPM)|XZ_SHELL_KNOWN(XZ_SHELL_F_BPM)|
  XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO)|XZ_SHELL_KNOWN(XZ_SHELL_F_GRID)|
  XZ_SHELL_KNOWN(XZ_SHELL_F_WAVE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE)|
  XZ_SHELL_KNOWN(XZ_SHELL_F_MASTER)|XZ_SHELL_KNOWN(XZ_SHELL_F_SYNC)|
  XZ_SHELL_KNOWN(XZ_SHELL_F_SYNC_STATUS);
 k->loaded=1;k->total_ms=COLS;k->playing=0;k->elapsed_at_ms=0;k->elapsed_fraction_ms=0;
 k->track_bpm_x100=bpm_x100;k->tempo_x100=tempo_x100;
 k->bpm_x100=(int32_t)(((int64_t)bpm_x100*(10000+tempo_x100)+5000)/10000);
 k->elapsed_ms=grid[d][head_beat].ms;
 k->grid=grid[d];k->grid_count=BEATS;
 k->wave=(struct xz_shell_wave){wave[d],COLS,COLS};
 k->stems=k->wave;
}
static int check_tick(const uint16_t *px,struct xz_shell_rect lane,int x,int down){
 return px[(lane.y+lane.h-1)*STRIDE+x]==rgb565(down?SH_RED:SH_WHITE);
}
static int check_tick_near(const uint16_t *px,struct xz_shell_rect lane,int x,int down){
 for(int dx=-1;dx<=1;dx++)if(x+dx>=98&&x+dx<798&&check_tick(px,lane,x+dx,down))return 1;
 return 0;
}
static int check_impulse(const uint16_t *px,struct xz_shell_rect lane,int view_decks,int x){
 int title_h=view_decks==4?20:0;
 int cy=lane.y+title_h+(lane.h-title_h)/2;
 for(int dx=-1;dx<=1;dx++)if(x+dx>=lane.x&&x+dx<lane.x+lane.w&&px[cy*STRIDE+x+dx]!=0)return 1;
 return 0;
}

/* Pitch fader scales the waveform smoothly around the playhead. */
static void test_pitch_fader_scales_smoothly(void){
 static const int pps_values[]={32,48,64,96,128,192,256};
 static const int tempos[]={-5000,-1600,-600,0,600,1600,5000,10000};
 for(int zoom=0;zoom<7;zoom++)for(int mode=0;mode<2;mode++){
  struct xz_shell u;struct xz_shell_model m,view;
  xz_shell_init(&u);fx_model_four_players(&m,&track);
  u.play_decks=2;u.zoom=zoom;u.display.wave_color=mode?XZ_SHELL_WAVE_STEMS:XZ_SHELL_WAVE_3BAND;
  m.sides_extra=0;m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_HIDDEN;
  int ph=98+700/2,prev_dx=INT32_MAX;
  for(unsigned t=0;t<sizeof tempos/sizeof tempos[0];t++){
   setup_deck(&m.deck[0],0,12000,tempos[t],16);
   setup_deck(&m.deck[1],1,12000,tempos[t],16);
   xz_shell_play_projection(&u,&m,&view);
   render(&u,&m,frame_a);
   struct xz_shell_rect lane=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,0);
   struct sh_wave_axis ax=sh_axis(pps_values[zoom],&m.deck[0]);
   int dx=(int)(sh_axis_px(ax,grid[0][17].ms)-sh_axis_px(ax,grid[0][16].ms));
   cases++;
   if(dx>prev_dx){failures++;fprintf(stderr,"FAIL non-monotonic pitch scaling zoom=%d tempo=%d dx=%d prev=%d\n",zoom,tempos[t],dx,prev_dx);}
   prev_dx=dx;
   if(ph+dx<798){
    cases++;
    if(!check_tick(frame_a,lane,ph+dx,0)||!check_impulse(frame_a,lane,2,ph+dx)){
     failures++;fprintf(stderr,"FAIL pitch-scaled beat/impulse mismatch zoom=%d mode=%d tempo=%d x=%d\n",zoom,mode,tempos[t],ph+dx);
    }
   }
  }
 }
}

/* 89 BPM vs 178 BPM: identical real-time scroll speed and 1:2 beat alignment. */
static void test_89_vs_178_alignment_and_scroll(void){
 static const int pps_values[]={32,48,64,96,128,192,256};
 for(int view_decks=2;view_decks<=4;view_decks+=2)
 for(int position=0;position<2;position++)
 for(int zoom=0;zoom<7;zoom++)
 for(int stem=0;stem<2;stem++){
  struct xz_shell u;struct xz_shell_model m,view;
  xz_shell_init(&u);fx_model_four_players(&m,&track);
  u.play_decks=view_decks;u.zoom=zoom;
  u.display.wave_position=(enum xz_shell_wave_position)position;
  u.display.wave_color=stem?XZ_SHELL_WAVE_STEMS:XZ_SHELL_WAVE_3BAND;
  m.sides_extra=0;m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_HIDDEN;
  /* Deck 0: 89 BPM at 0%, head on beat 16 (bar downbeat).
     Deck 1: 178 BPM at 0%, head on beat 32 (exact same wall-clock ms, 2x beat index).
     Deck 2: 89 BPM pitched +1.12% (~90 BPM), head on beat 16.
     Deck 3: 180 BPM at 0%, head on beat 32. */
  setup_deck(&m.deck[0],0,8900,0,16);
  setup_deck(&m.deck[1],1,17800,0,32);
  setup_deck(&m.deck[2],2,8900,112,16);
  setup_deck(&m.deck[3],3,18000,0,32);
  xz_shell_play_projection(&u,&m,&view);
  render(&u,&m,frame_a);
  struct xz_shell_rect l89=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,0);
  struct xz_shell_rect l178=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,1);
  int ph=98+(position==XZ_SHELL_POSITION_LEFT?700*27/100:350);
  struct sh_wave_axis ax89=sh_axis(pps_values[zoom],&m.deck[0]);
  struct sh_wave_axis ax178=sh_axis(pps_values[zoom],&m.deck[1]);
  /* Every beat k of 89 BPM aligns pixel-for-pixel with beat 2*k of 178 BPM across the visible lane. */
  for(int k=1;k<=4;k++){
   int64_t d89=sh_axis_px(ax89,grid[0][16+k].ms)-sh_axis_px(ax89,grid[0][16].ms);
   int64_t d178=sh_axis_px(ax178,grid[1][32+2*k].ms)-sh_axis_px(ax178,grid[1][32].ms);
   cases++;
   if(d89!=d178){failures++;fprintf(stderr,"FAIL 89 vs 178 beat %d offset mismatch zoom=%d d89=%lld d178=%lld\n",k,zoom,(long long)d89,(long long)d178);}
   int x=ph+(int)d89;
   if(x>=98&&x<796){
    int down89=(k%4)==0, down178=((2*k)%4)==0;
    cases++;
    if(!check_tick(frame_a,l89,x,down89)||!check_tick(frame_a,l178,x,down178)||
       !check_impulse(frame_a,l89,view_decks,x)||!check_impulse(frame_a,l178,view_decks,x)){
     failures++;fprintf(stderr,"FAIL 89 vs 178 rendered alignment view=%d k=%d zoom=%d pos=%d stem=%d x=%d\n",view_decks,k,zoom,position,stem,x);
    }
   }
  }
  /* 89 BPM pitched +1.12% (~90 BPM) vs 180 BPM at 0% in 4-deck view. */
  if(view_decks==4){
   struct xz_shell_rect l89p=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,2);
   struct xz_shell_rect l180=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,3);
   struct sh_wave_axis ax89p=sh_axis(pps_values[zoom],&m.deck[2]);
   int dx=(int)(sh_axis_px(ax89p,grid[2][17].ms)-sh_axis_px(ax89p,grid[2][16].ms));
   int x=ph+dx;
   if(x>=98&&x<796){
    cases++;
    if(!check_tick(frame_a,l89p,x,0)||!check_tick_near(frame_a,l180,x,0)){
     failures++;fprintf(stderr,"FAIL 89(+1.12%%) vs 180 alignment zoom=%d pos=%d stem=%d x=%d\n",zoom,position,stem,x);
    }
   }
  }
  /* After 100 ms of wall-clock playback, 89 BPM and 178 BPM advance by the same pixel count. */
  m.clock_ms=1000;
  for(int d=0;d<4;d++){m.deck[d].playing=1;m.deck[d].elapsed_at_ms=1000;}
  m.clock_ms=1100;
  render(&u,&m,frame_b);
  int x_after=ph+(int)(sh_axis_px(ax89,grid[0][17].ms)-sh_axis_px(ax89,grid[0][16].ms+100));
  if(x_after>=98&&x_after<796){
   cases++;
   if(!check_tick(frame_b,l89,x_after,0)||!check_tick(frame_b,l178,x_after,0)){
    failures++;fprintf(stderr,"FAIL 89 vs 178 scroll speed mismatch view=%d zoom=%d pos=%d x_after=%d\n",view_decks,zoom,position,x_after);
   }
  }
 }
}

/* The phase meter names the master, so it changes with a handover; its box is left out of the comparison. */
static int in_meter(int x,int y,struct xz_shell_rect lane){
 int ph=98+350;
 return y<lane.y+11&&x>=ph+10-2*(10+SH_METER_FULL_W)&&x<ph+10+SH_METER_FULL_W&&x!=ph;
}
/* 120 BPM at +6.67% aligns with 128 BPM at 0%; master handover and SYNC flags do not move the lane. */
static void test_beatmatch_and_master_handover(void){
 struct xz_shell u;struct xz_shell_model m,view;
 xz_shell_init(&u);fx_model_four_players(&m,&track);
 u.play_decks=2;u.zoom=3;m.sides_extra=0;m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_HIDDEN;
 setup_deck(&m.deck[0],0,12000,667,16); /* 120 BPM @ +6.67% = 128.00 BPM */
 setup_deck(&m.deck[1],1,12800,0,16);   /* 128 BPM @ 0.00% = 128.00 BPM */
 m.deck[0].master=1;m.deck[1].master=0;m.deck[1].sync=1;m.deck[1].sync_status=XZ_SHELL_SYNC_LOCKED;
 xz_shell_play_projection(&u,&m,&view);
 render(&u,&m,frame_a);
 struct xz_shell_rect l0=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,0);
 struct xz_shell_rect l1=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,1);
 int ph=98+350;
 for(int k=1;k<=4;k++){
  int x=ph+(int)(sh_axis_px(sh_axis(96,&m.deck[1]),grid[1][16+k].ms)-sh_axis_px(sh_axis(96,&m.deck[1]),grid[1][16].ms));
  int down=(k%4)==0;
  cases++;
  if(!check_tick(frame_a,l0,x,down)||!check_tick(frame_a,l1,x,down)||
     !check_impulse(frame_a,l0,2,x)||!check_impulse(frame_a,l1,2,x)){
   failures++;fprintf(stderr,"FAIL 120(+6.67%%) vs 128 beat %d alignment x=%d\n",k,x);
  }
 }
 /* Master handover: Deck 0 -> Deck 1, toggle SYNC flags, change display BPM: zero lane pixel change. */
 m.deck[0].master=0;m.deck[1].master=1;
 m.deck[0].sync=1;m.deck[0].sync_status=XZ_SHELL_SYNC_LOCKED;m.deck[0].sync_master_deck=1;
 m.deck[1].sync=0;m.deck[1].sync_status=XZ_SHELL_SYNC_OFF;m.deck[1].sync_master_deck=-1;
 m.deck[0].bpm_x100=12999;m.deck[1].bpm_x100=12701;
 render(&u,&m,frame_b);
 for(int d=0;d<2;d++){
  struct xz_shell_rect lane=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,d);
  int diff=0;
  for(int y=lane.y;y<lane.y+lane.h;y++)for(int x=lane.x;x<lane.x+lane.w;x++)if(!in_meter(x,y,lane))diff+=frame_a[y*STRIDE+x]!=frame_b[y*STRIDE+x];
  cases++;
  if(diff){failures++;fprintf(stderr,"FAIL master handover jumped lane %d by %d pixels\n",d+1,diff);}
 }
}

/* A DECK 1/2 that SYNC holds far from its slider (123 BPM under a 174.1 BPM master, slider at +8.35 %, seen on a unit on
   2027-01-01): the frame's tempo is the slider's, so the lane goes by the speed of the sound. Beats stand above beats, and
   the lane scrolls with the other one. The speed unknown: the frame's tempo, as before. */
static void test_sync_far_from_the_slider(void){
 static const int pps_values[]={32,48,64,96,128,192,256};
 for(int zoom=0;zoom<7;zoom++)for(int stem=0;stem<2;stem++){
  struct xz_shell u;struct xz_shell_model m,view;
  xz_shell_init(&u);fx_model_four_players(&m,&track);
  u.play_decks=2;u.zoom=zoom;u.display.wave_color=stem?XZ_SHELL_WAVE_STEMS:XZ_SHELL_WAVE_3BAND;
  m.sides_extra=0;m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_HIDDEN;
  setup_deck(&m.deck[0],0,17410,0,16);setup_deck(&m.deck[1],1,12300,835,16);
  m.deck[0].master=1;m.deck[1].master=0;m.deck[1].sync=1;m.deck[1].bpm_x100=17410;
  m.deck[0].pitch_rate_ppm=1000000;m.deck[1].pitch_rate_ppm=1415447;
  xz_shell_play_projection(&u,&m,&view);render(&u,&m,frame_a);
  struct xz_shell_rect l0=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,0),l1=xz_shell_play_rect(&view,XZ_SHELL_R_LANE,1);
  struct sh_wave_axis ax=sh_axis(pps_values[zoom],&m.deck[0]);int ph=98+350;
  for(int k=-4;k<=4;k++){
   int x=ph+(int)(sh_axis_px(ax,grid[0][16+k].ms)-sh_axis_px(ax,grid[0][16].ms));
   if(!k||x<99||x>796)continue;
   cases++;
   if(!check_tick_near(frame_a,l0,x,k%4==0)||!check_tick_near(frame_a,l1,x,k%4==0)){failures++;fprintf(stderr,"FAIL synced far from the slider: beat %d zoom=%d stem=%d x=%d\n",k,zoom,stem,x);}
  }
  m.deck[1].pitch_rate_ppm=0;cases++;
  if(sh_axis(96,&m.deck[1]).rate!=10835u){failures++;fprintf(stderr,"FAIL speed unknown: not the frame's tempo\n");}
 }
}

int main(void){
 fx_track_build(&track,7);
 test_pitch_fader_scales_smoothly();
 test_89_vs_178_alignment_and_scroll();
 test_beatmatch_and_master_handover();
 test_sync_far_from_the_slider();
 printf("RESULT realtime pitch-scaled waveform cases=%u failures=%u\n",cases,failures);
 return failures?1:0;
}
