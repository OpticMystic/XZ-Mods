/* SPDX-License-Identifier: MIT */
/* Boot: stock draws its play screen and then has nothing more to draw (no track, nobody touching). MODERN can only
   take the screen inside a paint of a stock flip. The shell's ownership rules and the owner tick's pump are the real
   code (verify_boot_pump.py extracts them), the paint rules are the real xz_classic_flip.h; stock is a model that
   flips while it draws and draws again only when asked to repaint. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef NDEBUG
#error boot pump acceptance requires active assertions
#endif
#include "xz_classic_flip.h"
#define XZ_THEME_FLAGSHIP 7
static int enabled=1,refreshed,key_setup_browser,mods_open_flag,interface_modern=1,owns_flag,dirty_flag;
static int handoff;
static int xz_shrt_handoff_yields(const int *h){return *h;}
static struct {uint32_t owns;} xz_mods_shell_proof_v1;
static struct {uint32_t pump;} sec;
static void xp_invalidate_locked(void){}
static unsigned repaints;static int repaint_asked;
static void xz_native_skin_request_repaint(void){repaints++;repaint_asked=1;}
static uint32_t now=60000,last_call_ms,last_pump_ms;
#include "boot_pump_owns.inc"
static uint32_t eligible_at;          /* the settings, the stock start-up windows: when the shell may own the screen */
static unsigned frames;
/* xz_shell_runtime_frame's ownership (checked against the source by the script). */
static void shell_frame(void){
 int eligible=now>=eligible_at;frames++;last_call_ms=now;
 if(!enabled||!candidate(eligible,XZ_THEME_FLAGSHIP)){set_owns(0);return;}
 refreshed=1;
 if(!owns_now(eligible,XZ_THEME_FLAGSHIP)){set_owns(0);return;}
 set_owns(1);
}
/* classic_primary_flip's paint decision: only a paint asks the shell for a frame. */
static struct xz_classic_flip flip={.count=-1};
static void stock_flip(const struct xz_mods_rect *region){
 if(owns_flag)return;                 /* the presenter draws MODERN now; stock's flips are held back */
 if(!xz_classic_flip_paints(&flip,region,now,xz_classic_flip_cadence(&flip,now,0)))return;
 shell_frame();
 const struct xz_mods_rect bar={0,0,799,17};
 xz_classic_flip_paint_done(&flip,1,&bar,1,now);
}
static void owner_tick(void){
 int pump=0;
#include "boot_pump_tick.inc"
 if(pump)xz_native_skin_request_repaint();
}
/* The stock event loop every 10 ms; stock draws until draws_until, then only when asked to repaint. */
static uint32_t draws_until;
static void run(uint32_t ms){
 static const struct xz_mods_rect away={200,350,320,389};
 for(uint32_t end=now+ms;(int32_t)(end-now)>0;now+=10){
  if(owns_flag)last_call_ms=now;      /* MODERN on the panel: the presenter asks for its frames */
  owner_tick();
  if(repaint_asked){repaint_asked=0;stock_flip(NULL);}
  else if((int32_t)(draws_until-now)>0)stock_flip(&away);
 }
}
int main(int argc,char **argv){
 const char *which=argc>1?argv[1]:"";uint32_t start=now;
 if(!strcmp(which,"stall")){
  /* Stock's last flip comes a second before the shell is eligible. */
  draws_until=start+2000;eligible_at=start+3000;run(2990);
  assert(!owns_flag&&frames);
  run(2100);
  if(!owns_flag){fprintf(stderr,"FAIL boot stall: MODERN never took the screen (%u frames asked, %u repaints), CLASSIC stays until a touch\n",frames,repaints);return 1;}
  /* One screen redraw a second while it waited, none once it has the screen. */
  assert(repaints<=4);unsigned before=repaints;run(30000);assert(repaints==before);
 }else if(!strcmp(which,"throttled")){
  /* The shell becomes eligible while stock still flips, but every flip left is within 100 ms of the last paint. */
  draws_until=start+2000;eligible_at=UINT32_MAX;run(1960);
  eligible_at=now;flip.painted_ms=now;run(40);unsigned asked=frames;
  assert(!owns_flag);run(60000);
  if(!owns_flag){fprintf(stderr,"FAIL throttled boot: the last flips painted nothing and MODERN never took the screen (%u frames)\n",frames);return 1;}
  assert(frames==asked+1&&repaints==1); /* one repaint, and the first frame asked for is enough */
 }else if(!strcmp(which,"late")){
  /* The top bar was painted in CLASSIC (its DECKS button shows only there); the settings choose MODERN after stock's
     last flip. The picture on the panel is old, the interface is not. */
  interface_modern=0;draws_until=start+2000;run(4000);assert(!owns_flag&&!repaints);
  interface_modern=1;run(2100);
  if(!owns_flag){fprintf(stderr,"FAIL late MODERN: chosen after stock's last flip, the CLASSIC picture stays (%u frames)\n",frames);return 1;}
 }else if(!strcmp(which,"busy")){
  /* Stock keeps drawing: frames are asked for anyway and nothing is pumped. */
  draws_until=start+20000;eligible_at=start+10000;run(11000);
  assert(owns_flag&&!repaints);
 }else if(!strcmp(which,"classic")){
  /* CLASSIC is the chosen interface: MODERN never owns the screen and no repaint is ever asked. A pump gated on
     "not owned" alone would redraw stock's whole screen every second for the whole set. */
  interface_modern=0;draws_until=start+2000;eligible_at=start+3000;run(60000);
  assert(!owns_flag&&!repaints);
 }else if(!strcmp(which,"owned")){
  /* Later hand-offs of the screen (stock's own pages) stay stock's: the first-frame pump ended. */
  draws_until=start+2000;eligible_at=start+500;run(1500);assert(owns_flag);
  handoff=1;set_owns(0);repaint_asked=0;unsigned before=repaints;run(30000);
  assert(repaints==before&&!owns_flag);
 }else return 2;
 printf("PASS boot pump, %s: %u frames asked, %u repaints\n",which,frames,repaints);
 return 0;
}
