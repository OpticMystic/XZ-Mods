/* SPDX-License-Identifier: MIT */
#define main controls_original_main
#include "test_runtime_controls.c"
#undef main
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
#include "../stock_dialog_fixture.h"
#include "../stock_dialog.c"
#ifdef XZ_STOCK_DIALOG_REFERENCE
static void xz_mods_native_frame_v1(const uint16_t*p,uint32_t w,uint32_t h,uint32_t stride){(void)p;(void)w;(void)h;(void)stride;}
/* The reference runtime predates the hub calm card; its baseline frames never reach the hub section. */
static int hub_calm_shown;
#endif
#include "ui_skin.h"
static uint16_t native_frame[800*480],frame[800*480];
static uint16_t rgb(uint32_t c){return (uint16_t)((c>>19&31)<<11|(c>>10&63)<<5|(c>>3&31));}
static int global_calls,rotate_calls,push_calls;
static int fixture_shell_live,fixture_shell_frames;
int xz_shell_runtime_frame(uint16_t *pixels,size_t stride,const struct xz_shell_runtime_frame_input *in){
 if(!fixture_shell_live||!in->eligible)return 0;fixture_shell_frames++;
 for(unsigned y=0;y<480;y++)for(unsigned x=0;x<800;x++)pixels[y*stride+x]=0x1234;
 return 1;
}
static void global_stock(void *s,const void *i){(void)s;(void)i;global_calls++;}
static int rotate_stock(int d){rotate_calls+=d;return 42;}
static int push_stock(void*a,void*b,void*c,void*d){(void)a;(void)b;(void)c;(void)d;push_calls++;return 43;}
static void native_dialog_fixture(void){
 memset(native_frame,0,sizeof native_frame);
 struct xz_canvas c={native_frame,800,800,480,0};
 xz_rect(c,0,0,800,40,0x203040);
 xz_text(c,18,10,"DECK 1",2,360,0xffffff);xz_text(c,420,10,"DECK 2",2,360,0xffffff);
 xz_rect(c,18,70,764,50,0x101820);xz_rect(c,18,350,764,50,0x101820);
 xz_rect(c,160,170,480,140,0x171717);
 xz_rect(c,160,170,480,3,0xff6030);
 xz_text(c,185,198,"E-8307: UNSUPPORTED DEVICE",2,440,0xffffff);
}
static void image(const char *dir,const char *name){
 if(!dir)return;char p[1024];snprintf(p,sizeof p,"%s/%s.ppm",dir,name);FILE*f=fopen(p,"wb");assert(f);
 fprintf(f,"P6\n800 480\n255\n");
 for(unsigned i=0;i<800*480;i++){uint16_t v=frame[i];unsigned char rgb[3]={(unsigned char)((v>>11)*255/31),(unsigned char)(((v>>5)&63)*255/63),(unsigned char)((v&31)*255/31)};assert(fwrite(rgb,1,3,f)==3);}fclose(f);
}
static void yields(const char *dir,const char *name){
 memcpy(frame,native_frame,sizeof frame);
 assert(!xz_mods_render_v1(frame,800,480,800,NULL));
 assert(!memcmp(frame,native_frame,sizeof frame));
 assert(!xz_mods_visible_v1()&&!xz_mods_full_frame_v1()&&!xz_mods_takeover_v1());
 /* The busy model path cannot paint cached badges, notices, keys or shell frames either. */
 pthread_mutex_lock(&ui_mutex);assert(!xz_mods_render_v1(frame,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);
 assert(!memcmp(frame,native_frame,sizeof frame));image(dir,name);
}
/* MODERN and an open MODS keep the screen over a live window: the frame is theirs, not the player's. */
static void keeps(const char *dir,const char *name){
 memcpy(frame,native_frame,sizeof frame);
 assert(xz_mods_render_v1(frame,800,480,800,NULL)&&memcmp(frame,native_frame,sizeof frame)&&xz_mods_visible_v1());
 image(dir,name);
}
#define STRIP_RED (frame[(XZ_UI_COUNTER_Y+1)*800+300]==rgb(0x5a0c0c))
int main(int argc,char **argv){
 const char *dir=argc>1?argv[1]:NULL;
 unsigned char self[32]={0};started=1;settings_readonly=1;
 if(argc>2&&!strcmp(argv[2],"baseline"))goto no_dialog;
 xz_ui_init(&ui);xz_ui_init(&inline_ui);xz_native_touch_init(&touch,&ui,&model,apply,NULL);stock_touch=stock;
 native_dialog_fixture();browse=0x1adb0d8;
 /* CLASSIC with MODS open: MODS stays over the window, the window in its own words in the dock strip. */
 touch.visible=1;visible=1;keeps(dir,"classic-mods-stock-window");
 assert(model.stock_window&&!strcmp(model.stock_window,XZ_STOCK_WINDOW_UNREAD)&&STRIP_RED);
 /* CLASSIC's own pages and layers with MODS closed step aside for the player's window. */
 touch.visible=0;visible=0;dv.open=dv.painted=dv.painted_open=1;yields(dir,"classic-picker-stock-dialog");
 dv.open=0;play_key.open=play_key_visible=1;yields(NULL,NULL);
 model.fb_takeover=fb_takeover_active=network_enabled=network_connected=1;yields(NULL,NULL);
 arcade_present=1;yields(NULL,NULL);arcade_present=0;
 /* MODERN never yields: the shell keeps the screen over the live window (it says the window in a notice). */
 model.fb_takeover=fb_takeover_active=network_enabled=network_connected=0;play_key.open=play_key_visible=0;
 fake_shell_running=fake_owns=fixture_shell_live=1;model.ui_interface=XZ_UI_INTERFACE_MODERN;keeps(dir,"modern-stock-window-kept");
 assert(fixture_shell_frames);fake_shell_running=fake_owns=fixture_shell_live=0;fixture_shell_frames=0;
 model.fb_takeover=fb_takeover_active=network_enabled=network_connected=1;play_key.open=play_key_visible=1;
 model.ui_interface=XZ_UI_INTERFACE_CLASSIC;yields(dir,"classic-cable-stock-dialog");
 /* Live native status/counter paths take the same full-screen priority. */
 browse=0;status=0x1adb118;yields(NULL,NULL);status=0;
 browse=0x1adb0d8;touch.visible=1;touch.capture=1;inline_contact=inline_wave_contact=four_contact=1;
 contact(self,300,220,1);assert(stock_calls==1&&last_stock.down&&last_stock.x==300&&last_stock.y==220);
 assert(!touch.capture&&!inline_contact&&!inline_wave_contact&&!four_contact);
 browse=0;contact(self,300,220,0);assert(stock_calls==2&&!last_stock.down);
 stock_global_key=global_stock;stock_encoder_rotate=rotate_stock;stock_encoder_push=push_stock;
 browse=0x1adb0d8;menu_back_key_hook(NULL,NULL);assert(global_calls==1);
 /* Stock modal dialog in CLASSIC keeps 0x4207 rotary pushes untouched; a dialog appearing mid-contact
    clears the mods-owned push contact cleanly so the next press reaches the dialog. */
 {unsigned char push_pkt[16]={0};push_pkt[8]=0x07;push_pkt[9]=0x42;
  int before_g=global_calls;
  push_pkt[11]=0;menu_back_key_hook(NULL,push_pkt);push_pkt[11]=2;menu_back_key_hook(NULL,push_pkt);
  assert(global_calls==before_g+2);
  browse=0;play_key.open=1;
  push_pkt[11]=0;menu_back_key_hook(NULL,push_pkt);assert(global_calls==before_g+2);
  browse=0x1adb0d8;play_key.open=0;
  push_pkt[11]=2;menu_back_key_hook(NULL,push_pkt);assert(global_calls==before_g+2);
  /* Even if a release packet was dropped before the stock dialog appeared, a new press op=0 reaches the dialog. */
#ifndef XZ_STOCK_DIALOG_REFERENCE
  selector_push_contact=SELECTOR_PUSH_UI;
#endif
  push_pkt[11]=0;menu_back_key_hook(NULL,push_pkt);push_pkt[11]=2;menu_back_key_hook(NULL,push_pkt);
#ifndef XZ_STOCK_DIALOG_REFERENCE
  assert(selector_push_contact==SELECTOR_PUSH_NONE);
#endif
  assert(global_calls==before_g+4);}
 assert(encoder_rotate_hook(3)==42&&rotate_calls==3);assert(encoder_push_hook(NULL,NULL,NULL,NULL)==43&&push_calls==1);
 /* MODERN opens the same MODS panel. A live window takes nothing from it: the panel keeps the screen, its touches,
    keys and the encoder, and its dock shows the window in the player's own words until the window goes. */
 model.fb_takeover=fb_takeover_active=network_enabled=network_connected=0;play_key.open=play_key_visible=0;
 fake_shell_running=fake_owns=fixture_shell_live=1;model.ui_interface=XZ_UI_INTERFACE_MODERN;
 model.theme=XZ_THEME_FLAGSHIP;model.modern_look.known=1;caution_text(browse_text,"E-8307: USB ACCESS ERROR");
 touch.visible=visible=1;touch.capture=0;ui.page=XZ_UI_PLAY;keeps(dir,"modern-mods-stock-window");
 assert(model.stock_window&&!strcmp(model.stock_window,"E-8307: USB ACCESS ERROR")&&STRIP_RED);
 int stock_keys=global_calls,stock_touches=stock_calls,stock_turns=rotate_calls,stock_pushes=push_calls;
 assert(encoder_rotate_hook(1)==1&&rotate_calls==stock_turns&&touch.visible&&ui.page==XZ_UI_PLAY);
 contact(self,60,200,1);contact(self,60,200,0);
 assert(stock_calls==stock_touches&&global_calls==stock_keys&&push_calls==stock_pushes&&touch.visible&&visible);
 browse=0;caution_text(browse_text,NULL);memcpy(frame,native_frame,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));
 assert(memcmp(frame,native_frame,sizeof frame)&&xz_mods_visible_v1()&&touch.visible&&!model.stock_window&&!STRIP_RED);
 image(dir,"modern-mods-resumed");
 fake_shell_running=fake_owns=fixture_shell_live=0;fixture_shell_frames=0;model.ui_interface=XZ_UI_INTERFACE_CLASSIC;
 /* Failures and unknown IDs draw the panel instead of handing off. */
 browse=0;memset(&model,0,sizeof model);model.ui_interface=XZ_UI_INTERFACE_CLASSIC;
 fb_takeover_active=network_enabled=network_connected=0;play_key.open=play_key_visible=0;
 touch.visible=visible=1;xz_ui_init(&ui);ui.page=XZ_UI_HOME;
 failed=1;memcpy(frame,native_frame,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));
 assert(memcmp(frame,native_frame,sizeof frame)&&xz_mods_visible_v1());failed=0;
 ids[0]=7777;memcpy(frame,native_frame,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));
 assert(memcmp(frame,native_frame,sizeof frame));ids[0]=0;
 /* Model the native counter draw; presenter input is deliberately unrelated video. */
 memset(native_frame,0,sizeof native_frame);
 struct xz_canvas c={native_frame,800,800,480,0};
 xz_rect(c,0,311,400,169,0x202830);xz_text(c,20,409,"E-8304",2,360,0xffffff);xz_text(c,20,439,"UNSUPPORTED",2,360,0xffffff);
 ids[0]=103;xz_mods_native_frame_v1(native_frame,800,480,800);
 started=0;memcpy(frame,native_frame,sizeof frame);assert(!xz_mods_render_v1(frame,800,480,800,NULL));
 assert(!memcmp(frame,native_frame,sizeof frame));started=1;
 memset(frame,0x55,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));
 for(unsigned y=311;y<480;y++)assert(!memcmp(frame+y*800,native_frame+y*800,400*sizeof *frame));
 assert(frame[80*800+700]!=native_frame[80*800+700]&&xz_mods_visible_v1());image(dir,"classic-mods-counter-E8304");
 int before=stock_calls;contact(self,200,420,1);assert(stock_calls==before+1);
 ids[0]=0;contact(self,200,420,0);assert(stock_calls==before+2);ids[0]=103;
 before=stock_calls;contact(self,700,460,1);contact(self,700,460,0);assert(stock_calls==before);
 touch.visible=visible=1;xz_ui_init(&ui);ui.page=XZ_UI_HOME;
 before=stock_calls;contact(self,700,460,1);contact(self,200,420,1);contact(self,200,420,0);assert(stock_calls==before);
 touch.visible=visible=1;xz_ui_init(&ui);ui.page=XZ_UI_HOME;
 memset(frame,0x33,sizeof frame);pthread_mutex_lock(&ui_mutex);
 assert(xz_mods_render_v1(frame,800,480,800,NULL));pthread_mutex_unlock(&ui_mutex);
 for(unsigned y=311;y<480;y++)assert(!memcmp(frame+y*800,native_frame+y*800,400*sizeof *frame));
 /* Right-deck and simultaneous errors preserve exactly their own regions. */
 ids[0]=0;ids[1]=104;xz_mods_native_frame_v1(native_frame,800,480,800);
 memset(frame,0x33,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));
 for(unsigned y=311;y<480;y++)assert(!memcmp(frame+y*800+400,native_frame+y*800+400,400*sizeof *frame));
 assert(memcmp(frame+311*800,native_frame+311*800,400*sizeof *frame));
 ids[0]=102;xz_mods_native_frame_v1(native_frame,800,480,800);
 memset(frame,0x33,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));
 assert(!memcmp(frame+311*800,native_frame+311*800,169*800*sizeof *frame));
 /* CLASSIC shows the stock deck area, so its dock never carries the error. */
 assert(!model.counter_error[0].code&&!model.counter_error[1].code);
 /* MODERN opens the same panel and keeps a known counter error in the dock's title row instead: the rest of the
    panel draws, the encoder and every other touch stay with MODS, a touch on the strip closes MODS onto the play
    screen, and an unknown or cleared id shows nothing. */
 {
  ids[0]=103;ids[1]=0;memset(&model,0,sizeof model);model.ui_interface=XZ_UI_INTERFACE_MODERN;model.theme=XZ_THEME_FLAGSHIP;
  model.modern_look.known=1;fake_shell_running=fake_owns=fixture_shell_live=1;touch.visible=visible=1;touch.capture=0;
  xz_ui_init(&ui);ui.page=XZ_UI_PLAY;
  memset(frame,0x55,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL)&&xz_mods_visible_v1());
  assert(model.counter_error[0].code&&!strcmp(model.counter_error[0].code,"E-8304")&&!strcmp(model.counter_error[0].text,"UNSUPPORTED"));
  assert(!model.counter_error[1].code&&frame[(XZ_UI_COUNTER_Y+1)*800+300]==rgb(0x5a0c0c));
  /* No stock area is pasted over MODS in MODERN: the dock is the panel's own. */
  assert(memcmp(frame+460*800,native_frame+460*800,400*sizeof *frame));
  image(dir,"modern-mods-counter-E8304");
  int stock_before=stock_calls,rotate_before=rotate_calls;
  assert(encoder_rotate_hook(1)==1&&rotate_calls==rotate_before&&touch.visible);
  contact(self,60,200,1);contact(self,60,200,0);assert(stock_calls==stock_before&&touch.visible&&visible);
  ids[1]=102;assert(xz_mods_render_v1(frame,800,480,800,NULL));
  assert(!strcmp(model.counter_error[1].code,"E-8302")&&!strcmp(model.counter_error[1].text,"CANNOT PLAY TRACK"));
  image(dir,"modern-mods-counter-both");
  ids[0]=7777;ids[1]=0;assert(xz_mods_render_v1(frame,800,480,800,NULL));
  assert(!model.counter_error[0].code&&!model.counter_error[1].code&&frame[(XZ_UI_COUNTER_Y+1)*800+300]!=rgb(0x5a0c0c));
  ids[0]=105;assert(xz_mods_render_v1(frame,800,480,800,NULL)&&!strcmp(model.counter_error[0].text,"NO FILE"));
  contact(self,300,XZ_UI_COUNTER_Y+12,1);assert(!touch.visible&&!visible&&stock_calls==stock_before);
  contact(self,300,XZ_UI_COUNTER_Y+12,0);assert(stock_calls==stock_before);
  fake_shell_running=fake_owns=fixture_shell_live=0;fixture_shell_frames=0;model.ui_interface=XZ_UI_INTERFACE_CLASSIC;
 }
 ids[0]=ids[1]=0;
 /* The E-8307 hub warning stays up while the loopback cable is in. It is never an error, in either interface and
    whatever the decks 3 and 4 route says: no window for the dock, no strip, and MODS keeps the screen, its keys and
    its touches; CLASSIC's own window shows the calm card. Any other E-8307 text is an ordinary window. */
 for(int iface=0;iface<2;iface++){
  memset(&model,0,sizeof model);model.ui_interface=iface?XZ_UI_INTERFACE_MODERN:XZ_UI_INTERFACE_CLASSIC;
  model.theme=iface?XZ_THEME_FLAGSHIP:0;model.modern_look.known=1;
  fake_shell_running=fake_owns=fixture_shell_live=iface;touch.visible=visible=1;touch.capture=0;
  fb_takeover_active=network_connected=network_enabled=0;play_key.open=play_key_visible=0;dv.open=dv.painted=dv.painted_open=0;
  xz_ui_init(&ui);ui.page=XZ_UI_PLAY;
  fixture_route=(struct xz_extra_route_status){0};fixture_route.state=XZ_EXTRA_ROUTE_NOT_DETECTED;
  status=0x1adb118;caution_text(status_text,"E-8307: HUBS ARE NOT SUPPORTED");
  memset(frame,0x55,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL)&&xz_mods_visible_v1());
  assert(!model.stock_window&&!STRIP_RED&&hub_calm_shown);
  image(dir,iface?"modern-mods-hub-no-error":"classic-mods-hub-no-error");
  int stock_before=stock_calls,rotate_before=rotate_calls;
  assert(encoder_rotate_hook(1)==1&&rotate_calls==rotate_before&&touch.visible);
  contact(self,60,200,1);contact(self,60,200,0);assert(stock_calls==stock_before&&touch.visible&&visible);
  static const enum xz_extra_route_state routes[]={XZ_EXTRA_ROUTE_STARTING,XZ_EXTRA_ROUTE_READY,XZ_EXTRA_ROUTE_FAILED,XZ_EXTRA_ROUTE_LOST};
  for(size_t r=0;r<sizeof routes/sizeof *routes;r++){
   fixture_route.state=routes[r];fixture_route.revision=3;fixture_route.fail_part=XZ_EXTRA_ROUTE_PART_PORT;
   assert(xz_mods_render_v1(frame,800,480,800,NULL)&&!model.stock_window&&!STRIP_RED&&hub_calm_shown);
  }
  fixture_route=(struct xz_extra_route_status){0};fixture_route.state=XZ_EXTRA_ROUTE_NOT_DETECTED;
  caution_text(status_text,"E-8307: USB ACCESS ERROR");memcpy(native_frame,frame,sizeof frame);keeps(NULL,NULL);
  assert(model.stock_window&&!strcmp(model.stock_window,"E-8307: USB ACCESS ERROR")&&STRIP_RED&&!hub_calm_shown);
  image(dir,iface?"modern-mods-usb-access-error":"classic-mods-usb-access-error");
  status=0;caution_text(status_text,NULL);
  assert(xz_mods_render_v1(frame,800,480,800,NULL)&&!model.stock_window&&!STRIP_RED&&!hub_calm_shown);
 }
 fake_shell_running=fake_owns=fixture_shell_live=0;fixture_shell_frames=0;
 no_dialog:
 /* Closing the stock dialog resumes the unchanged panel state and rendering. */
 memset(&model,0,sizeof model);model.ui_interface=XZ_UI_INTERFACE_CLASSIC;model.theme=0;
 touch.visible=visible=1;fb_takeover_active=network_connected=network_enabled=0;
 play_key.open=play_key_visible=0;dv.open=dv.painted=dv.painted_open=0;
 xz_ui_init(&ui);ui.page=XZ_UI_HOME;
 memset(frame,0,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));
 image(dir,"no-dialog-panel");
 touch.visible=visible=0;
 memset(frame,0,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));image(dir,"no-dialog-classic");
 fake_shell_running=fake_owns=fixture_shell_live=1;model.ui_interface=XZ_UI_INTERFACE_MODERN;
 memset(frame,0,sizeof frame);assert(xz_mods_render_v1(frame,800,480,800,NULL));image(dir,"no-dialog-modern");
 fake_shell_running=fake_owns=fixture_shell_live=0;
 puts("PASS real runtime all overlay priority, busy cache, modern native fallback, touch release, stock keys in CLASSIC only, MODERN and MODS keep the screen over a live window with its text in the dock, MODERN counter strip, E-8307 hub warning never an error, and resume");
 return 0;
}

