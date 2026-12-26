/* SPDX-License-Identifier: MIT */
/* xz_stock_breath (xz_directfb_hook.c, extracted by verify_stock_breath.py into stock_breath_source.inc): the 1 ms
   rest the stock event hook gives the stock interface thread. It is for a stock thread that loops through its
   events without waiting; it is not taken while stock publishes its own frames in CLASSIC, where the unmodded
   player takes none. A model clock; usleep advances it. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#ifdef NDEBUG
#error stock breath acceptance requires active assertions
#endif
#ifndef XZ_STOCK_FRAME_FLOOR_US
#define XZ_STOCK_FRAME_FLOOR_US 40000u
#endif
static uint64_t now_us=1700000000000000ull;
static unsigned sleeps;static uint64_t slept_us;
static uint64_t monotonic_us(void){return now_us;}
static uint32_t wallclock_ms(void){return (uint32_t)(now_us/1000u);} /* the same clock, as in the receiver */
static int fake_usleep(unsigned us){sleeps++;slept_us+=us;now_us+=us;return 0;}
#define usleep fake_usleep
static uint32_t stock_frame_floor_us=XZ_STOCK_FRAME_FLOOR_US;
static uint64_t stock_rested_us;
static volatile uint32_t stock_breaths,stock_breaths_spared;
#include "stock_breath_source.inc"
/* One second of stock events 2 ms apart; flip_every_us: a CLASSIC flip that often (0: none), as
   classic_primary_flip stamps it. Returns the rests taken. */
static unsigned second(unsigned flip_every_us){
 unsigned before=sleeps;uint64_t end=now_us+1000000u,next_flip=now_us;
 while(now_us<end){
  if(flip_every_us&&now_us>=next_flip){uint32_t ms=wallclock_ms();stock_flipped_ms=ms?ms:1u;next_flip+=flip_every_us;}
  xz_stock_breath();now_us+=2000;
 }
 return sleeps-before;
}
int main(void){
 /* No frames at all (stock loops through its events): 1 ms in every 20 ms, as before. */
 unsigned idle=second(0);
 printf("stock breaths a second: %u with no frames",idle);
 assert(idle>=40&&idle<=50&&slept_us==(uint64_t)idle*1000u&&stock_breaths==idle&&!stock_breaths_spared);
 /* CLASSIC at 61.6 frames a second, and at a slow 10: stock is publishing, no rest is taken from it. Before
    2026-12-26 this was the same 40 to 50 sleeps a second, each before the event stock was about to handle. */
 second(16240);unsigned playing=second(16240);
 printf(", %u while CLASSIC publishes 61.6 frames a second",playing);
 assert(!playing&&stock_breaths_spared>=40);
 assert(!second(90000));
 /* The frames stop: rested again XZ_STOCK_BREATH_FLIP_MS after the last flip, not before. */
 {
  uint32_t ms=wallclock_ms();stock_flipped_ms=ms?ms:1u;unsigned before=sleeps;uint64_t flipped=now_us;
  while(sleeps==before){xz_stock_breath();if(sleeps==before)now_us+=2000;}
  uint64_t waited=now_us-1000u-flipped; /* the sleep itself moved the clock 1 ms */
  assert(waited>=(uint64_t)XZ_STOCK_BREATH_FLIP_MS*1000u&&waited<(uint64_t)XZ_STOCK_BREATH_FLIP_MS*1000u+4000u);
  unsigned after=second(0);printf(", %u once they stop\n",after);assert(after>=40&&after<=50);
 }
 /* A frame held back for MODERN or MODS rests in stock_frame_pace: no second rest within 20 ms of it. */
 {unsigned before=sleeps;stock_flipped_ms=0;stock_rested_us=now_us;now_us+=19000;xz_stock_breath();assert(sleeps==before);
  now_us+=2000;xz_stock_breath();assert(sleeps==before+1);}
 /* The 32-bit millisecond clock wrapping between a flip and the event after it. */
 {
  now_us=((uint64_t)UINT32_MAX-3u)*1000u+((uint64_t)1<<32)*1000u*7u;stock_rested_us=0;
  uint32_t ms=wallclock_ms();assert(ms==UINT32_MAX-3u);stock_flipped_ms=ms;
  unsigned before=sleeps;now_us+=10000;assert(wallclock_ms()<10u);xz_stock_breath();assert(sleeps==before);
  now_us+=(uint64_t)XZ_STOCK_BREATH_FLIP_MS*1000u;xz_stock_breath();assert(sleeps==before+1);
 }
 /* The frame floor at 0 turns every rest off, as before. */
 {unsigned before=sleeps;stock_frame_floor_us=0;stock_flipped_ms=0;now_us+=1000000;xz_stock_breath();assert(sleeps==before);}
 puts("PASS stock breath: none while CLASSIC publishes frames, 1 ms in 20 ms when stock loops without drawing, resumed 100 ms after the last flip, clock wrap, floor 0");
 return 0;
}
