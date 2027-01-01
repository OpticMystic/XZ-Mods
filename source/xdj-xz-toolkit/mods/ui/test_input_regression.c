/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#define main existing_ui_tests
#include "test_runtime_controls.c"
#undef main
#include <sys/mman.h>
static uint32_t test_window=2;
static uint32_t panel_at;   /* the developer bridge's TouchPanel, in 32-bit memory; 0 none */
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
int xz_read_memory(uint32_t address,void *out,size_t n){
 uint32_t value;
 if(n==4&&address==0x3c6fc7c)value=test_window;
 else if(n==4&&address==0x1c888d0)value=0x10000;
 else if(n==1&&address>=0x222e36c&&address<0x222e36c+6*0xbc){*(uint8_t*)out=1;return 0;}
 else if(panel_at&&n==4&&address==0x1c8a308)value=0x20000;
 else if(panel_at&&n==4&&address==0x20074)value=panel_at;
 else if(panel_at&&address>=panel_at&&address-panel_at<=0x360-n){memcpy(out,(void *)(uintptr_t)address,n);return 0;}
 else return -1;
 memcpy(out,&value,4);return 0;
}
static void reset_input(void){
 fake_shell_running=fake_owns=0;
 memset(&model,0,sizeof(model));memset(&pads,0,sizeof(pads));
 started=audio_available=requested_stems=native_active=native_play=1;
 model.enabled=XZ_UI_STEM;model.stems_overlay=XZ_STEM_LAYOUT_BELOW;
 arcade_present=arcade_touch_owned=0;settings_running=0;settings_readonly=1;
 for(int d=0;d<2;d++){fixture_pc_source[d]=(struct xz_pc_stem_source){.slot=-1,.epoch=1};fixture_pc_valid[d]=1;}
 xz_ui_init(&ui);xz_ui_init(&inline_ui);xz_native_touch_init(&touch,&ui,&model,apply,NULL);
 stock_touch=stock;stock_calls=0;inline_contact=inline_wave_contact=inline_cancelled=0;
 shortcut_contact=-1;head_contact=-1;head_shown=0;test_window=2;refresh();
}
/* A tap of the developer bridge (dev_bridge.h) reaches stock as one of the panel's own: the press where it was asked,
   the release at 0,0. Never while a finger is down, in a calibration mode, or when the object is not a TouchPanel. */
static void bridge_tap(void){
 unsigned char *panel=mmap((void *)0x50000000,4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
 assert(panel==(void *)0x50000000);
 const uint32_t type=0x474ea8;uint32_t mode;
 reset_input();assert(xz_ui_runtime_dev_touch(1,400,300)==-EAGAIN&&!stock_calls);
 panel_at=0x50000000;assert(xz_ui_runtime_dev_touch(1,400,300)==-EAGAIN&&!stock_calls);
 memcpy(panel,&type,4);
 assert(!xz_ui_runtime_dev_touch(0,0,0)&&!stock_calls);                       /* no press, no release */
 mode=2;memcpy(panel+0x40,&mode,4);assert(xz_ui_runtime_dev_touch(1,400,300)==-EBUSY&&!stock_calls);
 mode=1;memcpy(panel+0x40,&mode,4);panel[0x358]=1;assert(xz_ui_runtime_dev_touch(1,400,300)==-EBUSY&&!stock_calls);
 panel[0x358]=0;test_window=6;native_active=native_play=0;
 assert(!xz_ui_runtime_dev_touch(1,400,300)&&stock_calls==1&&last_stock.down==1&&last_stock.x==400&&last_stock.y==300);
 assert(xz_ui_runtime_dev_touch(1,1,1)==-EAGAIN&&stock_calls==1);            /* one contact at a time */
 assert(!xz_ui_runtime_dev_touch(0,7,7)&&stock_calls==2&&!last_stock.down&&!last_stock.x&&!last_stock.y);
 assert(!xz_ui_runtime_dev_touch(0,0,0)&&stock_calls==2);
 stock_touch=NULL;assert(xz_ui_runtime_dev_touch(1,400,300)==-EAGAIN);
 panel_at=0;munmap(panel,4096);
 puts("PASS developer bridge tap: stock's TouchPanel only, never over a finger or a calibration, one press and one release");
}
static void scene_release(void){
 for(int layout=1;layout<XZ_STEM_LAYOUT_COUNT;layout++){
  reset_input();model.stems_overlay=layout;unsigned char self[32]={0};
  struct xz_wave_layout geometry;assert(xz_wave_layout_get(layout,&geometry));
  contact(self,240,18+geometry.lane_y[0]+20,1);assert(inline_wave_contact);
  /* Browse, waveform resize, or a modal changes the native scene before up.
     Its cleared-coordinate release must reach stock without an old mapping. */
  native_active=native_play=0;test_window=6;
  contact(self,0,0,0);
  if(last_stock.x||last_stock.y||last_stock.down){
   fprintf(stderr,"FAIL layout=%d: stock release was (%u,%u,%u), expected (0,0,0) after scene change\n",layout,last_stock.x,last_stock.y,last_stock.down);assert(0);
  }
  assert(!inline_contact&&!inline_wave_contact);
  int before=stock_calls;contact(self,715,274,1);contact(self,0,0,0);
  assert(stock_calls==before+2);
 }
 puts("PASS scene-change release and following stock waveform/Browse input across four layouts");
}
static void shortcut_drag(void){
 reset_input();unsigned char self[32]={0};test_window=29;native_play=native_active=0;
 contact(self,510,250,1);assert(shortcut_contact==2);
 contact(self,700,350,1);contact(self,0,0,0);
 if(model.wave_mode!=XZ_WAVE_STOCK){fprintf(stderr,"FAIL Shortcut: dragging out still committed waveform mode %d\n",model.wave_mode);assert(0);}
 test_window=29;contact(self,575,250,1);test_window=2;contact(self,0,0,0);
 assert(model.wave_mode==XZ_WAVE_STOCK&&shortcut_contact<0);
 test_window=29;unsigned before=fixture_repaints;
 contact(self,510,250,1);contact(self,0,0,0);
 assert(model.wave_mode==XZ_WAVE_THREE_BAND&&fixture_repaints==before+1);
 puts("PASS Shortcut drag/screen-change cancellation");
}
static void busy_buttons(void){
 static uint16_t normal[800*480],busy[800*480];
 for(int key=0;key<2;key++){
  reset_input();model.key_feedback=key;
  memset(normal,0,sizeof(normal));assert(xz_mods_render_v1(normal,800,480,800,NULL)==1);
  for(unsigned i=0;i<800*480;i++)busy[i]=0x1234;
  pthread_mutex_lock(&ui_mutex);
  int rendered=xz_mods_render_v1(busy,800,480,800,NULL);
  pthread_mutex_unlock(&ui_mutex);
  if(!rendered){
   fprintf(stderr,"FAIL busy render with key feedback %d dropped top-right STEMS/MODS buttons\n",key);assert(0);
  }
  for(unsigned y=0;y<24;y++)for(unsigned x=676;x<800;x++)
   if(normal[y*800+x])assert(normal[y*800+x]==busy[y*800+x]);
  test_window=29;pthread_mutex_lock(&ui_mutex);
  assert(!xz_mods_render_v1(busy,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);test_window=2;
  /* Cached buttons never draw over an open mod panel or takeover. */
  __atomic_store_n(&visible,1,__ATOMIC_RELEASE);pthread_mutex_lock(&ui_mutex);
  assert(!xz_mods_render_v1(busy,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);
  /* The takeover is on screen only while VJ.Tools is linked; the VJ.TOOLS view preference alone keeps the
     cached buttons (2026-10-30: busy CLASSIC frames dropped the top row on a USB with the view on and no PC). */
  __atomic_store_n(&visible,0,__ATOMIC_RELEASE);__atomic_store_n(&fb_takeover_active,1,__ATOMIC_RELEASE);
  pthread_mutex_lock(&ui_mutex);assert(xz_mods_render_v1(busy,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);
  __atomic_store_n(&network_enabled,1,__ATOMIC_RELEASE);__atomic_store_n(&network_connected,1,__ATOMIC_RELEASE);
  pthread_mutex_lock(&ui_mutex);assert(!xz_mods_render_v1(busy,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);
  __atomic_store_n(&network_enabled,0,__ATOMIC_RELEASE);__atomic_store_n(&network_connected,0,__ATOMIC_RELEASE);
  __atomic_store_n(&fb_takeover_active,0,__ATOMIC_RELEASE);
 }
 puts("PASS actual busy renderer retains top-right buttons with key feedback on/off and respects panel/takeover");
}
/* The key strip over the stock CLASSIC play screen (key_strip_classic_play.rgb565.gz, a captured stock frame): a
   busy renderer replays the last coherent strip instead of exposing the native countdown for a flip, and draws
   nothing over it with key feedback off, MODS open or the takeover linked. Replaces verify_key_stability.py,
   which compiled a copy of xz_mods_render_v1 and needed a hardware capture that is not in the source. */
static int key_boxes_equal(const uint16_t *a,const uint16_t *b,const struct xz_key_strip_box box[2]){
 for(int d=0;d<2;d++)for(int y=box[d].y;y<box[d].y+box[d].h;y++)
  if(memcmp(a+(size_t)y*800+box[d].x,b+(size_t)y*800+box[d].x,(size_t)box[d].w*2))return 0;
 return 1;
}
static void key_strip_busy(const char *path){
 static uint16_t stock[800*480],normal[800*480],busy[800*480];
 FILE *f=fopen(path,"rb");assert(f&&fread(stock,2,800*480,f)==800*480);fclose(f);
 struct xz_key_strip_box box[2];
 for(int d=0;d<2;d++)assert(xz_key_strip_area(stock,800,0,d,&box[d])&&box[d].w>0&&box[d].h>0);
 reset_input();model.ui_interface=XZ_UI_INTERFACE_CLASSIC;model.key_feedback=1;
 memcpy(normal,stock,sizeof stock);assert(xz_mods_render_v1(normal,800,480,800,NULL)==1);
 assert(!key_boxes_equal(normal,stock,box));
 memcpy(busy,stock,sizeof stock);pthread_mutex_lock(&ui_mutex);
 int rendered=xz_mods_render_v1(busy,800,480,800,NULL);pthread_mutex_unlock(&ui_mutex);
 if(!rendered||!key_boxes_equal(busy,normal,box)){
  fprintf(stderr,"FAIL busy render exposed the native key countdown (rendered=%d)\n",rendered);assert(0);
 }
 /* Off, MODS open and a linked takeover leave the native strip alone on a busy frame. */
 xz_mods_key_feedback_proof_v1.enabled=0;memcpy(busy,stock,sizeof stock);pthread_mutex_lock(&ui_mutex);
 xz_mods_render_v1(busy,800,480,800,NULL);pthread_mutex_unlock(&ui_mutex);assert(key_boxes_equal(busy,stock,box));
 xz_mods_key_feedback_proof_v1.enabled=1;
 __atomic_store_n(&visible,1,__ATOMIC_RELEASE);memcpy(busy,stock,sizeof stock);pthread_mutex_lock(&ui_mutex);
 assert(!xz_mods_render_v1(busy,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);assert(key_boxes_equal(busy,stock,box));
 __atomic_store_n(&visible,0,__ATOMIC_RELEASE);
 __atomic_store_n(&fb_takeover_active,1,__ATOMIC_RELEASE);__atomic_store_n(&network_enabled,1,__ATOMIC_RELEASE);
 __atomic_store_n(&network_connected,1,__ATOMIC_RELEASE);memcpy(busy,stock,sizeof stock);pthread_mutex_lock(&ui_mutex);
 assert(!xz_mods_render_v1(busy,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);assert(key_boxes_equal(busy,stock,box));
 __atomic_store_n(&fb_takeover_active,0,__ATOMIC_RELEASE);__atomic_store_n(&network_enabled,0,__ATOMIC_RELEASE);
 __atomic_store_n(&network_connected,0,__ATOMIC_RELEASE);
 puts("PASS key strip over the stock CLASSIC play screen survives a busy renderer; off, MODS and a linked takeover leave the native strip");
}
static void paint_only_redraw(void){
 reset_input();unsigned char self[32]={0};
 fixture_pc_metadata_redraws=fixture_repaints=0;
 for(int i=0;i<10;i++){contact(self,700,10,1);contact(self,0,0,0);}
 if(fixture_pc_metadata_redraws){
  fprintf(stderr,"FAIL stem layout repaint requested database/title metadata %u times\n",fixture_pc_metadata_redraws);assert(0);
 }
 assert(fixture_repaints==10);
 puts("PASS ten layout changes request GUI paint only, with zero native database/title requests");
}
static void ram_debug_box(void){
 static uint16_t pixels[832*480],normal[800*480],busy[800*480];
 for(int theme=0;theme<XZ_THEME_COUNT;theme++){
  for(unsigned i=0;i<832*480;i++)pixels[i]=0x1234;
  xz_ui_render_ram_debug(pixels,832,theme,0,1,540);
  for(unsigned i=0;i<832*480;i++)assert(pixels[i]==0x1234);
  xz_ui_render_ram_debug(pixels,832,theme,1,1,540);
  unsigned painted=0;
  for(unsigned y=0;y<480;y++)for(unsigned x=0;x<832;x++){
   if(x>=488&&x<592&&y<XZ_TOP_BAR_H)painted+=pixels[y*832+x]!=0x1234;
   else assert(pixels[y*832+x]==0x1234);
  }
  assert(painted>100);
 }
 reset_input();struct xz_ui_action toggle={.kind=XZ_UI_RAM_DEBUG,.value=1};apply(NULL,&toggle,1);
 assert(model.ram_debug&&xz_mods_ram_debug_v1.enabled&&settings_snapshot().ram_debug);
 unsigned samples=xz_mods_ram_debug_v1.samples;refresh();assert(xz_mods_ram_debug_v1.samples==samples+1&&model.ram_debug_valid);
 refresh();assert(xz_mods_ram_debug_v1.samples==samples+1);
 memset(normal,0,sizeof(normal));assert(xz_mods_render_v1(normal,800,480,800,NULL));
 for(unsigned i=0;i<800*480;i++)busy[i]=0x1234;
 pthread_mutex_lock(&ui_mutex);assert(xz_mods_render_v1(busy,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);
 for(unsigned y=0;y<24;y++)for(unsigned x=488;x<800;x++)if(normal[y*800+x])assert(normal[y*800+x]==busy[y*800+x]);
 toggle.value=0;apply(NULL,&toggle,1);assert(!settings_snapshot().ram_debug);samples=xz_mods_ram_debug_v1.samples;refresh();assert(samples==xz_mods_ram_debug_v1.samples);
 struct xz_ui_widget controls[XZ_UI_WIDGETS];ui.page=XZ_UI_RAM_SETUP;size_t count=xz_ui_layout(&ui,&model,controls);
 for(size_t i=0;i<count;i++)assert(controls[i].kind!=XZ_UI_RAM_DEBUG);
 puts("PASS optional RAM box: all themes, confined pixels, busy frame persistence, setting disable and one-second sampling");
}
static unsigned back_stock_calls;
static void back_stock(void *self,const void *input){(void)self;(void)input;back_stock_calls++;}
static void back_input(unsigned operation){unsigned char input[12]={0};uint16_t key=0x4208;memcpy(input+8,&key,2);input[11]=(unsigned char)operation;menu_back_key_hook(NULL,input);}
static void menu_back_navigation(void){
 static uint16_t frame[800*480];
 for(int theme=0;theme<XZ_THEME_COUNT;theme++)for(int page=0;page<XZ_UI_PAGE_COUNT;page++){
  struct xz_ui test;struct xz_ui_model state={0};xz_ui_init(&test);test.page=(enum xz_ui_page)page;state.theme=theme;
  struct xz_ui_widget w[XZ_UI_WIDGETS];size_t n=xz_ui_layout(&test,&state,w);int found=0;
  for(size_t k=0;k<n;k++)if(w[k].kind==XZ_UI_BACK){
   assert(w[k].x==0&&w[k].y==0&&w[k].w>=100&&w[k].h>=40);found=1;
   for(size_t j=0;j<n;j++)if(j!=k)assert(!(w[k].x<w[j].x+w[j].w&&w[j].x<w[k].x+w[k].w&&w[k].y<w[j].y+w[j].h&&w[j].y<w[k].y+w[k].h));
  }
  assert(found&&xz_ui_render(&test,&state,frame,800*480,800));
 }
 reset_input();stock_global_key=back_stock;menu_back_contact=0;back_stock_calls=0;
 /* PLAY: the section RAM TRACKS and KEYS open from (the retired SETTINGS page opens PLAY). */
 ui.page=XZ_UI_PLAY;xz_ui_navigate(&ui,XZ_UI_RAM_SETUP);touch.visible=1;__atomic_store_n(&visible,1,__ATOMIC_RELEASE);
 unsigned char self[32]={0};contact(self,62,20,1);contact(self,0,0,0);assert(ui.page==XZ_UI_PLAY&&touch.visible);
 xz_ui_navigate(&ui,XZ_UI_KEY_SETUP);xz_ui_navigate(&ui,XZ_UI_BROWSE_SETUP);
 back_input(0);assert(ui.page==XZ_UI_KEY_SETUP&&touch.visible&&!back_stock_calls);back_input(1);assert(ui.page==XZ_UI_KEY_SETUP);back_input(2);
 back_input(0);back_input(3);assert(ui.page==XZ_UI_PLAY&&touch.visible);
 back_input(0);assert(!touch.visible&&!__atomic_load_n(&visible,__ATOMIC_ACQUIRE));back_input(1);back_input(3);assert(!back_stock_calls&&!menu_back_contact);
 back_input(0);back_input(2);assert(back_stock_calls==2);
 touch.visible=0;back_input(0);touch.visible=1;back_input(1);back_input(2);assert(back_stock_calls==5&&!menu_back_contact);
 unsigned char play[12]={0};uint16_t play_key=0x4101;memcpy(play+8,&play_key,2);menu_back_key_hook(NULL,play);assert(back_stock_calls==6);
 puts("PASS onscreen Back on every page/theme; previous page/root close; physical press/long/release capture; stock-held and other-key passthrough");
}
static void hidden_inline(void){
 static uint16_t pixels[536*XZ_WAVE_INLINE_HEIGHT];
 reset_input();inline_layout_publish();
 assert(inline_enabled()!=XZ_STEM_LAYOUT_HIDDEN);
 assert(render_inline(NULL,pixels,sizeof pixels/sizeof *pixels,536,536,XZ_WAVE_INLINE_HEIGHT));
 fake_shell_running=fake_owns=1;inline_layout_publish();
 assert(inline_enabled()==XZ_STEM_LAYOUT_HIDDEN);
 uint32_t before=xz_prepared_proof_v1.sequence;
 for(size_t i=0;i<sizeof pixels/sizeof *pixels;i++)pixels[i]=0x1234;
 assert(!render_inline(NULL,pixels,sizeof pixels/sizeof *pixels,536,536,XZ_WAVE_INLINE_HEIGHT));
 pthread_mutex_lock(&ui_mutex);
 assert(!render_inline(NULL,pixels,sizeof pixels/sizeof *pixels,536,536,XZ_WAVE_INLINE_HEIGHT));
 pthread_mutex_unlock(&ui_mutex);
 assert(xz_prepared_proof_v1.sequence==before);
 for(size_t i=0;i<sizeof pixels/sizeof *pixels;i++)assert(pixels[i]==0x1234);
 fake_shell_running=fake_owns=0;inline_layout_publish();
 assert(inline_enabled()!=XZ_STEM_LAYOUT_HIDDEN);
 assert(render_inline(NULL,pixels,sizeof pixels/sizeof *pixels,536,536,XZ_WAVE_INLINE_HEIGHT));
 puts("PASS hidden native inline controls perform no refresh or drawing while MODERN owns the display, and resume on handback");
}
int main(int argc,char **argv){
 assert(argc==2||(argc==3&&!strcmp(argv[1],"keys")));
 if(!strcmp(argv[1],"keys"))key_strip_busy(argv[2]);
 else if(!strcmp(argv[1],"scene"))scene_release();
 else if(!strcmp(argv[1],"hidden"))hidden_inline();
 else if(!strcmp(argv[1],"shortcut"))shortcut_drag();
 else if(!strcmp(argv[1],"buttons"))busy_buttons();
 else if(!strcmp(argv[1],"redraw"))paint_only_redraw();
 else if(!strcmp(argv[1],"ram"))ram_debug_box();
 else if(!strcmp(argv[1],"back"))menu_back_navigation();
 else if(!strcmp(argv[1],"bridge"))bridge_tap();
 else assert(0);
 return 0;
}
