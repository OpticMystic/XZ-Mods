/* SPDX-License-Identifier: MIT */
/* Reuse the exact guarded native-memory fixture, not firmware or a live device. */
#define main existing_shell_model_checks
#include "../test_shell_model.c"
#undef main
#include "classic_mixer_runtime.c"
static struct xz_extra_decks fixture_extra;
static unsigned repaints,acquires,releases,active_holds;
static int fixture_layout=XZ_LAYOUT_MIXER;
/* This fixture flag represents a live global window, not a latched message ID. */
static int fixture_window_up;
int xz_stock_dialog_active(void){return fixture_window_up;}
int xz_deck_layout_get(void){return fixture_layout;}
static struct xz_extra_column wave_columns[188];
int xz_read_memory(uint32_t address,void *out,size_t count){return read_memory(address,out,count);}
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){
 assert(!active_holds&&!hold->analysis[0]&&!hold->analysis[1]);
 *out=fixture_extra;hold->analysis[0]=wave_columns;active_holds=1;acquires++;return out->route_up;
}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){
 if(hold->analysis[0]){assert(active_holds);active_holds=0;releases++;hold->analysis[0]=NULL;}
 for(int i=0;i<2;i++){out->deck[i].wave.columns=NULL;out->deck[i].grid=NULL;}
}
void xz_native_skin_request_repaint(void){repaints++;}
/* The native theme map: off unless a test turns it on; then it flips the low bits of each mapped pixel. */
static int fixture_theme;static unsigned mapped_pixels;
int xz_mods_native_style_v1(void){return fixture_theme;}
void xz_mods_native_pixels_v1(uint16_t *p,uint32_t n){mapped_pixels+=n;for(uint32_t i=0;i<n;i++)p[i]^=0x0841;}
/* 2 DECKS following the sides: a pixel of a side's half (column x 0..129, y 18..159 / 160..308; panel from y 309). */
static int in_half(int side,int x,int y){
 return (x<130&&y>=xz_classic_column_half_y(side)&&y<xz_classic_column_half_y(side)+xz_classic_column_half_h(side))||
        (y>=309&&x>=side*400&&x<side*400+400);
}
static uint16_t pair_base[800*480],pair_plain[800*480];
static void pair_fill(uint16_t *p){for(unsigned i=0;i<800*480;i++)p[i]=pair_base[i];}
/* Pixels the frame changed, each inside a half of sides; returns how many. */
static unsigned pair_changed(const uint16_t *p,unsigned sides){
 unsigned n=0;
 for(int y=0;y<480;y++)for(int x=0;x<800;x++)if(p[y*800+x]!=pair_base[y*800+x]){
  assert(((sides&1u)&&in_half(0,x,y))||((sides&2u)&&in_half(1,x,y)));n++;
 }
 return n;
}
static uint16_t pixels[800*480],footer_pixels[300*34];
static int band_worker_run;
static void *band_worker(void *unused){
 (void)unused;
 while(__atomic_load_n(&band_worker_run,__ATOMIC_ACQUIRE))if(!xz_classic_mixer_runtime_draw()){struct timespec rest={0,50000};nanosleep(&rest,NULL);}
 return NULL;
}
int main(void){
 fixture();fixture_window_up=0;fixture_extra.route_up=1;
 for(unsigned i=0;i<188;i++)wave_columns[i]=(struct xz_extra_column){150,80,40};
 fixture_extra.deck[0].loaded=1;fixture_extra.deck[0].known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE);
 fixture_extra.deck[0].wave=(struct xz_extra_wave){wave_columns,188,300000,270};
 assert(!xz_classic_mixer_runtime_start());
 const struct xz_classic_mixer_key keys[2]={{1,"4A","2A",-21},{1,"9B","9B",0}};
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1000,keys));
 assert(xz_classic_mixer_runtime_visible());
 assert(!active_holds&&acquires==releases&&xz_classic_mixer_runtime_layout()==XZ_LAYOUT_MIXER);
 unsigned wave_pixels=0;for(int y=441;y<473;y++)for(int x=6;x<194;x++)if(pixels[y*800+x]!=pixels[y*800])wave_pixels++;
 assert(wave_pixels>188);
 assert(native.deck[0].auto_cue&&(native.deck[0].known&K(AUTO_CUE)));
 assert(!strcmp(native.deck[0].key,"4A"));
 unsigned reads=read_calls;
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1050,keys)&&read_calls==reads);
 for(unsigned i=0;i<300*34;i++)footer_pixels[i]=(uint16_t)(i+1);
 xz_classic_mixer_native_overview(0,footer_pixels,300*34,7,423);
 xz_classic_mixer_native_overview(1,footer_pixels,300*34,407,423);
 int x,y;
 assert(xz_classic_mixer_runtime_native_point(0,299,33,&x,&y)&&x==306&&y==456);
 assert(xz_classic_mixer_runtime_native_point(1,0,0,&x,&y)&&x==407&&y==423);
 assert(!xz_classic_mixer_runtime_native_point(2,0,0,&x,&y));
 xz_classic_mixer_native_overview(0,footer_pixels,300*34,407,423);
 xz_classic_mixer_native_overview(0,footer_pixels,300*34-1,7,423);
 assert(xz_classic_mixer_runtime_native_point(0,299,33,&x,&y)&&x==306);
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1100,keys)&&read_calls>reads);
 assert(overview_sequence[0]&&overview_sequence[1]);
 assert(!memcmp(overview[0],footer_pixels,sizeof footer_pixels));
 /* A load invalidates old native overview pixels even if the capture lock is busy. */
 put16(title_record(0)+0x22,'X');put32(total(0)+0xc,999);
 pthread_mutex_lock(&overview_mutex);
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1200,keys));
 assert(!overview_sequence[0]&&(pending_invalidation&1));
 pthread_mutex_unlock(&overview_mutex);
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1210,keys));
 assert(!overview_sequence[0]&&!pending_invalidation);
 xz_classic_mixer_native_overview(0,footer_pixels,300*34,7,423);
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1220,keys)&&overview_sequence[0]);
 /* The side column: four tags beside the lanes (MIXER: 3 1 2 4), and the band's top rows cleared. */
 for(int y=309;y<311;y++)for(int x=0;x<800;x++)assert(!pixels[y*800+x]);
 int tags=0;for(int y=22;y<309;y++)for(int x=0;x<130;x++)tags+=pixels[y*800+x]!=0;
 assert(tags>3000);
 /* Decks 3 and 4 down with DECK VIEW four: the band stays, decks 3 and 4 NOT CONNECTED; never a hide. */
 unsigned before=repaints;
 fixture_extra.route_up=0;
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1230,keys));
 assert(xz_classic_mixer_runtime_visible()&&repaints==before&&!active_holds&&acquires==releases);
 uint16_t dim=(uint16_t)(((0x16>>3)<<11)|((0x1c>>2)<<5)|(0x26>>3));
 assert(pixels[312*800+60]==dim&&pixels[312*800+660]==dim&&pixels[312*800+260]!=dim);
 fixture_extra.route_up=1;
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1300,keys));
 fixture_window_up=1;
 assert(!xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1400,keys));
 assert(!xz_classic_mixer_runtime_visible());
 assert(!active_holds&&acquires==releases);
 fixture_layout=XZ_LAYOUT_TWO;unsigned held_before=acquires;
 assert(!xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1450,keys)&&held_before==acquires);
 fixture_layout=XZ_LAYOUT_FOUR;

 /* 2 DECKS following the sides. */
 fixture_window_up=0;fixture_layout=XZ_LAYOUT_TWO;
 fixture_extra.route_up=1;fixture_extra.left_on_3=1;fixture_extra.right_on_4=0;
 fixture_extra.deck[0].known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_TITLE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY);
 snprintf(fixture_extra.deck[0].title,sizeof fixture_extra.deck[0].title,"Fixture");strcpy(fixture_extra.deck[0].key,"8A");
 fixture_extra.deck[1]=fixture_extra.deck[0];
 for(unsigned i=0;i<800*480;i++)pair_base[i]=(uint16_t)(i*2654435761u>>9);
 /* Four decks: only the band y 309..479 and the side column, the bounds ui_runtime.c overlay_mark_mixer() gives the
    receiver for its partial flips. */
 fixture_layout=XZ_LAYOUT_FOUR;pair_fill(pixels);
 assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1900,keys));
 for(int y=0;y<XZ_CLASSIC_HALF_PANEL_Y;y++)for(int x=0;x<800;x++)
  if(!(x<XZ_CLASSIC_COLUMN_X+XZ_CLASSIC_COLUMN_W&&y>=XZ_CLASSIC_COLUMN_Y&&y<XZ_CLASSIC_COLUMN_Y+XZ_CLASSIC_COLUMN_H))
   assert(pixels[y*800+x]==pair_base[y*800+x]);
 /* Inside those bounds every pixel is the mods' own, whatever stock had drawn there: the same frame over another
    stock picture is the same band and column, live and with decks 3 and 4 NOT CONNECTED. That is what lets the
    receiver drop stock's flips under them (xz_mods_overlay_owned_v1, xz_classic_flip.h). */
 {
  static uint16_t other[800*480];
  for(int down=0;down<2;down++){
   fixture_extra.route_up=!down;
   pair_fill(pixels);assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1900,keys));
   for(unsigned i=0;i<800*480;i++)other[i]=(uint16_t)~pair_base[i];
   assert(xz_classic_mixer_runtime_frame(other,800,800*480,1,0,1900,keys));
   for(int y=0;y<480;y++)for(int x=0;x<800;x++){
    int owned=y>=XZ_CLASSIC_HALF_PANEL_Y||(x<XZ_CLASSIC_COLUMN_X+XZ_CLASSIC_COLUMN_W&&y>=XZ_CLASSIC_COLUMN_Y&&y<XZ_CLASSIC_COLUMN_Y+XZ_CLASSIC_COLUMN_H);
    if(owned&&other[y*800+x]!=pixels[y*800+x]){fprintf(stderr,"FAIL four decks (route %s): stock shows through the band or column at %d,%d\n",down?"down":"up",x,y);assert(0);}
   }
  }
  fixture_extra.route_up=1;
 }
 /* ---- the native model comes from the worker, the overviews are made once ---- */
 {
  static uint16_t direct[800*480];
  uint32_t t=100000;fixture_layout=XZ_LAYOUT_FOUR;fixture_extra.route_up=1;
  /* Nobody has asked for a while: the worker leaves the player's memory alone. */
  unsigned was=read_calls;assert(!xz_classic_mixer_runtime_refresh(t)&&read_calls==was);
  pair_fill(pixels);assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&read_calls>was); /* no worker yet: its own */
  /* Ten seconds of paints 33 ms apart with the worker by every 50 ms: not one read on the painting thread. */
  unsigned painting=0,working=0,gathers=0,paints=0;uint32_t next_paint=t+33,next_work=t+50;
  for(t+=1;t<110000;t++){
   if(t==next_work){was=read_calls;gathers+=(unsigned)xz_classic_mixer_runtime_refresh(t);working+=read_calls-was;next_work+=50;}
   if(t==next_paint){was=read_calls;assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));painting+=read_calls-was;paints++;next_paint+=33;}
  }
  printf("four decks, ten seconds: %u paints with %u guarded reads of their own, %u gathers by the worker with %u\n",paints,painting,gathers,working);
  if(painting>150){fprintf(stderr,"FAIL the band's paint still reads the native decks' model on the stock interface thread\n");assert(0);}
  assert(gathers>=90&&gathers<=110&&native.deck[0].auto_cue&&!strcmp(native.deck[0].key,"4A")&&!strcmp(native.deck[1].key,"9B"));
  /* The worker's model is what the paint's own would be: the same pixels. */
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));memcpy(direct,pixels,sizeof direct);
  native_worker_ms=0;refreshed=0;was=read_calls;
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&read_calls>was&&!memcmp(direct,pixels,sizeof direct));
  /* The worker is at it, or late: the paint keeps the last model; later than FRESH it gathers for itself again. */
  t+=1000;gathering=1;was=read_calls;assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&read_calls==was);
  assert(!xz_classic_mixer_runtime_refresh(t));gathering=0;
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&read_calls>was);
  /* A track loaded between two gathers no paint saw: the old overview is dropped with the next paint all the same. */
  t+=100;xz_classic_mixer_native_overview(0,footer_pixels,300*34,7,423);
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&overview_sequence[0]);
  put16(title_record(0)+0x22,'Z');put32(total(0)+0xc,1001);
  assert(xz_classic_mixer_runtime_refresh(t+80)&&xz_classic_mixer_runtime_refresh(t+160));
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+170,keys)&&!overview_sequence[0]);
  /* The key names are the paint's own, never a pointer the worker keeps. */
  const struct xz_classic_mixer_key none[2]={{0}};
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+171,none)&&!native.deck[0].key&&!(native.deck[0].known&K(KEY)));
  /* Overviews made once and copied: the same pixels as made on every draw, and remade when their source changes. */
  t+=1000;for(unsigned i=0;i<300*34;i++)footer_pixels[i]=(uint16_t)(i*40503u);
  for(int d=0;d<2;d++)xz_classic_mixer_native_overview(d,footer_pixels,300*34,7+400*d,423);
  static struct xz_extra_column long_wave[2][5000];
  for(unsigned i=0;i<5000;i++){long_wave[0][i]=(struct xz_extra_column){(uint8_t)(i*7),(uint8_t)(i*13),(uint8_t)(i*29)};long_wave[1][i]=(struct xz_extra_column){(uint8_t)(i*3),(uint8_t)(i*5),(uint8_t)(i*11)};}
  struct xz_extra_deck kept[2]={fixture_extra.deck[0],fixture_extra.deck[1]};
  for(int side=0;side<2;side++){
   struct xz_extra_deck *x=&fixture_extra.deck[side];x->loaded=1;x->known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE);
   x->wave=(struct xz_extra_wave){long_wave[side],5000,300000,381};x->jog_content_epoch=5u+(unsigned)side;
  }
  for(int step=0;step<6;step++){
   if(step==1)fixture_extra.deck[0].jog_content_epoch++;
   if(step==2){const uint32_t colors[3]={0xff0000,0x00ff00,0x0000ff};xz_layered_band_configure(colors);}
   if(step==3)fixture_extra.deck[1].wave=(struct xz_extra_wave){long_wave[0],4000,240000,500};
   if(step==4){for(unsigned i=0;i<300*34;i++)footer_pixels[i]=(uint16_t)(i*2221u);xz_classic_mixer_native_overview(1,footer_pixels,300*34,407,423);}
   if(step==5)xz_layered_band_configure(NULL);
   assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));
   for(int side=0;side<2;side++)assert(extra_fit_key[side].columns==fixture_extra.deck[side].wave.columns&&native_fit_sequence[side]==overview_sequence[side]&&overview_sequence[side]);
   struct xz_classic_mixer_view v={.native=native.deck,.extra=&fixture_extra,.now_ms=t,.layout=XZ_LAYOUT_FOUR,.native_overview={overview[0],overview[1]}};
   memcpy(direct,pixels,sizeof direct);assert(xz_classic_mixer_draw(direct,800,800*480,&v));
   assert(!memcmp(direct+311*800,pixels+311*800,169*800*sizeof *pixels));
  }
  /* Made once: with nothing changed the sources are not read again. */
  memset(long_wave,0,sizeof long_wave);memcpy(direct,pixels,sizeof direct);
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));
  if(memcmp(direct,pixels,sizeof direct)){fprintf(stderr,"FAIL the band resamples the DECK 3/4 overviews on every paint\n");assert(0);}
  fixture_extra.deck[0]=kept[0];fixture_extra.deck[1]=kept[1];
 }
 /* ---- the band and the side column are drawn by the worker, a paint copies them ---- */
 {
  static uint16_t want[800*480],before[800*480];
  uint32_t t=200000;fixture_layout=XZ_LAYOUT_FOUR;fixture_extra.route_up=1;
  struct xz_extra_deck kept=fixture_extra.deck[0];
  fixture_extra.deck[0].loaded=1;fixture_extra.deck[0].playing=1;fixture_extra.deck[0].total_ms=600000;
  fixture_extra.deck[0].known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_PLAYING)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIME_MODE);
  /* No worker: every paint draws for itself, as before. */
  uint32_t own=xz_classic_band_cost_v1[2];unsigned was=acquires;
  for(int i=0;i<4;i++){t+=33;assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));}
  assert(xz_classic_band_cost_v1[2]==own+4&&acquires==was+4&&!xz_classic_band_cost_v1[1]);
  /* Its first visit makes the buffers; the next paint still draws for itself and has a picture from then on. */
  assert(xz_classic_mixer_runtime_asked()&&xz_classic_mixer_runtime_draw()&&!xz_classic_mixer_runtime_asked()&&!xz_classic_mixer_runtime_draw());
  t+=33;assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&xz_classic_band_cost_v1[2]==own+5);
  /* From then on a paint takes no DECK 3/4 snapshot, reads nothing and draws nothing: it shows what the worker drew
     for the paint before it, every pixel, and nothing outside the band and the column. */
  unsigned moved=0;own=xz_classic_band_cost_v1[2];
  for(int i=0;i<200;i++){
   fixture_extra.deck[0].elapsed_ms=i*33;
   pthread_mutex_lock(&state_mutex);assert(band_draw(want,800,800*480,0,XZ_LAYOUT_FOUR,t,keys)>0);pthread_mutex_unlock(&state_mutex);
   assert(xz_classic_mixer_runtime_asked()&&xz_classic_mixer_runtime_draw());
   moved+=memcmp(want,before,sizeof want)!=0;memcpy(before,want,sizeof want);
   t+=33;was=acquires;unsigned reads_was=read_calls;pair_fill(pixels);
   assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));
   if(acquires!=was||read_calls!=reads_was||xz_classic_band_cost_v1[2]!=own){fprintf(stderr,"FAIL a four-deck paint draws the band on the stock interface thread while the worker keeps a picture\n");assert(0);}
   for(int y=0;y<480;y++)for(int x=0;x<800;x++){
    int in=y>=XZ_CLASSIC_HALF_PANEL_Y||(x<XZ_CLASSIC_COLUMN_X+XZ_CLASSIC_COLUMN_W&&y>=XZ_CLASSIC_COLUMN_Y&&y<XZ_CLASSIC_COLUMN_Y+XZ_CLASSIC_COLUMN_H);
    assert(pixels[y*800+x]==(in?want:pair_base)[y*800+x]);
   }
  }
  if(moved<=30||xz_classic_band_cost_v1[1]!=200){fprintf(stderr,"FAIL moved %u copied %u\n",moved,xz_classic_band_cost_v1[1]);assert(0);}
  /* The worker is kept off its cores: the last picture until FRESH, then the paint draws for itself again. */
  own=xz_classic_band_cost_v1[2];
  t+=100;assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&xz_classic_band_cost_v1[2]==own);
  t+=100;was=acquires;assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&xz_classic_band_cost_v1[2]==own+1&&acquires==was+1);
  /* It lost the processor in the middle of a picture, lock and all: the band stays up with the picture there is, the
     paint waits for nobody and stock's panels never come through. */
  pthread_mutex_lock(&state_mutex);picture_state=PICTURE_DRAWING;
  for(int i=0;i<20;i++){
   t+=100;pair_fill(pixels);
   if(!xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)||pixels[400*800+400]==pair_base[400*800+400]){fprintf(stderr,"FAIL the band drops out while the worker draws\n");assert(0);}
  }
  picture_state=PICTURE_ASKED;pthread_mutex_unlock(&state_mutex);
  /* A new view or theme shows with the paint that sees it, never in the old one's picture. */
  assert(xz_classic_mixer_runtime_draw());
  fixture_layout=XZ_LAYOUT_MIXER;t+=10;own=xz_classic_band_cost_v1[2];
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&xz_classic_mixer_runtime_layout()==XZ_LAYOUT_MIXER&&xz_classic_band_cost_v1[2]==own+1);
  pthread_mutex_lock(&state_mutex);assert(band_draw(want,800,800*480,0,XZ_LAYOUT_MIXER,t,keys)>0);pthread_mutex_unlock(&state_mutex);
  assert(!memcmp(want+309*800,pixels+309*800,171*800*sizeof *want));
  assert(xz_classic_mixer_runtime_draw());t+=10;own=xz_classic_band_cost_v1[2];
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,7,t,keys)&&xz_classic_band_cost_v1[2]==own+1);
  /* A stock window, or nothing eligible: hidden at once whatever picture there is. */
  assert(xz_classic_mixer_runtime_draw());fixture_window_up=1;t+=10;
  assert(!xz_classic_mixer_runtime_frame(pixels,800,800*480,1,7,t,keys)&&!xz_classic_mixer_runtime_visible());fixture_window_up=0;
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,7,t,keys)&&xz_classic_mixer_runtime_visible());
  assert(!xz_classic_mixer_runtime_frame(pixels,800,800*480,0,7,t,keys)&&!xz_classic_mixer_runtime_visible());
  /* A real worker beside the painter, a thousand paints: the band in every one. */
  fixture_layout=XZ_LAYOUT_FOUR;band_worker_run=1;pthread_t worker;assert(!pthread_create(&worker,NULL,band_worker,NULL));
  uint32_t copied=xz_classic_band_cost_v1[1];
  for(int i=0;i<1000;i++){
   t+=3;assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));
   struct timespec rest={0,200000};nanosleep(&rest,NULL);
  }
  __atomic_store_n(&band_worker_run,0,__ATOMIC_RELEASE);pthread_join(worker,NULL);
  assert(xz_classic_band_cost_v1[1]>copied+500&&!active_holds&&acquires==releases);
  /* Stopped and started again: no picture of the earlier run. */
  xz_classic_mixer_runtime_stop();assert(!xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));
  assert(!xz_classic_mixer_runtime_start()&&!picture[0].valid&&!picture[1].valid);
  own=xz_classic_band_cost_v1[2];assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys)&&xz_classic_band_cost_v1[2]==own+1);
  fixture_extra.deck[0]=kept;
  puts("PASS the four-deck band comes from the worker: 200 paints with no snapshot, no read and no drawing of their own, same pixels; own drawing without a worker, kept through a preempted one");
 }
 fixture_layout=XZ_LAYOUT_TWO;
 /* Left on DECK 3: exactly its column half and its panel. */
 pair_fill(pixels);
 assert(xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2000,keys,1u));
 assert(xz_classic_mixer_runtime_pair()==1u&&xz_classic_mixer_runtime_visible()&&!active_holds&&acquires==releases);
 assert(pair_changed(pixels,1u)>50000);
 memcpy(pair_plain,pixels,sizeof pair_plain);
 /* A half is the mods' alone as well: the same half over another stock picture. */
 {
  static uint16_t other[800*480];for(unsigned i=0;i<800*480;i++)other[i]=(uint16_t)~pair_base[i];
  assert(xz_classic_mixer_runtime_pair_frame(other,800,800*480,1,0,2000,keys,1u));
  for(int y=0;y<480;y++)for(int x=0;x<800;x++)if(in_half(0,x,y))assert(other[y*800+x]==pair_plain[y*800+x]);
 }
 /* The wave painted both sides, the snapshot says only the left: only the left is drawn. */
 pair_fill(pixels);assert(xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2010,keys,3u));
 assert(xz_classic_mixer_runtime_pair()==1u&&pair_changed(pixels,1u)>50000);
 /* The snapshot has both, the wave painted the left only: only the left. */
 fixture_extra.right_on_4=1;
 pair_fill(pixels);assert(xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2020,keys,1u));
 assert(xz_classic_mixer_runtime_pair()==1u&&pair_changed(pixels,1u)>50000);
 /* Both. */
 unsigned before_pair=repaints;
 pair_fill(pixels);assert(xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2030,keys,3u));
 assert(xz_classic_mixer_runtime_pair()==3u&&pair_changed(pixels,3u)>100000&&repaints==before_pair);
 /* The right side back on DECK 2: one native repaint gives its stock half back. */
 fixture_extra.right_on_4=0;
 pair_fill(pixels);assert(xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2040,keys,1u));
 assert(xz_classic_mixer_runtime_pair()==1u&&repaints==before_pair+1&&pair_changed(pixels,1u));
 /* Route loss: nothing drawn, hidden, one repaint, the hold released. */
 fixture_extra.route_up=0;fixture_extra.left_on_3=0;
 pair_fill(pixels);assert(!xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2050,keys,1u));
 assert(!xz_classic_mixer_runtime_visible()&&!xz_classic_mixer_runtime_pair()&&repaints==before_pair+2&&!pair_changed(pixels,0));
 assert(!active_holds&&acquires==releases);
 /* MODS, a game or a takeover (not eligible), or the wave painting no pair: hidden without a snapshot. */
 fixture_extra.route_up=1;fixture_extra.left_on_3=1;
 assert(xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2060,keys,1u));
 unsigned taken=acquires;before_pair=repaints;
 pair_fill(pixels);assert(!xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,0,0,2070,keys,1u));
 assert(!xz_classic_mixer_runtime_visible()&&repaints==before_pair+1&&acquires==taken&&!pair_changed(pixels,0));
 assert(!xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2080,keys,0u)&&acquires==taken);
 /* A native caution owns the screen. */
 fixture_window_up=1;refreshed=0;
 assert(!xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2090,keys,1u)&&!xz_classic_mixer_runtime_visible());
 fixture_window_up=0;refreshed=0;
 /* A four-deck view has no halves. */
 fixture_layout=XZ_LAYOUT_FOUR;assert(!xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2100,keys,1u));
 fixture_layout=XZ_LAYOUT_TWO;
 /* A theme maps the halves like the stock beside them, then DECK 3's badges go back in their own colours (white). */
 fixture_theme=1;mapped_pixels=0;
 pair_fill(pixels);assert(xz_classic_mixer_runtime_pair_frame(pixels,800,800*480,1,0,2110,keys,1u));
 assert(mapped_pixels==130u*142u+400u*171u);
 uint16_t badge=0xffff;
 assert(pixels[(18+10)*800+6]==badge&&pixels[(309+10)*800+10]==badge);
 unsigned themed=0;for(int y=0;y<480;y++)for(int x=0;x<800;x++){
  if(!in_half(0,x,y))assert(pixels[y*800+x]==pair_base[y*800+x]);
  else if(pixels[y*800+x]==(uint16_t)(pair_plain[y*800+x]^0x0841))themed++;
 }
 assert(themed>50000);
 {  /* and under a theme */
  static uint16_t other[800*480];for(unsigned i=0;i<800*480;i++)other[i]=(uint16_t)~pair_base[i];
  assert(xz_classic_mixer_runtime_pair_frame(other,800,800*480,1,0,2110,keys,1u));
  for(int y=0;y<480;y++)for(int x=0;x<800;x++)if(in_half(0,x,y))assert(other[y*800+x]==pixels[y*800+x]);
 }
 fixture_theme=0;
 assert(!active_holds&&acquires==releases);
 puts("PASS 2 DECKS pair frame: only halves both the wave and the snapshot put on DECK 3/4, repaint when a half goes back, route loss / not eligible / caution / four-deck hide, theme map with boxes kept, holds balanced");
 fixture_layout=XZ_LAYOUT_FOUR;
 /* Smooth motion-gated Deck 1/2 clock projection between 75 ms worker gathers:
    - advances MM:SS.FF on every 33 ms paint once two consecutive gathers confirm forward playback;
    - clamps small negative gather jitter so .FF never flickers backwards;
    - never triggers END prematurely before native elapsed_ms reaches total_ms;
    - stops projecting with zero drift as soon as native elapsed_ms stops advancing (pause/cue). */
 {
  static uint16_t prev_clock[28*188],cur_clock[28*188];
  xz_classic_mixer_runtime_stop();assert(!xz_classic_mixer_runtime_start());
  uint32_t t=300000;uint32_t f0=frame(0);
  put16(f0+0x22,0); /* 0.00% tempo (1.0x) */
  put32(f0+0xc,50000);
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t,keys));
  assert(!native_clock[0].moving); /* single sample after >150 ms gap never extrapolates */
  for(int r=0;r<28;r++)memcpy(prev_clock+r*188,pixels+(311+67+r)*800+206,188*sizeof *pixels);
  assert(xz_classic_mixer_runtime_draw());
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+33,keys));
  assert(xz_classic_mixer_runtime_draw());
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+66,keys));
  for(int r=0;r<28;r++)memcpy(cur_clock+r*188,pixels+(311+67+r)*800+206,188*sizeof *pixels);
  assert(!memcmp(prev_clock,cur_clock,sizeof prev_clock));

  /* Second gather at t+75 confirms playback: worker draws for t+75, t+108, t+141 must advance .FF every 33 ms. */
  put32(f0+0xc,50075);
  assert(xz_classic_mixer_runtime_refresh(t+75));
  assert(xz_classic_mixer_runtime_draw()); /* finishes t+66 request & consumes t+75 mail */
  assert(native_clock[0].moving&&native_projected_ms(0,t+75)==50075);
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+75,keys));
  assert(xz_classic_mixer_runtime_draw()); /* draws picture for t+75 (50.07) */
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+108,keys)); /* shows t+75 (50.07), asks t+108 */
  for(int r=0;r<28;r++)memcpy(prev_clock+r*188,pixels+(311+67+r)*800+206,188*sizeof *pixels);
  assert(xz_classic_mixer_runtime_draw()); /* draws picture for t+108 (50.10) */
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+141,keys)); /* shows t+108 (50.10), asks t+141 */
  for(int r=0;r<28;r++)memcpy(cur_clock+r*188,pixels+(311+67+r)*800+206,188*sizeof *pixels);
  assert(memcmp(prev_clock,cur_clock,sizeof prev_clock)!=0); /* 50.07 -> 50.10 (.FF advanced between gathers!) */
  memcpy(prev_clock,cur_clock,sizeof prev_clock);
  assert(xz_classic_mixer_runtime_draw()); /* draws picture for t+141 (50.14) */
  assert(native_clock[0].shown_ms==50141);
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+149,keys)); /* shows t+141 (50.14), asks t+149 */
  for(int r=0;r<28;r++)memcpy(cur_clock+r*188,pixels+(311+67+r)*800+206,188*sizeof *pixels);
  assert(memcmp(prev_clock,cur_clock,sizeof prev_clock)!=0); /* 50.10 -> 50.14 */

  /* Gather at t+150 arrives slightly behind t+149's projected 50149: monotonic guard prevents backward .01 flicker. */
  assert(xz_classic_mixer_runtime_draw()); /* draws picture for t+149 (shown_ms = 50149) */
  assert(native_clock[0].shown_ms==50149);
  put32(f0+0xc,50146);
  assert(xz_classic_mixer_runtime_refresh(t+150));
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+150,keys));
  assert(xz_classic_mixer_runtime_draw()); /* draws picture for t+150 with new 50146 gather -> clamped to 50149 */
  assert(native_clock[0].moving&&native_clock[0].shown_ms==50149);
  assert(native_projected_ms(0,t+183)==50179);

  /* Active loop wrap (2200..4400 ms) wraps smoothly without dropping moving. */
  put32(f0+0xc,4300);
  assert(xz_classic_mixer_runtime_refresh(t+230));
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+230,keys));
  assert(xz_classic_mixer_runtime_draw());
  put32(f0+0xc,4375);
  assert(xz_classic_mixer_runtime_refresh(t+305));
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+305,keys));
  assert(xz_classic_mixer_runtime_draw());
  assert(native_clock[0].moving);
  int32_t wrapped_ms=native_projected_ms(0,t+355);
  assert(wrapped_ms==2225);

  /* Near end-of-track (total 240000 ms): projection clamps to total_ms - 1 until native transport hits total_ms. */
  put32(f0+0xc,239900);
  assert(xz_classic_mixer_runtime_refresh(t+400));
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+400,keys));
  assert(xz_classic_mixer_runtime_draw());
  put32(f0+0xc,239975);
  assert(xz_classic_mixer_runtime_refresh(t+475));
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+475,keys));
  assert(xz_classic_mixer_runtime_draw());
  assert(native_clock[0].moving&&native_projected_ms(0,t+530)==239999);

  /* Pause: native elapsed_ms stops changing -> moving clears immediately and never drifts. */
  assert(xz_classic_mixer_runtime_refresh(t+550));
  assert(xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,t+550,keys));
  assert(xz_classic_mixer_runtime_draw());
  assert(!native_clock[0].moving&&native_projected_ms(0,t+620)==239975);
  put16(f0+0x22,(unsigned)-125);put32(f0+0xc,32000);
 }
 xz_classic_mixer_runtime_stop();
 assert(!xz_classic_mixer_runtime_frame(pixels,800,800*480,1,0,1500,keys));
 assert(!active_holds&&acquires==releases);
 puts("PASS held analysis through drawing, route-down/caution/TWO/shutdown releases; actual Classic mixer runtime: guarded native fields, 10Hz refresh, captured geometry, overview copy/load invalidation under contention, side column and band rows, decks 3/4 NOT CONNECTED while down, caution repaint, shutdown");
 return 0;
}
