/* SPDX-License-Identifier: MIT
 * The rotary selector's push through the real ui_runtime.c hook, driven the way stock drives it: a model of
 * UiKey_KeyPush (0xe14c0) keeps the selector's entry of the browse key table {flags, 0, state, handler} and
 * BrowseKeyProcessing (0xe15e8) calls the handler for an entry whose state is not 0 (encoder_push.h).
 * The owner's report: BROWSE, then a push of the selector, did nothing. A push the mods took left the entry's
 * state set, so stock started no pass for the next press. Built by verify_push_entry_runtime.py; with
 * -DOLD_PUSH_API it builds against the runtime before the fix, where the first check fails. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#define XZ_MENU_RUNTIME_MAIN retained_menu_runtime_main
#include "test_menu_runtime.c"
#undef main

static uint32_t table[74][4];                 /* stock's browse key table: kind 8 is the selector */
static int seen[64],seen_count,shell_owns=1,stock_calls;
#ifdef OLD_PUSH_API
int xz_shell_runtime_encoder_push(int eligible,int theme,uint32_t flags,uint32_t state){
    (void)eligible;(void)theme;
    if(shell_owns&&seen_count<64)seen[seen_count++]=flags==1&&state==2?1:flags==1&&state==3?2:3;
    return shell_owns;
}
#else
static int pe_shell_cancels;
int xz_shell_runtime_selector_push(int eligible,int theme,int phase){
    (void)theme;
    int owns=eligible&&shell_owns;
    if(owns&&seen_count<64)seen[seen_count++]=phase==XZ_PUSH_DOWN?1:phase==XZ_PUSH_HOLD?2:phase==XZ_PUSH_NONE?0:3;
    else if(!eligible&&(phase==XZ_PUSH_UP||phase==XZ_PUSH_UP_HELD))pe_shell_cancels++;
    return owns;
}
#endif
static int stock_push(void *a,void *b,void *c,void *d){(void)a;(void)b;(void)c;(void)d;stock_calls++;table[8][2]=0;return 1;}
/* UiKey_KeyPush for kind 8: flags = press|hold; a press sets 2 from 0, a hold sets 3 when set; 1 = a pass. */
static int key_push(int press,int hold){
    uint32_t *e=table[8];e[1]=0;
    if(press){int pass=!e[2];if(pass)e[2]=2;e[0]=1;return pass;}
    if(hold){int pass=!!e[2];if(pass)e[2]=3;e[0]=1;return pass;}
    e[0]=0;return e[2]!=0;
}
static void key_pass(void){if(table[8][2])encoder_push_hook(table[8],NULL,NULL,NULL);}
static void pe_click(void){if(key_push(1,0))key_pass();if(key_push(0,0))key_pass();}
static __attribute__((unused)) void pe_held(void){if(key_push(1,0))key_pass();if(key_push(0,1))key_pass();if(key_push(0,0))key_pass();}
static int pe_count(int kind){int n=0;for(int i=0;i<seen_count;i++)n+=seen[i]==kind;return n;}
static void pe_modern(void){
    rekordbox_reset(XZ_UI_INTERFACE_MODERN,XZ_REKORDBOX_INTERFACE,XZ_REKORDBOX_STOCK);
    started=1;play_key.open=0;touch.visible=0;__atomic_store_n(&visible,0,__ATOMIC_RELEASE);
    memset(table,0,sizeof table);seen_count=0;pe_shell_cancels=0;shell_owns=1;stock_calls=0;
    stock_encoder_push=stock_push;
#ifndef OLD_PUSH_API
    push_entry_address=(uintptr_t)table[8];
    selector_push_contact=SELECTOR_PUSH_NONE;
#endif
}

#ifndef OLD_PUSH_API
static int pe_global_calls;
static void pe_stock_global(void *self,const void *input){(void)self;(void)input;pe_global_calls++;}
static void pe_on_key_pkt(uint16_t code,unsigned channel,unsigned op){
    unsigned char input[16]={0};
    input[8]=(unsigned char)(code&255u);input[9]=(unsigned char)(code>>8);
    input[10]=(unsigned char)channel;input[11]=(unsigned char)op;
    menu_back_key_hook(NULL,input);
}
static void pe_on_key_click(void){pe_on_key_pkt(0x4207u,0,0);pe_on_key_pkt(0x4207u,0,2);}
static void pe_on_key_hold(void){pe_on_key_pkt(0x4207u,0,0);pe_on_key_pkt(0x4207u,0,1);pe_on_key_pkt(0x4207u,0,2);}

static int pe_deck_global_calls;
static uint16_t pe_deck_global_last_code;
static unsigned pe_deck_global_last_op;
int xz_runtime_deck_global_key(uint16_t code,unsigned channel,unsigned operation){
    (void)channel;
    pe_deck_global_calls++;pe_deck_global_last_code=code;pe_deck_global_last_op=operation;
    return 0;
}

static void pe_uimain_tests(void){
    /* 1. Post-boot MODERN push intercepted directly on UiMain (menu_back_key_hook): reaches shell without
       touching stock_global_key or waiting on Ui_EventTask / BrowseKeyProcessing / encoder_push_hook. */
    pe_modern();stock_global_key=pe_stock_global;pe_global_calls=0;pe_deck_global_calls=0;
    pe_on_key_click();
    assert(seen_count==2&&seen[0]==1&&seen[1]==3&&pe_global_calls==0&&stock_calls==0);
    /* Repeated press packet while down is swallowed and never double-fires; double-press clicks twice cleanly. */
    seen_count=0;
    pe_on_key_pkt(0x4207u,0,0);pe_on_key_pkt(0x4207u,0,0);pe_on_key_pkt(0x4207u,0,2);
    assert(seen_count==2&&seen[0]==1&&seen[1]==3&&pe_global_calls==0);
    seen_count=0;pe_on_key_click();pe_on_key_click();
    assert(pe_count(1)==2&&pe_count(3)==2&&pe_global_calls==0);
    /* Shift-combo awareness: xz_runtime_deck_global_key still sees 0x4207 press before interception so
       SHIFT + rotary push breaks any pending SHIFT double-press. */
    assert(pe_deck_global_calls>0&&pe_deck_global_last_code==0x4207u);
    /* Long press (op 0, op 1, op 2): press, hold, release delivered to shell without leaking to stock. */
    seen_count=0;pe_on_key_hold();
    assert(seen_count==3&&seen[0]==1&&seen[1]==2&&seen[2]==3&&pe_global_calls==0);
    /* Rotary turn (0x4207, channel 1, op 4) is NOT intercepted by the push path: passes to stock_global_key. */
    seen_count=0;pe_on_key_pkt(0x4207u,1,4);
    assert(seen_count==0&&pe_global_calls==1);
    /* Mid-contact owner change: press in MODERN shell, then MODS opens before release -> shell hold timer
       cancelled immediately on panel_show_locked, release stays swallowed (never leaks to stock, never activates
       MODS, and closing MODS before release never fires a delayed shell click), next press goes to MODS. */
    pe_modern();stock_global_key=pe_stock_global;pe_global_calls=0;xz_ui_init(&ui);
    pe_on_key_pkt(0x4207u,0,0);assert(seen_count==1&&seen[0]==1&&pe_global_calls==0&&pe_shell_cancels==0);
    pthread_mutex_lock(&ui_mutex);panel_show_locked();pthread_mutex_unlock(&ui_mutex);
    assert(pe_shell_cancels==1&&selector_push_contact==SELECTOR_PUSH_UI);
    ui.page=XZ_UI_EXTRAS;ui.focus_kind=XZ_UI_PANEL;ui.focus_index=XZ_UI_GAMES;ui.focus_deck=-1;
    pe_on_key_pkt(0x4207u,0,1);pe_on_key_pkt(0x4207u,0,2);
    assert(pe_global_calls==0&&seen_count==1&&ui.page==XZ_UI_EXTRAS&&selector_push_contact==SELECTOR_PUSH_NONE);
    pe_on_key_click();
    assert(ui.page==XZ_UI_GAMES&&pe_global_calls==0&&selector_push_contact==SELECTOR_PUSH_NONE);
    /* Mid-contact MODS OFF: press in MODERN shell, then MODS OFF toggles while knob is still down -> shell hold
       timer cancelled immediately, orphan hold/release swallowed so stock never receives a half-contact, and the
       very next press passes whole to stock_global_key. */
    pe_modern();stock_global_key=pe_stock_global;pe_global_calls=0;
    pe_on_key_pkt(0x4207u,0,0);assert(seen_count==1&&pe_shell_cancels==0);
    pthread_mutex_lock(&ui_mutex);mods_off_set_locked(1);pthread_mutex_unlock(&ui_mutex);
    assert(pe_shell_cancels==1&&pe_global_calls==0);
    pe_on_key_pkt(0x4207u,0,1);pe_on_key_pkt(0x4207u,0,2);
    assert(pe_global_calls==0&&selector_push_contact==SELECTOR_PUSH_NONE);
    pe_on_key_click();
    assert(pe_global_calls==2&&seen_count==1);
    pthread_mutex_lock(&ui_mutex);mods_off_set_locked(0);pthread_mutex_unlock(&ui_mutex);
    /* CLASSIC mode with MODS closed and no overlay: press, hold, and release pass straight to stock_global_key. */
    rekordbox_reset(XZ_UI_INTERFACE_CLASSIC,XZ_REKORDBOX_INTERFACE,XZ_REKORDBOX_STOCK);xz_ui_init(&ui);
    started=1;play_key.open=0;touch.visible=0;__atomic_store_n(&visible,0,__ATOMIC_RELEASE);
    memset(&dv,0,sizeof dv);shell_owns=0;seen_count=0;pe_global_calls=0;
    selector_push_contact=SELECTOR_PUSH_NONE;stock_global_key=pe_stock_global;
    pe_on_key_hold();
    assert(pe_global_calls==3&&seen_count==0&&selector_push_contact==SELECTOR_PUSH_NONE);
    /* Press started in CLASSIC (passed to stock), then MODS opens before release: orphan hold/release still
       pass to stock so stock clears its browse key entry. */
    pe_global_calls=0;pe_on_key_pkt(0x4207u,0,0);assert(pe_global_calls==1&&selector_push_contact==SELECTOR_PUSH_NONE);
    touch.visible=1;ui.page=XZ_UI_EXTRAS;ui.focus_kind=XZ_UI_PANEL;ui.focus_index=XZ_UI_GAMES;ui.focus_deck=-1;
    pe_on_key_pkt(0x4207u,0,1);pe_on_key_pkt(0x4207u,0,2);
    assert(pe_global_calls==3&&ui.page==XZ_UI_EXTRAS);
    /* CLASSIC mode with MODS open: press activates once, hold/release swallowed, stock untouched. */
    pe_global_calls=0;pe_on_key_hold();
    assert(ui.page==XZ_UI_GAMES&&ui.history_count==1&&pe_global_calls==0&&selector_push_contact==SELECTOR_PUSH_NONE);
    /* CLASSIC mode with play_key open: push swallowed on UiMain without closing play_key. */
    touch.visible=0;play_key.open=1;pe_global_calls=0;pe_on_key_click();
    assert(play_key.open&&pe_global_calls==0&&selector_push_contact==SELECTOR_PUSH_NONE);
    play_key.open=0;
    /* CLASSIC mode with DECK VIEW picker open: push applies view on UiMain, stock untouched. */
    native_play=1;xz_deck_layout_set(XZ_LAYOUT_TWO);
    dv.open=1;dv.painted=1;dv.painted_open=1;dv.tile=XZ_LAYOUT_FOUR;dv.input_at=xz_game_milliseconds()|1u;
    pe_global_calls=0;pe_on_key_click();
    assert(!dv.open&&xz_deck_layout_get()==XZ_LAYOUT_FOUR&&pe_global_calls==0&&selector_push_contact==SELECTOR_PUSH_NONE);
    xz_deck_layout_set(XZ_LAYOUT_TWO);memset(&dv,0,sizeof dv);
    /* MODS OFF: 0x4207 passes untouched to stock_global_key even in MODERN. */
    pe_modern();stock_global_key=pe_stock_global;pe_global_calls=0;
    __atomic_store_n(&mods_off,1,__ATOMIC_RELEASE);
    pe_on_key_click();
    assert(pe_global_calls==2&&seen_count==0);
    __atomic_store_n(&mods_off,0,__ATOMIC_RELEASE);
    stock_global_key=NULL;
    puts("PASS UiMain 0x4207 push interception: instant MODERN push, double/long press, turn passthrough, Classic/MODS/play_key/DECK VIEW/MODS OFF/owner-change");
}
#endif

int main(void){
    setvbuf(stdout,NULL,_IONBF,0);
    /* The reported flow at the hook: two clicks with no turn between reach the shell as two presses, and
       the entry is left as stock's handler leaves it. */
    pe_modern();
    pe_click();
    printf("first click: shell saw %d phases, entry state %u\n",seen_count,(unsigned)table[8][2]);
    pe_click();
    printf("second click: shell saw %d phases (%d presses), entry state %u\n",seen_count,pe_count(1),(unsigned)table[8][2]);
    assert(pe_count(1)==2&&pe_count(3)==2&&table[8][2]==0&&stock_calls==0);
    for(int i=0;i<10;i++)pe_click();
    assert(pe_count(1)==12&&pe_count(3)==12&&table[8][2]==0);
#ifndef OLD_PUSH_API
    /* A held push: press, one hold, its release; nothing repeated, the entry cleared. */
    pe_modern();pe_held();
    assert(seen_count==3&&seen[0]==1&&seen[1]==2&&seen[2]==3&&table[8][2]==0);
    /* A pass of the same contact again (another key's pass while the selector is down) reads nothing. */
    pe_modern();
    if(key_push(1,0))key_pass();
    key_pass();key_pass();
    assert(seen_count==3&&seen[0]==1&&seen[1]==0&&seen[2]==0&&table[8][2]==XZ_PUSH_MARK_DOWN);
    if(key_push(0,0))key_pass();
    assert(table[8][2]==0);
    /* The screen changed owner between the press and the release: the release is still the mods',
       never a half contact for stock's hidden browser, and the entry is cleared. */
    pe_modern();
    if(key_push(1,0))key_pass();
    shell_owns=0;
    if(key_push(0,0))key_pass();
    assert(stock_calls==0&&table[8][2]==0);
    /* A press the mods did not take goes to stock, untouched. */
    pe_modern();shell_owns=0;pe_click();
    assert(stock_calls==1&&seen_count==0);
    /* The CLASSIC MODS panel acts on the press only: a held push opens one child, the hold and release
       never activate again. */
    rekordbox_reset(XZ_UI_INTERFACE_CLASSIC,XZ_REKORDBOX_MODS,XZ_REKORDBOX_STOCK);xz_ui_init(&ui);
    memset(table,0,sizeof table);stock_calls=0;push_entry_address=(uintptr_t)table[8];
    touch.visible=1;ui.page=XZ_UI_EXTRAS;ui.focus_kind=XZ_UI_PANEL;ui.focus_index=XZ_UI_GAMES;ui.focus_deck=-1;
    pe_held();
    assert(ui.page==XZ_UI_GAMES&&ui.history_count==1&&table[8][2]==0&&stock_calls==0);
    /* Only stock's own entry is ever written. */
    uint32_t other[4]={1,0,2,0};push_entry_address=(uintptr_t)table[8];touch.visible=0;
    model.ui_interface=XZ_UI_INTERFACE_MODERN;shell_owns=1;
    encoder_push_hook(other,NULL,NULL,NULL);
    assert(other[2]==2);
    pe_uimain_tests();
#endif
    puts("PASS selector push through the runtime hook: every click reaches the shell, holds once, the entry left as stock leaves it");
    return 0;
}
