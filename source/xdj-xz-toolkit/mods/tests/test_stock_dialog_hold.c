/* SPDX-License-Identifier: MIT */
/* The stock-window observation is shared by the calls of one burst (stock_dialog.c held_state). The real
   stock_dialog.c over the firmware read fixture, with the reads counted and a clock this test steps.
   verify_stock_dialog_hold.py also builds this file with XZ_STOCK_DIALOG_HOLD_US=0: every call observes, as before. */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef NDEBUG
#error Stock dialog hold acceptance requires active assertions
#endif
#include "../stock_dialog_fixture.h"
static unsigned reads;
int counted_read(uint32_t at,void *out,size_t n);
#define xz_read_memory counted_read
#include "../stock_dialog.c"
#undef xz_read_memory
int counted_read(uint32_t at,void *out,size_t n){reads++;return xz_read_memory(at,out,n);}
static uint64_t now_us=1000000;static int clock_fails;
uint64_t xz_stock_dialog_clock_us(void){return clock_fails?0:now_us;}
void xz_log(const char *text){(void)text;}
static unsigned repaints;
void xz_native_skin_request_repaint(void){repaints++;}
enum {OBSERVATION=9}; /* guarded reads with no window up: 2 prologues, 2 window cells twice, 1 prologue, counters twice */

/* What the stock interface thread asks for while it draws one CLASSIC play frame: every primary Flip asks twice
   (xz_mods_visible_v1, xz_mods_takeover_v1), every window unlock twice (native_wave_runtime.c unlock_hook, before
   2026-12-25 for every window), the waveform's lock and unlock once each (play_scene). */
static unsigned frame_reads(unsigned flips,unsigned unlocks,unsigned draw_us){
 unsigned before=reads,asks=flips*2+unlocks*2+2;
 for(unsigned i=0;i<asks;i++){
  if(i&1)(void)xz_stock_counter_ids(NULL);else (void)xz_stock_dialog_active();
  now_us+=draw_us/asks;
 }
 return reads-before;
}
static void *other_thread(void *unused){
 (void)unused;unsigned before=reads;
 assert(!xz_stock_dialog_active());assert(reads==before+OBSERVATION); /* its own observation, not this thread's */
 return NULL;
}
int main(void){
#if XZ_STOCK_DIALOG_HOLD_US
 const unsigned hold=XZ_STOCK_DIALOG_HOLD_US;
 /* One observation, then none while it is young; counters and the window share it. */
 assert(!xz_stock_dialog_active()&&reads==OBSERVATION);
 for(int i=0;i<50;i++){assert(!xz_stock_dialog_active());assert(!xz_stock_counter_ids(NULL));}
 assert(reads==OBSERVATION);
 now_us+=hold-1;assert(!xz_stock_dialog_active()&&reads==OBSERVATION);
 now_us+=1;assert(!xz_stock_dialog_active()&&reads==2*OBSERVATION);
 /* A window raised inside the hold is seen once the observation is HOLD old, and asks stock to repaint. */
 unsigned r=repaints;
 browse=0x1adb0d8;caution_text(browse_text,"E-8304: USB ACCESS ERROR");
 assert(!xz_stock_dialog_active());now_us+=hold;assert(xz_stock_dialog_active()&&repaints==r+1);
 char text[XZ_STOCK_WINDOW_TEXT];assert(xz_stock_window_text(text)&&!strcmp(text,"E-8304: USB ACCESS ERROR"));
 browse=0;caution_text(browse_text,NULL);
 assert(xz_stock_dialog_active());now_us+=hold;assert(!xz_stock_dialog_active()&&repaints==r+2);
 /* A counter error: the mask and the IDs come from the same observation. */
 ids[1]=103;now_us+=hold;uint32_t got[2]={0};
 assert(xz_stock_counter_ids(got)==2u&&got[1]==103&&!xz_stock_dialog_active());
 unsigned before=reads;ids[1]=0;assert(xz_stock_counter_ids(got)==2u&&reads==before);
 now_us+=hold;assert(!xz_stock_counter_ids(got)&&!got[1]);
 /* A clock that steps back observes again; a clock that fails never keeps an observation. */
 before=reads;now_us-=10;assert(!xz_stock_dialog_active()&&reads==before+OBSERVATION);
 clock_fails=1;before=reads;
 for(int i=0;i<3;i++)assert(!xz_stock_dialog_active());
 assert(reads==before+3*OBSERVATION);
 browse=0x1adb0d8;assert(xz_stock_dialog_active());browse=0;assert(!xz_stock_dialog_active());
 clock_fails=0;now_us+=hold;
 before=reads;assert(!xz_stock_dialog_active()&&reads==before+OBSERVATION);
 /* Each thread keeps its own. */
 pthread_t thread;assert(!pthread_create(&thread,NULL,other_thread,NULL));assert(!pthread_join(thread,NULL));
 before=reads;assert(!xz_stock_dialog_active()&&reads==before);
 /* A 16.24 ms CLASSIC frame whose calls spread over 6 ms: at most three observations, not one per call. */
 now_us+=hold;
 for(unsigned flips=1;flips<=5;flips++){
  unsigned n=frame_reads(flips,4,6000);now_us+=10240;
  printf("%u flips, 4 window unlocks: %u guarded reads a frame (%u system calls), was %u (%u)\n",flips,n,n*2,
   (flips*2+4*2+2)*OBSERVATION,(flips*2+4*2+2)*OBSERVATION*2);
  assert(n<=3*OBSERVATION);
 }
 puts("PASS stock window observation shared inside 4 ms: per thread, exact after the hold, never kept by a failed clock");
#else
 /* No hold: the previous behaviour, one observation per call. */
 assert(!xz_stock_dialog_active()&&reads==OBSERVATION);
 browse=0x1adb0d8;assert(xz_stock_dialog_active());browse=0;assert(!xz_stock_dialog_active());
 unsigned n=frame_reads(4,4,6000);assert(n==(4*2+4*2+2)*OBSERVATION);
 (void)other_thread;(void)clock_fails;
 printf("PASS hold 0: every call observes (%u guarded reads in a 4-flip frame)\n",n);
#endif
 return 0;
}
