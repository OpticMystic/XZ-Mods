/* SPDX-License-Identifier: MIT */
/* What the receiver's three questions cost (ui_runtime.c xz_mods_visible_v1, xz_mods_takeover_v1,
   xz_mods_full_frame_v1), through the real ui_runtime.c and stock_dialog.c with every guarded read counted. The
   receiver asks them on every stock Flip and at every vertical blank. With CLASSIC closed they read nothing of the
   player; their answers, with or without a player window up, are the ones the old order gave, and with the panel,
   the shell, the key controls or the VJ picture up they observe as before. No clock here, so nothing is held
   (stock_dialog.c): every observation shows as its reads. */
#define main controls_original_main
#include "test_runtime_controls.c"
#undef main
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
#define xz_read_memory fixture_read_memory
#include "../stock_dialog_fixture.h"
#undef xz_read_memory
static unsigned reads;
int xz_read_memory(uint32_t at,void *out,size_t n){reads++;return fixture_read_memory(at,out,n);}
#include "../stock_dialog.c"
int xz_shell_runtime_frame(uint16_t *pixels,size_t stride,const struct xz_shell_runtime_frame_input *in){
 (void)pixels;(void)stride;(void)in;return 0;
}
static int vj_content=1;
static int fixture_vj_content(void){return vj_content;}
/* The answers of the order before 2026-12-26: the stock windows first, then the question. */
static int old_dialog_up(int window){
 if(!window)return 0;
 if(__atomic_load_n(&visible,__ATOMIC_ACQUIRE)||!__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE))return 0;
 return !xz_shell_runtime_owns();
}
static int old_visible(int window){
 if(xz_mods_is_off()||old_dialog_up(window))return 0;
 return __atomic_load_n(&visible,__ATOMIC_ACQUIRE)||__atomic_load_n(&play_key_visible,__ATOMIC_ACQUIRE)||xz_shell_runtime_owns();
}
static int old_takeover(int window){return !xz_mods_is_off()&&!old_dialog_up(window)&&takeover_link_shown();}
static int old_full(int window){
 if(xz_mods_is_off()||old_dialog_up(window)||takeover_on_screen())return 0;
 if(__atomic_load_n(&visible,__ATOMIC_ACQUIRE))return !__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE);
 return xz_shell_runtime_owns();
}
static void vj_link(int on){
 __atomic_store_n(&fb_takeover_active,on,__ATOMIC_RELEASE);__atomic_store_n(&network_enabled,on,__ATOMIC_RELEASE);
 __atomic_store_n(&network_connected,on,__ATOMIC_RELEASE);
}
int main(void){
 started=1;settings_readonly=1;
 xz_ui_init(&ui);xz_ui_init(&inline_ui);xz_native_touch_init(&touch,&ui,&model,apply,NULL);stock_touch=stock;
 receiver_vj_content=fixture_vj_content;
 model.ui_interface=XZ_UI_INTERFACE_CLASSIC;interface_publish_locked();
 assert(__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE));
 /* One observation is what the comment in stock_dialog.c says it is. */
 status=browse=0;reads=0;assert(!xz_stock_dialog_active());unsigned one=reads;assert(one==9);

 /* CLASSIC closed: a play frame of five flips and one blank asks the first two questions six times. Nothing is read,
    with no window and with a player window up. Before: one observation for each question of each call. */
 for(int window=0;window<2;window++){
  status=window?0x1adb118:0;if(window)caution_text(status_text,"E-8304: USB ACCESS ERROR");
  reads=0;
  for(int i=0;i<6;i++){assert(!xz_mods_visible_v1()&&!xz_mods_takeover_v1());}
  assert(!xz_mods_full_frame_v1());
  if(reads){fprintf(stderr,"FAIL closed CLASSIC, window %d: %u guarded reads for the receiver's questions (0 expected)\n",window,reads);assert(0);}
 }
 printf("closed CLASSIC: 0 guarded reads for 13 questions (before: %u)\n",13*one);

 /* Every state the three answers depend on, with and without a player window: the same answers as the old order,
    and an observation whenever the answer depends on one. */
 unsigned states=0;
 for(int off=0;off<2;off++)for(int panel=0;panel<2;panel++)for(int keys=0;keys<2;keys++)for(int shell=0;shell<2;shell++)
 for(int linked=0;linked<2;linked++)for(int classic=0;classic<2;classic++)for(int window=0;window<2;window++){
  __atomic_store_n(&mods_off,off,__ATOMIC_RELEASE);
  __atomic_store_n(&visible,panel,__ATOMIC_RELEASE);__atomic_store_n(&play_key_visible,keys,__ATOMIC_RELEASE);
  fake_shell_running=shell;fake_owns=shell;vj_link(linked);
  __atomic_store_n(&stock_counter_classic,classic,__ATOMIC_RELEASE);
  status=window?0x1adb118:0;caution_text(status_text,window?"E-8304: USB ACCESS ERROR":NULL);
  int want_visible=old_visible(window),want_takeover=old_takeover(window),want_full=old_full(window);
  reads=0;int got=xz_mods_visible_v1();unsigned visible_reads=reads;
  reads=0;int got_takeover=xz_mods_takeover_v1();unsigned takeover_reads=reads;
  reads=0;int got_full=xz_mods_full_frame_v1();unsigned full_reads=reads;
  if(got!=want_visible||got_takeover!=want_takeover||got_full!=want_full){
   fprintf(stderr,"FAIL off=%d panel=%d keys=%d shell=%d link=%d classic=%d window=%d: visible %d (%d) takeover %d (%d) full %d (%d)\n",
    off,panel,keys,shell,linked,classic,window,got,want_visible,got_takeover,want_takeover,got_full,want_full);assert(0);
  }
  /* Only states whose answer can actually change on a player window observe stock (play_key_visible in CLASSIC,
     or VJ takeover in CLASSIC); closed CLASSIC, MODERN, panel and shell skip the guarded reads completely. */
  assert(!off&&!panel&&!shell&&keys?visible_reads>=one:!visible_reads);
  assert(!off&&linked&&classic?takeover_reads>=one:!takeover_reads);
  assert(!full_reads);
  states++;
 }
 /* The key controls over CLASSIC's play screen yield to a player window, which is why that state still looks. */
 __atomic_store_n(&mods_off,0,__ATOMIC_RELEASE);__atomic_store_n(&visible,0,__ATOMIC_RELEASE);fake_shell_running=fake_owns=0;vj_link(0);
 __atomic_store_n(&stock_counter_classic,1,__ATOMIC_RELEASE);__atomic_store_n(&play_key_visible,1,__ATOMIC_RELEASE);
 status=0;assert(xz_mods_visible_v1());
 status=0x1adb118;caution_text(status_text,"E-8304: USB ACCESS ERROR");assert(!xz_mods_visible_v1());
 __atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);status=0;
 printf("PASS the receiver's questions: nothing read of the player while CLASSIC is closed, the old answers in %u states, observed as before with the panel, shell, key controls or VJ picture up\n",states);
 return 0;
}
