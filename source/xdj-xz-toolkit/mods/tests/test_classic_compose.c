/* SPDX-License-Identifier: MIT */
/* Stock's composition under rectangles the mods own (xz_classic_compose.h, the primary surface's Blit) and the real
   flip path (extracted by verify_classic_flip.py), over a model of stock's frame: windows copied with a colour key into
   one persistent back buffer, then one flip of the whole surface, as firmware 1.26 does. A second back buffer takes
   every blit and every paint without the hook; after each flip both must be the same, whatever the paint did. */
#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#error composition acceptance requires active assertions
#endif
#include "xz_classic_flip.h"
#include "xz_classic_pace.h"
enum {W=800,H=480,WINDOWS=7};
typedef int DFBResult;typedef unsigned DFBSurfaceFlipFlags;
typedef struct {int x1,y1,x2,y2;} DFBRegion;
typedef struct {int x,y,w,h;} DFBRectangle;
typedef struct {int w,h;uint16_t *pixels;} IDirectFBSurface;
struct fake_dfb {void (*WaitIdle)(struct fake_dfb*);};
static struct fake_dfb *directfb_interface;
#define DFB_OK 0
#define DSFLIP_WAIT 1u
#define DSFLIP_BLIT 2u
#define DSFLIP_WAITFORSYNC 5u
#include "xz_classic_compose.h"
static uint16_t hooked[W*H],plain[W*H];
static IDirectFBSurface surface={W,H,hooked},reference={W,H,plain},window[WINDOWS];
static uint64_t now_us=5000000,copied;
static uint32_t wallclock_ms(void){return (uint32_t)(now_us/1000u);}
static uint64_t monotonic_us(void){return now_us;}
static int overlay_up,panel_visible;
static int overlay_is_active(void){return overlay_up;}
static uint32_t overlay_wake_seen;
static void overlay_wake_threads(void){}
static int mods_panel_visible(void){return panel_visible;}
static int framebuffer_presenter_started=1,primary_60hz_presenter_started;
static void *mods_render=(void*)1;
static uint32_t flip_count,classic_front_stale,classic_input_ms,stock_flipped_ms,xz_kart_primary_display_proof_v1[16],diagnostic_primary_logged;
static volatile uint32_t classic_paints,classic_patches,classic_restores,classic_touched,classic_hidden,classic_clipped,classic_whole;
static void classic_paint_cost(uint64_t a,uint64_t b){(void)a;(void)b;}
static void classic_flip_cost(uint64_t a,uint64_t b){(void)a;(void)b;}
static int diagnostic_primary_active(int o){(void)o;return 0;}
static int diagnostic_writer_claim(unsigned w){(void)w;return 1;}
static void diagnostic_writer_release(void){}
static void draw_probe_overlay(IDirectFBSurface *s){(void)s;}
static void write_runtime_stats_if_due(void){}
static void stock_frame_pace(void){now_us+=4000;}
/* This frame's paint: which rectangles it covers, whether it draws at all, a counter error shown from stock's pixels. */
enum {NONE,FOUR,LEFT,RIGHT,BOTH};
static int band,failing;static unsigned counter_mask,frame_ink,paints;
static struct xz_mods_rect box(int x,int y,int w,int h){return (struct xz_mods_rect){x,y,x+w-1,y+h-1};}
static int owned_rects(struct xz_mods_rect *out){
 int n=0;
 if(band==FOUR){out[n++]=box(0,309,800,171);out[n++]=box(0,22,130,287);}
 if(band==LEFT||band==BOTH){out[n++]=box(0,309,400,171);out[n++]=box(0,18,130,142);}
 if(band==RIGHT||band==BOTH){out[n++]=box(400,309,400,171);out[n++]=box(0,160,130,149);}
 return n;
}
static void paint(uint16_t *to){
 struct xz_mods_rect r[8];int n=owned_rects(r);r[n++]=box(0,0,800,18);
 /* A key box of the 2 DECKS view: drawn only where stock's own pixels are there, as key_strip.c does. */
 if(band==NONE&&to[125*W+20]<0x8000){r[n++]=box(4,119,107,35);}
 for(int i=0;i<n;i++)for(int y=r[i].y1;y<=r[i].y2;y++)for(int x=r[i].x1;x<=r[i].x2;x++)to[y*W+x]=(uint16_t)(0x8000u|((frame_ink*31u+(unsigned)(x^y))&0x7fffu));
}
static int draw_mods_on_surface(IDirectFBSurface *s){assert(s==&surface);paints++;if(failing)return 0;paint(hooked);return 1;}
static int report(struct xz_mods_rect *out,int capacity){int n=owned_rects(out);out[n++]=box(0,0,800,18);assert(n<=capacity);return n;}
static xz_mods_overlay_rects_fn_v1 mods_overlay_rects=report;
static int owned_report(struct xz_mods_rect *out,int capacity){int n=owned_rects(out);assert(n<=capacity);return n;}
static xz_mods_overlay_owned_fn_v1 mods_overlay_owned=owned_report;
static xz_mods_overlay_wave_fn_v1 mods_overlay_wave;
static unsigned stock_counters(void){return counter_mask;}
static unsigned (*mods_stock_counter_mask)(void)=stock_counters;
/* A counter error is captured from stock's own picture: all of it must be there. */
static uint16_t expected_stock[W*H];static unsigned captures;
static void capture_mods_native(IDirectFBSurface *s){
 if(!counter_mask)return;
 captures++;if(memcmp(s->pixels,expected_stock,sizeof expected_stock)){fprintf(stderr,"FAIL a counter error is captured with stock's picture missing under the band\n");exit(1);}
}
static DFBResult fake_blit(IDirectFBSurface *to,IDirectFBSurface *from,const DFBRectangle *r,int x,int y){
 for(int j=0;j<r->h;j++)for(int i=0;i<r->w;i++){
  int sx=r->x+i,sy=r->y+j,dx=x+i,dy=y+j;
  if(sx<0||sy<0||sx>=from->w||sy>=from->h||dx<0||dy<0||dx>=W||dy>=H)continue;
  if(to==&surface)copied++;
  uint16_t p=from->pixels[sy*from->w+sx];if(p)to->pixels[dy*W+dx]=p;
 }
 return DFB_OK;
}
static DFBResult (*original_primary_blit)(IDirectFBSurface *,IDirectFBSurface *,const DFBRectangle *,int,int)=fake_blit;
static struct xz_classic_compose classic_compose;static struct xz_classic_pace classic_pace;
static pthread_t compose_thread;static int compose_thread_known;
static unsigned whole_flips;
static int original_primary_flip(IDirectFBSurface *s,const DFBRegion *region,unsigned flags){
 (void)s;assert(!region);whole_flips++;
 if((flags&DSFLIP_WAITFORSYNC)==DSFLIP_WAITFORSYNC)now_us=(now_us/16240u+1u)*16240u+3000u;
 return DFB_OK;
}
#include "classic_blit_source.inc"
#include "classic_flip_source.inc"
static uint32_t seed=1;
static unsigned pick(unsigned n){seed=seed*1103515245u+12345u;return (seed>>8)%n;}
static void ink(IDirectFBSurface *s){for(int i=0;i<s->w*s->h;i++)s->pixels[i]=pick(5)?(uint16_t)(1u+(seed>>9)%0x7ffeu):0;}
static void compose(int source,int x,int y,int w,int h,int dx,int dy){
 DFBRectangle r={x,y,w,h};
 hooked_primary_blit(&surface,&window[source],&r,dx,dy);fake_blit(&reference,&window[source],&r,dx,dy);
}
static void flip(const char *what){
 memcpy(expected_stock,plain,sizeof plain);
 hooked_primary_flip(&surface,NULL,DSFLIP_WAITFORSYNC);
 if(!overlay_up&&!failing)paint(plain);
 for(int i=0;i<W*H;i++)if(hooked[i]!=plain[i]){fprintf(stderr,"FAIL %s: the back buffer has %04x at %d,%d, stock with the mods over it %04x\n",what,hooked[i],i%W,i/W,plain[i]);exit(1);}
 now_us+=12000;frame_ink++;
}
/* Stock's play frame: every window inside the box of what changed (main window, waveform, both decks' counters). */
static const struct {int x,y,w,h;} play[WINDOWS]={{0,0,800,480},{131,18,536,268},{7,423,300,34},{407,423,300,34},{7,360,300,40},{407,360,300,40},{690,20,110,280}};
static void play_frame(void){for(int i=0;i<WINDOWS;i++)compose(i,0,0,play[i].w,play[i].h,play[i].x,play[i].y);}
int main(void){
 for(int i=0;i<WINDOWS;i++){window[i]=(IDirectFBSurface){play[i].w,play[i].h,malloc((size_t)play[i].w*(size_t)play[i].h*2)};assert(window[i].pixels);ink(&window[i]);}
 /* Two decks: nothing is left out. Four: nothing is copied under the band and the column. */
 uint64_t frame_pixels=0;for(int i=0;i<WINDOWS;i++)frame_pixels+=(uint64_t)play[i].w*(uint64_t)play[i].h;
 band=NONE;for(int i=0;i<3;i++){play_frame();flip("two decks");}
 copied=0;play_frame();flip("two decks");assert(copied==frame_pixels&&!classic_compose.blits);
 band=FOUR;play_frame();flip("four decks come up");
 copied=0;unsigned before=paints;play_frame();flip("four decks");
 uint64_t four=copied;
 if(four>=frame_pixels-170000u){fprintf(stderr,"FAIL stock still copies its windows under the four-deck band: %llu of %llu pixels a frame\n",(unsigned long long)four,(unsigned long long)frame_pixels);return 1;}
 assert(paints==before+1&&classic_compose.blits==5u&&classic_compose.pixels==frame_pixels-four&&!classic_compose.replays);
 /* The frame the band leaves on: stock's picture is all there, in the same flip. */
 band=NONE;play_frame();flip("the band goes away");assert(classic_compose.replays);
 /* Random frames: views, failed paints, counter errors, an overlay over CLASSIC, windows anywhere, partly off the
    surface, more of them than can be kept, frames with nothing changed. */
 unsigned replayed=0,cut=0;
 for(int n=0;n<4000;n++){
  if(!pick(6))band=(int)pick(5);
  failing=!pick(9);overlay_up=!pick(11);counter_mask=pick(13)?0:1u+pick(3);panel_visible=0;
  if(counter_mask)band=NONE; /* the band gives way to stock's counter error */
  if(!pick(4)){int w=(int)pick(WINDOWS);ink(&window[w]);}
  uint32_t was=classic_compose.replays,blits=classic_compose.blits;
  unsigned count=pick(40)?pick(9):120u+pick(60);
  for(unsigned i=0;i<count;i++){
   int s=(int)pick(WINDOWS),w=1+(int)pick((unsigned)window[s].w),h=1+(int)pick((unsigned)window[s].h);
   if(pick(3)){w=1+(int)pick(40);h=1+(int)pick(40);if(w>window[s].w)w=window[s].w;if(h>window[s].h)h=window[s].h;}
   compose(s,(int)pick((unsigned)(window[s].w-w)+1u),(int)pick((unsigned)(window[s].h-h)+1u),w,h,(int)pick(W+80)-40,(int)pick(H+80)-40);
  }
  flip("random frame");replayed+=classic_compose.replays!=was;cut+=classic_compose.blits!=blits;
 }
 assert(replayed>200&&cut>500&&captures>100);
 /* The pace: a frame is one flip; its blanks, its work and the processor time in it. */
 {
  struct xz_classic_pace p={0};uint64_t t=1000000;
  xz_pace_enter(&p,t,10);xz_pace_leave(&p,t,10);assert(!p.work_us&&!p.frames[0]);
  const unsigned blanks[6]={1,2,3,4,5,9};
  for(int i=0;i<6;i++){uint64_t end=t+blanks[i]*16240u;xz_pace_enter(&p,end-4000u,1000u*(unsigned)(i+1));xz_pace_leave(&p,end,1000u*(unsigned)(i+1)+500u);t=end;}
  assert(p.frames[0]==2&&p.frames[1]==1&&p.frames[2]==1&&p.frames[3]==2);
  assert(p.work_us==24u*16240u-24000u&&p.work_max_us==9u*16240u-4000u&&p.cpu_us==990u+5u*500u);
  xz_pace_enter(&p,t+2000000u,0);xz_pace_leave(&p,t+2000000u,0);assert(p.frames[3]==2); /* another screen was up */
  p.left_us=0;xz_pace_enter(&p,t+2100000u,0);assert(p.work_max_us==9u*16240u-4000u);
  xz_pace_window(&p);assert(!p.frames[0]&&!p.work_us&&!p.cpu_us);
  uint64_t a=xz_pace_thread_us();for(volatile int i=0;i<3000000;i++){}
  assert(xz_pace_thread_us()>a);
 }
 printf("PASS composition: %llu of %llu pixels a four-deck frame copied, %u random frames the same as with every blit (%u cut, %u replayed), counter errors captured whole\n",
        (unsigned long long)four,(unsigned long long)frame_pixels,4000u,cut,replayed);
 return 0;
}
