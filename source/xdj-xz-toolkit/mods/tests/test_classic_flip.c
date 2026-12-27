/* SPDX-License-Identifier: MIT */
/* The real CLASSIC flip path (xz_directfb_hook.c classic_primary_flip and hooked_primary_flip, extracted by
   verify_classic_flip.py into classic_flip_source.inc) over a model of the unit: one persistent back buffer that stock
   and the mods draw into, a front buffer the panel shows, Flip(region) copying back to front, and a 61.6 Hz blank a
   DSFLIP_WAITFORSYNC flip sleeps for. A region without BLIT still copies; the whole surface without BLIT swaps
   (directfb.h DSFLIP_BLIT). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#error CLASSIC flip acceptance requires active assertions
#endif
#include <pthread.h>
#include "xz_classic_flip.h"
#include "xz_classic_pace.h"
typedef int DFBResult;typedef unsigned DFBSurfaceFlipFlags;
typedef struct {int x1,y1,x2,y2;} DFBRegion;
typedef struct {int unused;} IDirectFBSurface;
typedef struct {int x,y,w,h;} DFBRectangle;
struct fake_dfb {void (*WaitIdle)(struct fake_dfb*);};
static struct fake_dfb *directfb_interface;
#define DFB_OK 0
#define DSFLIP_WAIT 1u
#define DSFLIP_BLIT 2u
#define DSFLIP_ONSYNC 4u
#define DSFLIP_WAITFORSYNC 5u
enum {W=800,H=480,PERIOD_US=16240,MOD=0x8000,IDLE_US=(XZ_CLASSIC_FLIP_IDLE_MS+10u)*1000u}; /* stock pixels are below MOD, mod pixels at or above it */
static uint16_t buffers[2][W*H],truth[W*H]; /* truth: what stock alone would show */
static int front,overlay_up,mods_draw=1,wave_on;
static uint64_t now_us=5000000;
static unsigned waits,flips,paints,captures;static uint64_t copied;
static struct {DFBRegion region;int whole;unsigned flags;} calls[64];static unsigned call_count;
static struct xz_mods_rect mods_rect[XZ_MODS_OVERLAY_RECTS],old_rect[XZ_MODS_OVERLAY_RECTS];
static int mods_count,old_count,unknown_extent;static uint16_t version=MOD;
#define back (!front)
static uint32_t wallclock_ms(void){return (uint32_t)(now_us/1000u);}
static uint64_t monotonic_us(void){return now_us;}
static int overlay_is_active(void){return overlay_up;}
static uint32_t overlay_wake_seen;
static unsigned overlay_wakes;
static void overlay_wake_threads(void){overlay_wakes++;}
static int mods_panel_visible(void){return overlay_up;}
static int framebuffer_presenter_started=1,primary_60hz_presenter_started;
static void *mods_render=(void*)1;
static uint32_t flip_count;
static uint32_t classic_front_stale;
static volatile uint32_t classic_paints,classic_patches,classic_restores,classic_touched,classic_hidden,classic_clipped;
/* The paint's cost on the stock interface thread (xz_directfb_hook.c classic_paint_cost): the model's clock here. */
static uint64_t monotonic_us(void);
static uint64_t paint_cost_us;static unsigned paint_cost_calls;
static void classic_paint_cost(uint64_t began,uint64_t ended){assert(ended>=began);paint_cost_us+=ended-began;paint_cost_calls++;}
/* Stock's own flip (classic_flip_cost) and its flips of the whole surface (classic_whole), for the stats line. */
static volatile uint32_t classic_whole;
static uint64_t flip_cost_us;static unsigned flip_cost_calls;
static void classic_flip_cost(uint64_t began,uint64_t ended){assert(ended>=began);flip_cost_us+=ended-began;flip_cost_calls++;}
static uint32_t classic_input_ms; /* the last touch event (xz_directfb_hook.c classic_input_seen) */
static uint32_t stock_flipped_ms; /* stock's last CLASSIC flip (xz_directfb_hook.c, read by xz_stock_breath) */
static uint32_t xz_kart_primary_display_proof_v1[16],diagnostic_primary_logged;
static int diagnostic_primary_active(int o){(void)o;return 0;}
static int diagnostic_writer_claim(unsigned w){(void)w;return 1;}
static void diagnostic_writer_release(void){}
static void draw_probe_overlay(IDirectFBSurface *s){(void)s;}
static void write_runtime_stats_if_due(void){}
static void stock_frame_pace(void){now_us+=4000;}
static void capture_mods_native(IDirectFBSurface *s){(void)s;captures++;}
static void fill(uint16_t *p,struct xz_mods_rect r,uint16_t v){for(int y=r.y1;y<=r.y2;y++)for(int x=r.x1;x<=r.x2;x++)p[y*W+x]=v;}
static int draw_mods_on_surface(IDirectFBSurface *s){
 (void)s;if(!mods_draw)return 0;
 paints++;now_us+=300;
 /* A control that went away puts stock's pixels back (rec_mark.h, transient_notice.h). */
 for(int i=0;i<old_count;i++)for(int y=old_rect[i].y1;y<=old_rect[i].y2;y++)
  memcpy(buffers[back]+y*W+old_rect[i].x1,truth+y*W+old_rect[i].x1,(size_t)(old_rect[i].x2-old_rect[i].x1+1)*2);
 version=(uint16_t)(MOD|((version+1)&0x7fff));
 for(int i=0;i<mods_count;i++)fill(buffers[back],mods_rect[i],version);
 return 1;
}
static int report(struct xz_mods_rect *out,int capacity){
 int n=0;if(unknown_extent)return -1;
 for(int i=0;i<mods_count;i++)out[n++]=mods_rect[i];
 for(int i=0;i<old_count;i++){int held=0;for(int k=0;k<n;k++)held|=xz_rect_holds(&out[k],&old_rect[i]);if(!held)out[n++]=old_rect[i];}
 assert(n<=capacity);
 old_count=mods_count;memcpy(old_rect,mods_rect,sizeof old_rect);return n;
}
static xz_mods_overlay_rects_fn_v1 mods_overlay_rects=report;
/* The rectangles the mods own (xz_mods_overlay_owned_v1): the four-deck band and side column, painted whole on
   every paint as draw_mods_on_surface does for every rectangle here. owned_from: the first of them, 0 none. */
static int owned_from;
static int owned_report(struct xz_mods_rect *out,int capacity){
 int n=0;if(!owned_from||unknown_extent)return 0;
 for(int i=owned_from;i<mods_count;i++){assert(n<capacity);out[n++]=mods_rect[i];}
 return n;
}
static xz_mods_overlay_owned_fn_v1 mods_overlay_owned=owned_report;
static int wave_window(struct xz_mods_rect *r){*r=(struct xz_mods_rect){131,18,666,285};return wave_on;}
static xz_mods_overlay_wave_fn_v1 mods_overlay_wave=wave_window;
static int original_primary_flip(IDirectFBSurface *s,const DFBRegion *region,unsigned flags){
 (void)s;assert(call_count<64);
 calls[call_count].whole=!region;calls[call_count].flags=flags;if(region)calls[call_count].region=*region;call_count++;
 flips++;
 if((flags&DSFLIP_WAITFORSYNC)==DSFLIP_WAITFORSYNC){waits++;now_us=(now_us/PERIOD_US+1)*PERIOD_US;}
 if(!region&&!(flags&DSFLIP_BLIT)){front=!front;return 19;}
 DFBRegion r=region?*region:(DFBRegion){0,0,W-1,H-1};
 for(int y=r.y1;y<=r.y2;y++)memcpy(buffers[front]+y*W+r.x1,buffers[back]+y*W+r.x1,(size_t)(r.x2-r.x1+1)*2);
 uint64_t pixels=(uint64_t)(r.x2-r.x1+1)*(uint64_t)(r.y2-r.y1+1);copied+=pixels;now_us+=pixels*344u/80000u;
 return 19;
}
#include "xz_classic_compose.h"
static struct xz_classic_compose classic_compose;static struct xz_classic_pace classic_pace;
static pthread_t compose_thread;static int compose_thread_known;
static unsigned (*mods_stock_counter_mask)(void);
static DFBResult (*original_primary_blit)(IDirectFBSurface *,IDirectFBSurface *,const DFBRectangle *,int,int); /* test_classic_compose.c has the blits */
#include "classic_flip_source.inc"

static IDirectFBSurface surface;
static uint16_t stock_ink=1;
static struct xz_mods_rect box(int x,int y,int w,int h){return (struct xz_mods_rect){x,y,x+w-1,y+h-1};}
/* Stock draws a region of its back buffer and publishes it. */
static int stock_flip(struct xz_mods_rect r,unsigned flags){
 stock_ink=(uint16_t)(stock_ink%32766u+1u);
 fill(truth,r,stock_ink);fill(buffers[back],r,stock_ink);call_count=0;
 DFBRegion region={r.x1,r.y1,r.x2,r.y2};
 return hooked_primary_flip(&surface,&region,flags);
}
static int stock_whole(unsigned flags){
 stock_ink=(uint16_t)(stock_ink%32766u+1u);struct xz_mods_rect r=box(0,0,W,H);
 fill(truth,r,stock_ink);fill(buffers[back],r,stock_ink);call_count=0;
 return hooked_primary_flip(&surface,NULL,flags);
}
static int in_mods(int x,int y){for(int i=0;i<mods_count;i++)if(x>=mods_rect[i].x1&&x<=mods_rect[i].x2&&y>=mods_rect[i].y1&&y<=mods_rect[i].y2)return 1;return 0;}
/* The panel shows stock's published pixels and, over them, every mod control. */
static void check_panel(const char *what){
 for(int y=0;y<H;y++)for(int x=0;x<W;x++){
  uint16_t p=buffers[front][y*W+x];int ok=in_mods(x,y)?p>=MOD:p==truth[y*W+x];
  if(!ok){fprintf(stderr,"FAIL %s: panel %d,%d shows %04x (stock %04x, mods %d)\n",what,x,y,p,truth[y*W+x],in_mods(x,y));assert(0);}
 }
}
static void two_decks(void){mods_count=3;owned_from=0;mods_rect[0]=box(0,0,800,18);mods_rect[1]=box(4,119,107,35);mods_rect[2]=box(4,262,107,35);}
static void four_decks(void){mods_count=3;owned_from=1;mods_rect[0]=box(0,0,800,18);mods_rect[1]=box(0,309,800,171);mods_rect[2]=box(0,22,130,287);}
static void fresh(void){
 memset(buffers,0,sizeof buffers);memset(truth,0,sizeof truth);front=0;overlay_up=0;mods_draw=1;wave_on=0;unknown_extent=0;old_count=0;
 classic_front_stale=1;two_decks();now_us+=1000000;stock_whole(DSFLIP_BLIT);check_panel("start");now_us+=1000000;
 stock_whole(DSFLIP_BLIT);check_panel("second frame");
}
/* A play frame as stock may publish it: the waveform, both time counters, two meters. */
static const struct {int x,y,w,h;} play_frame[5]={{131,18,536,268},{100,350,120,40},{500,350,120,40},{700,60,80,100},{700,180,80,100}};
struct rate {double fps;unsigned waits,paints;uint64_t copied;};
static int touching; /* a finger on the panel: an input event before every frame */
static struct rate play(unsigned frames,unsigned per_frame,unsigned draw_us){
 waits=paints=0;copied=0;uint64_t begun=now_us;
 for(unsigned f=0;f<frames;f++){
  uint64_t due=begun+(uint64_t)(f+1)*PERIOD_US;
  if(touching)classic_input_ms=wallclock_ms();
  for(unsigned i=0;i<per_frame;i++){now_us+=draw_us/per_frame;stock_flip(box(play_frame[i].x,play_frame[i].y,play_frame[i].w,play_frame[i].h),DSFLIP_BLIT);}
  if(now_us<due)now_us=due; /* stock's own frame clock */
 }
 return (struct rate){frames*1e6/(double)(now_us-begun),waits,paints,copied};
}
int main(void){
 /* The old promotion, still what a runtime without the rectangle report gets: one blank per stock flip. */
 fresh();
 struct rate before[6],after[6];
 mods_overlay_rects=NULL;for(unsigned n=1;n<=5;n++){before[n]=play(60,n,3000);assert(before[n].waits==60*n);}
 mods_overlay_rects=report;fresh();
 for(int stems=0;stems<2;stems++){
  wave_on=stems;
  for(unsigned n=1;n<=5;n++){
   after[n]=play(60,n,3000);check_panel("play");
   printf("stems %s, %u flips a frame: whole-surface sync %.1f fps -> dirty regions %.1f fps (%u waits, %u paints)\n",
    stems?"shown":"hidden",n,before[n].fps,after[n].fps,after[n].waits,after[n].paints);
   /* Nobody touches the panel: the controls repaint every seventh frame (100 ms), not every second one. */
   assert(!after[n].waits&&after[n].fps>61.0&&after[n].paints>=7&&after[n].paints<=11);
   assert(after[n].copied<before[n].copied/2);
  }
 }
 assert(before[3].fps<21&&before[5].fps<13);
 /* A finger on the panel: the short period, for press feedback; ACTIVE after the last event, the long one again. */
 wave_on=0;touching=1;struct rate touched=play(60,3,3000);check_panel("play, touched");touching=0;
 printf("3 flips a frame: %u paints a second untouched, %u touched\n",after[3].paints,touched.paints);
 assert(!touched.waits&&touched.fps>61.0&&touched.paints>=26&&touched.paints<=32);
 now_us+=(uint64_t)XZ_CLASSIC_FLIP_ACTIVE_MS*1000u;
 {struct rate later=play(60,3,3000);assert(later.paints>=7&&later.paints<=11);check_panel("play, released");}
 assert(xz_classic_flip_period(1000,0)==XZ_CLASSIC_FLIP_IDLE_MS&&xz_classic_flip_period(1000,1000)==XZ_CLASSIC_FLIP_PERIOD_MS);
 assert(xz_classic_flip_period(1000+XZ_CLASSIC_FLIP_ACTIVE_MS-1,1000)==XZ_CLASSIC_FLIP_PERIOD_MS);
 assert(xz_classic_flip_period(1000+XZ_CLASSIC_FLIP_ACTIVE_MS,1000)==XZ_CLASSIC_FLIP_IDLE_MS);
 assert(xz_classic_flip_period(900,1000)==XZ_CLASSIC_FLIP_IDLE_MS); /* a clock step back is not a touch */

 /* Four decks: the band and the side column are the mods' alone, over stock's deck panels, where stock goes on
    drawing both time counters in every frame. Those flips are dropped: no paint, no copy. The band is painted and
    copied every OWNED period, the panel never shows stock under it, and nothing waits for a blank. A runtime
    without the owned report (and this code before 2026-12-26) painted before each one: 120 paints a second. */
 {
  fresh();four_decks();now_us+=IDLE_US;stock_flip(box(700,60,20,20),DSFLIP_BLIT);check_panel("four decks");
  struct rate four[6];
  for(unsigned n=1;n<=5;n++){
   uint32_t hidden=classic_hidden,touched=classic_touched;
   four[n]=play(60,n,3000);check_panel("four decks play");
   unsigned counters=n>=3?2u:n==2?1u:0u; /* play_frame: the second and third flips are the counters, inside the band */
   printf("four decks, %u flips a frame: %.1f fps, %u paints a second, %u counter flips dropped\n",n,four[n].fps,four[n].paints,classic_hidden-hidden);
   assert(!four[n].waits&&four[n].fps>61.0);
   assert(four[n].paints<=33); /* at most one each OWNED period */
   if(counters){
    assert(four[n].paints>=24);                       /* the band's clocks still move thirty times a second */
    assert(classic_hidden-hidden>=60u*counters-33u);  /* every counter flip but the ones a due paint took */
    assert(classic_touched-touched<=33u);
   }
  }
  /* The same play with the owned report absent: every counter flip repaints, as it did. */
  mods_overlay_owned=NULL;now_us+=IDLE_US;stock_flip(box(700,60,20,20),DSFLIP_BLIT);
  struct rate old=play(60,3,3000);check_panel("four decks, no owned report");
  printf("four decks, 3 flips a frame, no owned report: %u paints a second\n",old.paints);
  assert(old.paints>=110&&four[3].paints*3u<old.paints&&four[3].copied<old.copied);
  mods_overlay_owned=owned_report;
  /* One dropped flip: no call reaches DirectFB, nothing is painted or captured, the panel keeps the band. */
  now_us+=IDLE_US;stock_flip(box(700,60,20,20),DSFLIP_BLIT);
  unsigned p=paints,c=captures;uint32_t hidden=classic_hidden;
  assert(stock_flip(box(100,350,120,40),DSFLIP_BLIT)==DFB_OK&&!call_count&&paints==p&&captures==c&&classic_hidden==hidden+1);
  check_panel("counter under the band");
  /* A region across the band's top edge: only the part above the band goes out, with no paint. */
  uint32_t clipped=classic_clipped;
  stock_flip(box(300,290,100,60),DSFLIP_BLIT);
  assert(call_count==1&&!calls[0].whole&&calls[0].region.y1==290&&calls[0].region.y2==308&&calls[0].region.x1==300&&calls[0].region.x2==399);
  assert(paints==p&&classic_clipped==clipped+1);check_panel("across the band's edge");
  /* A region across the column's right edge: the part beside the column. */
  stock_flip(box(100,100,100,50),DSFLIP_BLIT);
  assert(call_count==1&&calls[0].region.x1==130&&calls[0].region.x2==199&&calls[0].region.y1==100&&calls[0].region.y2==149&&paints==p);
  check_panel("across the column's edge");
  /* The corner where band and column meet: both are taken out, the rest is still one rectangle. */
  stock_flip(box(120,300,30,20),DSFLIP_BLIT);
  assert(paints==p&&call_count==1&&calls[0].region.x1==130&&calls[0].region.x2==149&&calls[0].region.y1==300&&calls[0].region.y2==308);
  check_panel("corner of band and column");
  /* A region that also reaches a control the mods do not own is painted first, as before. */
  stock_flip(box(100,350,120,40),DSFLIP_BLIT);assert(paints==p);
  stock_flip(box(100,10,120,400),DSFLIP_BLIT);assert(paints==p+1);check_panel("top bar and band"); /* the top bar is a control */
  /* A flip that waits for the blank is stock's pace: it is never dropped. */
  p=paints;stock_flip(box(100,350,120,40),DSFLIP_BLIT|DSFLIP_WAITFORSYNC);
  assert(call_count>=1&&paints==p+1&&(calls[0].flags&DSFLIP_WAITFORSYNC)==DSFLIP_WAITFORSYNC);check_panel("waiting flip under the band");
  /* The whole surface is never dropped, and after a paint that failed nothing is. */
  p=paints;stock_whole(DSFLIP_BLIT);assert(paints==p+1&&call_count>=1&&calls[0].whole);check_panel("whole under the band");
  mods_draw=0;now_us+=IDLE_US;stock_flip(box(700,60,20,20),DSFLIP_BLIT);hidden=classic_hidden;
  stock_flip(box(100,350,120,40),DSFLIP_BLIT);assert(call_count==1&&classic_hidden==hidden);
  mods_draw=1;stock_flip(box(100,350,120,40),DSFLIP_BLIT);check_panel("after a failed paint");
  /* MODS OFF or stock dialog yielding inside OWNED period on a bounded full-screen stock repaint {0,0,800,480}:
     must un-clip the region so the retired 4-deck mixer band & column are overwritten immediately. */
  mods_draw=0;mods_count=0;
  stock_flip(box(0,0,W,H),DSFLIP_BLIT);
  assert(call_count==1&&calls[0].region.x1==0&&calls[0].region.y1==0&&calls[0].region.x2==W-1&&calls[0].region.y2==H-1);
  check_panel("mods yielded inside owned period");
  mods_draw=1;four_decks();now_us+=IDLE_US;stock_flip(box(700,60,20,20),DSFLIP_BLIT);check_panel("four decks restored");
  /* The band going away (2 DECKS again): its rectangle is restored and copied, and counter flips reach the panel. */
  two_decks();now_us+=IDLE_US;stock_flip(box(700,60,20,20),DSFLIP_BLIT);now_us+=IDLE_US;stock_flip(box(700,60,20,20),DSFLIP_BLIT);
  hidden=classic_hidden;stock_flip(box(100,350,120,40),DSFLIP_BLIT);
  assert(call_count==1&&classic_hidden==hidden&&calls[0].region.x1==100&&calls[0].region.y2==389);check_panel("two decks again");
  /* The rules themselves. */
  struct xz_classic_flip s={.count=-1};
  struct xz_mods_rect r[3]={{0,0,799,17},{0,309,799,479},{0,22,129,308}},own[2]={{0,309,799,479},{0,22,129,308}};
  struct xz_mods_rect in={100,350,219,389},q;
  q=in;assert(xz_classic_flip_outside(&s,&q)==1); /* nothing painted yet */
  xz_classic_flip_paint_done(&s,1,r,3,1000);q=in;assert(xz_classic_flip_outside(&s,&q)==1&&!s.owned); /* none owned */
  assert(xz_classic_flip_cadence(&s,1000,0)==XZ_CLASSIC_FLIP_IDLE_MS);
  xz_classic_flip_own(&s,own,2);assert(s.owned==6u);q=in;assert(xz_classic_flip_outside(&s,&q)==0);
  assert(xz_classic_flip_cadence(&s,1000,0)==XZ_CLASSIC_FLIP_OWNED_MS&&xz_classic_flip_cadence(&s,1000,1000)==XZ_CLASSIC_FLIP_PERIOD_MS);
  q=(struct xz_mods_rect){0,300,799,479};assert(xz_classic_flip_outside(&s,&q)==2&&q.y1==300&&q.y2==308&&q.x1==130&&q.x2==799);
  q=(struct xz_mods_rect){0,400,799,500};assert(xz_classic_flip_outside(&s,&q)==1); /* not a valid panel region: left alone */
  q=(struct xz_mods_rect){200,100,300,200};assert(xz_classic_flip_outside(&s,&q)==1&&q.x1==200);
  /* An owned rectangle that covers neither a whole side of the region nor all of it leaves no single rectangle:
     the region stays, and the flip repaints first. */
  {
   struct xz_classic_flip h={.count=-1};struct xz_mods_rect half[2]={{0,0,799,17},{0,309,399,479}};
   xz_classic_flip_paint_done(&h,1,half,2,1000);xz_classic_flip_own(&h,half+1,1);assert(h.owned==2u);
   q=(struct xz_mods_rect){300,300,500,389};assert(xz_classic_flip_outside(&h,&q)==1&&q.x1==300&&q.y1==300&&q.x2==500&&q.y2==389);
   assert(xz_classic_flip_touches(&h,&q));
   q=(struct xz_mods_rect){300,350,500,389};assert(xz_classic_flip_outside(&h,&q)==2&&q.x1==400&&q.x2==500&&q.y1==350);
   q=(struct xz_mods_rect){20,320,380,470};assert(xz_classic_flip_outside(&h,&q)==0);
  }
  /* An owned rectangle the paint did not report with those bounds is not owned; a later paint forgets them. */
  struct xz_mods_rect other[1]={{0,310,799,479}};xz_classic_flip_own(&s,other,1);assert(!s.owned);
  xz_classic_flip_own(&s,own,2);assert(s.owned==6u);xz_classic_flip_paint_done(&s,1,r,3,1100);assert(!s.owned);
  xz_classic_flip_own(&s,own,2);xz_classic_flip_paint_done(&s,0,NULL,0,1200);q=in;assert(!s.owned&&xz_classic_flip_outside(&s,&q)==1);
  xz_classic_flip_paint_done(&s,1,r,-1,1300);xz_classic_flip_own(&s,own,2);assert(!s.owned); /* unknown extent */
  xz_classic_flip_own(&s,NULL,2);assert(!s.owned);
  puts("PASS four decks: stock's flips under the band and column are dropped or cut to what shows, the band repaints 30 times a second instead of on every counter flip");
 }

 /* Every CLASSIC flip, dropped ones too, tells xz_stock_breath that stock is publishing its own frames; a flip
    held back for MODERN or MODS does not (stock_frame_pace rests the thread there). */
 {
  fresh();four_decks();now_us+=IDLE_US;stock_flip(box(700,60,20,20),DSFLIP_BLIT);
  stock_flipped_ms=0;now_us+=3000;uint32_t at=wallclock_ms();stock_flip(box(200,60,50,50),DSFLIP_BLIT);assert(stock_flipped_ms==at);
  now_us+=3000;at=wallclock_ms();uint32_t hidden=classic_hidden;
  stock_flip(box(100,350,120,40),DSFLIP_BLIT);assert(classic_hidden==hidden+1&&stock_flipped_ms==at);
  overlay_up=1;now_us+=50000;stock_flip(box(200,60,50,50),DSFLIP_BLIT);assert(stock_flipped_ms==at);overlay_up=0;
  two_decks();
 }

 /* A region away from every control: stock's own call, untouched, with no paint and no capture. */
 fresh();stock_flip(box(0,0,800,18),DSFLIP_BLIT);unsigned p=paints,c=captures;
 assert(stock_flip(box(200,60,50,50),0x100)==19);
 assert(call_count==1&&!calls[0].whole&&calls[0].flags==0x100&&calls[0].region.x1==200&&calls[0].region.y2==109);
 assert(paints==p&&captures==c);check_panel("untouched region");
 /* Still untouched 40 ms later, past the short period: nobody touched the panel, so no paint and no surface lock. */
 classic_input_ms=0;now_us+=40000;stock_flip(box(200,60,50,50),DSFLIP_BLIT);
 assert(call_count==1&&paints==p&&captures==c);check_panel("untouched region, 40 ms");
 /* Touching a control repaints it first, even within the period, and the panel never shows stock under it. */
 unsigned t=classic_touched;
 uint64_t cost=paint_cost_us;unsigned cost_calls=paint_cost_calls;
 stock_flip(box(50,100,100,100),DSFLIP_BLIT);assert(paints==p+1&&captures==c+1&&classic_touched==t+1);check_panel("over a control");
 /* The paint's time is kept for the stats line (the model's paint takes 300 us); a flip that paints nothing keeps none. */
 assert(paint_cost_calls>cost_calls&&paint_cost_us>=cost+300);
 cost=paint_cost_us;cost_calls=paint_cost_calls;stock_flip(box(200,60,50,50),DSFLIP_BLIT);assert(paint_cost_us==cost&&paint_cost_calls==cost_calls);
 for(unsigned i=0;i<call_count;i++)assert(!(calls[i].flags&DSFLIP_WAITFORSYNC));
 /* A control changing outside the region reaches the panel with the next due paint. */
 mods_count=4;mods_rect[3]=box(140,22,500,206);now_us+=IDLE_US;stock_flip(box(700,400,20,20),DSFLIP_BLIT);check_panel("picker opens");
 assert(classic_touched==t+1); /* a paint the clock asked for */
 mods_count=3;now_us+=IDLE_US;stock_flip(box(700,400,20,20),DSFLIP_BLIT);check_panel("picker closes");
 /* The same change after a touch: on the panel within the short period. */
 classic_input_ms=wallclock_ms();p=paints;
 mods_count=4;mods_rect[3]=box(140,22,500,206);now_us+=40000;stock_flip(box(700,400,20,20),DSFLIP_BLIT);
 assert(paints==p+1);check_panel("picker opens under a finger");
 mods_count=3;now_us+=40000;stock_flip(box(700,400,20,20),DSFLIP_BLIT);assert(paints==p+2);check_panel("picker closes under a finger");
 classic_input_ms=0;
 /* A new set of rectangles is copied whole even inside the period of the last large copy. */
 now_us+=IDLE_US;stock_flip(box(700,400,20,20),DSFLIP_BLIT);four_decks();stock_flip(box(300,0,20,20),DSFLIP_BLIT);check_panel("four decks at once");

 /* The UI lock is busy: stock's call goes out as it is; the next flip repairs every control. */
 fresh();mods_draw=0;stock_flip(box(0,100,200,100),7);
 assert(call_count==1&&calls[0].flags==7&&!calls[0].whole);
 mods_draw=1;stock_flip(box(700,400,20,20),DSFLIP_BLIT);check_panel("after a busy paint");
 /* A frame whose extent is unknown is published whole, as before. */
 fresh();unknown_extent=1;now_us+=IDLE_US;stock_flip(box(700,400,20,20),DSFLIP_BLIT);
 assert(call_count==1&&calls[0].whole&&calls[0].flags==(DSFLIP_BLIT|DSFLIP_WAITFORSYNC));unknown_extent=0;

 /* MODERN, MODS or VJ on the panel: stock flips are held back while the presenter writes the scan-out. The first
    CLASSIC flip publishes everything, once, and keeps the back buffer. */
 fresh();overlay_up=1;assert(stock_flip(box(300,300,100,50),DSFLIP_BLIT)==DFB_OK&&!call_count);
 for(int i=0;i<W*H;i++)buffers[front][i]=0x4444;
 overlay_up=0;int kept=back;stock_flip(box(700,400,20,20),0);
 assert(call_count==1&&calls[0].whole&&(calls[0].flags&DSFLIP_BLIT)&&back==kept);check_panel("leaving MODERN");
 stock_flip(box(200,60,50,50),DSFLIP_BLIT);assert(call_count==1&&!calls[0].whole);
 /* The presenter's last copy lands after that flip: it raised the flag again, so the next flip repairs it. */
 for(int i=0;i<W*H;i++)buffers[front][i]=0x4444;
 classic_front_stale=1;
 stock_flip(box(200,60,50,50),DSFLIP_BLIT);check_panel("late presenter copy");

 /* Stem rows or DECK 3/4 lanes in the waveform window: a stock region inside it covers the whole window. */
 fresh();wave_on=1;stock_flip(box(0,0,10,10),DSFLIP_BLIT);
 stock_flip(box(400,100,20,20),DSFLIP_BLIT);
 assert(calls[0].region.x1==131&&calls[0].region.y1==18&&calls[0].region.x2==666&&calls[0].region.y2==285);
 stock_flip(box(700,400,20,20),DSFLIP_BLIT);assert(calls[0].region.x1==700&&calls[0].region.x2==719);wave_on=0;
 /* Whole-surface flips stay stock's, and after a swap the other buffer is painted before it shows. */
 fresh();stock_whole(DSFLIP_BLIT);assert(call_count==1&&calls[0].whole&&calls[0].flags==DSFLIP_BLIT);check_panel("whole");
 stock_whole(0);assert(call_count==1&&calls[0].whole&&!calls[0].flags);check_panel("swap");
 p=paints;stock_whole(0);assert(paints==p+1);check_panel("second swap");

 /* Large control closes inside PERIOD while stock keeps flipping another control (top bar): the
    retired rectangle must still be blitted once so no ghost stays on the panel. */
 fresh();
 mods_count=4;mods_rect[3]=box(140,22,500,206);now_us+=IDLE_US;
 stock_flip(box(700,400,20,20),DSFLIP_BLIT);check_panel("picker open before quick close");
 mods_count=3;now_us+=5000; /* inside 33 ms PERIOD */
 stock_flip(box(0,0,800,18),DSFLIP_BLIT); /* touches top bar: repaints, picker in overlay_before only, large=0 */
 now_us+=5000; /* still inside 33 ms PERIOD */
 stock_flip(box(0,0,800,18),DSFLIP_BLIT); /* picker leaves report(): retired rect must flush it */
 check_panel("picker closed inside period");

 /* Unknown extent on a partial flip without DSFLIP_BLIT: promotion must add DSFLIP_BLIT so it never swaps. */
 fresh();unknown_extent=1;now_us+=IDLE_US;
 {int kept=back;stock_flip(box(700,400,20,20),0);
  assert(call_count==1&&calls[0].whole&&(calls[0].flags==(DSFLIP_BLIT|DSFLIP_WAITFORSYNC))&&back==kept);}
 /* Unknown extent on a real whole-surface swap (region==NULL, flags==0): swaps and invalidates painted state. */
 {int kept=back;stock_whole(0);assert(call_count==1&&calls[0].whole&&calls[0].flags==DSFLIP_WAITFORSYNC&&back!=kept);}
 unknown_extent=0;p=paints;stock_flip(box(200,60,50,50),DSFLIP_BLIT);assert(paints==p+1);check_panel("after unknown swap");

 /* Bounds clamping & signed overflow safety under ASan/UBSan. */
 {
  struct xz_mods_rect extreme={INT32_MIN,INT32_MIN,INT32_MAX,INT32_MAX};
  assert(xz_rect_pixels(&extreme)==(int64_t)W*H);
  struct xz_mods_rect off={-50,-50,-1,-1};assert(xz_rect_pixels(&off)==0);
  struct xz_mods_rect inv={100,100,50,50};assert(xz_rect_pixels(&inv)==0);
  struct xz_mods_rect reg={-10,50,200,100},wave={131,18,900,600};
  assert(xz_classic_flip_grow(&reg,&wave));
  assert(reg.x1==0&&reg.y1==18&&reg.x2==799&&reg.y2==479);
  struct xz_classic_flip s={.count=-1};
  struct xz_mods_rect dirty[3]={{-5,-5,10,10},{900,10,950,20},{790,470,850,500}};
  xz_classic_flip_paint_done(&s,1,dirty,3,100);
  assert(s.count==2&&s.rect[0].x1==0&&s.rect[0].y1==0&&s.rect[0].x2==10&&s.rect[0].y2==10);
  assert(s.rect[1].x1==790&&s.rect[1].y1==470&&s.rect[1].x2==799&&s.rect[1].y2==479);
  xz_classic_flip_paint_done(&s,1,NULL,2,110);assert(s.count==-1);
  xz_classic_flip_paint_done(&s,1,dirty,-5,120);assert(s.count==-1);
  /* Unknown rectangles, an invalid region and the whole surface all reach a control. */
  struct xz_mods_rect away={400,300,420,320};
  assert(xz_classic_flip_touches(&s,&away)&&xz_classic_flip_paints(&s,&away,121,XZ_CLASSIC_FLIP_IDLE_MS));
  xz_classic_flip_paint_done(&s,1,dirty,3,130);
  assert(!xz_classic_flip_touches(&s,&away)&&xz_classic_flip_touches(&s,NULL)&&xz_classic_flip_touches(&s,&inv));
  assert(!xz_classic_flip_paints(&s,&away,130+XZ_CLASSIC_FLIP_IDLE_MS-1,XZ_CLASSIC_FLIP_IDLE_MS));
  assert(xz_classic_flip_paints(&s,&away,130+XZ_CLASSIC_FLIP_IDLE_MS,XZ_CLASSIC_FLIP_IDLE_MS));
  assert(xz_classic_flip_paints(&s,&away,130+XZ_CLASSIC_FLIP_PERIOD_MS,XZ_CLASSIC_FLIP_PERIOD_MS));
  assert(xz_classic_flip_paints(&s,&away,129,XZ_CLASSIC_FLIP_IDLE_MS)); /* the clock stepped back */
 }

 /* Random stock regions, control sets, busy paints and pauses. After any flip that painted, the panel is exact. */
 fresh();srand(1);unsigned exact=0;int broken=0;
 for(int i=0;i<4000;i++){
  if(rand()%40==0){if(rand()%2)two_decks();else four_decks();now_us+=IDLE_US;}
  if(rand()%300==0)classic_input_ms=rand()%2?wallclock_ms():0;
  mods_draw=rand()%25!=0;now_us+=(uint64_t)(rand()%9000);
  int w=1+rand()%300,h=1+rand()%200;p=paints;
  if(rand()%200==0)stock_whole(DSFLIP_BLIT);else stock_flip(box(rand()%(W-w),rand()%(H-h),w,h),DSFLIP_BLIT);
  for(unsigned k=0;k<call_count;k++)assert(!(calls[k].flags&DSFLIP_WAITFORSYNC));
  if(!mods_draw){broken=1;continue;}
  if(paints!=p)broken=0;
  if(!broken&&(paints!=p||i%8==0)&&old_count==mods_count&&!memcmp(old_rect,mods_rect,sizeof(struct xz_mods_rect)*(size_t)mods_count)){check_panel("random");exact++;}
 }
 assert(exact>1000);
 /* Stock's own flip is timed apart from the paint: once a flip, the copy of its region alone (2500 pixels here), and
    a flip that waits for the blank shows its wait. A flip of the whole surface is counted; a region is not. */
 {
  mods_draw=1;two_decks();now_us+=1000000;stock_whole(DSFLIP_BLIT);now_us+=1000;
  uint64_t took=flip_cost_us,painted=paint_cost_us;unsigned timed=flip_cost_calls,p=paints;uint32_t whole=classic_whole;
  stock_flip(box(200,60,50,50),DSFLIP_BLIT);
  assert(paints==p&&flip_cost_calls==timed+1&&flip_cost_us-took==2500u*344u/80000u&&classic_whole==whole);
  took=flip_cost_us;timed=flip_cost_calls;
  now_us=(now_us/PERIOD_US)*PERIOD_US+PERIOD_US/2;stock_flip(box(50,100,100,100),DSFLIP_BLIT|DSFLIP_WAITFORSYNC);
  assert(paints==p+1&&flip_cost_calls==timed+1&&flip_cost_us-took>=PERIOD_US/4&&flip_cost_us-took<PERIOD_US);
  assert(paint_cost_us>=painted+300); /* that flip's paint (300 us in the model) is kept apart from its wait */
  stock_whole(DSFLIP_BLIT);assert(classic_whole==whole+1);
  stock_flip(box(0,0,W,H),DSFLIP_BLIT);assert(classic_whole==whole+2);
 }
 printf("PASS CLASSIC partial flips: stock's own regions and flags, no blank waits, unasked repaints 100 ms apart untouched and 33 ms under a finger, controls exact on the panel in %u random states, one whole flip after MODERN\n",exact);
 return 0;
}
