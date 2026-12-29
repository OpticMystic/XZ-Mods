/* A USB 1 / USB 2 tile on MODERN's SOURCE screen for a stick MODERN does not list (no exported library, or one it
   cannot read) says the slot opens in the CLASSIC browser. Through the real shell runtime: the three ways in (the
   slot's USB key pressed again, an encoder push on the tile, a second touch on it) must each do what the tile says,
   or keep MODERN on screen and say why. Never a bare hand-off that shows the XZ's play screen for the grace period
   and then MODERN again (found 2026-11-30 by code read: SET_SOURCE called hand_off_locked and ran no stock key).

   The encoder push is replayed as ui_runtime.c's UiKey_EncoderPush hook does it on the native key task: the shell
   pass, then xz_shell_runtime_take_stock_key, the stock key handler, xz_shell_runtime_stock_key_ran.
   Also MATCHING from SHORTCUT's jump row: the runtime's library offers every category, so the shell's MATCHING
   hand-off cannot be reached while MODERN has a list, and without one the jump goes to SOURCE, not to a hand-off. */
#ifdef NDEBUG
#error Source tile push tests require assertions
#endif
#define xz_shlib_tag_count stp_fixture_tag_count
#include "../shell_runtime.c"
#undef xz_shlib_tag_count
uint32_t stp_fixture_tag_count(const struct xz_shlib *lib){(void)lib;return 0;}
#include "../shell/shell_internal.h"
#include "../shell/browse_fixtures.h"
#include "../shell/four_deck_fixtures.h"
#include "../encoder_push.h"
#include <assert.h>

static struct xz_shlib *fixture_lib;
static void fixture_lists_clear(void){
 for(int k=0;k<L_COUNT;k++){xz_shlib_list_free(lists[k].result);memset(&lists[k],0,sizeof lists[k]);}
 drain_retired();
}
static void fixture_list_publish(void){
 fixture_lists_clear();
 for(int k=0;k<L_COUNT;k++){lists[k].req.screen=list_screen[k];lists[k].req.category=XZ_SHELL_CAT_TRACK;lists[k].source=0;lists[k].requested=1;lists[k].wanted=lists[k].built=1;}
 assert(!xz_shlib_build(fixture_lib,&lists[L_BROWSE].req,&lists[L_BROWSE].result));
 filter_slot=0;load_enabled=1;guards=1u<<G_LOAD;
}
static struct bx_library library;
static struct fx_track fixture_track;
static struct xz_shell_browse_model browse;
int xz_extra_deck_input(const struct xz_extra_deck_event *e){(void)e;return 1;}
int xz_extra_order_matches(const struct xz_extra_order *o,int source,uint64_t generation,uint32_t row,uint32_t id){
 (void)o;(void)source;(void)generation;(void)row;(void)id;return 0;
}
int xz_native_four_mixer_order(void){return 0;}
unsigned xz_native_browse_mode(void){return 0;}
int xz_read_memory(uint32_t address,void *out,size_t length){(void)address;(void)out;(void)length;return -1;}
void xz_native_skin_request_repaint(void){}
uint32_t xz_extra_decks_epoch(void){return 1;}
void xz_extra_order_release(struct xz_extra_order *order){(void)order;}
void xz_log(const char *message){(void)message;}

/* ui_runtime.c's stock source key handlers, as on the unit: every one armed. Records what ran. */
static int stock_ran[8],handler_missing;
int xz_ui_runtime_stock_source_key(int which,int run){
 if(!run)return 1;
 if(handler_missing)return -1;
 if(which>=0&&which<8)stock_ran[which]++;
 return 0;
}

static const int theme=XZ_THEME_FLAGSHIP;
enum { USB1=0x203, USB2=0x204 };
enum stick { FOLDERS, UNREADABLE };
/* MODERN owns PLAY; USB 1 holds a library MODERN lists; USB 2 holds a stick it does not (folders or unreadable). */
static void start(enum stick kind){
 memset(&model,0,sizeof model);memset(&queue,0,sizeof queue);memset(stock_ran,0,sizeof stock_ran);handler_missing=0;
 __atomic_store_n(&enabled,1,__ATOMIC_RELEASE);__atomic_store_n(&interface_modern,1,__ATOMIC_RELEASE);
 refreshed=1;memset(&handoff,0,sizeof handoff);memset(&contacts,0,sizeof contacts);memset(&push_state,0,sizeof push_state);
 memset(&touch_state,0,sizeof touch_state);
 fixture_list_publish();
 quick_return=menu_passed=0;stock_key_pending=-1;notice_text[0]=0;
 fx_model_four(&model,&fixture_track);
 bx_tracks(&browse,&library,XZ_SHELL_BROWSE);browse.media_generation=7;browse.source_name="USB1";
 memset(usb,0,sizeof usb);memset(usb_plain,0,sizeof usb_plain);
 usb[0].status=USB_READY;usb[0].lib=fixture_lib;usb[0].tracks=BX_TRACKS;usb[0].generation=5;
 media_published[0]=5;browse_source=0;
 if(kind==FOLDERS){usb[1].status=USB_NONE;usb_plain[1]=1;}else usb[1].status=USB_ERROR;
 model.browse=&browse;model.clock_ms=1000;
 model.capabilities|=XZ_SHELL_CAP_SOURCE|XZ_SHELL_CAP_BROWSE|XZ_SHELL_CAP_SEARCH|XZ_SHELL_CAP_FILTER|XZ_SHELL_CAP_LOAD;
 fill_source();model.source=&source_model;
 fill_settings();model.settings_screen=&settings_model;
 xz_shell_init(&shell);xz_shell_browse_reset();
 assert(source_model.device[0].status==XZ_SHELL_DEVICE_READY);
 assert(source_model.device[1].status==(kind==FOLDERS?XZ_SHELL_DEVICE_STOCK:XZ_SHELL_DEVICE_UNREADABLE));
}
static int tap_key(int code){
 int a=xz_shell_runtime_key(1,theme,(uint16_t)code,0,0),b=xz_shell_runtime_key(1,theme,(uint16_t)code,0,2);
 assert(a==b);
 return a;
}
/* The encoder push as ui_runtime.c's hook runs it: press and release passes, each followed by the stock key step. */
static void encoder_push(void){
 int phases[2]={XZ_PUSH_DOWN,XZ_PUSH_UP};
 for(int i=0;i<2;i++){
  if(!xz_shell_runtime_selector_push(1,theme,phases[i]))continue;
  int which=xz_shell_runtime_take_stock_key();
  if(which>=0){int ran=xz_ui_runtime_stock_source_key(which,1);xz_shell_runtime_stock_key_ran(which,ran);}
 }
}
static void touch_tile(int tile){
 struct xz_shell_rect r=xz_shell_source_rect(tile);
 int x=r.x+r.w/2,y=r.y+r.h/2;
 xz_shell_runtime_touch(1,theme,x,y,1,0);xz_shell_runtime_touch(1,theme,x,y,0,0);
}
static int failures,checks;
static const char *kind_name(enum stick k){return k==FOLDERS?"no export":"CAN'T READ";}
/* The SOURCE screen with USB 2's tile shown, as the first USB 2 press leaves it. */
static void tile_shown(enum stick kind){
 start(kind);
 int swallowed=tap_key(USB2);
 assert(swallowed&&xz_shell_screen(&shell)==XZ_SHELL_SOURCE&&shell.stack[shell.depth-1].cursor==XZ_SHELL_SRC_USB2&&!handoff.handed);
}
/* What the tile promises: the slot's stock USB key runs (stock's browser for that stick) and MODERN stays aside. */
static void expect_opened(const char *way,enum stick kind,int ran_usb2){
 checks++;
 int ok=ran_usb2==1&&handoff.handed;
 if(!ok){failures++;fprintf(stderr,"WRONG %s (%s): stock USB 2 key %s, %s\n",way,kind_name(kind),
  ran_usb2?"ran":"did not run",handoff.handed?"MODERN stepped aside (the XZ's play screen, then MODERN again)":"MODERN on screen");}
}
int main(int argc,char **argv){
 assert(argc==2&&!xz_shlib_open(argv[1],1024*1024,&fixture_lib));
 (void)&bx_folders;bx_build(&library);fx_track_build(&fixture_track,1);
 for(int k=FOLDERS;k<=UNREADABLE;k++){
  enum stick kind=(enum stick)k;
  /* 1. The USB 2 key pressed again: stock gets the key itself (its UiKey_Usb2), MODERN steps aside. */
  tile_shown(kind);
  checks++;
  if(tap_key(USB2)||!handoff.handed){failures++;fprintf(stderr,"WRONG USB 2 key again (%s): did not reach stock\n",kind_name(kind));}
  /* 2. An encoder push on the tile: the same stock key, run on the key task; MODERN stays aside. */
  tile_shown(kind);encoder_push();
  expect_opened("encoder push",kind,stock_ran[3]);
  /* The hand-off holds while stock shows its browser: it is not a timed one. */
  checks++;
  if(handoff.handed&&xz_shrt_handoff_yields(&handoff)!=1){failures++;fprintf(stderr,"WRONG encoder push (%s): hand-off does not yield to BACK\n",kind_name(kind));}
  /* A source key over that screen brings MODERN back (unchanged behaviour). */
  if(handoff.handed){checks++;if(!tap_key(USB1)||handoff.handed){failures++;fprintf(stderr,"WRONG USB 1 over stock's browser (%s): MODERN did not come back\n",kind_name(kind));}}
  /* 3. Two touches on the tile (highlight, select). Touch runs on the touch thread, where stock's key handlers
     never run (as for LINK and REKORDBOX): MODERN must stay and say how to open it, never step aside to nothing. */
  tile_shown(kind);touch_tile(XZ_SHELL_SRC_USB2-1);touch_tile(XZ_SHELL_SRC_USB2-1);
  checks++;
  {int honest=!handoff.handed&&!stock_ran[3]&&notice_text[0]&&strstr(notice_text,"PUSH THE ENCODER");
   int opened=stock_ran[3]==1&&handoff.handed;
   if(!honest&&!opened){failures++;fprintf(stderr,"WRONG two touches (%s): %s, notice \"%s\"\n",kind_name(kind),
    handoff.handed?"MODERN stepped aside and no stock key ran":"nothing happened",notice_text);}}
  /* 4. The handler not armed (firmware differs): MODERN comes back at once and says so. */
  tile_shown(kind);handler_missing=1;encoder_push();
  checks++;
  if(handoff.handed||!strstr(notice_text,"USB2")){failures++;fprintf(stderr,"WRONG push without a handler (%s): handed=%d notice \"%s\"\n",kind_name(kind),handoff.handed,notice_text);}
 }
 /* 5. USB 1 (the library MODERN lists) is unchanged: a push opens MODERN's BROWSE, no stock key. */
 start(FOLDERS);
 tap_key(USB1);
 checks++;
 if(xz_shell_screen(&shell)!=XZ_SHELL_BROWSE||handoff.handed||stock_ran[2]){failures++;fprintf(stderr,"WRONG USB 1 with a library: not MODERN's BROWSE\n");}
 /* 6. MATCHING on SHORTCUT's jump row. With a list, the runtime's library offers MATCHING (MODERN opens it); without
    one the jump goes to SOURCE. Neither path reaches the shell's MATCHING hand-off. */
 checks++;
 if(!((xz_shlib_categories()>>XZ_SHELL_CAT_MATCHING)&1)){failures++;fprintf(stderr,"WRONG MATCHING: the runtime's library does not offer it\n");}
 start(FOLDERS);
 browse.category_available=xz_shlib_categories();
 {struct xz_shell_event e={XZ_SHELL_KEY,0,0,0,XZ_SHELL_KEY_SHORTCUT,-1};lock_as("test");deliver_locked(&e,1000);pthread_mutex_unlock(&mutex);}
 assert(xz_shell_screen(&shell)==XZ_SHELL_SHORTCUT);
 {struct xz_shell_rect r=xz_shell_shortcut_jump(XZ_SHELL_JUMP_MATCHING);
  xz_shell_runtime_touch(1,theme,r.x+r.w/2,r.y+r.h/2,1,0);xz_shell_runtime_touch(1,theme,r.x+r.w/2,r.y+r.h/2,0,0);}
 checks++;
 if(handoff.handed||xz_shell_screen(&shell)!=XZ_SHELL_BROWSE){failures++;fprintf(stderr,"WRONG MATCHING jump with a list: %s%s\n",
  xz_shell_screen_name(xz_shell_screen(&shell)),handoff.handed?", handed to stock":"");}
 start(FOLDERS);
 usb[0].status=USB_NONE;usb[0].lib=NULL;browse_source=-1;model.browse=NULL;
 model.capabilities&=~(uint32_t)(XZ_SHELL_CAP_BROWSE|XZ_SHELL_CAP_SEARCH|XZ_SHELL_CAP_FILTER);fill_source();
 {struct xz_shell_event e={XZ_SHELL_KEY,0,0,0,XZ_SHELL_KEY_SHORTCUT,-1};lock_as("test");deliver_locked(&e,1000);pthread_mutex_unlock(&mutex);}
 assert(xz_shell_screen(&shell)==XZ_SHELL_SHORTCUT);
 {
  struct xz_shell_rect r=xz_shell_shortcut_jump(XZ_SHELL_JUMP_MATCHING);
  xz_shell_runtime_touch(1,theme,r.x+r.w/2,r.y+r.h/2,1,0);xz_shell_runtime_touch(1,theme,r.x+r.w/2,r.y+r.h/2,0,0);
  checks++;
  if(handoff.handed){failures++;fprintf(stderr,"WRONG MATCHING jump without a list: handed to stock (%s)\n",xz_shell_screen_name(xz_shell_screen(&shell)));}
 }
 /* The same row's other jumps without a list: SOURCE too, never a bare hand-off. */
 for(int j=XZ_SHELL_JUMP_TRACK;j<=XZ_SHELL_JUMP_SEARCH;j++){
  memset(&handoff,0,sizeof handoff);xz_shell_init(&shell);
  {struct xz_shell_event e={XZ_SHELL_KEY,0,0,0,XZ_SHELL_KEY_SHORTCUT,-1};lock_as("test");deliver_locked(&e,1000);pthread_mutex_unlock(&mutex);}
  assert(xz_shell_screen(&shell)==XZ_SHELL_SHORTCUT);
  struct xz_shell_rect r=xz_shell_shortcut_jump(j);
  xz_shell_runtime_touch(1,theme,r.x+r.w/2,r.y+r.h/2,1,0);xz_shell_runtime_touch(1,theme,r.x+r.w/2,r.y+r.h/2,0,0);
  checks++;
  if(handoff.handed){failures++;fprintf(stderr,"WRONG jump %d without a list: handed to stock (%s)\n",j,xz_shell_screen_name(xz_shell_screen(&shell)));}
 }
 /* 7. Swallowed selector push timed 500 ms hold (UiMain interception): hold fires once at 500 ms without
       stock's op 1 timer and release does not click; losing ownership before release clears the timer. */
 start(FOLDERS);
 tap_key(USB1);
 assert(xz_shell_screen(&shell)==XZ_SHELL_BROWSE);
 {
  uint32_t holds_before=xz_mods_shell_proof_v1.timed_holds;
  assert(xz_shell_runtime_selector_push(1,theme,XZ_PUSH_DOWN)==1);
  assert(push_state.down&&push_state.timed&&!push_state.held);
  uint32_t t0=push_state.at;
  lock_as("test");hold_tick_locked(t0+499u,1);pthread_mutex_unlock(&mutex);
  assert(!push_state.held&&xz_mods_shell_proof_v1.timed_holds==holds_before);
  lock_as("test");hold_tick_locked(t0+500u,1);pthread_mutex_unlock(&mutex);
  assert(push_state.held&&!push_state.timed&&xz_mods_shell_proof_v1.timed_holds==holds_before+1);
  assert(xz_shell_runtime_selector_push(1,theme,XZ_PUSH_UP)==1);
  assert(!push_state.down&&!push_state.held&&!push_state.timed);
  /* Ownership lost mid-press: release with eligible=0 clears the pending timer cleanly. */
  assert(xz_shell_runtime_selector_push(1,theme,XZ_PUSH_DOWN)==1);
  assert(push_state.down&&push_state.timed);
  assert(xz_shell_runtime_selector_push(0,theme,XZ_PUSH_UP)==0);
  assert(!push_state.down&&!push_state.held&&!push_state.timed);
  checks++;
 }
 printf("%s source tile push through the runtime: %d checks (USB 2 without an export and CAN'T READ: key again, encoder push, "
        "two touches, no handler; USB 1 with a library; MATCHING jump): %d wrong\n",failures?"FAIL":"PASS",checks,failures);
 fixture_lists_clear();xz_shlib_free(fixture_lib);
 return failures!=0;
}
