/* SPDX-License-Identifier: MIT */
/* xz_mods_overlay_rects_v1: the closed CLASSIC frame reports every pixel it writes. The receiver flips only stock's
   dirty region plus these rectangles, so a pixel outside them would stay invisible, and a control that went away
   would stay on the panel. Each scene renders over stock pixels in one persistent back buffer, as on the unit, and
   compares the buffer before and after. */
#define _DEFAULT_SOURCE
#define main existing_ui_tests
#include "../ui/test_runtime_controls.c"
#undef main
#include "../ui/native_palette.h"
static uint32_t test_window=2;
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
int xz_read_memory(uint32_t address,void *out,size_t n){
 uint32_t value;
 if(n==4&&address==0x3c6fc7c)value=test_window;
 else if(n==4&&address==0x1c888d0)value=0x10000;
 else return -1;
 memcpy(out,&value,4);return 0;
}
static void reset_input(void){
 started=audio_available=requested_stems=native_active=native_play=1;settings_running=0;settings_readonly=1;
 model.enabled=XZ_UI_STEM;model.stems_overlay=XZ_STEM_LAYOUT_BELOW;
 for(int d=0;d<2;d++){fixture_pc_source[d]=(struct xz_pc_stem_source){.slot=-1,.epoch=1};fixture_pc_valid[d]=1;}
 xz_ui_init(&ui);xz_ui_init(&inline_ui);xz_native_touch_init(&touch,&ui,&model,apply,NULL);
 stock_touch=stock;shortcut_contact=-1;head_contact=-1;refresh();
}
static uint16_t stock_native[800*480],stock_play[800*480],back[800*480],before[800*480];
/* The four-deck band stands in as a fill of the bounds its own tests prove (test_classic_mixer_runtime.c). */
static int mixer_on;
int xz_classic_mixer_runtime_frame(uint16_t *pixels,size_t stride,size_t count,int eligible,int theme,uint32_t now,const struct xz_classic_mixer_key keys[2]){
 (void)count;(void)eligible;(void)theme;(void)now;(void)keys;if(!mixer_on)return 0;
 for(int y=309;y<480;y++)for(int x=0;x<800;x++)pixels[(size_t)y*stride+(size_t)x]^=0x5555;
 for(int y=22;y<309;y++)for(int x=0;x<130;x++)pixels[(size_t)y*stride+(size_t)x]^=0x5555;
 return 1;
}
static void paint_halves(uint16_t *pixels,size_t stride,unsigned pair){
 for(int side=0;side<2;side++)if(pair>>side&1u){
  for(int y=309;y<480;y++)for(int x=0;x<400;x++)pixels[(size_t)y*stride+(size_t)(x+400*side)]^=0x5555;
  for(int y=side?160:18;y<(side?309:160);y++)for(int x=0;x<130;x++)pixels[(size_t)y*stride+(size_t)x]^=0x5555;
 }
}
unsigned xz_classic_mixer_runtime_pair(void){return fixture_two_pair;}
static unsigned scenes;
/* One paint over the back buffer as it stands; every changed pixel lies in a reported rectangle. */
static int paint(const char *name,int busy){
 struct xz_mods_rect r[XZ_MODS_OVERLAY_RECTS];
 memcpy(before,back,sizeof before);
 if(busy)pthread_mutex_lock(&ui_mutex);
 int drawn=xz_mods_render_v1(back,800,480,800,NULL);
 if(busy)pthread_mutex_unlock(&ui_mutex);
 int n=xz_mods_overlay_rects_v1(r,XZ_MODS_OVERLAY_RECTS);
 if(!drawn){assert(!memcmp(before,back,sizeof back));return -2;}
 for(int y=0;y<480;y++)for(int x=0;x<800;x++)if(before[y*800+x]!=back[y*800+x]){
  int held=n<0;for(int i=0;i<n&&!held;i++)held=x>=r[i].x1&&x<=r[i].x2&&y>=r[i].y1&&y<=r[i].y2;
  if(!held){fprintf(stderr,"FAIL %s busy=%d: pixel %d,%d painted outside the %d reported rectangles\n",name,busy,x,y,n);assert(0);}
 }
 scenes++;return n;
}
/* Stock draws through the theme's colour map (native_skin_runtime.c). */
static void stock_theme(int theme){
 for(int i=0;i<800*480;i++)stock_play[i]=theme?xz_native_palette_pixel(theme,stock_native[i]):stock_native[i];
}
static void stock_repaint(void){memcpy(back,stock_play,sizeof back);}
/* Fresh stock pixels, then the same buffer again, then a busy UI lock: the paths a flip can take. */
static void scene(const char *name){
 stock_repaint();assert(paint(name,0)>0);assert(paint(name,0)>0);
 paint(name,1);stock_repaint();paint(name,1);assert(paint(name,0)>0);
}
static int covers(int x,int y){
 struct xz_mods_rect r[XZ_MODS_OVERLAY_RECTS];int n=xz_mods_overlay_rects_v1(r,XZ_MODS_OVERLAY_RECTS);
 for(int i=0;i<n;i++)if(x>=r[i].x1&&x<=r[i].x2&&y>=r[i].y1&&y<=r[i].y2)return 1;
 return 0;
}
int main(int argc,char **argv){
 assert(argc==2);
 FILE *f=fopen(argv[1],"rb");assert(f&&fread(stock_native,2,800*480,f)==800*480);fclose(f);stock_theme(0);
 reset_input();model.ui_interface=XZ_UI_INTERFACE_CLASSIC;model.key_feedback=1;interface_publish_locked();
 /* The first frame of a thread has no predecessor: its extent is unknown. */
 stock_repaint();assert(xz_mods_overlay_rects_v1(NULL,16)==-1);
 struct xz_mods_rect r[XZ_MODS_OVERLAY_RECTS];
 assert(paint("first",0)==-1);stock_repaint();
 for(int theme=0;theme<XZ_THEME_COUNT;theme++){
  model.theme=theme;stock_theme(theme);
  for(int keys=0;keys<2;keys++)for(int metrics=0;metrics<2;metrics++)for(int ram=0;ram<2;ram++){
   model.key_feedback=keys;model.metrics_enabled=metrics;model.ram_debug=ram;model.ram_debug_valid=1;
   char name[96];snprintf(name,sizeof name,"theme %d keys %d metrics %d ram %d",theme,keys,metrics,ram);
   scene(name);
  }
 }
 model.theme=0;stock_theme(0);model.key_feedback=1;model.metrics_enabled=model.ram_debug=0;
 scene("key strips");
 for(int d=0;d<2;d++)assert(covers(4,119+143*d)&&covers(110,153+143*d));
 /* With no large control up the waveform window is never a mods rectangle: its flips stay stock's own. */
 assert(xz_mods_overlay_rects_v1(r,XZ_MODS_OVERLAY_RECTS)<=4);
 for(int y=18;y<286;y+=3)for(int x=131;x<667;x+=5)assert(!covers(x,y));
 /* Nor is stock's bottom deck strip (BPM and its orange MASTER badge): no paint or patch of the mods reaches it. */
 for(int y=XZ_CLASSIC_HALF_PANEL_Y;y<480;y++)for(int x=0;x<800;x+=2)assert(!covers(x,y));
 /* And none of 2 DECKS' rectangles is the mods' alone (xz_mods_overlay_owned_v1): every stock flip stays stock's. */
 assert(xz_mods_overlay_owned_v1(r,XZ_MODS_OVERLAY_RECTS)==0);
 assert(xz_mods_overlay_owned_v1(NULL,XZ_MODS_OVERLAY_RECTS)==0&&xz_mods_overlay_owned_v1(r,0)==0);
 /* LOAD ERR on MODS appears and goes: both frames report the band it changes. */
 xz_ui_notice_set(&async_notice,"LOAD FAILED",xz_game_milliseconds());scene("load notice");
 async_notice.text[0]=0;assert(paint("load notice gone",0)>0);
 /* The DECK VIEW picker opens and closes. The closing frame still reports its old rectangle. */
 dv.open=1;dv_input(xz_game_milliseconds());scene("picker");assert(covers(140,22)&&covers(639,227));
 dv.open=0;stock_repaint();assert(paint("picker closed",0)>0&&covers(140,22));
 assert(paint("picker gone",0)>0&&!covers(300,120));
 /* The Shortcut screen's WAVEFORM COLOR group. */
 test_window=29;native_play=0;scene("shortcut");assert(covers(350,226)&&covers(597,278));
 test_window=2;native_play=1;stock_repaint();paint("shortcut gone",0);assert(covers(350,226));
 /* Four decks, then 2 DECKS with each side on DECK 3 or 4. */
 mixer_on=1;xz_deck_layout_set(XZ_LAYOUT_FOUR);scene("four decks");assert(covers(799,479)&&covers(0,309)&&covers(129,22));
 /* The band and the side column are the mods' alone: reported as owned with the bounds of their rectangles, on
    a frame drawn with the UI lock free and on one drawn from the caches while it is busy. */
 for(int busy=0;busy<2;busy++){
  struct xz_mods_rect own[XZ_MODS_OVERLAY_RECTS];
  assert(paint("four decks owned",busy)>0);
  int n=xz_mods_overlay_rects_v1(r,XZ_MODS_OVERLAY_RECTS),owned=xz_mods_overlay_owned_v1(own,XZ_MODS_OVERLAY_RECTS);
  assert(owned==2&&own[0].x1==0&&own[0].y1==XZ_CLASSIC_HALF_PANEL_Y&&own[0].x2==799&&own[0].y2==479);
  assert(own[1].x1==XZ_CLASSIC_COLUMN_X&&own[1].y1==XZ_CLASSIC_COLUMN_Y&&own[1].x2==XZ_CLASSIC_COLUMN_X+XZ_CLASSIC_COLUMN_W-1&&
         own[1].y2==XZ_CLASSIC_COLUMN_Y+XZ_CLASSIC_COLUMN_H-1);
  for(int k=0;k<owned;k++){int same=0;for(int i=0;i<n;i++)same|=!memcmp(&own[k],&r[i],sizeof own[k]);assert(same);}
  assert(xz_mods_overlay_owned_v1(own,1)==1); /* a short list is filled, never overrun */
 }
 mixer_on=0;xz_deck_layout_set(XZ_LAYOUT_TWO);fixture_pair_paint=paint_halves;
 for(fixture_two_pair=1;fixture_two_pair<4;fixture_two_pair++){
  scene("pair");
  /* Each side on DECK 3 or 4 owns its half of the bottom strip and of the column; a stock side owns nothing. */
  struct xz_mods_rect own[XZ_MODS_OVERLAY_RECTS];int owned=xz_mods_overlay_owned_v1(own,XZ_MODS_OVERLAY_RECTS);
  assert(owned==2*((int)(fixture_two_pair&1u)+(int)(fixture_two_pair>>1&1u)));
  for(int k=0;k<owned;k+=2){
   int side=fixture_two_pair==2u?1:k/2;
   assert(own[k].x1==xz_classic_half_panel_x(side)&&own[k].x2==xz_classic_half_panel_x(side)+399&&own[k].y1==XZ_CLASSIC_HALF_PANEL_Y&&own[k].y2==479);
   assert(own[k+1].x1==XZ_CLASSIC_COLUMN_X&&own[k+1].y1==xz_classic_column_half_y(side)&&
          own[k+1].y2==xz_classic_column_half_y(side)+xz_classic_column_half_h(side)-1);
  }
 }
 fixture_two_pair=0;fixture_pair_paint=NULL;stock_repaint();paint("halves gone",0);assert(covers(799,479));
 assert(xz_mods_overlay_owned_v1(r,XZ_MODS_OVERLAY_RECTS)==0); /* the frame that restored them owns nothing */
 assert(paint("halves gone",0)>0&&!covers(799,479));
 /* The browse header cells over a synthetic stock header (key_strip.c xz_browse_head_present). */
 native_play=0;stock_repaint();
 for(int y=2;y<34;y++)for(int x=140;x<740;x++)back[y*800+x]=y==2||y==33?0:y==31?0x118b:0x198c;
 back[15*800+668]=0x1234; /* rightmost filled column XZ_BROWSE_HEAD_RIGHT must be inside reported bounds */
 xz_mods_render_v1(back,800,480,800,NULL);
 for(int y=2;y<34;y++)for(int x=140;x<740;x++)back[y*800+x]=y==2||y==33?0:y==31?0x118b:0x198c;
 back[15*800+668]=0x1234;
 assert(paint("browse header",0)>0&&covers(380,29)&&covers(668,15));assert(paint("browse header",1)!=0);native_play=1;
 /* The waveform window belongs to the flips while the mods draw in it: stem rows or four lanes, never else. */
 model.stems_overlay=XZ_STEM_LAYOUT_BELOW;inline_layout_publish();
 assert(xz_mods_overlay_wave_v1(r)&&r->x1==131&&r->y1==18&&r->x2==666&&r->y2==285);
 model.stems_overlay=XZ_STEM_LAYOUT_HIDDEN;inline_layout_publish();assert(!xz_mods_overlay_wave_v1(r));
 xz_deck_layout_set(XZ_LAYOUT_MIXER);assert(xz_mods_overlay_wave_v1(r));xz_deck_layout_set(XZ_LAYOUT_TWO);
 /* A MODS panel frame is not tracked, nor the first CLASSIC frame after it. */
 touch.visible=1;__atomic_store_n(&visible,1,__ATOMIC_RELEASE);
 assert(xz_mods_render_v1(back,800,480,800,NULL)&&xz_mods_overlay_rects_v1(r,XZ_MODS_OVERLAY_RECTS)==-1);
 assert(!xz_mods_overlay_wave_v1(r));
 assert(xz_mods_overlay_owned_v1(r,XZ_MODS_OVERLAY_RECTS)==0); /* nor does it own a rectangle */
 touch.visible=0;__atomic_store_n(&visible,0,__ATOMIC_RELEASE);stock_repaint();
 assert(xz_mods_render_v1(back,800,480,800,NULL)&&xz_mods_overlay_rects_v1(r,XZ_MODS_OVERLAY_RECTS)==-1);
 assert(xz_mods_render_v1(back,800,480,800,NULL)&&xz_mods_overlay_rects_v1(r,XZ_MODS_OVERLAY_RECTS)>0);
 /* Stem rows inside stock's waveform draw: the provider refresh runs at 20 Hz, the rows are drawn every time. */
 {
  static uint16_t rows[536*XZ_WAVE_INLINE_HEIGHT];
  model.stems_overlay=XZ_STEM_LAYOUT_BELOW;inline_layout_publish();
  uint32_t t0=xz_game_milliseconds(),sequence=xz_prepared_proof_v1.sequence;int calls=0;
  do{for(size_t i=0;i<sizeof rows/sizeof *rows;i++)rows[i]=0;
   assert(render_inline(NULL,rows,sizeof rows/sizeof *rows,536,536,XZ_WAVE_INLINE_HEIGHT));
   size_t inked=0;for(size_t i=0;i<sizeof rows/sizeof *rows;i++)inked+=rows[i]!=0;
   assert(inked);calls++;usleep(2000);
  }while(xz_game_milliseconds()-t0<220);
  uint32_t refreshes=(xz_prepared_proof_v1.sequence-sequence)/2; /* a refresh opens and closes the record */
  if(refreshes<3||refreshes>6||calls<12){fprintf(stderr,"FAIL stem rows: %u refreshes in %d frames\n",refreshes,calls);assert(0);}
  printf("stem rows: %d frames, %u provider refreshes in 220 ms\n",calls,refreshes);
 }
 printf("PASS CLASSIC overlay rectangles hold every painted pixel: %u paints\n",scenes);
 return 0;
}
