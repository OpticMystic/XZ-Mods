/* SPDX-License-Identifier: MIT */
/* The statistics line's CLASSIC cost fields (xz_directfb_hook.c write_runtime_stats_if_due, classic_paint_cost,
   classic_cost_window, extracted by verify_classic_gui_cost.py into classic_cost_source.inc): what the mods cost the
   stock interface thread in each one-second window. */
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#ifdef NDEBUG
#error CLASSIC cost fields require active assertions
#endif
enum { VSYNC_PROBING, VSYNC_LOCKED, VSYNC_UNAVAILABLE };
static volatile uint32_t flip_count,filmstrip_draw_count,tick_count,preview_draw_count,preview_frame_count,framebuffer_present_count;
static volatile uint32_t vsync_state=VSYNC_LOCKED,vsync_count,present_late_count,present_timer_ticks,present_missed_vsync,present_skipped;
static volatile uint32_t classic_paints,classic_patches,classic_restores,classic_touched,classic_paint_us,classic_paint_max_us;
static volatile uint32_t classic_whole,classic_flip_us,classic_flip_max_us,classic_hidden,classic_clipped;
static uint32_t present_late_limit_us,stock_frame_floor_us;
static volatile uint32_t present_late_admitted,present_late_admit_max_us,stock_breaths,stock_breaths_spared,present_hist[5];
static struct timeval stats_window_started;
static float present_interval_min_ms,present_interval_max_ms,latest_scroll_px_f;
static uint16_t preview_width,preview_height,asset_width,asset_height;
static uint32_t *mods_classic_cost,*mods_wave_cost,*mods_master_cost,*mods_hold_cost,*mods_native_cost,*mods_sync_cost;
static uint32_t *mods_scroll_cost,*mods_band_cost,*mods_stock_columns;
#include "xz_classic_pace.h"
static struct xz_classic_pace classic_pace;
static struct {uint32_t blits,pixels,replays;} classic_compose;
static uint32_t display_rest;static volatile uint32_t display_rest_polls;
/* The model's clock and the report queue. */
static uint64_t now_us=1700000000000000ull;
static int fake_gettimeofday(struct timeval *t,void *zone){(void)zone;t->tv_sec=(time_t)(now_us/1000000u);t->tv_usec=(suseconds_t)(now_us%1000000u);return 0;}
#define gettimeofday fake_gettimeofday
#ifndef REPORT_TEXT
#error verify_classic_gui_cost.py passes the text size of a queued report
#endif
static char reported[REPORT_TEXT+1];static size_t reported_length;static unsigned reports;
static int xz_display_report_submit(unsigned kind,const char *text,size_t length){
 assert(kind==1u&&length<REPORT_TEXT); /* xz_display_reports.h: a longer line is dropped */
 memcpy(reported,text,length);reported[length]=0;reported_length=length;reports++;return 1;
}
#include "classic_cost_source.inc"
static const char *field(const char *name){
 static char value[64];char key[64];snprintf(key,sizeof key," %s=",name);
 const char *at=strstr(reported,key);assert(at);at+=strlen(key);
 size_t n=strcspn(at," \n");assert(n<sizeof value);memcpy(value,at,n);value[n]=0;return value;
}
static void second(void){unsigned before=reports;now_us+=1000000u;write_runtime_stats_if_due();assert(reports==before+1);}
int main(void){
 uint32_t refresh[11]={1,11},wave[5]={1,0,0,0,0};
 write_runtime_stats_if_due();assert(!reports); /* the first call opens the window */
 /* A runtime without the counters (an older libxz-mods.so): the fields are there and read zero. */
 classic_paint_cost(now_us,now_us+700);classic_paint_cost(now_us,now_us+250);
 second();
 assert(!strcmp(field("classic_paint_us"),"950")&&!strcmp(field("classic_paint_max_us"),"700"));
 assert(!strcmp(field("classic_flip"),"0/0"));
 /* Stock's own flips: their summed time and the longest, cleared with the window; a clock step is no flip. */
 classic_flip_cost(now_us,now_us+16200);classic_flip_cost(now_us,now_us+32400);classic_flip_cost(now_us,now_us+300);
 classic_flip_cost(now_us,now_us-5);classic_flip_cost(now_us,now_us+2000000u);
 second();assert(!strcmp(field("classic_flip"),"48900/32400"));
 second();assert(!strcmp(field("classic_flip"),"0/0"));
 assert(!strcmp(field("classic_wave"),"0/0/0/0")&&!strcmp(field("classic_refresh"),"0/0/0/0/0"));
 assert(!strcmp(field("classic_master"),"0/0")&&!strcmp(field("classic_whole"),"0"));
 assert(!strcmp(field("classic_hidden"),"0/0"));
 /* Stock flips dropped inside a rectangle the mods own, and those cut down to what shows: per window. */
 classic_hidden=118;classic_clipped=4;second();assert(!strcmp(field("classic_hidden"),"118/4"));
 second();assert(!strcmp(field("classic_hidden"),"0/0"));
 /* The event-loop rests stock was spared while it published CLASSIC frames, beside the ones it took. */
 stock_breaths=2;stock_breaths_spared=47;second();
 assert(!strcmp(field("stock_breaths"),"2")&&!strcmp(field("breaths_spared"),"47"));
 second();assert(!strcmp(field("stock_breaths"),"0")&&!strcmp(field("breaths_spared"),"0"));
 assert(reported[reported_length-1]=='\n');
 /* Each window shows what happened in it: the paints' time is cleared, the mods' running counters are differenced. */
 second();assert(!strcmp(field("classic_paint_us"),"0")&&!strcmp(field("classic_paint_max_us"),"0"));
 mods_classic_cost=refresh;mods_wave_cost=wave;
 wave[1]=60;wave[2]=42000;wave[3]=1900;wave[4]=9000;refresh[2]=20;refresh[3]=31000;refresh[4]=1;refresh[5]=1600;refresh[6]=75;
 second();
 assert(!strcmp(field("classic_wave"),"60/42000/1900/9000")&&!strcmp(field("classic_refresh"),"20/31000/1/1600/75"));
 assert(wave[3]==0); /* the longest unlock is per window: the reader clears it */
 wave[1]+=61;wave[2]+=30000;wave[3]=800;wave[4]+=8000;refresh[2]+=19;refresh[3]+=28000;refresh[6]+=70;
 second();
 assert(!strcmp(field("classic_wave"),"61/30000/800/8000")&&!strcmp(field("classic_refresh"),"19/28000/0/0/70"));
 /* A runtime with seven words (before the master and redraw counters): those two read zero, the rest are shown. */
 refresh[7]=2;refresh[8]=2;classic_whole=3;second();
 assert(!strcmp(field("classic_master"),"0/0")&&!strcmp(field("classic_whole"),"3"));
 /* With them: the key master gained or lost and the whole-screen redraws asked of stock, per window; stock's
    flips of its whole surface are the receiver's own count and clear with the window. */
 mods_master_cost=refresh;second();
 assert(!strcmp(field("classic_master"),"2/2")&&!strcmp(field("classic_whole"),"0"));
 refresh[7]+=4;refresh[8]+=5;classic_whole=6;second();
 assert(!strcmp(field("classic_master"),"4/5")&&!strcmp(field("classic_whole"),"6"));
 second();assert(!strcmp(field("classic_master"),"0/0")&&!strcmp(field("classic_whole"),"0"));
 /* A runtime with eleven words also shows the refreshes that held the last confirmed master and the redraws the play
    screen was spared; one without them reads zero. */
 refresh[9]=3;refresh[10]=1;second();assert(!strcmp(field("classic_hold"),"0/0"));
 mods_hold_cost=refresh;second();assert(!strcmp(field("classic_hold"),"3/1")&&!strcmp(field("classic_master"),"0/0"));
 refresh[9]+=2;second();assert(!strcmp(field("classic_hold"),"2/0"));second();assert(!strcmp(field("classic_hold"),"0/0"));
 /* The display threads' rest is a state and a count per window; the native gathers and the stock clock's polls are the
    mods' running counters, zero from a runtime without them. */
 display_rest=1;display_rest_polls=30;second();
 assert(!strcmp(field("display_rest"),"1/30")&&!strcmp(field("classic_native"),"0/0")&&!strcmp(field("sync_poll"),"0/0/0"));
 display_rest=0;second();assert(!strcmp(field("display_rest"),"0/0"));
 uint32_t native[3]={1,10,2},sync[4]={1,28,1500,3};mods_native_cost=native;mods_sync_cost=sync;second();
 assert(!strcmp(field("classic_native"),"10/2")&&!strcmp(field("sync_poll"),"28/1500/3"));
 native[1]+=9;sync[1]+=12;sync[2]+=600;sync[3]+=18;second();
 assert(!strcmp(field("classic_native"),"9/0")&&!strcmp(field("sync_poll"),"12/600/18"));
 /* How stock's frames fit the panel, the waveform surface, the band and the composition under it: per window. */
 assert(!strcmp(field("classic_pace"),"0/0/0/0")&&!strcmp(field("classic_band"),"0/0/0")&&!strcmp(field("stock_columns"),"0")&&!strcmp(field("classic_scroll"),"0/0"));
 classic_pace=(struct xz_classic_pace){.left_us=7,.frames={20,6,2,1},.work_us=800000,.work_max_us=61000,.cpu_us=700000};
 classic_compose.blits=180;classic_compose.pixels=5100999;classic_compose.replays=6;second();
 assert(!strcmp(field("classic_pace"),"20/6/2/1")&&!strcmp(field("classic_work"),"800000/61000/700000")&&!strcmp(field("classic_under"),"180/5100/6"));
 second();assert(!strcmp(field("classic_pace"),"0/0/0/0")&&!strcmp(field("classic_work"),"0/0/0")&&!strcmp(field("classic_under"),"0/0/0")&&classic_pace.left_us==7);
 uint32_t scroll[12]={2},drawn[4]={1},columns[1]={0};mods_scroll_cost=scroll;mods_band_cost=drawn;mods_stock_columns=columns;
 scroll[7]=30;scroll[8]=120000;drawn[1]=29;drawn[2]=1;drawn[3]=30;columns[0]=536;second();
 assert(!strcmp(field("classic_scroll"),"30/120000")&&!strcmp(field("classic_band"),"29/1/30")&&!strcmp(field("stock_columns"),"536"));
 second();assert(!strcmp(field("classic_scroll"),"0/0")&&!strcmp(field("classic_band"),"0/0/0")&&!strcmp(field("stock_columns"),"0"));
 /* Counters that wrap still difference correctly. */
 wave[1]=5;wave[2]=7; /* wrapped past 2^32 */
 second();
 {
  char want[64];snprintf(want,sizeof want,"%u/%u/0/0",5u-121u,7u-72000u);assert(!strcmp(field("classic_wave"),want));
 }
 /* A clock step never becomes a paint that took hours. */
 classic_paint_cost(now_us,now_us-5);classic_paint_cost(now_us,now_us+2000000u);
 second();assert(!strcmp(field("classic_paint_us"),"0"));
 /* A busy second (every count and time as large as one second allows) still fits the report queue with room. */
 flip_count=framebuffer_present_count=preview_draw_count=preview_frame_count=filmstrip_draw_count=tick_count=vsync_count=9999;
 present_late_count=present_timer_ticks=present_missed_vsync=present_skipped=present_late_admitted=9999;
 present_late_admit_max_us=present_late_limit_us=12000;stock_frame_floor_us=100000;stock_breaths=9999;
 for(int i=0;i<5;i++)present_hist[i]=9999;
 classic_paints=classic_patches=classic_restores=classic_touched=9999;classic_paint_us=classic_paint_max_us=999999;
 preview_width=preview_height=asset_width=asset_height=4096;latest_scroll_px_f=4095.99f;
 present_interval_min_ms=present_interval_max_ms=999.99f;
 wave[1]+=9999;wave[2]+=999999;wave[3]=999999;wave[4]+=999999;refresh[2]+=9999;refresh[3]+=999999;refresh[4]+=9999;refresh[5]+=999999;refresh[6]+=9999;
 refresh[7]+=9999;refresh[8]+=9999;refresh[9]+=9999;refresh[10]+=9999;classic_whole=9999;classic_flip_us=classic_flip_max_us=999999;
 classic_hidden=classic_clipped=9999;stock_breaths_spared=9999;
 display_rest=1;display_rest_polls=9999;native[1]+=9999;native[2]+=9999;sync[1]+=9999;sync[2]+=999999;sync[3]+=9999;
 for(int i=0;i<4;i++)classic_pace.frames[i]=99;
 classic_pace.work_us=classic_pace.work_max_us=classic_pace.cpu_us=999999;classic_compose.blits=99999;classic_compose.pixels=99999999;classic_compose.replays=9999;
 scroll[7]+=9999;scroll[8]+=999999;drawn[1]+=9999;drawn[2]+=9999;drawn[3]+=9999;columns[0]+=99999;
 second();
 assert(reported_length<REPORT_TEXT-100&&reported[reported_length-1]=='\n');
 assert(!strcmp(field("classic_wave"),"9999/999999/999999/999999")&&!strcmp(field("classic_refresh"),"9999/999999/9999/999999/9999"));
 assert(!strcmp(field("classic_hold"),"9999/9999")&&!strcmp(field("classic_master"),"9999/9999")&&!strcmp(field("classic_whole"),"9999"));
 printf("PASS CLASSIC cost fields: paint time per window, the mods' wave, refresh, master and redraw counters differenced, absent counters read zero, busiest line %zu bytes\n",reported_length);
 return 0;
}
