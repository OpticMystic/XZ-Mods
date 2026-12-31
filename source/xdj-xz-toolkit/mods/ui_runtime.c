#define _GNU_SOURCE
#include "writes.h"
#include "ui_runtime.h"
#include "games_gate.h"
#include "ui/play_key.h"
#include "ui/play_key_classic.h"
#include "ui/menu_key.h"
#include "encoder_push.h"
#pragma weak xz_extra_decks_snapshot
#pragma weak xz_extra_decks_route_status
#pragma weak xz_extra_decks_rescan
#include "network/runtime.h"
#include "network/ports.h"
#include "ui/ui_network.h"
#include "ui/ui_support.h"
#include "metrics_runtime.h"
#include "diary/runtime.h"
#pragma weak xz_diary_notice_code
#pragma weak xz_diary_error_code
/* Portable UI harnesses omit the OS sampler. */
#include "djlink_runtime.h"
#pragma weak xz_djlink_runtime_set_enabled
#pragma weak xz_djlink_runtime_status
#include "link_runtime.h"
#pragma weak xz_link_runtime_set_enabled
#include "tracklist_runtime.h"
#include "recorder_state.h"
#pragma weak xz_tracklist_set_enabled
#pragma weak xz_tracklist_status_json
#pragma weak xz_recorder_status_json
extern size_t xz_live_stems_status_json(char *,size_t) __attribute__((weak));
extern int xz_live_stems_set_enabled(int) __attribute__((weak));
extern int xz_live_stems_note(int,char *,size_t,char *,size_t) __attribute__((weak));
#include "live_stems.h"
#include "live_progress.h"
#pragma weak xz_live_stems_progress
#pragma weak xz_live_stems_server
#pragma weak xz_live_stems_sign
#pragma weak xz_link_runtime_status
#pragma weak xz_metrics_start
#pragma weak xz_metrics_stop
#pragma weak xz_metrics_enable
#pragma weak xz_metrics_snapshot
#include "runtime.h"
#include "audio/runtime.h"
#include "key/runtime.h"
#include "key/control.h"
#pragma weak xz_key_has_applied
#pragma weak xz_audio_output_epoch
extern int xz_sync_link_runtime_master_observe(struct xz_master_observation *) __attribute__((weak));
#pragma weak xz_extra_decks_route

#include "key/native.h"
#include "key/display.h"
#include "key/browser.h"
#include "key/traffic.h"
#include "key/native_browse.h"
#include "ui/key_strip.h"
#include "ui/key_frame_cache.h"
#include "xz_draw_slots.h"
#include "ui/transient_notice.h"
#include "ui/play_notice.h"
/* Root's native browse operations. Weak so UI tests link without the stock ABI. */
extern int xz_native_browse_open_sort(void) __attribute__((weak));
extern unsigned xz_native_browse_mode(void) __attribute__((weak));
/* Live counters for the frame-level key strip and browse header. */
struct xz_key_strip_proof { uint32_t version, drawn[2], errors[2], head_drawn, head_taps, head_opened, head_failed; };
__attribute__((visibility("default"))) struct xz_key_strip_proof xz_mods_key_strip_proof_v1 = { .version = 1 };
__attribute__((visibility("default"),used)) struct {
    uint32_t version,enabled,play_drawn[2],browse_drawn[2];
} xz_mods_key_feedback_proof_v1={.version=1,.enabled=1};
__attribute__((visibility("default"),used)) struct {
    uint32_t version,enabled,free_mib,valid,samples;
} xz_mods_ram_debug_v1={.version=1};
static uint32_t ram_debug_sample_ms;
#include "ram/runtime.h"
#include "ram/decks.h"
#pragma weak xz_ram_deck_status
#pragma weak xz_ram_deck_status_try
#pragma weak xz_ram_deck_command
#pragma weak xz_ram_usage
#include "ui/native_touch.h"
#include "ui/stem_pads.h"
/* DECK 3/4 stems (extra_stems.h): the engine keeps what the DJ set; pads, screens and lamps here only ask it. */
#include "extra_stems.h"
#pragma weak xz_extra_stems_set_enabled
#pragma weak xz_extra_stems_controls
#pragma weak xz_extra_stems_controls_try
#pragma weak xz_extra_stems_set_mute
#pragma weak xz_extra_stems_set_level
#pragma weak xz_extra_stems_set_bypass
#pragma weak xz_extra_stems_status_json
#pragma weak xz_extra_decks_epoch
#include "pc_control/stems.h"
#include "pc_control/wave.h"
#include "ui/native_led.h"
#include "ui/native_wave_runtime.h"
#include "ui/layered_wave_runtime.h"
#include "ui/native_skin_runtime.h"
#include "ui/wave_viewport.h"
#include "ui/extra_detail.h"
#include "ui/classic_mixer.h"
#include "ui/classic_mixer_runtime.h"
#include "settings.h"
#include "settings_internal.h"
#include "usb_profile.h"
#include "dj_runtime.h"
#include "shell_runtime.h"
/* Deck select (runtime.c). Weak so UI harnesses link without it. */
#pragma weak xz_runtime_deck_global_key
#pragma weak xz_runtime_deck_global_input
#pragma weak xz_runtime_deck_early_key
#pragma weak xz_runtime_deck_games_pending
#pragma weak xz_shell_runtime_extra_load_key
#pragma weak xz_shell_runtime_key_setup_load
/* The classic four-deck detail panel: its state (ui/native_wave_runtime.c), the DECK 3/4 players
   (extra_decks.c) and DECK SELECT (runtime.c). Weak like the rest: without them the panel never opens. */
#pragma weak xz_native_four_detail
#pragma weak xz_native_four_set_detail
#pragma weak xz_native_four_detail_notice
#pragma weak xz_extra_decks_snapshot
#pragma weak xz_extra_deck_input
#pragma weak xz_runtime_deck_select_target
#pragma weak xz_classic_mixer_runtime_start
#pragma weak xz_classic_mixer_runtime_stop
#pragma weak xz_classic_mixer_runtime_frame
#pragma weak xz_classic_mixer_runtime_layout
#pragma weak xz_classic_mixer_runtime_visible
#pragma weak xz_classic_mixer_runtime_hide
#pragma weak xz_classic_mixer_runtime_native_point
#pragma weak xz_classic_mixer_runtime_pair_frame
#pragma weak xz_classic_mixer_runtime_pair
#pragma weak xz_classic_mixer_runtime_refresh
#pragma weak xz_classic_mixer_runtime_draw
#pragma weak xz_classic_mixer_runtime_asked
#pragma weak xz_extra_detail_notice_text
#include "ui/layout_cycle.h"
#include "ui/deck_view.h"
#include "ui/route_card.h"
#include "ui/classic_column.h"
#pragma weak xz_native_four_card
#pragma weak xz_native_four_card_input
/* 2 DECKS follows the sides (FOUR_DECK.md): the halves the wave last painted as DECK 3 or 4. */
#pragma weak xz_native_two_pair
/* CLASSIC's calm card for the loopback cable's E-8307 window and the RAM-only notice in the wave lanes. */
#pragma weak xz_native_raw_skin_hub_calm
#pragma weak xz_native_ram_notice_set
#include "ui/native_raw_skin.h"
#pragma weak xz_shell_runtime_take_deck_view
#pragma weak xz_shell_runtime_screen
#pragma weak xz_support_identity_load
#include "audio/vendor/sha256/sha256.h"
/* The settings fingerprint for REPORT AN ISSUE, the diary's; host harnesses without it send none. */
#pragma weak sha256_init
#pragma weak sha256_update
#pragma weak sha256_final
/* FLAGSHIP shell. Weak so UI harnesses link without it; the device build links it. */
#pragma weak xz_shell_runtime_start
#pragma weak xz_shell_runtime_stop
#pragma weak xz_shell_runtime_follow_interface
#pragma weak xz_shell_runtime_key_hit
#pragma weak xz_shell_runtime_key_frame
#pragma weak xz_shell_runtime_owns
#pragma weak xz_shell_runtime_idle
#pragma weak xz_shell_pipeline_allowed
#pragma weak xz_shell_pipeline_epoch
#pragma weak xz_shell_pipeline_begin
#pragma weak xz_shell_pipeline_end
#pragma weak xz_shell_pipeline_accept
#pragma weak xz_shell_runtime_frame
#pragma weak xz_shell_runtime_touch
#pragma weak xz_shell_runtime_touch_begin
#pragma weak xz_shell_runtime_key
#pragma weak xz_shell_runtime_encoder_turn
#pragma weak xz_shell_runtime_encoder_push
#pragma weak xz_shell_runtime_selector_push
#pragma weak xz_shell_runtime_take_ui_requests
#pragma weak xz_shell_runtime_notice
#pragma weak xz_shell_runtime_will_refresh
#pragma weak xz_shell_runtime_take_stem_mute
#pragma weak xz_shell_runtime_take_mods_page
#pragma weak xz_shell_runtime_take_dj_pick
#pragma weak xz_shell_runtime_take_ui_action
#pragma weak xz_shell_runtime_rekordbox_action
#pragma weak xz_shell_runtime_take_stock_key
#pragma weak xz_shell_runtime_track_search
#pragma weak xz_shell_runtime_stock_key_ran
#pragma weak xz_shell_runtime_show_utility
#pragma weak xz_shell_runtime_stock_play
#pragma weak xz_shell_runtime_look
#pragma weak xz_shell_runtime_look_set
#pragma weak xz_shell_runtime_close_mods
#pragma weak xz_shell_runtime_mods_open
#pragma weak xz_shrt_key_lookup
/* The device build links the internal store. Host fixtures that do not test
   it leave these unset, so the XZ simply forgets settings between boots there. */
extern int xz_settings_internal_load(struct xz_settings *, unsigned *) __attribute__((weak));
extern int xz_settings_internal_save(const struct xz_settings *) __attribute__((weak));
#include <errno.h>
#include <sys/time.h>
#include <sys/sysinfo.h>
#include "doom/native_bridge.h"
#include "kart/xz_kart_runtime.h"
#include "ota/native_update.h"
#include "arcade/arcade.h"
#include "arcade/input.h"
#include "arcade/clock.h"
#include "arcade/native_clock.h"
#include "arcade/wave_rider_runtime.h"
#include "arcade/rhythm_lab_runtime.h"
#include "arcade/game_nav.h"
#include "../vendor/tools/xz_runtime/mods_bridge.h"
#include <dlfcn.h>
#include <pthread.h>
#include "xz_thread.h"
#include "xz_mutex.h"
#include "xz_wake.h"
#include "clock_compat.h" /* after xz_wake.h: it declares syscall for strict C builds */
#include <stdio.h>
#include <string.h>
#include "stock_dialog.h"
#include "recorder_poll.h"
#include "ui/rec_mark.h"
#pragma weak xz_stock_dialog_active
#pragma weak xz_stock_counter_ids
#pragma weak xz_stock_usb_hub_text
#pragma weak xz_stock_window_text
static int stock_dialog_up(void);
static int stock_counter_classic=1;
static int mods_off;
__attribute__((visibility("default"))) int xz_mods_is_off(void){return __atomic_load_n(&mods_off,__ATOMIC_ACQUIRE);}
static void mods_off_set_locked(int off);
static unsigned stock_counter_mask(uint32_t ids[2]){return xz_stock_counter_ids?xz_stock_counter_ids(ids):0;}
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <math.h>

static pthread_mutex_t ui_mutex = XZ_MUTEX_INITIALIZER;
static struct xz_ui ui;
static struct xz_ui inline_ui;
static struct xz_play_key play_key;
static uint64_t play_key_instance;
static int play_key_raw_down;
static int panel_contact; /* the current contact began on MODS in MODERN */
static void selector_push_cancel_shell_locked(void);
static void play_key_open_locked(int deck){selector_push_cancel_shell_locked();xz_play_key_open(&play_key,deck);play_key.instance=++play_key_instance;}
static struct xz_classic_key_slots classic_keys;
static int classic_key_visible;
static int play_key_dirty;
static int play_key_visible; /* atomic: a busy frame keeps the last complete overlay frame */
static int play_key_back_contact;
static struct xz_ui_model model;
static struct xz_native_touch touch;
static struct xz_audio_status audio_status[2];
/* DJ Profiles. Weak so harnesses without the USB reader still link; the header chip then stays hidden. */
extern int xz_dj_runtime_start(pthread_mutex_t *,struct xz_ui_dj *) __attribute__((weak));
extern void xz_dj_runtime_stop(void) __attribute__((weak));
extern void xz_dj_runtime_rescan(void) __attribute__((weak));
extern void xz_dj_runtime_pick(int) __attribute__((weak));
extern void xz_dj_runtime_current(int,int,int) __attribute__((weak));
extern int xz_dj_runtime_usb_of(const char *) __attribute__((weak));
extern void xz_dj_runtime_detail(int) __attribute__((weak));
extern void xz_dj_runtime_images(int) __attribute__((weak));
extern void xz_dj_runtime_preview(int) __attribute__((weak));
extern void xz_dj_runtime_save(const struct xz_ui *) __attribute__((weak));
static struct xz_ui_dj dj_view;
static xz_stock_touch stock_touch;
static void (*forward_touch)(int, int, int);
static int started, visible, audio_available, key_available, forwarded_down, shell_returning;
struct xz_touch_diagnostic {
 uint32_t version,size,received,completed,downs,ups,last_down,last_x,last_y,last_ms,max_ms,actions,last_action;
};
__attribute__((visibility("default"))) struct xz_touch_diagnostic xz_mods_touch_diagnostic_v1={.version=1,.size=sizeof(struct xz_touch_diagnostic)};
/* Read-only ABI evidence: retain full native status words, not just the down byte. */
__attribute__((visibility("default"))) uint32_t xz_mods_touch_words_v1[9]={1,9*4};

/* A live player window takes the screen, keys, encoder and touch only from CLASSIC's own pages. MODERN and an open
   MODS (either interface) keep all of them and show the window's text themselves: the dock strip here, the play
   screen's notice in the shell. Polls every call, so the hub calm card and the window text stay current. */
static int stock_dialog_up(void){
    if(!(xz_stock_dialog_active&&xz_stock_dialog_active()))return 0;
    if(__atomic_load_n(&visible,__ATOMIC_ACQUIRE)||!__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE))return 0;
    return !(xz_shell_runtime_owns&&xz_shell_runtime_owns());
}
static struct xz_key_snapshot key_snapshot[2];
static int key_valid[2];
/* List generation last seen while the play screen showed. A newer local USB list
   draw with the play screen hidden means the user is on a browse page. */
static uint32_t play_list_generation;
static int browse_context(void) {
    uint32_t generation = xz_key_browser_list_generation();
    if (xz_native_play_visible()) { play_list_generation = generation; return 0; }
    return generation != play_list_generation;
}
/* A successful KEY SYNC stays shown until that deck loads another track or its shift changes. */
static unsigned key_sync_led_mask;
int xz_ui_runtime_key_synced(int deck){return deck>=0&&deck<2&&!!(__atomic_load_n(&key_sync_led_mask,__ATOMIC_ACQUIRE)&(1u<<deck));}
static struct { int valid,cents,mt_before,target_deck; uint32_t epoch;struct xz_key_owner target_owner; } key_sync[2];
static unsigned profile_slot = ~0u;
_Static_assert((int)XZ_BROWSE_TITLE==XZ_KEY_COLUMN_TITLE&&(int)XZ_BROWSE_ARTIST==XZ_KEY_COLUMN_ARTIST&&
    (int)XZ_BROWSE_KEY==XZ_KEY_COLUMN_KEY&&(int)XZ_BROWSE_BPM==XZ_KEY_COLUMN_BPM,"browse column values");
struct xz_key_ui_deck_proof {uint32_t valid,epoch,original,minor,playing,master,master_tempo;int32_t cents,desired;};
struct xz_key_ui_proof {uint32_t version,sequence,requests;struct xz_key_ui_deck_proof deck[2];};
__attribute__((visibility("default"))) struct xz_key_ui_proof xz_mods_key_proof_v1={.version=1};
static int fb_takeover_active;
static int doom_phase,doom_previous_takeover;
static uint32_t doom_launched_at;
static struct xz_arcade arcade;
static struct xz_arcade_input arcade_input;
static int arcade_input_pending;
static unsigned arcade_contact_count;
static uint16_t arcade_contacts[2][64];
static int arcade_present,arcade_opening_touch,arcade_touch_owned,arcade_previous_takeover;
/* Encoder focus over the on-screen controls of the game being drawn. */
static struct xz_game_nav game_nav;
static struct xz_game_targets game_frame;
static uint32_t arcade_clock_sequence[2];
static uint32_t arcade_clock_poll;
static int arcade_native_clock_checked,arcade_native_clock_ready;
static int wave_rider_previous_takeover,lab_previous_takeover;
struct xz_arcade_proof {uint32_t version,frames,inputs,phase,mode,live,deck;float bpm,x,y;};
__attribute__((visibility("default"))) struct xz_arcade_proof xz_arcade_proof_v1={.version=1};
static int network_enabled, network_connected;
/* Optional receiver capability; older bridges keep their established link behavior. */
static int (*receiver_vj_content)(void);
/* fb_takeover_active mirrors model.fb_takeover: the VJ.TOOLS view PREFERENCE (saved on the USB, fb_takeover=). The
   view is only on screen while VJ.Tools is linked, which is what the receiver shows (xz_mods_takeover_v1), or while
   Doom runs (it forces the preference on for its lifetime). Every reader that means "the takeover is on screen"
   asks these two, lock-free. Until 2026-10-30 they read the preference: a USB with the VJ.TOOLS view on and no PC
   linked kept MODERN ineligible from boot (stuck on CLASSIC, the button above LINK flipped a preference nothing
   showed), and CLASSIC's busy frames skipped the cached top row. */
static int takeover_link_shown(void){
    return __atomic_load_n(&fb_takeover_active,__ATOMIC_ACQUIRE)&&__atomic_load_n(&network_enabled,__ATOMIC_ACQUIRE)&&
        __atomic_load_n(&network_connected,__ATOMIC_ACQUIRE)&&
        (!receiver_vj_content||receiver_vj_content());
}
static int takeover_on_screen(void){
    return takeover_link_shown()||__atomic_load_n(&doom_phase,__ATOMIC_ACQUIRE)!=0||xz_doom_running();
}
static char device_ip[16];
/* The receiver keeps one VJ.Tools client: the last one that sent a valid header (xz_directfb_hook.c accept loop,
   connected = vjfs_client_fd >= 0). A reconnect, or a second short connection that sends a header and closes, drops
   that to 0 for a moment; the VJ.Tools Library reconnected about every 4 s on 2026-10-30. The link counts as live
   only once it has stayed up LINK_SETTLE_MS, and as gone only once it has stayed down LINK_HOLD_MS. The hold is
   shorter than the receiver's 2.5 s picture grace (VJFS_OVERLAY_GRACE_MS, frame_is_fresh), which keeps the last VJ
   frame on screen through the gap, so a real disconnect hands back to MODERN or CLASSIC before that picture would
   give way to the bare stock screen. Header-less probes never reach it: the receiver closes them unaccepted. */
#define LINK_SETTLE_MS 250u
#define LINK_HOLD_MS 2000u
struct link_hold { int live, raw; uint32_t since; };
static struct link_hold link_hold;
static uint32_t (*link_clock)(void)=xz_game_milliseconds;
static int link_hold_step(struct link_hold *h,int raw,uint32_t now){
    raw=!!raw;
    if(raw!=h->raw||!h->since){h->raw=raw;h->since=now?now:1;}
    uint32_t held=now-h->since;
    if(!h->live&&raw&&held>=LINK_SETTLE_MS)h->live=1;
    else if(h->live&&!raw&&held>=LINK_HOLD_MS)h->live=0;
    return h->live;
}
static struct xz_stem_pads pads;
static struct xz_stem_pads extra_pads; /* DECK 3/4: who holds which pad; the mutes are the engine's */
static uint32_t extra_pads_epoch;
/* USB STEMS on or off, all four decks. */
static void stems_set_enabled(int on){
    xz_audio_set_enabled(on);
    if(xz_extra_stems_set_enabled)xz_extra_stems_set_enabled(on);
}
/* A mute, level or BYPASS of DECK 3 (deck 2) or DECK 4 (deck 3); 1 when the deck is one of them. A refusal (the track
   just changed, or has no stems) does nothing, as on decks 1 and 2. */
static int extra_stem_control(int deck,int kind,int stem,float value){
    if(deck<2||deck>3)return 0;
    struct xz_extra_stem_controls c;
    if(!xz_extra_stems_controls||!xz_extra_stems_controls(deck-2,&c)||!c.on_track)return 1;
    if(kind==XZ_UI_MUTE&&stem>=0&&stem<4)(void)xz_extra_stems_set_mute(deck-2,c.generation,(unsigned)stem,!((c.muted>>stem)&1u));
    else if(kind==XZ_UI_LEVEL&&stem>=0&&stem<4)(void)xz_extra_stems_set_level(deck-2,c.generation,(unsigned)stem,value);
    else if(kind==XZ_UI_BYPASS)(void)xz_extra_stems_set_bypass(deck-2,c.generation,value!=0);
    return 1;
}
static struct xz_jump_state jump_state;
static int deck_page[2] = {-1,-1}; /* stock's pad page per deck: atomic (the LED hook's thread stores it) */
/* Who holds ui_mutex for long, and what the stem pads showed meanwhile (wavejump, 2026-11-28). Counters since start
   and two rings of CLOCK_MONOTONIC microseconds (low 32 bits), read by tools through /proc/<pid>/mem; nothing reads
   them here. pad_*: xz_ui_runtime_pad_color found the lock busy (cached: it gave its last answer again; stock: no
   answer for that page yet, stock's colour showed), ring stamps with bit 0 set = stock. refresh_*: UI refreshes
   (owner tick or the presenter's fallback in render_mods_frame_mode), those over XZ_UI_SLOW_REFRESH_US, the
   longest; slow ring: end stamp, duration, where (1 owner tick, 2 presenter). */
#define XZ_UI_LOCK_RING 32u
#define XZ_UI_SLOW_REFRESH_US 4000u
struct xz_ui_lock_proof {
    uint32_t version,size;
    uint32_t pad_calls,pad_busy_cached,pad_busy_stock,pad_ring_head;
    uint32_t refresh_owner,refresh_frame,refresh_slow,refresh_max_us,slow_ring_head;
    uint32_t pad_ring[XZ_UI_LOCK_RING];
    uint32_t slow_at[XZ_UI_LOCK_RING],slow_us[XZ_UI_LOCK_RING],slow_where[XZ_UI_LOCK_RING];
};
__attribute__((visibility("default"),used)) struct xz_ui_lock_proof xz_mods_ui_lock_proof_v1={.version=1,.size=sizeof(struct xz_ui_lock_proof)};
static uint32_t ui_lock_mono_us(void) {
    struct timespec t;
    if (xz_clock_gettime_compat(CLOCK_MONOTONIC, &t)) return 0; /* no librt: the raw clock, as clock_compat.h */
    return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u);
}
static unsigned sync_down, sync_owned;
static unsigned master_tempo_down, master_tempo_owned;
/* Wakes the settings writer (normal priority). Interface actions and the stock list-text hook (RR 24) signal it:
   never a condition variable, see xz_wake.h. */
static struct xz_wake settings_changed;
static pthread_t settings_thread;
static int settings_running, settings_pending, settings_readonly, settings_created;
static struct xz_usb_profile settings_profile,settings_owner;
static int saved_network_dhcp=1;
static int settings_owner_valid,settings_target_empty;
static int settings_slot = -1;
static uint64_t settings_revision,settings_save_revision;
static struct { struct xz_usb_profile profile; struct xz_settings values; uint64_t revision,ui_revision; int usb_writable,slot; } settings_request;
static void profile_apply_locked(const struct xz_settings *saved,const char *origin);
static int settings_owner_matches_locked(void);
static void refresh_local(void);
static void classic_cost_master(int have_master);
static int key_master_shown_locked(struct xz_master_observation *authority,const struct xz_deck_key views[4],
                                   struct xz_deck_key *master);
static int requested_stems;
static int native_focus=-1;
static uint32_t followed_generation;
static int inline_gesture_layout=XZ_STEM_LAYOUT_BELOW;
static int inline_redraw_pending;
static int inline_requested, inline_contact, inline_contact_deck, inline_wave_contact, inline_wave_deck, inline_cancelled;
/* A contact that began on the four-deck surface keeps the lane order and lane it began on. One that began
   on the open DECK 3/4 detail panel (ui/extra_detail.h) keeps the panel control and deck it began on; one
   that began on a DECK 3/4 lane is a tap that opens, switches or closes the panel while it keeps to that lane. */
static int four_contact, four_contact_order, four_contact_deck;
static int four_panel_hit=-1, four_panel_deck=-1, four_tap, four_seek_column=-1, four_seek_noticed;
static struct { int active,deck,kind,cancelled,native_down,last_x,last_y,layout; } mixer_contact;
static uint32_t displayed_generation[2], reported_generation[2];
static unsigned char overview[2][192];
struct prepared_proof_deck { uint32_t state,rate,frames,mixed,missed; int32_t lag; float correlation; };
struct prepared_proof { uint32_t version,sequence; struct prepared_proof_deck deck[2]; };
__attribute__((visibility("default"))) struct prepared_proof xz_prepared_proof_v1={1,0,{{0}}};
static char settings_usb[1024];
static char settings_message[96];
static uint32_t settings_flash_at; /* nonzero: when the last save result was reported */
static uint32_t settings_profile_applies, stem_layout_actions, stem_layout_revision;
static const char *stem_layout_origin="boot";

static int stem_json_string(char *out,size_t capacity,const char *text){
    size_t n=0;static const char hex[]="0123456789abcdef";
    if(capacity<3)return 0;out[n++]='"';
    for(const unsigned char *p=(const unsigned char *)text;*p;p++){
        if(n+7>=capacity)return 0;
        if(*p=='"'||*p=='\\'){out[n++]='\\';out[n++]=(char)*p;}
        else if(*p<32){out[n++]='\\';out[n++]='u';out[n++]='0';out[n++]='0';out[n++]=hex[*p>>4];out[n++]=hex[*p&15];}
        else out[n++]=(char)*p;
    }
    out[n++]='"';out[n]=0;return 1;
}
/* The screen observer can inspect readiness without a shell or any control action. */
extern size_t xz_shell_browser_status_json_v1(char *,size_t) __attribute__((weak));
static void tracklist_apply_locked(int on);
static void appearance_changed(void);
static void shell_follow_interface_locked(void);
/* Private bench (bench_adapter.h op 13): a NETWORK page option as its row sets it, not saved to the profile.
   3 is RECORDING TRACKLIST (MODS > PLAY), the same way; out[0] then reports it.
   4 is INTERFACE (0 CLASSIC, 1 MODERN), unsaved; out[0] reports MODERN (controls and native both use it). */
int xz_ui_runtime_bench_link_option(int which,int value,int out[2]){
    pthread_mutex_lock(&ui_mutex);
    if(which==0){
        model.pro_dj_link_decks=value!=0;
        if(xz_djlink_runtime_set_enabled)xz_djlink_runtime_set_enabled(model.pro_dj_link_decks);
    }else if(which==1){
        model.ableton_link=value!=0?XZ_ABLETON_LINK_SEND:XZ_ABLETON_LINK_OFF;
        if(xz_link_runtime_set_enabled)xz_link_runtime_set_enabled(model.ableton_link);
    }else if(which==3){
        tracklist_apply_locked(value!=0);
    }else if(which==4){
        /* Test only: MODERN (1) or CLASSIC (0) as the SCREEN page sets it, unsaved. */
        model.ui_interface=value?XZ_UI_INTERFACE_MODERN:XZ_UI_INTERFACE_CLASSIC;
        appearance_changed();
        shell_follow_interface_locked();
    }
    out[0]=which==3?!!(model.enabled&XZ_UI_TRACKLIST):which==4?model.ui_interface==XZ_UI_INTERFACE_MODERN:model.pro_dj_link_decks;out[1]=model.ableton_link;
    pthread_mutex_unlock(&ui_mutex);
    return 0;
}
/* The build's label for the status reply and the log: build.py --diary-version, "0.6.1+r90" shown as "0.6.1 r90"
   (test builds carry the shared r-number after the "+"; a release has none). */
#ifndef XZ_DIARY_VERSION
#define XZ_DIARY_VERSION "unknown"
#endif
const char *xz_ui_runtime_build_label(void){
    static char label[48];
    if(!label[0]){
        snprintf(label,sizeof label,"%s",XZ_DIARY_VERSION);
        for(char *c=label;*c;c++)if(*c=='+'||*c=='"'||*c=='\\')*c=' ';
    }
    return label;
}
__attribute__((visibility("default"))) size_t xz_mods_stem_status_json_v1(char *out,size_t capacity){
    struct xz_audio_status state[2]={{0}};int available,on,layout,metrics,slot,owner_usb,owner_matches,target_empty;
    char boot_json[128];const char *boot=getenv("XZ_MODS_BOOT_RUNTIME");
    if(!boot||strlen(boot)>60||!stem_json_string(boot_json,sizeof(boot_json),boot))strcpy(boot_json,"null");
    uint32_t revision,profiles,actions;const char *origin;
    char input_json[256];
    if(!out||capacity<128||pthread_mutex_trylock(&ui_mutex))return 0;
    available=audio_available;on=!!(model.enabled&XZ_UI_STEM);
    layout=model.stems_overlay;metrics=model.metrics_enabled;slot=settings_profile.root[0]?settings_slot:-1;
    owner_usb=!settings_owner_valid?0:!strncmp(settings_owner.root,"/media/usb1/",12)?1:!strncmp(settings_owner.root,"/media/usb2/",12)?2:0;
    owner_matches=settings_owner_matches_locked();target_empty=settings_target_empty;
    revision=stem_layout_revision;profiles=settings_profile_applies;actions=stem_layout_actions;origin=stem_layout_origin;
    snprintf(input_json,sizeof input_json,"{\"page\":%d,\"down\":%d,\"capture\":%d,\"visible\":%d,\"opening\":%d,\"panel_contact\":%d,\"raw_down\":%d,\"network_step\":%d}",ui.page,ui.down,ui.capture,touch.visible,touch.opening_contact,panel_contact,play_key_raw_down,(int)ui.network.step);

    pthread_mutex_unlock(&ui_mutex);
    if(available)for(int i=0;i<2;i++)if(xz_audio_get_status(i,&state[i]))return 0;
    char browser[1600];size_t browser_size=xz_shell_browser_status_json_v1?xz_shell_browser_status_json_v1(browser,sizeof browser):0;
    if(!browser_size)strcpy(browser,"{\"available\":false}");
    int n=snprintf(out,capacity,"{\"version\":1,\"build\":\"%s\",\"runtime_pid\":%ld,\"boot_runtime\":%s,\"ovpgz004\":true,\"engine\":%s,\"enabled\":%s,\"layout\":%d,\"layout_revision\":%u,\"layout_origin\":\"%s\",\"layout_control_count\":%u,\"profile_apply_count\":%u,\"profile_usb\":%d,\"profile_owner_usb\":%d,\"profile_owner_matches_target\":%s,\"profile_target_empty\":%s,\"metrics_enabled\":%s,\"input\":%s,\"browser\":%s,\"decks\":[",xz_ui_runtime_build_label(),(long)getpid(),boot_json,available?"true":"false",on?"true":"false",layout,revision,origin,actions,profiles,slot<0?0:slot+1,owner_usb,owner_matches?"true":"false",target_empty?"true":"false",metrics?"true":"false",input_json,browser);
    if(n<0||(size_t)n>=capacity)return 0;size_t used=(size_t)n;
    for(int i=0;i<2;i++){
        char path[sizeof(state[i].path)*6+3],error[sizeof(state[i].error)*6+3],format[sizeof(state[i].format_name)*6+3];
        if(!stem_json_string(path,sizeof(path),state[i].path)||!stem_json_string(error,sizeof(error),state[i].error)||
           !stem_json_string(format,sizeof(format),state[i].format_name))return 0;
        n=snprintf(out+used,capacity-used,"%s{\"deck\":%d,\"state\":%d,\"status\":\"%s\",\"prepared\":%s,\"generation\":%u,\"reader_rate\":%u,\"mixed_blocks\":%u,\"skipped_blocks\":%u,\"moved_blocks\":%u,\"cue_blocks\":%u,\"miss_blocks\":%u,\"unproven_blocks\":%u,\"identity_blocks\":%u,\"stream_miss_blocks\":%u,\"alignment_frames\":%d,\"alignment_correlation\":%.6f,\"path\":%s,\"error\":%s,\"format\":%s,\"flat\":[%u,%u,%u],\"store\":{\"held\":%u,\"grant\":%u,\"need\":%u,\"class\":%u,\"lead_ms\":%u,\"behind_ms\":%u},\"stems_ram\":%llu,\"wait_ram\":%s,\"align\":[%d,%d,%d],\"diag\":[%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d]}",
            i?",":"",i+1,state[i].state,xz_audio_state_name(state[i].state),state[i].prepared?"true":"false",state[i].generation,
            state[i].reader_rate,state[i].mixed_blocks,state[i].skipped_blocks,state[i].moved_blocks,state[i].cue_blocks,
            state[i].miss_blocks,state[i].unproven_blocks,state[i].identity_blocks,state[i].stream_miss_blocks,state[i].alignment_frames,(double)state[i].alignment_correlation,path,error,format,
            state[i].flat_built,state[i].flat_chunks,state[i].flat_ms,state[i].store_held,state[i].store_grant,state[i].store_need,
            state[i].store_class,state[i].store_lead_ms,state[i].store_behind_ms,(unsigned long long)state[i].retained_stems_bytes,
            state[i].stems_wait_ram?"true":"false",state[i].aligned_from,(int)state[i].aligned_milli,(int)state[i].checked_milli,
            (int)state[i].stem_diag[0],(int)state[i].stem_diag[1],(int)state[i].stem_diag[2],(int)state[i].stem_diag[3],(int)state[i].stem_diag[4],
            (int)state[i].stem_diag[5],(int)state[i].stem_diag[6],(int)state[i].stem_diag[7],(int)state[i].stem_diag[8],(int)state[i].stem_diag[9],
            (int)state[i].stem_diag[10],(int)state[i].stem_diag[11]);
        if(n<0||(size_t)n>=capacity-used)return 0;used+=(size_t)n;
    }
    if(used+2>capacity)return 0;out[used++]=']';out[used]=0;
    /* The MASTER REC recorder and the recording tracklist (recorder_state.h, tracklist_runtime.h): counters and
       state only, no track text. null when this runtime has neither. */
    {
        /* "live": live stems (live_stems.h): the helper, the provider and each deck's session. */
        /* "software": the prepared stems of decks 3 and 4 (extra_stems.h). */
        static const char *const names[4]={",\"recorder\":",",\"tracklist\":",",\"live\":",",\"software\":"};
        size_t (*const parts[4])(char *,size_t)={xz_recorder_status_json,xz_tracklist_status_json,xz_live_stems_status_json,xz_extra_stems_status_json};
        for(int i=0;i<4;i++){
            size_t head=strlen(names[i]);
            if(used+head+5>capacity)return 0;
            memcpy(out+used,names[i],head);used+=head;
            size_t part=parts[i]?parts[i](out+used,capacity-used):0;
            if(!part){if(used+5>capacity)return 0;memcpy(out+used,"null",5);part=4;}
            used+=part;
        }
    }
    if(used+2>capacity)return 0;out[used++]='}';out[used]=0;return used;
}

static enum xz_ui_usb_reason usb_stem_reason(const struct xz_audio_status *state){
    if(!audio_available)return XZ_UI_USB_WHY_ENGINE;
    if(!(model.enabled&XZ_UI_STEM))return XZ_UI_USB_WHY_OFF;
    switch(state->state){
    case XZ_AUDIO_STOPPED:case XZ_AUDIO_WAITING_TRACK:return XZ_UI_USB_WHY_NO_TRACK;
    case XZ_AUDIO_LOADING_TRACK:case XZ_AUDIO_DECODING:case XZ_AUDIO_PREPARED_BUFFERING:
    case XZ_AUDIO_DISABLED:return XZ_UI_USB_WHY_LOADING;
    case XZ_AUDIO_PREPARED_ALIGNING:return XZ_UI_USB_WHY_ALIGNING;
    case XZ_AUDIO_EXPERIMENTAL_READY:return XZ_UI_USB_WHY_NONE;
    case XZ_AUDIO_CACHE_MISSING:return XZ_UI_USB_WHY_NOT_PREPARED;
    default:return XZ_UI_USB_WHY_ERROR;
    }
}

/* MODERN's stem row while a deck has no stem buttons (enum xz_shell_stem_state). The look for a track's stems takes
   from a second to tens of seconds: until it has an answer the row says so, never that there are none. */
static unsigned char shell_stem_state(const struct xz_audio_status *state){
    if(!audio_available||!(model.enabled&XZ_UI_STEM))return XZ_SHELL_STEMS_NONE;
    switch(state->state){
    case XZ_AUDIO_LOADING_TRACK:case XZ_AUDIO_DECODING:case XZ_AUDIO_PREPARED_ALIGNING:case XZ_AUDIO_PREPARED_BUFFERING:
        return XZ_SHELL_STEMS_LOADING;
    case XZ_AUDIO_PREPARED_ERROR:case XZ_AUDIO_DECODE_FAILED:case XZ_AUDIO_ALIGNMENT_BLOCKED:
    case XZ_AUDIO_CACHE_CHOICE_INVALID:case XZ_AUDIO_CACHE_AMBIGUOUS:return XZ_SHELL_STEMS_FAILED;
    default:return XZ_SHELL_STEMS_NONE;
    }
}

/* XZ SDK HOST BINDING V1. The manager worker owns files, hashing and processes.
   Render and touch copy its snapshot with a trylock read and never wait on it.
   Host-only runtime fixtures link no manager: these weak references stay unset
   and the panel reports the manager as absent. The device build links mods/sdk. */
#pragma weak xz_sdk_host_start
#pragma weak xz_sdk_host_stop
#pragma weak xz_sdk_host_read
#pragma weak xz_sdk_host_submit
#pragma weak xz_sdk_host_foreground
static int sdk_started;
static struct xz_sdk_ui_session sdk_session;
static struct xz_sdk_snapshot sdk_read;
static char sdk_usb_root[XZ_SDK_PATH];

static int (*stock_uikey_link)(void *);
/* UiKey handlers get their arguments in r0-r3; forwarding all four keeps the stock call exact. */
static int (*stock_uikey_rekordbox)(void *,void *,void *,void *);
static int uikey_rekordbox_hook(void *,void *,void *,void *);
/* Stock's USB 1 and USB 2 key handlers (rbp 1.26 UiKey_Usb1 0xe09dc, UiKey_Usb2 0xe0968). Not hooked: called
   only after their first 20 bytes match that firmware (xz_ui_runtime_stock_source_key). */
static int (*stock_uikey_usb[2])(void *);
static void *key_player(int deck);
_Static_assert((int)XZ_UI_RB_MODS==(int)XZ_REKORDBOX_MODS&&(int)XZ_UI_RB_STOCK==(int)XZ_REKORDBOX_STOCK&&(int)XZ_UI_RB_INTERFACE==(int)XZ_REKORDBOX_INTERFACE&&
    (int)XZ_UI_RB_VJ_SCREEN==(int)XZ_REKORDBOX_VJ_SCREEN&&(int)XZ_UI_RB_STEMS==(int)XZ_REKORDBOX_STEMS&&(int)XZ_UI_RB_NOTHING==(int)XZ_REKORDBOX_NOTHING&&
    (int)XZ_UI_RB_DECK_VIEW==(int)XZ_REKORDBOX_DECK_VIEW&&(int)XZ_UI_RB_MODS_OFF==(int)XZ_REKORDBOX_MODS_OFF&&(int)XZ_UI_RB_CHOICES==(int)XZ_REKORDBOX_ACTIONS,"one REKORDBOX action numbering");
_Static_assert((int)XZ_LAYOUT_TWO==(int)XZ_DECK_VIEW_TWO&&(int)XZ_LAYOUT_FOUR==(int)XZ_DECK_VIEW_FOUR&&(int)XZ_LAYOUT_MIXER==(int)XZ_DECK_VIEW_MIXER&&
    (int)XZ_LAYOUT_COUNT==(int)XZ_DECK_VIEW_COUNT,"one DECK VIEW numbering");
_Static_assert((int)XZ_UI_ROUTE_NO_ENGINE==(int)XZ_EXTRA_ROUTE_NO_ENGINE&&(int)XZ_UI_ROUTE_NOT_DETECTED==(int)XZ_EXTRA_ROUTE_NOT_DETECTED&&
    (int)XZ_UI_ROUTE_SCANNING==(int)XZ_EXTRA_ROUTE_SCANNING&&(int)XZ_UI_ROUTE_STARTING==(int)XZ_EXTRA_ROUTE_STARTING&&
    (int)XZ_UI_ROUTE_WAITING_NATIVE_STOP==(int)XZ_EXTRA_ROUTE_WAITING_NATIVE_STOP&&(int)XZ_UI_ROUTE_READY==(int)XZ_EXTRA_ROUTE_READY&&
    (int)XZ_UI_ROUTE_FAILED==(int)XZ_EXTRA_ROUTE_FAILED&&(int)XZ_UI_ROUTE_LOST==(int)XZ_EXTRA_ROUTE_LOST&&
    (int)XZ_UI_ROUTE_PART_NONE==(int)XZ_EXTRA_ROUTE_PART_NONE&&(int)XZ_UI_ROUTE_PART_PORT==(int)XZ_EXTRA_ROUTE_PART_PORT&&
    (int)XZ_UI_ROUTE_PART_CABLE==(int)XZ_EXTRA_ROUTE_PART_CABLE&&(int)XZ_UI_ROUTE_PART_SOCKET==(int)XZ_EXTRA_ROUTE_PART_SOCKET&&
    (int)XZ_UI_ROUTE_PART_SELECTOR==(int)XZ_EXTRA_ROUTE_PART_SELECTOR&&
    sizeof(((struct xz_ui_model *)0)->route.reason)==sizeof(((struct xz_extra_route_status *)0)->reason),
    "model.route mirrors struct xz_extra_route_status");

static void arcade_contact_update_locked(unsigned channel,uint16_t key,unsigned op,int consumed){
 if(!key||channel<1||channel>2||(op!=0&&op!=2&&op!=3))return;
 uint16_t *contacts=arcade_contacts[channel-1];int empty=-1;
 for(int i=0;i<64;i++){
  if(contacts[i]==key){if(op==2||op==3){contacts[i]=0;if(arcade_contact_count)arcade_contact_count--;}return;}
  if(!contacts[i]&&empty<0)empty=i;
 }
 if(op==0&&consumed&&empty>=0){contacts[empty]=key;arcade_contact_count++;}
}
static void arcade_input_publish_locked(void){
 __atomic_store_n(&arcade_input_pending,arcade_present||xz_wave_rider_present()||xz_rhythm_lab_present()||arcade_contact_count,__ATOMIC_RELEASE);
}
int xz_ui_runtime_arcade_input_pending(void){return __atomic_load_n(&started,__ATOMIC_ACQUIRE)&&__atomic_load_n(&arcade_input_pending,__ATOMIC_ACQUIRE);}
static int shell_key_setup_active;
static void shell_return_arm_locked(void);
static void rhythm_lab_to_dj(void) {
    xz_rhythm_lab_close();arcade_input_publish_locked();xz_native_touch_visible(&touch,0);
    model.fb_takeover=lab_previous_takeover;
    __atomic_store_n(&fb_takeover_active,model.fb_takeover,__ATOMIC_RELEASE);xz_ui_navigate(&ui,XZ_UI_GAMES);
    shell_return_arm_locked();
    __atomic_store_n(&visible,0,__ATOMIC_RELEASE);
}
static void wave_rider_to_dj(void) {
    xz_wave_rider_close();arcade_input_publish_locked();
    xz_native_touch_visible(&touch,0);
    model.fb_takeover=wave_rider_previous_takeover;
    __atomic_store_n(&fb_takeover_active,model.fb_takeover,__ATOMIC_RELEASE);
    xz_ui_navigate(&ui,XZ_UI_GAMES);
    shell_return_arm_locked();
    __atomic_store_n(&visible,0,__ATOMIC_RELEASE);
}
static void arcade_to_dj(void) {
    arcade_present=0;arcade.leave=0;arcade_opening_touch=0;arcade.touch_down=0;arcade_input_publish_locked();
    xz_native_touch_visible(&touch,0);
    model.fb_takeover=arcade_previous_takeover;
    __atomic_store_n(&fb_takeover_active,model.fb_takeover,__ATOMIC_RELEASE);
    xz_ui_navigate(&ui,XZ_UI_EXTRAS);
    shell_return_arm_locked();
    __atomic_store_n(&visible,0,__ATOMIC_RELEASE);
}
/* Entering the paused screen, or DJ VIEW pressed on it, returns to the deck. */
static int arcade_leaving(int was_music){
    return arcade_present&&(arcade.leave||(!was_music&&arcade.phase==XZ_ARCADE_MUSIC));
}
static int arcade_read_memory(void *unused,uint32_t address,void *out,size_t n){
    (void)unused;return xz_read_memory(address,out,n);
}
static void arcade_clock_tick(uint32_t now){
    if((uint32_t)(now-arcade_clock_poll)<30)return;
    arcade_clock_poll=now;
    if(!arcade_native_clock_checked){arcade_native_clock_ready=xz_arcade_native_clock_valid(arcade_read_memory,NULL);arcade_native_clock_checked=1;}
    if(arcade.clock_deck==3)return;
    if(arcade.clock_deck<3&&arcade_native_clock_ready){
        struct xz_arcade_track_clock sample[2];
        int valid[2]={xz_arcade_native_clock_read(arcade_read_memory,NULL,0,&sample[0]),xz_arcade_native_clock_read(arcade_read_memory,NULL,1,&sample[1])};
        unsigned deck=arcade.clock_deck<2?arcade.clock_deck:arcade.clock_selected;
        if(arcade.clock_deck==2){
            if(valid[1-deck]&&sample[1-deck].playing&&(!valid[deck]||!sample[deck].playing))deck=1-deck;
            else if(!valid[deck]&&valid[1-deck])deck=1-deck;
        }
        if(valid[deck]){xz_arcade_music(&arcade,sample[deck].bpm,sample[deck].bar_phase,sample[deck].playing,sample[deck].track,deck,now);return;}
    }
    if(arcade.clock_deck<3){
        struct xz_arcade_beat packet[2];int valid[2];
        for(unsigned i=0;i<2;i++)valid[i]=xz_arcade_clock_read(i,&packet[i])&&(uint32_t)(now-packet[i].at)<1800;
        unsigned deck=arcade.clock_deck<2?arcade.clock_deck:arcade.clock_selected;
        if(arcade.clock_deck==2&&!valid[deck]&&valid[1-deck])deck=1-deck;
        if(valid[deck]){
            if(packet[deck].sequence!=arcade_clock_sequence[deck]){
                arcade_clock_sequence[deck]=packet[deck].sequence;arcade.clock_selected=deck;
                xz_arcade_sync(&arcade,packet[deck].bpm,packet[deck].bar,packet[deck].at);
            }
            return;
        }
    }
    if(arcade.clock_deck==4||(arcade.clock_deck==2&&!arcade.music_known)){
        float bpm;unsigned tap_mode;
        if(xz_arcade_mixer_clock_read(arcade_read_memory,NULL,&bpm,&tap_mode)){
            (void)tap_mode;xz_arcade_tempo(&arcade,bpm,now);return;
        }
    }
    if(arcade.music_known&&(uint32_t)(now-arcade.music_at)>300)xz_arcade_music_missing(&arcade);
}
static void arcade_tick(void) {
    enum xz_arcade_phase previous=arcade.phase;
    uint32_t now=xz_game_milliseconds();
    arcade_clock_tick(now);
    xz_arcade_step(&arcade,now);
    if(previous!=XZ_ARCADE_MUSIC&&arcade.phase==XZ_ARCADE_MUSIC)arcade_to_dj();
}
int xz_ui_runtime_arcade_key(void *self,const void *input) {
    if(!__atomic_load_n(&started,__ATOMIC_ACQUIRE)||!self||!input)return 0;
    uint16_t key;memcpy(&key,(const unsigned char *)input+8,2);
    if(key==0x4101||(key>=0x4103&&key<=0x4113))return 0;
    if((key==0x4305||key==0x4306)&&!xz_ui_runtime_arcade_input_pending())return 0;
    unsigned channel=((const unsigned char *)self)[0x26];
    if(channel<1||channel>2)return 0;
    pthread_mutex_lock(&ui_mutex);
    int was_music=arcade.phase==XZ_ARCADE_MUSIC;
    if(xz_rhythm_lab_input((int)channel-1,input,xz_game_milliseconds())) {
        if(xz_rhythm_lab_leave_requested())rhythm_lab_to_dj();
        arcade_contact_update_locked(channel,key,((const unsigned char *)input)[11]&15u,1);arcade_input_publish_locked();
        pthread_mutex_unlock(&ui_mutex);return 1;
    }
    if(xz_wave_rider_input((int)channel-1,input,xz_game_milliseconds())) {
        if(xz_wave_rider_leave_requested())wave_rider_to_dj();
        arcade_contact_update_locked(channel,key,((const unsigned char *)input)[11]&15u,1);arcade_input_publish_locked();
        pthread_mutex_unlock(&ui_mutex);return 1;
    }
    int consumed=xz_arcade_input_event(&arcade_input,&arcade,arcade_present,(int)channel-1,input,xz_game_milliseconds());
    if(consumed)xz_arcade_proof_v1.inputs++;
    arcade_contact_update_locked(channel,key,((const unsigned char *)input)[11]&15u,consumed);
    if(arcade_leaving(was_music))arcade_to_dj();
    arcade_input_publish_locked();
    pthread_mutex_unlock(&ui_mutex);return consumed;
}

static int uikey_link_hook(void *arg0) {
    if(!xz_mods_is_off())xz_ui_runtime_on_source_key(0);
    return stock_uikey_link ? stock_uikey_link(arg0) : 0;
}

/* UiKey_Usb1 / UiKey_Usb2 as firmware 1.26 has them: push {r3,r4,r5,lr}; mov r5,r0; bl Ui_Cautoin_KeyDispOff;
   mov r0,#3 (USB 1) or #2 (USB 2); bl ChangeBrowseDevice. The rest is UiKey_Link's shape (clear the 74 key states,
   write the entry's state unless its flags are 1). */
static void stock_uikey_usb_resolve(void) {
    static const unsigned char want[2][20] = {
        {0x38,0x40,0x2d,0xe9,0x00,0x50,0xa0,0xe1,0x27,0x06,0x00,0xeb,0x03,0x00,0xa0,0xe3,0xb3,0xad,0xff,0xeb},
        {0x38,0x40,0x2d,0xe9,0x00,0x50,0xa0,0xe1,0x44,0x06,0x00,0xeb,0x02,0x00,0xa0,0xe3,0xd0,0xad,0xff,0xeb}};
    static const uint32_t at[2] = {0xe09dcu, 0xe0968u};
    for (int i = 0; i < 2; i++) {
        unsigned char actual[20];
        if (!xz_read_memory(at[i], actual, sizeof actual) && !memcmp(actual, want[i], sizeof actual))
            stock_uikey_usb[i] = (int (*)(void *))(uintptr_t)at[i];
        else xz_log(i ? "Source key USB 2 handler unavailable: firmware guard rejected" : "Source key USB 1 handler unavailable: firmware guard rejected");
    }
}

/* which: 0 LINK, 1 REKORDBOX, 2 USB 1, 3 USB 2 (shell_runtime.h xz_shell_runtime_take_stock_key). */
int xz_ui_runtime_stock_source_key(int which, int run) {
    if (which < 0 || which > 3) return run ? -1 : 0;
    if (!run) return which == 1 ? stock_uikey_rekordbox != NULL : which == 0 ? stock_uikey_link != NULL : stock_uikey_usb[which - 2] != NULL;
    /* Every handler reads only the entry's flags word and may clear its state (rbp 1.26: UiKey_rekordbox
       0xe0a50, UiKey_Link 0xdf994, UiKey_Usb1 0xe09dc, UiKey_Usb2 0xe0968); r1-r3 are unused. */
    static const uint32_t handler[4] = {0xdf994u, 0xe0a50u, 0xe09dcu, 0xe0968u};
    uint32_t entry[4] = {1, 0, 2, handler[which]};
    if (which == 1) { if (!stock_uikey_rekordbox) return -1; stock_uikey_rekordbox(entry, NULL, NULL, NULL); }
    else if (which == 0) { if (!stock_uikey_link) return -1; stock_uikey_link(entry); }
    else { if (!stock_uikey_usb[which - 2]) return -1; stock_uikey_usb[which - 2](entry); }
    return 0;
}

/* MODERN display preferences stay under ui_mutex, with the other saved values. */
static int modern_browse_columns;
static struct { int modern_wave_color, wave_position, key_display, wave_zoom, usb_colors, hidden_parts; }
    modern_display = {2,0,0,3,0,0};
/* RECORDING TRACKLIST lives in model.enabled (XZ_UI_TRACKLIST, an ENABLE row). Sets the bit and the feature. */
static void tracklist_apply_locked(int on) {
    if (on) model.enabled |= XZ_UI_TRACKLIST; else model.enabled &= ~(uint32_t)XZ_UI_TRACKLIST;
    if (xz_tracklist_set_enabled) xz_tracklist_set_enabled(!!on);
}
/* LIVE STEMS (experimental) lives in model.enabled too (XZ_UI_LIVE_STEMS, an ENABLE row on STEMS). Starting the
   service creates one thread; stopping only tells it to leave (live_stems.h), so the UI never waits here. */
static void live_stems_apply_locked(int on) {
    if (on) model.enabled |= XZ_UI_LIVE_STEMS; else model.enabled &= ~(uint32_t)XZ_UI_LIVE_STEMS;
    if (xz_live_stems_set_enabled) (void)xz_live_stems_set_enabled(!!on);
}
/* Boot, before any remembered settings: LIVE STEMS is on by default (settings.h XZ_LIVE_STEMS_*). Only the bit, so a
   remembered OFF never starts the service first; the service follows the bit once the restores are done. */
static void live_stems_default_locked(void) {
    struct xz_settings defaults; xz_settings_default(&defaults);
    if (xz_live_stems_setting_on(defaults.live_stems)) model.enabled |= XZ_UI_LIVE_STEMS;
    else model.enabled &= ~(uint32_t)XZ_UI_LIVE_STEMS;
}
static struct xz_settings settings_snapshot(void) {
    return (struct xz_settings){.recording_tracklist=!!(model.enabled & XZ_UI_TRACKLIST),.live_stems=model.enabled & XZ_UI_LIVE_STEMS ? XZ_LIVE_STEMS_ON : XZ_LIVE_STEMS_OFF,.ableton_link=model.ableton_link,.pro_dj_link_decks=model.pro_dj_link_decks,.network_dhcp=saved_network_dhcp,.stems=requested_stems,
        .gate=!!(model.enabled & XZ_UI_GATE), .smart=!!(model.enabled & XZ_UI_SMART), .theme=model.theme,
        .ui_interface=model.ui_interface, .classic_theme=model.classic_theme, .modern_theme=model.modern_theme,
        .stem_page=model.stem_page, .shift_pages=model.shift_pages, .pad_feedback=model.pad_feedback, .shift_keysync=model.shift_keysync,
        .fb_takeover=xz_sdk_ui_saved_takeover(&sdk_session,model.fb_takeover), .takeover_assign=model.takeover_assign, .stem_bank=model.stem_bank, .jump=model.jump,
        .stems_overlay=model.stems_overlay, .modern_stems=model.modern_stems, .wave_mode=model.wave_mode,
        .browse_columns={model.browse_columns[0],model.browse_columns[1],model.browse_columns[2]},
        .browse_key_prefix=model.browse_key_prefix, .browse_traffic=model.browse_traffic, .key_format=model.key_format,
        .stem_colors={model.stem_colors[0],model.stem_colors[1],model.stem_colors[2]},.stem_order=model.stem_order,.key_feedback=model.key_feedback,.ram_debug=model.ram_debug,
        .rekordbox_menu=model.rekordbox_assign[0]==XZ_REKORDBOX_MODS,.rekordbox_press=model.rekordbox_assign[0],.rekordbox_shift=model.rekordbox_assign[1],.metrics_enabled=model.metrics_enabled,
        .deck_view=model.deck_view,.deck_view_button=1,.browse_preview=model.browse_preview,
        .band_colors={model.band_colors[0],model.band_colors[1],model.band_colors[2]},
        .modern_wave_color=modern_display.modern_wave_color,.wave_position=modern_display.wave_position,
        .key_display=modern_display.key_display,.wave_zoom=modern_display.wave_zoom,
        .usb_colors=modern_display.usb_colors,.hidden_parts=modern_display.hidden_parts,.modern_browse_columns=modern_browse_columns,.controller_locale=(int)model.controller_locale};
}
/* Profile values that only the UI owns. The backend already rejects invalid profiles. */
static void browse_settings(const struct xz_settings *saved) {
    saved_network_dhcp=saved->network_dhcp;
    if(xz_net_runtime_set_dhcp)xz_net_runtime_set_dhcp(saved_network_dhcp);
    model.pro_dj_link_decks=!!saved->pro_dj_link_decks;
    if(xz_djlink_runtime_set_enabled)xz_djlink_runtime_set_enabled(model.pro_dj_link_decks);
    model.ableton_link=saved->ableton_link==XZ_ABLETON_LINK_SEND?XZ_ABLETON_LINK_SEND:XZ_ABLETON_LINK_OFF;
    if(xz_link_runtime_set_enabled)xz_link_runtime_set_enabled(model.ableton_link);
    if (xz_key_browser_columns_valid(saved->browse_columns))
        memcpy(model.browse_columns, saved->browse_columns, sizeof(model.browse_columns));
    model.browse_preview = !!saved->browse_preview;
    model.browse_key_prefix = !!saved->browse_key_prefix; model.browse_traffic = !!saved->browse_traffic;
    model.key_format = saved->key_format >= 0 && saved->key_format <= 2 ? saved->key_format : 0;
    model.metrics_enabled=!!saved->metrics_enabled;
    if(xz_metrics_enable)xz_metrics_enable(xz_mods_is_off()?0:model.metrics_enabled);
    model.ram_debug=!!saved->ram_debug;
    __atomic_store_n(&xz_mods_ram_debug_v1.enabled,xz_mods_is_off()?0:model.ram_debug,__ATOMIC_RELEASE);
    model.key_feedback = !!saved->key_feedback;
    __atomic_store_n(&xz_mods_key_feedback_proof_v1.enabled,model.key_feedback,__ATOMIC_RELEASE);
}
#pragma weak xz_layered_band_configure
#pragma weak xz_native_skin_band_colors
/* Stem layers use the saved pad colours: drums, harmonics, vocals. */
static void wave_configure(void) {
    uint32_t colors[3];
    for (int i = 0; i < 3; i++) colors[i] = xz_ui_model_stem_color(&model, i);
    xz_layered_wave_configure(xz_mods_is_off()?0:model.wave_mode, colors);
    for(int i=0;i<3;i++)colors[i]=xz_band_palette_color(model.band_colors[i],0);
    if(xz_layered_band_configure)xz_layered_band_configure(colors);
    if(xz_native_skin_band_colors)xz_native_skin_band_colors(colors);
}
/* The interface and classic theme decide the look; every renderer, the shell
   included, reads the derived model.theme. */
_Static_assert((int)XZ_UI_INTERFACE_CLASSIC==(int)XZ_INTERFACE_CLASSIC&&(int)XZ_UI_INTERFACE_MODERN==(int)XZ_INTERFACE_MODERN&&(int)XZ_UI_MODERN_THEMES==(int)XZ_MODERN_THEME_COUNT,"one interface numbering");
/* Interface choice owns drawing; the shared media/SYNC worker remains active in CLASSIC. */
static int shell_unavailable;
static void shell_follow_interface_locked(void) {
    int modern = !xz_mods_is_off() && model.ui_interface == XZ_UI_INTERFACE_MODERN;
    if (!started || !xz_shell_runtime_follow_interface) {
        shell_unavailable = modern ? 1 : 0;
        return;
    }
    int rc = xz_shell_runtime_follow_interface(modern);
    shell_unavailable = modern && rc != 0;
    if (rc) xz_log("FLAGSHIP shell unavailable; the restyled stock screen stays");
    else if (modern) shell_return_arm_locked();
}
/* In MODERN mode with the FLAGSHIP shell running, the Classic DirectFB skin pack (~35.3 MiB) is not
   needed: keep the native skin adapter on theme 0 so imagedata.dat is loaded lazily only if the user
   switches to a styled Classic theme (or if the FLAGSHIP shell is unavailable). */
static int native_skin_theme_locked(void) {
    if (xz_mods_is_off()) return 0;
    if (model.ui_interface == XZ_UI_INTERFACE_MODERN && !shell_unavailable) return 0;
    return model.theme;
}
/* The lock-free copy of "the interface is CLASSIC" that the stock-window yield reads (stock_dialog_up). Every
   write of model.ui_interface publishes it. Until 2026-10-29 only an INTERFACE or THEME press did, so a player
   that booted into MODERN kept the initial CLASSIC value: a live player window then took the screen and every
   key from MODERN whenever the shell was not drawing (at boot, after MODS closed), and the shell, asked only
   from the frame that had already yielded, never came back. */
static void interface_publish_locked(void) {
    int classic=xz_mods_is_off()||model.ui_interface==XZ_UI_INTERFACE_CLASSIC;
    if(classic)__atomic_store_n(&shell_returning,0,__ATOMIC_RELEASE);
    __atomic_store_n(&stock_counter_classic,classic,__ATOMIC_RELEASE);
}
static void appearance_changed(void) {
    interface_publish_locked();
    int look = xz_settings_look(model.ui_interface, model.classic_theme);
    if (look == model.theme) return;
    model.theme = look;
    shell_follow_interface_locked();
    if(!xz_mods_is_off())xz_native_skin_request(native_skin_theme_locked());
    wave_configure();
}
/* The XZ owns applied settings. Browsing nominates a USB without applying it;
   boot restore and explicit profile actions choose settings. A queued edit
   keeps its revision, proven owner and mount destination so a source switch
   cannot lose it or write another user's USB. The XZ remembers the latest edit independently. */
static void settings_claim_owner_locked(const struct xz_usb_profile *profile){
    settings_owner=*profile;settings_owner_valid=!!profile->root[0];
}
static int settings_owner_matches_locked(void){
    return settings_owner_valid&&settings_owner.mount_id==settings_profile.mount_id&&!strcmp(settings_owner.root,settings_profile.root);
}
static void settings_restore_usb_locked(const char *usb,int restored){
    struct xz_settings saved; unsigned present=0;
    int rc=xz_usb_profile_load(&settings_profile,usb,xz_settings_mount_id(usb),&saved,&present);
    if(rc!=-2 && settings_profile.root[0]) {
        snprintf(settings_usb,sizeof(settings_usb),"%s",settings_profile.root);
        if(!strncmp(usb,"/media/usb1/",12)) settings_slot=0;
        else if(!strncmp(usb,"/media/usb2/",12)) settings_slot=1;
        settings_target_empty=rc==1;
        struct xz_settings merged=settings_snapshot();
        if(!rc&&!xz_settings_overlay(&merged,&saved,present)){
            profile_apply_locked(&merged,"boot-usb");settings_claim_owner_locked(&settings_profile);
            model.settings_status="SETTINGS RESTORED FROM USB";
        }
        if(rc<0)model.settings_status="INVALID USB SETTINGS: KEPT CURRENT";
        else if(rc&&!restored)model.settings_status="USB SETTINGS READY";
    }
}
#pragma weak xz_extra_decks_set_performance_settings
#pragma weak xz_extra_decks_jump_snapshot
static void performance_publish_locked(void){
 if(xz_extra_decks_set_performance_settings){
  struct xz_performance_settings settings={.revision=settings_revision,.jump=model.jump,
   .gate=!!(model.enabled&XZ_UI_GATE),.smart=!!(model.enabled&XZ_UI_SMART)};
  xz_extra_decks_set_performance_settings(&settings);
 }
}
int xz_ui_runtime_jump_snapshot(int deck,struct xz_jump_snapshot *out){
 if(!out||(unsigned)deck>=4)return 0;
 if(deck>=2)return xz_extra_decks_jump_snapshot?xz_extra_decks_jump_snapshot(deck-2,out):0;
 pthread_mutex_lock(&ui_mutex);*out=xz_jump_snapshot(&model.jump,jump_state.page[deck]);
 pthread_mutex_unlock(&ui_mutex);return 1;
}
/* ---- DECK VIEW (saved), the pad page per deck, and decks 3/4's route ---- */
static unsigned layout_seen; /* the xz_deck_layout_revision the settings hold */
static void settings_queue(void);
/* The saved DECK VIEW setting. xz_deck_layout_get() returns view from here on, every frame, and settings_queue
   saves it. Every view change reaches it through deck_view_apply (play-screen picker and card, MODS, the button
   next to LINK, the retired wave order rows). ui_mutex held. */
static void deck_view_save_locked(int view){
    if((unsigned)view>=XZ_DECK_VIEW_COUNT)return;
    xz_deck_layout_set(view);layout_seen=xz_deck_layout_revision();
    model.deck_view=view;model.four_wave_mixer=view==XZ_DECK_VIEW_MIXER;
    settings_queue();
}
/* Any other xz_deck_layout_set is saved like a MODS change on the next refresh. */
static void deck_view_follow_locked(void){
    unsigned now=xz_deck_layout_revision();
    if(now==layout_seen)return;
    layout_seen=now;
    int view=xz_deck_layout_get();
    if(view==model.deck_view)return;
    model.deck_view=view;model.four_wave_mixer=view==XZ_DECK_VIEW_MIXER;settings_queue();
}
/* Decks 3 and 4's BEAT JUMP pad page: the software player's own, through the parity branch's snapshot (no
   ui_mutex for logical decks 2 and 3). -1 while their players do not run. */
static int extra_jump_page(int logical_deck){
    struct xz_jump_snapshot s;
    return xz_ui_runtime_jump_snapshot(logical_deck,&s)?(int)s.page:-1;
}
/* Decks 3 and 4's route: the connector's published status, copied field for field (no IO, no lock). Without
   the connector in this build every field stays zero: NO_ENGINE. */
/* The player's live window for the dock (stock_window), and CLASSIC's calm card over the E-8307 hub window, which
   the loopback cable raises and is never an error (ui/native_raw_skin.c). */
static char stock_window_copy[XZ_STOCK_WINDOW_TEXT];
static int hub_calm_shown;
static void stock_window_refresh_locked(void){
    model.stock_window=xz_stock_window_text&&xz_stock_window_text(stock_window_copy)?stock_window_copy:NULL;
    int calm=xz_stock_usb_hub_text&&xz_stock_usb_hub_text()!=NULL;
    if(calm!=hub_calm_shown){
        hub_calm_shown=calm;
        if(xz_native_raw_skin_hub_calm)xz_native_raw_skin_hub_calm(calm);
        xz_native_skin_request_repaint();
    }
}
/* The number of a window's E-code ("E-8304: ..." gives 8304), or 0. */
static unsigned stock_window_code(const char *t){
    unsigned n=0;
    if(!t||t[0]!='E'||t[1]!='-')return 0;
    for(int i=2;i<6;i++){if(t[i]<'0'||t[i]>'9')return 0;n=n*10+(unsigned)(t[i]-'0');}
    return n;
}
static void route_refresh_locked(void){
    struct xz_extra_route_status s={0};
    if(xz_extra_decks_route_status)s=xz_extra_decks_route_status();
    model.route.state=(int)s.state;model.route.fail_part=(int)s.fail_part;
    memcpy(model.route.reason,s.reason,sizeof model.route.reason);model.route.reason[sizeof model.route.reason-1]=0;
    model.route.checked_at_ms=s.checked_at_ms;model.route.revision=s.revision;
    model.route.ready_revision=s.ready_revision;
    stock_window_refresh_locked();
}
static void deck_status_refresh_locked(void){
    deck_view_follow_locked();
    if(!xz_shell_runtime_look||!xz_shell_runtime_look(&model.modern_look))memset(&model.modern_look,0,sizeof model.modern_look);
    for(int deck=0;deck<4;deck++)model.jump_page[deck]=deck<2?jump_state.page[deck]:extra_jump_page(deck);
    route_refresh_locked();
}
static void settings_queue(void) {
    settings_revision++;performance_publish_locked();
    if (settings_readonly) { model.settings_status = "CHANGES LAST UNTIL REBOOT"; return; }
    if (!settings_running) { model.settings_status = "SETTINGS SAVE UNAVAILABLE"; return; }
    if (!settings_profile.root[0] && !xz_settings_internal_save) { model.settings_status = "SETTINGS NOT SAVED: INSERT A USB"; return; }
    /* Pin the values and user when the action happens, before another USB can load. */
    settings_request.profile = settings_profile;
    settings_request.values = settings_snapshot();
    settings_request.revision = ++settings_save_revision;
    settings_request.ui_revision = settings_revision;
    int selected=xz_ui_runtime_profile_selected();
    settings_request.usb_writable=(selected<0||selected==settings_slot)&&((settings_target_empty&&!settings_owner_valid)||settings_owner_matches_locked());
    settings_request.slot=settings_slot;
    model.settings_status = settings_profile.root[0]&&settings_request.usb_writable ? "SAVING SETTINGS TO USB" : "SAVING SETTINGS ON THIS XZ";
    settings_pending = 1; xz_wake_set(&settings_changed);
}
/* Shows the save result in the MODS footer for a few seconds on every page. */
static void settings_report(const char *status) {
    model.settings_status = status;
    settings_flash_at = xz_game_milliseconds() | 1u;
}
static void profile_status(int slot, int rc) {
    snprintf(settings_message,sizeof(settings_message),"USB %d %s",slot+1,
        rc < 0 ? "SETTINGS INVALID: KEPT CURRENT" : rc ? "HAS NO SETTINGS: KEPT CURRENT" : settings_owner_matches_locked()?"SAVE TARGET READY":"PROFILE KEPT");
    model.settings_status = settings_readonly ? "CHANGES LAST UNTIL REBOOT" : settings_message;
}
static void *settings_writer(void *unused) {
    (void)unused;
    pthread_mutex_lock(&ui_mutex);
    while (settings_running || settings_pending) {
        int selected = xz_ui_runtime_profile_selected();
        int previous_selected = selected;
        int previous_slot = settings_slot;
        struct xz_usb_profile previous = settings_profile;
        pthread_mutex_unlock(&ui_mutex);
        char root[1024] = {0}; unsigned long mount_id = 0;
        if (selected >= 0) {
            if (xz_settings_find_usb((unsigned)selected,root)) root[0]=0;
        } else if (previous.root[0]) {
            snprintf(root,sizeof(root),"%s",previous.root);
            selected=previous_slot;
        } else {
            for (int slot=0;slot<2;slot++) if (!xz_settings_find_usb((unsigned)slot,root)) { selected=slot; break; }
        }
        if (root[0]) {
            struct stat volume;
            if (stat(root,&volume)||!S_ISDIR(volume.st_mode)) root[0]=0;
            else {
                mount_id=xz_settings_mount_id(root);
                if(!mount_id&&!strncmp(root,"/media/",7))root[0]=0;
            }
        }
        int switched=strcmp(root,previous.root)||mount_id!=previous.mount_id||selected!=previous_slot;
        struct xz_usb_profile next=previous; struct xz_settings loaded; xz_settings_default(&loaded);
        int load_result=0; unsigned present=0;
        if (switched) {
            if(root[0]) load_result=xz_usb_profile_load(&next,root,mount_id,&loaded,&present);
            else xz_usb_profile_removed(&next);
        }
        pthread_mutex_lock(&ui_mutex);
        /* A source selection during disk I/O is handled in the next poll. */
        if(switched && previous_selected==xz_ui_runtime_profile_selected() &&
            previous.generation==settings_profile.generation && next.generation!=previous.generation && load_result!=-2) {
            settings_profile=next; settings_slot=selected;
            settings_target_empty=next.root[0]&&load_result==1;
            snprintf(settings_usb,sizeof(settings_usb),"%s",next.root);
            /* Browsing only changes the save destination. Boot and explicit
               profile actions own restoration; painting a track list must not
               change live controls, levels, or readiness. Keep any queued edit
               so it can still save to the XZ if its USB destination changed. */
            if(next.root[0]) profile_status(selected,load_result);
            else model.settings_status=settings_readonly?"CHANGES LAST UNTIL REBOOT":"USB REMOVED: SETTINGS KEPT";
        }
        if(settings_pending) {
            struct xz_usb_profile target=settings_request.profile;
            struct xz_settings saved=settings_request.values;
            uint64_t revision=settings_request.revision;
            uint64_t ui_revision=settings_request.ui_revision;
            int writable=settings_request.usb_writable;
            int current=revision==settings_save_revision;
            settings_pending=0;
            int current_slot=xz_ui_runtime_profile_selected();
            int same_user=(current_slot<0||current_slot==settings_slot) && target.generation==settings_profile.generation &&
                !strcmp(target.root,settings_profile.root) && target.mount_id==settings_profile.mount_id;
            int slot=settings_request.slot;
            pthread_mutex_unlock(&ui_mutex);
            /* The captured owner and mount identity, not the current browse source,
               authorize this write. save_mount rechecks the physical mount. */
            int usb_rc=!current?-1:!target.root[0]?1:!writable?-1:xz_usb_profile_save(&target,target.generation,&saved);
            int internal_rc=current&&xz_settings_internal_save?xz_settings_internal_save(&saved):XZ_INTERNAL_SETTINGS_UNAVAILABLE;
            pthread_mutex_lock(&ui_mutex);
            if(usb_rc==0){
                if(target.generation==settings_profile.generation)settings_target_empty=0;
                if(current&&revision==settings_save_revision&&ui_revision==settings_revision)settings_claim_owner_locked(&target);
            }
            if(!settings_pending && current && revision==settings_save_revision && ui_revision==settings_revision) {
                if(usb_rc==0) snprintf(settings_message,sizeof(settings_message),"SAVED TO USB %d",slot+1);
                else if(target.root[0]&&!writable&&same_user) snprintf(settings_message,sizeof(settings_message),"%s",internal_rc==XZ_INTERNAL_SETTINGS_OK?"SAVED ON THIS XZ / USB PROFILE KEPT":"NOT SAVED: USB PROFILE KEPT");
                else if(!same_user&&internal_rc==XZ_INTERNAL_SETTINGS_OK) snprintf(settings_message,sizeof(settings_message),"SAVED ON THIS XZ / USB CHANGED");
                else if(usb_rc<0) snprintf(settings_message,sizeof(settings_message),"NOT SAVED TO USB %d: CHECK USB",slot+1);
                else snprintf(settings_message,sizeof(settings_message),"%s",
                    internal_rc==XZ_INTERNAL_SETTINGS_OK?"SAVED ON THIS XZ / NO USB":"NOT SAVED: INSERT A USB");
                settings_report(settings_message);
            }
        }
        if(settings_running&&!settings_pending) {
            xz_wake_wait_locked(&settings_changed,&ui_mutex,1000);
        }
    }
    pthread_mutex_unlock(&ui_mutex); return NULL;
}


/* PC STEM HOST BINDING V1. Source and gestures stay separate from local audio. */
static struct xz_pc_stems pc_stems;
static pthread_mutex_t pc_mutex=XZ_MUTEX_INITIALIZER;
static int pc_observing,pc_present,pc_map_confirmed[4],pc_setup_step[2],pc_last_link;
static void inline_layout_publish(void) {
    if(xz_mods_is_off()){
        __atomic_store_n(&inline_requested,XZ_STEM_LAYOUT_HIDDEN,__ATOMIC_RELEASE);
        return;
    }
    if((touch.visible||model.ui_interface==XZ_UI_INTERFACE_MODERN||(model.fb_takeover&&model.connection.connected))&&
       xz_native_four_detail&&xz_native_four_set_detail&&xz_native_four_detail()>=0)xz_native_four_set_detail(-1);
    if((touch.visible||model.ui_interface==XZ_UI_INTERFACE_MODERN||(model.fb_takeover&&model.connection.connected))&&
       xz_classic_mixer_runtime_hide)xz_classic_mixer_runtime_hide();
    int layout=(unsigned)model.stems_overlay<XZ_STEM_LAYOUT_COUNT?model.stems_overlay:XZ_STEM_LAYOUT_HIDDEN;
    int shell_owned=!xz_ui_runtime_native_wave_visible();
    __atomic_store_n(&inline_requested,(requested_stems||pc_present)&&!touch.visible&&!shell_owned?layout:XZ_STEM_LAYOUT_HIDDEN,__ATOMIC_RELEASE);
}
/* ---- MODS ----
   One menu, this panel, in both interfaces: MODERN draws it in the FLAGSHIP skin over the shell (the shell is
   not eligible while it shows, shell_eligible_locked). Closing it also closes the shell's UTILITY when
   it was under the panel, so MODS always closes to the screen it was opened from. */
/* REPORT AN ISSUE: the screen under MODS when it opened, as an enum only (native_support.h). */
static int report_before=XZ_SUPPORT_AT_UNKNOWN;
static enum xz_menu_place classic_menu_place_locked(void);
static int report_place_locked(void){
    if(model.ui_interface==XZ_UI_INTERFACE_MODERN){
        switch(xz_shell_runtime_screen?xz_shell_runtime_screen():-1){
        case XZ_SHELL_PLAY:return XZ_SUPPORT_AT_PLAY;
        case XZ_SHELL_BROWSE:return XZ_SUPPORT_AT_BROWSE;
        case XZ_SHELL_PLAYLIST:return XZ_SUPPORT_AT_PLAYLIST;
        case XZ_SHELL_TAG_LIST:return XZ_SUPPORT_AT_TAG_LIST;
        case XZ_SHELL_SEARCH:return XZ_SUPPORT_AT_SEARCH;
        case XZ_SHELL_INFO:return XZ_SUPPORT_AT_INFO;
        case XZ_SHELL_SHORTCUT:return XZ_SUPPORT_AT_SHORTCUT;
        case XZ_SHELL_UTILITY:return XZ_SUPPORT_AT_UTILITY;
        case XZ_SHELL_SOURCE:return XZ_SUPPORT_AT_SOURCE;
        default:return XZ_SUPPORT_AT_UNKNOWN;}
    }
    switch(classic_menu_place_locked()){
    case XZ_MENU_AT_PLAY:return XZ_SUPPORT_AT_PLAY;
    case XZ_MENU_AT_STOCK_MENU:return XZ_SUPPORT_AT_STOCK_MENU;
    case XZ_MENU_AT_TRACK_LIST:return XZ_SUPPORT_AT_TRACK_LIST;
    case XZ_MENU_AT_TAG_LIST:return XZ_SUPPORT_AT_TAG_LIST;
    case XZ_MENU_AT_GRID_ADJUST:return XZ_SUPPORT_AT_GRID_ADJUST;
    case XZ_MENU_AT_SOURCE:return XZ_SUPPORT_AT_SOURCE;
    case XZ_MENU_AT_INFO:return XZ_SUPPORT_AT_INFO;
    case XZ_MENU_AT_SHORTCUT:return XZ_SUPPORT_AT_SHORTCUT;
    case XZ_MENU_AT_UTILITY:return XZ_SUPPORT_AT_UTILITY;
    case XZ_MENU_AT_TAKEOVER:return XZ_SUPPORT_AT_TAKEOVER;
    case XZ_MENU_AT_GAME:return XZ_SUPPORT_AT_GAME;
    case XZ_MENU_AT_OTHER:return XZ_SUPPORT_AT_OTHER;
    default:return XZ_SUPPORT_AT_UNKNOWN;}
}
static void shell_return_arm_locked(void){
    int want=model.ui_interface==XZ_UI_INTERFACE_MODERN&&!xz_mods_is_off()&&!touch.visible&&
        !arcade_present&&!xz_rhythm_lab_present()&&!xz_wave_rider_present()&&!xz_doom_running()&&
        (!takeover_on_screen()||(xz_shell_runtime_mods_open&&xz_shell_runtime_mods_open()))&&
        xz_shell_runtime_frame!=NULL;
    __atomic_store_n(&shell_returning,want,__ATOMIC_RELEASE);
}
static void panel_show_locked(void){
    if(!touch.visible)report_before=report_place_locked();
    selector_push_cancel_shell_locked();
    play_key.open=0;play_key_dirty=1;__atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);
    __atomic_store_n(&shell_returning,0,__ATOMIC_RELEASE);
    xz_native_touch_visible(&touch,1);__atomic_store_n(&visible,1,__ATOMIC_RELEASE);
}
/* A setup that ends back on the play screen (to_play) closes MODS. */
static void panel_hide_locked(int to_play){
    if(to_play&&xz_shell_runtime_close_mods)xz_shell_runtime_close_mods();
    xz_native_touch_visible(&touch,0);
    shell_return_arm_locked();
    __atomic_store_n(&visible,0,__ATOMIC_RELEASE);
}
static uint32_t pc_link_epoch=1;
static unsigned pc_available_roles;
static struct {int valid,target;uint32_t epoch;unsigned known,active;} pc_test[2];
static void (*stock_pc_midi)(void *,void *,const void *);
static int pc_previous_source[2],pc_previous_target[2]={-1,-1};
static uint32_t pc_previous_epoch[2];
static void pc_midi_hook(void *self,void *input,const void *message){
    if(stock_pc_midi)stock_pc_midi(self,input,message);
    pthread_mutex_lock(&pc_mutex);
    struct xz_pc_stem_state before[XZ_PC_DECKS];memcpy(before,pc_stems.deck,sizeof(before));
    int accepted=xz_pc_stems_native_feedback(&pc_stems,message),changed=0;
    if(accepted)for(unsigned d=0;d<XZ_PC_DECKS;d++){
        const struct xz_pc_stem_state *after=&pc_stems.deck[d];
        if(before[d].known!=after->known||before[d].active!=after->active||
           before[d].pending!=after->pending||before[d].caps!=after->caps)changed=1;
    }
    pthread_mutex_unlock(&pc_mutex);
    if(changed)xz_native_skin_request_repaint();
}
static int pc_source(unsigned deck,struct xz_pc_stem_source *out){
    return deck<2&&xz_pc_stems_native_source(deck,out)&&(!out->pc||(out->slot>=0&&out->slot<4));
}
static int local_stem_source(int deck){
    struct xz_pc_stem_source source;
    return deck>=0&&deck<2&&pc_source((unsigned)deck,&source)&&!source.pc;
}
static void pc_refresh_locked(void){
    pc_available_roles=xz_pc_wave_available_roles();
    struct xz_pc_stem_source source[2];int valid[2],connected[4]={0};uint32_t epochs[4]={0};
    int link=xz_pc_stems_native_ready();
    pthread_mutex_lock(&pc_mutex);
    if(pc_last_link&&!link){memset(pc_map_confirmed,0,sizeof(pc_map_confirmed));pc_link_epoch++;}
    pc_last_link=link;
    for(unsigned d=0;d<2;d++){
        valid[d]=pc_source(d,&source[d]);
        if(valid[d]&&source[d].pc&&source[d].slot>=0){
            unsigned target=(unsigned)source[d].slot;
            epochs[target]=source[d].epoch;
            connected[target]=link&&pc_observing&&source[d].linked&&source[d].rekordbox&&source[d].loaded;
        }
    }
    for(unsigned target=0;target<4;target++){
        xz_pc_stems_session(&pc_stems,target,connected[target],((uint64_t)pc_link_epoch<<32)|epochs[target]);
        if(connected[target]&&pc_map_confirmed[target])xz_pc_stems_verify(&pc_stems,target);
    }
    xz_pc_stems_tick(&pc_stems,xz_game_milliseconds());
    pc_present=0;
    for(unsigned d=0;d<2;d++){
        int kind=valid[d]?(source[d].pc?XZ_UI_SOURCE_PC:XZ_UI_SOURCE_LOCAL):XZ_UI_SOURCE_UNKNOWN;
        int target=valid[d]?source[d].slot:-1;
        uint32_t epoch=valid[d]?source[d].epoch:0;
        if(pc_previous_source[d]!=kind||pc_previous_target[d]!=target||pc_previous_epoch[d]!=epoch){
            struct xz_ui_action cancelled[XZ_UI_ACTIONS];
            if(inline_contact&&inline_contact_deck==(int)d){xz_ui_cancel(&inline_ui,cancelled);inline_cancelled=1;}
            if(ui.deck==(int)d){xz_ui_cancel(&ui,cancelled);if(touch.capture)touch.opening_contact=1;}
            pc_test[d].valid=0;
            pc_previous_source[d]=kind;pc_previous_target[d]=target;pc_previous_epoch[d]=epoch;
            if(kind!=XZ_UI_SOURCE_LOCAL)pc_setup_step[d]=XZ_UI_PC_STEP_DETECT;
        }
        struct xz_ui_pc_stems *out=&model.deck[d].pc_stems;
        *out=(struct xz_ui_pc_stems){.source=kind,.target=target,.epoch=epoch,.available=pc_available_roles,.setup_step=pc_setup_step[d]};
        if(kind!=XZ_UI_SOURCE_LOCAL)pc_present=1;
        if(target>=0&&target<4){
            struct xz_pc_stem_state *state=&pc_stems.deck[target];
            out->connected=state->connected;out->verified=state->verified;out->caps=state->caps;
            out->known=state->known;out->active=state->active;out->pending=state->pending;
        }
        if(!valid[d])out->reason="PLAYER SOURCE IS NOT READABLE";
        else if(kind==XZ_UI_SOURCE_PC&&!pc_observing)out->reason="PC SOURCE OBSERVER IS UNAVAILABLE";
        else if(kind==XZ_UI_SOURCE_PC&&!source[d].linked)out->reason="RECONNECT THE COMPUTER BY USB";
        else if(kind==XZ_UI_SOURCE_PC&&!source[d].rekordbox)out->reason="OPEN THE DJ SOFTWARE IN PERFORMANCE MODE";
        else if(kind==XZ_UI_SOURCE_PC&&!source[d].loaded)out->reason="LOAD AN ANALYZED TRACK IN THE DJ SOFTWARE";
        else if(kind==XZ_UI_SOURCE_PC&&!out->verified)out->reason="IMPORT THE XZ STEMS MAP AND RUN THE LIVE TEST";
    }
    pthread_mutex_unlock(&pc_mutex);
    inline_layout_publish();
}
static int pc_action_current(const struct xz_ui_action *a,struct xz_pc_stem_source *source){
    if(a->deck<0||a->deck>1||!pc_source((unsigned)a->deck,source)||!source->pc||source->slot<0||
       !source->linked||!source->rekordbox||!source->loaded||!pc_observing||!xz_pc_stems_native_ready())return 0;
    if(a->pc_target!=source->slot||a->pc_epoch!=source->epoch)return 0;
    return 1;
}
static void pc_apply(const struct xz_ui_action *a){
    if(a->deck<0||a->deck>1||a->phase!=XZ_UI_PRESS)return;
    int d=a->deck;struct xz_pc_stem_source source;
    if(a->kind==XZ_UI_PC_SETUP){
        xz_ui_navigate(&ui,XZ_UI_PC_STEMS);ui.deck=d;
        snprintf(ui.notice,sizeof(ui.notice),"%s",xz_ui_pc_reason_text((enum xz_ui_pc_reason)a->index));
        panel_show_locked();
        pc_setup_step[d]=XZ_UI_PC_STEP_DETECT;pc_refresh_locked();return;
    }
    if(a->kind==XZ_UI_PC_CHECK){
        pc_refresh_locked();
        struct xz_ui_pc_stems *state=&model.deck[d].pc_stems;
        if(state->source!=XZ_UI_SOURCE_PC||!state->connected){snprintf(ui.notice,sizeof(ui.notice),"%s",state->reason?state->reason:"SELECT A DECK PLAYING FROM THE PC");return;}
        if(a->index==XZ_UI_PC_STEP_DONE)pc_setup_step[d]=XZ_UI_PC_STEP_DETECT;
        else if(pc_setup_step[d]==XZ_UI_PC_STEP_DETECT)pc_setup_step[d]=XZ_UI_PC_STEP_MAPPING;
        else if(pc_setup_step[d]==XZ_UI_PC_STEP_MAPPING)pc_setup_step[d]=XZ_UI_PC_STEP_TEST;
        pc_refresh_locked();return;
    }
    if(a->kind==XZ_UI_PC_TOGGLE&&a->phase==XZ_UI_PRESS){
        pc_refresh_locked();
        if(a->index<0||a->index>=XZ_PC_ROLES||!(pc_available_roles&(1u<<a->index))){snprintf(ui.notice,sizeof(ui.notice),"BASS IS PART OF INST / TURN ON 4 STEMS IN THE DJ SOFTWARE");return;}
        if(!pc_action_current(a,&source)){snprintf(ui.notice,sizeof(ui.notice),"PC SOURCE OR TRACK CHANGED / CHECK AGAIN");return;}
        pthread_mutex_lock(&pc_mutex);
        int sent=xz_pc_stems_toggle(&pc_stems,(unsigned)source.slot,(unsigned)a->index,xz_game_milliseconds());
        pthread_mutex_unlock(&pc_mutex);
        snprintf(ui.notice,sizeof(ui.notice),"%s",sent?"STEM COMMAND SENT / WAITING FOR THE DJ SOFTWARE":"STEM COMMAND NOT SENT / CHECK THE PC LINK");
        pc_refresh_locked();return;
    }
    if(a->kind==XZ_UI_PC_TEST&&a->phase==XZ_UI_PRESS){
        pc_refresh_locked();
        if(!pc_action_current(a,&source)){snprintf(ui.notice,sizeof(ui.notice),"PC SOURCE OR TRACK CHANGED / CHECK AGAIN");return;}
        pthread_mutex_lock(&pc_mutex);
        struct xz_pc_stem_state *state=&pc_stems.deck[source.slot];
        pc_test[d].valid=1;pc_test[d].target=source.slot;pc_test[d].epoch=source.epoch;
        pc_test[d].known=state->known;pc_test[d].active=state->active;
        int was_verified=state->verified;xz_pc_stems_verify(&pc_stems,(unsigned)source.slot);
        int sent=xz_pc_stems_toggle(&pc_stems,(unsigned)source.slot,XZ_PC_DRUMS,xz_game_milliseconds());
        if(!was_verified){state->verified=0;state->caps&=~XZ_PC_TOGGLE;}
        pthread_mutex_unlock(&pc_mutex);
        if(!sent){pc_test[d].valid=0;snprintf(ui.notice,sizeof(ui.notice),"TEST NOT SENT / CHECK MIDI MAPPING AND USB");return;}
        pc_setup_step[d]=XZ_UI_PC_STEP_CONFIRM;snprintf(ui.notice,sizeof(ui.notice),"TEST SENT / CHECK DRUMS IN THE DJ SOFTWARE");
        pc_refresh_locked();return;
    }
    if(a->kind==XZ_UI_PC_CONFIRM&&a->phase==XZ_UI_PRESS){
        if(!a->index){pc_setup_step[d]=XZ_UI_PC_STEP_TEST;pc_test[d].valid=0;pc_refresh_locked();return;}
        pc_refresh_locked();
        if(!pc_test[d].valid||!pc_action_current(a,&source)||pc_test[d].target!=source.slot||pc_test[d].epoch!=source.epoch){
            snprintf(ui.notice,sizeof(ui.notice),"PC SOURCE OR TRACK CHANGED / RUN THE TEST AGAIN");return;
        }
        pthread_mutex_lock(&pc_mutex);
        pc_map_confirmed[source.slot]=1;xz_pc_stems_verify(&pc_stems,(unsigned)source.slot);
        pthread_mutex_unlock(&pc_mutex);
        pc_setup_step[d]=XZ_UI_PC_STEP_DONE;pc_test[d].valid=0;
        snprintf(ui.notice,sizeof(ui.notice),"ONSCREEN STEMS CONTROL THE DJ SOFTWARE");pc_refresh_locked();
    }
}

static void levels(int deck) {
    if (deck < 0 || deck > 1) return;
    struct xz_ui_deck *d = &model.deck[deck];
    float value[4] = {1, 1, 1, 1};
    if (!d->bypass) {
        for(unsigned r=0;r<(unsigned)xz_stem_count(d->stem_count);r++)value[r]=d->muted&(1u<<r)?0:d->levels[r];
    }
    (void)xz_audio_set_levels4_for_generation(deck,displayed_generation[deck],value);
}

/* Always-visible key strip per deck, and the inline Shift+Sync error it shows for 4 s. */
static struct xz_key_strip_deck key_strip[2];
static _Thread_local struct xz_key_frame_cache key_frame_cache;
static _Thread_local struct {
    int valid,theme,layout,vj,takeover,shortcut,selected,ram_debug,ram_valid;
    int live; /* LIVE STEMS' connected sign (model.live_server) */
    uint32_t ram_free_mib;
    int metrics_enabled;struct xz_metrics_sample metrics;
    uint32_t scene,colors[3];
    struct xz_ui_transient_notice notice;
    int dv,dv_view,dv_ready,dv_open,dv_tile,dv_focus,dv_pair; /* the DECK VIEW button and picker badge() painted */
    struct xz_rec_reading rec; /* the REC mark's last reading, in xz_game_milliseconds() */
} badge_frame_cache;
static struct xz_ui_transient_notice async_notice;
/* The stock pixels badge() covered, restored when it stops, for each thread that presents CLASSIC frames
   (xz_draw_slots.h): under the REC mark on CLASSIC's band (ui/rec_mark.h), the MODS badge's notice, and the
   play-screen notice in the top bar's METRICS columns (ui/play_notice.h), never over the lanes. */
struct badge_covered { struct xz_rec_band_pixels rec_band; struct xz_ui_notice_pixels notice; struct xz_play_notice_pixels play_notice; };
XZ_DRAW_SLOT_POOL(struct badge_covered,badge_covered)
/* The play-screen sentence badge() last drew, which a busy frame repeats for at most 250 ms. */
static _Thread_local struct { char text[XZ_NATIVE_PLAY_NOTICE_BYTES]; uint32_t at; int theme; } play_notice_cache;
#pragma weak xz_native_play_notice
/* A STEMS button notice where the DJ is looking: the shell's own notice in MODERN, the badge in CLASSIC or over
   MODS. Under ui_mutex. */
static void stems_notice_locked(const char *text){
    if(!text)return;
    if(model.ui_interface==XZ_UI_INTERFACE_MODERN&&!touch.visible&&xz_shell_runtime_notice){xz_shell_runtime_notice(text);return;}
    xz_ui_notice_set(&async_notice,text,xz_game_milliseconds());
    snprintf(ui.notice,sizeof ui.notice,"%s",async_notice.text);
}
void xz_ui_runtime_notice(const char *text){
    pthread_mutex_lock(&ui_mutex);
    xz_ui_notice_set(&async_notice,text,xz_game_milliseconds());
    snprintf(ui.notice,sizeof ui.notice,"%s",async_notice.text);
    pthread_mutex_unlock(&ui_mutex);
    xz_native_skin_request_repaint();
}
__attribute__((visibility("default"))) struct {
    uint32_t version,busy,cached;
} xz_mods_key_present_proof_v1={.version=1};
static char strip_error[2][40];
static uint32_t strip_error_until[2];
static int key_sync_fail(int deck,enum xz_key_sync_failure failure) {
    xz_key_sync_failure_text(failure,deck,strip_error[deck]);
    strip_error_until[deck]=xz_game_milliseconds()+4000u;if(!strip_error_until[deck])strip_error_until[deck]=1;
    snprintf(ui.notice,sizeof(ui.notice),"D%d KEY SYNC: %s",deck+1,strip_error[deck]);
    __atomic_add_fetch(&xz_mods_key_strip_proof_v1.errors[deck],1,__ATOMIC_RELAXED);
    return 0;
}
static int (*native_master_tempo_on)(void *,int);
/* Same local UI manager/array and +0x138 innards path used by ram/runtime.c. */
static void *key_player(int deck) {
    uint32_t manager,array,count,player,innards;unsigned char channel;
    if(deck<0||deck>1||xz_read_memory(0x1c8a308,&manager,4)||manager<0x10000||(manager&3)||manager>UINT32_MAX-0x4c||
       xz_read_memory(manager+0x40,&array,4)||xz_read_memory(manager+0x48,&count,4)||count<2||
       array<0x10000||(array&3)||array>UINT32_MAX-8||xz_read_memory(array+deck*4,&player,4)||
       player<0x10000||(player&3)||player>UINT32_MAX-0x13c||xz_read_memory(player+0x138,&innards,4)||
       innards<0x10000||(innards&3)||innards>UINT32_MAX-0x34||xz_read_memory(innards+0x26,&channel,1)||channel!=deck+1)return NULL;
    return (void *)(uintptr_t)innards;
}
static int key_sync_end(int deck,void *player,int reset) {
    if(!key_sync[deck].valid)return 1;
    if(!player||!native_master_tempo_on)return 0;
    /* Clear only this toggle's request, including while key metadata is temporarily unavailable. */
    if(reset)(void)xz_key_clear_desired_cents(deck,key_sync[deck].epoch,key_sync[deck].cents);
    /* 1.26 boolean setter at 0x289790 forwards 0 and 1 unchanged. */
    native_master_tempo_on(player,key_sync[deck].mt_before);
    __atomic_fetch_and(&key_sync_led_mask,~(1u<<deck),__ATOMIC_RELEASE);
    key_sync[deck].valid=0;model.deck[deck].key_synced=key_strip[deck].synced=0;
    strip_error_until[deck]=0;return 1;
}
static uint32_t key_notice_seen[2];
static pthread_mutex_t key_projection_mutex=XZ_MUTEX_INITIALIZER;
static struct { struct xz_deck_key master;int deck,format,feedback,traffic;uint32_t at; } key_projection;
void xz_key_project_extra(struct xz_extra_decks *extra){
    struct xz_deck_key master;int md,format,feedback,traffic;uint32_t at;
    pthread_mutex_lock(&key_projection_mutex);
    master=key_projection.master;md=key_projection.deck;format=key_projection.format;
    feedback=key_projection.feedback;traffic=key_projection.traffic;at=key_projection.at;
    pthread_mutex_unlock(&key_projection_mutex);
    int valid=master.playing_valid&&(uint32_t)(xz_game_milliseconds()-at)<=250u&&extra->master_actual.deck==md;
    if(valid&&md<2)valid=xz_audio_output_epoch&&xz_audio_output_epoch((unsigned)md)==master.owner.native_epoch;
    if(valid&&md>=2)valid=xz_key_owner_equal(md,master.owner,extra->deck[md-2].key_state.owner);
    for(int i=0;i<2;i++){
        struct xz_extra_deck *d=&extra->deck[i];d->key_feedback=feedback;d->key_color=0;
        if(d->key_state.metadata_valid)xz_music_key_format(d->key_state.original,format,d->original_display);
        if(d->key_state.playing_valid)xz_music_key_format(d->key_state.playing.key,format,d->playing_key);
        if(valid&&traffic&&md!=i+2&&d->key_state.playing_valid){
            enum xz_key_match m=xz_key_match(d->key_state.playing,master.playing);
            d->key_color=m==XZ_KEY_COMPATIBLE?0x52d794:m==XZ_KEY_DETUNED?0xffbd59:0;
        }
    }
}
static int deck_key_read(int deck,struct xz_deck_key *out,struct xz_key_snapshot *native){
    memset(out,0,sizeof *out);
    if((unsigned)deck>=4)return 0;
    if(deck>=2){
        struct xz_extra_decks extra={0};
        if(!xz_extra_decks_snapshot||!xz_extra_decks_snapshot(&extra))return 0;
        const struct xz_extra_deck *d=&extra.deck[deck-2];
        if(!d->loaded||!(d->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY_STATE)))return 0;
        *out=d->key_state;return out->engine_ready;
    }
    struct xz_key_snapshot s;
    if(model.deck[deck].pc_stems.source!=XZ_UI_SOURCE_LOCAL||!xz_key_native_snapshot((unsigned)deck,&s))return 0;
    if(native)*native=s;
    out->owner.native_epoch=s.epoch;out->original=s.original;out->metadata_valid=1;
    out->engine_ready=key_available;out->master_tempo=s.master_tempo;out->engaged=key_sync[deck].valid;out->target_deck=key_sync[deck].target_deck;
    xz_key_get_desired_cents(deck,s.epoch,&out->desired_cents);
    out->playing_valid=!xz_key_get_applied_cents(deck,s.epoch,&out->applied_cents)&&
        xz_key_playing(&s,out->applied_cents,&out->playing);
    out->audio_state=out->playing_valid&&xz_key_has_applied&&xz_key_has_applied(deck,s.epoch)?XZ_KEY_AUDIO_APPLIED:XZ_KEY_AUDIO_PREPARED;
    if(out->audio_state==XZ_KEY_AUDIO_PREPARED&&out->desired_cents)out->playing_valid=0;
    return 1;
}
static struct xz_master_observation key_master(void){
    struct xz_master_observation m={.deck=XZ_MASTER_UNKNOWN};
    if(xz_sync_link_runtime_master_observe){
        if(!xz_sync_link_runtime_master_observe(&m)||!m.revision||!m.operator_epoch||
           (uint32_t)(xz_game_milliseconds()-m.observed_ms)>XZ_MASTER_MAX_AGE_MS)
            m=(struct xz_master_observation){.deck=XZ_MASTER_UNKNOWN};
        return m; /* UNKNOWN never falls back to native flags. */
    }
    if(xz_extra_decks_route&&xz_extra_decks_route().available)return m;
    /* Standalone native-only fixtures/builds have no global authority observer. */
    for(int d=0;d<2;d++){
        struct xz_key_snapshot s;
        if(model.deck[d].pc_stems.source==XZ_UI_SOURCE_LOCAL&&xz_key_native_snapshot((unsigned)d,&s)&&s.master){
            if(m.deck>=0)return (struct xz_master_observation){.deck=XZ_MASTER_UNKNOWN};
            m.deck=d;m.revision=s.epoch;m.operator_epoch=1;
        }
    }
    return m;
}
static int key_master_same(struct xz_master_observation a,struct xz_master_observation b){
    return a.deck==b.deck&&a.revision==b.revision&&a.operator_epoch==b.operator_epoch&&
        a.request_epoch==b.request_epoch&&a.lease_generation==b.lease_generation&&
        a.route_epoch==b.route_epoch&&a.load_revision==b.load_revision&&a.transport_generation==b.transport_generation;
}
static int key_request_locked(int deck,enum xz_key_command_kind kind,int step){
    if((unsigned)deck>=4)return 0;
    if(deck<2&&kind==XZ_KEY_SYNC_TOGGLE&&key_sync[deck].valid)return key_sync_end(deck,key_player(deck),1);
    struct xz_master_observation m=key_master();
    struct xz_deck_key source,target={0},again;struct xz_key_snapshot native={0};
    struct xz_key_command c={.kind=kind,.step=step,.target_deck=-1};
    enum xz_key_refusal refusal=XZ_KEY_OK;
    if(!deck_key_read(deck,&source,&native)||!source.engine_ready)refusal=XZ_KEY_NO_SOURCE;
    else if(kind==XZ_KEY_SYNC_TOGGLE){
        if(m.deck>=0&&m.deck<4)(void)deck_key_read(m.deck,&target,NULL);
        refusal=xz_key_plan_sync(deck,&source,&target,&m,&c);
    }else if((kind!=XZ_KEY_STEP&&kind!=XZ_KEY_RESET)||(kind==XZ_KEY_STEP&&step!=-1&&step!=1))return 0;
    else c.source_owner=source.owner;
    if(refusal!=XZ_KEY_OK){
        snprintf(ui.notice,sizeof ui.notice,"%s",xz_key_refusal_text(refusal));
        if(deck<2)key_sync_fail(deck,refusal==XZ_KEY_IS_MASTER?XZ_KEY_SYNC_IS_MASTER:
            refusal==XZ_KEY_NO_MASTER?XZ_KEY_SYNC_NEED_MASTER:XZ_KEY_SYNC_NO_MASTER_KEY);
        return 0;
    }
    if(!deck_key_read(deck,&again,NULL)||!xz_key_owner_equal(deck,source.owner,again.owner))return 0;
    if(c.target_valid&&(!key_master_same(m,key_master())||!deck_key_read(c.target_deck,&again,NULL)||
        !xz_key_owner_equal(c.target_deck,c.target_owner,again.owner)))return 0;
    if(deck>=2){
        struct xz_extra_decks before={0};
        if(xz_extra_decks_snapshot)(void)xz_extra_decks_snapshot(&before);
        key_notice_seen[deck-2]=before.notice_seq;
        struct xz_extra_deck_event e={.deck=deck-2,.kind=XZ_EXTRA_IN_KEY,.pressed=1,.key=c};
        int accepted=xz_extra_deck_input&&xz_extra_deck_input(&e);
        snprintf(ui.notice,sizeof ui.notice,"%s",accepted?"KEY REQUEST QUEUED / PLAY TO VERIFY":"KEY QUEUE BUSY / RETRY");
        return accepted;
    }
    int cents=kind==XZ_KEY_RESET?0:source.desired_cents+step*100;
    void *player=NULL;
    if(kind==XZ_KEY_SYNC_TOGGLE){
        player=key_player(deck);
        if(!player||!native_master_tempo_on)return key_sync_fail(deck,XZ_KEY_SYNC_NO_ENGINE);
        native.master_tempo=1;
        if(!xz_key_sync_cents(&native,&c.target,&cents))return key_sync_fail(deck,XZ_KEY_SYNC_RANGE);
        native_master_tempo_on(player,1);
    }
    if(xz_key_set_desired_cents(deck,native.epoch,cents)){
        if(player)native_master_tempo_on(player,source.master_tempo);
        return key_sync_fail(deck,XZ_KEY_SYNC_RANGE);
    }
    key_sync[deck].valid=kind==XZ_KEY_SYNC_TOGGLE;
    key_sync[deck].target_deck=c.target_deck;key_sync[deck].target_owner=c.target_owner;
    key_sync[deck].mt_before=source.master_tempo;key_sync[deck].epoch=native.epoch;key_sync[deck].cents=cents;
    model.deck[deck].key_synced=key_sync[deck].valid;
    if(key_sync[deck].valid)__atomic_fetch_or(&key_sync_led_mask,1u<<deck,__ATOMIC_RELEASE);
    else __atomic_fetch_and(&key_sync_led_mask,~(1u<<deck),__ATOMIC_RELEASE);
    strip_error_until[deck]=0;__atomic_add_fetch(&xz_mods_key_proof_v1.requests,1,__ATOMIC_RELAXED);
    snprintf(ui.notice,sizeof ui.notice,"D%d KEY %+dc%s",deck+1,cents,kind==XZ_KEY_SYNC_TOGGLE?" / MASTER CAPTURED":"");
    return 1;
}
static int sync_key(int deck){return key_request_locked(deck,XZ_KEY_SYNC_TOGGLE,0);}
int xz_key_control_request(int deck,enum xz_key_command_kind kind,int step){
    pthread_mutex_lock(&ui_mutex);
    int accepted=key_request_locked(deck,kind,step);
    char notice[sizeof ui.notice];snprintf(notice,sizeof notice,"%s",ui.notice);
    xz_ui_notice_set(&async_notice,notice,xz_game_milliseconds());
    pthread_mutex_unlock(&ui_mutex);
    if(xz_shell_runtime_notice)xz_shell_runtime_notice(notice);
    xz_native_skin_request_repaint();return accepted;
}

static int (*stock_master_tempo_key)(void *,const void *);
static int master_tempo_key_hook(void *self,const void *input) {
    const unsigned char *player=self,*key=input;
    int deck=(int)player[0x26]-1,operation=key[0x0b]&15,consumed=0;
    if(deck<0||deck>1)return stock_master_tempo_key?stock_master_tempo_key(self,input):0;
    unsigned bit=1u<<deck;
    pthread_mutex_lock(&ui_mutex);
    if(operation==0&&!(master_tempo_down&bit)) {
        master_tempo_down|=bit;
        /* +0x34 is SHIFT: SHIFT+MASTER TEMPO keeps its stock function and leaves KEY SYNC on. */
        if(started&&!xz_mods_is_off()&&key_available&&!player[0x34]&&key_sync[deck].valid&&native_master_tempo_on) {
            if(key_sync_end(deck,self,1)) {
                master_tempo_owned|=bit;
            }
        }
    }
    consumed=!!(master_tempo_owned&bit);
    if(operation==2||operation==3) {
        master_tempo_down&=~bit;master_tempo_owned&=~bit;
    }
    pthread_mutex_unlock(&ui_mutex);
    return consumed?1:stock_master_tempo_key?stock_master_tempo_key(self,input):0;
}

static int sdk_display_busy(void) {
    return xz_doom_running() || arcade_present || xz_wave_rider_present() || xz_rhythm_lab_present();
}
/* Manager worker only, with no manager lock held. The record parses before ui_mutex. */
static int sdk_apply_profile(void *context, const char *record, int persist) {
    struct xz_settings saved; unsigned present = 0;
    (void)context;
    if (!record || xz_settings_parse_present(record, &saved, &present)) return -1;
    pthread_mutex_lock(&ui_mutex);
    struct xz_settings merged = settings_snapshot();
    int applied = __atomic_load_n(&started, __ATOMIC_ACQUIRE) && !xz_settings_overlay(&merged, &saved, present);
    if (applied) {
        profile_apply_locked(&merged,"app-profile");
        if(persist){settings_claim_owner_locked(&settings_profile);settings_queue();}
        else model.settings_status="PROFILE APPLIED / NOT SAVED";
    }
    pthread_mutex_unlock(&ui_mutex);
    return applied ? 0 : -1;
}
/* Manager worker only: games keep the display until they exit. */
static int sdk_display_available(void *context) {
    (void)context;
    pthread_mutex_lock(&ui_mutex);
    int available = __atomic_load_n(&started, __ATOMIC_ACQUIRE) && !sdk_display_busy();
    pthread_mutex_unlock(&ui_mutex);
    return available;
}
static void sdk_takeover(struct xz_sdk_ui_change change) {
    if (!change.set_takeover) return;
    model.fb_takeover = change.takeover;
    __atomic_store_n(&fb_takeover_active, xz_mods_is_off()?0:model.fb_takeover, __ATOMIC_RELEASE);
}
/* Under ui_mutex from refresh(). Takeover follows snapshot.foreground (a child is
   running), not the brief launch reservation in xz_sdk_host_foreground(). The
   display is taken once and the panel closes once; the MODS badge reopens it. */
static void sdk_refresh(void) {
    if (!sdk_started) return;
    int fresh = xz_sdk_host_read(&sdk_read) == 0;
    xz_sdk_ui_model_read(&model.sdk, fresh ? &sdk_read : NULL, sdk_display_busy());
    struct xz_sdk_ui_change change = xz_sdk_ui_session_step(&sdk_session, model.sdk.foreground, model.fb_takeover);
    sdk_takeover(change);
    if (change.close_panel && touch.visible) { xz_native_touch_visible(&touch, 0); shell_return_arm_locked(); __atomic_store_n(&visible, 0, __ATOMIC_RELEASE); }
}
static void sdk_apply(const struct xz_ui_action *a) {
    struct xz_sdk_ui_plan plan;
    xz_sdk_ui_plan(&model.sdk, a, &plan);
    if (plan.notice[0]) snprintf(ui.notice, sizeof(ui.notice), "%s", plan.notice);
    if (plan.submit && (!sdk_started || xz_sdk_host_submit(&plan.command)))
        snprintf(ui.notice, sizeof(ui.notice), "%s", sdk_started ? "APP MANAGER BUSY OR LIST CHANGED / TAP AGAIN" : "APP MANAGER IS NOT RUNNING / OPEN SET UP APPS");
}
/* A foreground app, or one being launched, keeps the display; games wait for STOP. */
static int sdk_refuses_game(const struct xz_ui_action *a) {
    if (!xz_sdk_ui_game_launch(a->kind) || !sdk_started || !xz_sdk_host_foreground()) return 0;
    ui.page = XZ_UI_APPS;
    snprintf(ui.notice, sizeof(ui.notice), "STOP THE RUNNING APP BEFORE STARTING A GAME");
    return 1;
}
/* Lifecycle only: called from xz_ui_runtime_start after the UI is live. */
static void sdk_start(void) {
    static const char *roots[XZ_SDK_ROOTS];
    static struct xz_sdk_host_config config;
    int extra = 0;
    unsigned count = xz_sdk_ui_roots(getenv("XZ_MODS_USB"), roots, sdk_usb_root, sizeof(sdk_usb_root), &extra);
    const char *kart_test_root = xz_kart_runtime_sdk_test_root();
    if(kart_test_root && count < XZ_SDK_ROOTS) { roots[count++] = kart_test_root; extra = 1; }
    config = (struct xz_sdk_host_config){ .root_count = count,
        .applications_folder = XZ_SDK_UI_APPLICATIONS_FOLDER, .autoload_folder = XZ_SDK_UI_AUTOLOAD_FOLDER,
        .stage_root = XZ_SDK_UI_STAGE_ROOT, .autoload_enabled = 1,
        .apply_profile = sdk_apply_profile, .display_available = sdk_display_available };
    memcpy(config.roots, roots, sizeof(config.roots));
    int ok = XZ_GAMES_ON() && xz_sdk_host_start && xz_sdk_host_start(&config) == 0;   /* the app host is part of the optional games */
    pthread_mutex_lock(&ui_mutex);
    sdk_started = ok; memset(&sdk_session, 0, sizeof(sdk_session));
    model.sdk.host = ok ? XZ_SDK_UI_RUNNING : XZ_SDK_UI_ABSENT; model.sdk.roots = count; model.sdk.extra_root = extra;
    pthread_mutex_unlock(&ui_mutex);
    if (ok) xz_game_display_owner(xz_sdk_host_foreground);
    else xz_log("XZ SDK app manager unavailable; MODS > EXTRAS > APPLICATIONS shows setup");
}
/* Lifecycle only. The worker may be waiting for ui_mutex, so stop runs unlocked. */
static void sdk_stop(void) {
    if (!sdk_started) return;
    xz_game_display_owner(NULL);
    xz_sdk_host_stop();
    pthread_mutex_lock(&ui_mutex);
    sdk_started = 0; model.sdk.host = XZ_SDK_UI_ABSENT; model.sdk.foreground = 0;
    sdk_takeover(xz_sdk_ui_session_step(&sdk_session, 0, model.fb_takeover));
    pthread_mutex_unlock(&ui_mutex);
}

static void ram_apply_locked(int deck,const struct xz_ram_status *src,const struct xz_audio_status *audio) {
    struct xz_ram_status s=*src;
    struct xz_ui_ram *r=&model.deck[deck].ram;
    switch(s.state){
    case XZ_RAM_EMPTY:r->state=XZ_UI_RAM_EMPTY;break;
    case XZ_RAM_LOADING:r->state=XZ_UI_RAM_LOADING;break;
    case XZ_RAM_READY:r->state=XZ_UI_RAM_READY;break;
    case XZ_RAM_ERROR:r->state=XZ_UI_RAM_ERROR;break;
    case XZ_RAM_DETACHED:r->state=XZ_UI_RAM_DETACHED;break;
    default:r->state=XZ_UI_RAM_UNAVAILABLE;break;}
    r->copied=s.copied;r->bytes=s.bytes;r->retained_stems_bytes=0;
    r->reason=s.reason;r->phase=s.phase;r->key=s.key;r->supported=s.supported;
    r->route_up=s.route_up;r->source_current=s.source_current;r->can_request=s.can_request;r->can_release=s.can_release;
    r->retained_assets=s.retained_assets;r->software=deck>=2;
    s.message[sizeof(s.message)-1]=0;snprintf(r->message,sizeof(r->message),"%s",s.message);
    if(deck<2&&(s.state==XZ_RAM_READY||s.state==XZ_RAM_DETACHED)){
        struct xz_audio_status local={0};
        const struct xz_audio_status *a=audio;
        if(!a){xz_audio_get_status(deck,&local);a=&local;}
        /* A store holding part of a track still builds from the stick: only stems that need it no more count here. */
        r->retained_stems_bytes=a->stems_whole?a->retained_stems_bytes:0;
        snprintf(r->message,sizeof(r->message),"ORIGINAL IN RAM / %s",r->retained_stems_bytes?"PREPARED STEMS IN RAM":"STEMS STILL NEED USB");
    }
}
static void ram_refresh(int deck) {
    struct xz_ram_status s;memset(&s,0,sizeof(s));
    /* This runs for every frame: never wait for a RAM worker. A busy lock keeps the previous model. */
    if(xz_ram_deck_status_try){if(!xz_ram_deck_status_try((unsigned)deck,&s))return;}
    else if(xz_ram_deck_status)xz_ram_deck_status((unsigned)deck,&s);
    else if(deck<2)xz_ram_status(deck,&s);
    ram_apply_locked(deck,&s,NULL);
}

/* The worker copies asynchronously; these only start, stop or free it and report the next step. */
static void ram_action(const struct xz_ui_action *a) {
    int deck=a->deck;
    if(deck<0||deck>=4)return;
    enum xz_ram_command command=a->kind==XZ_UI_RAM_REQUEST?XZ_RAM_LOAD:a->kind==XZ_UI_RAM_CANCEL?XZ_RAM_CANCEL:XZ_RAM_RELEASE;
    enum xz_ram_result result=XZ_RAM_REFUSED;
    if(xz_ram_deck_command)result=xz_ram_deck_command((unsigned)deck,command,&a->ram_key);
    else if(deck<2){
        int rc=command==XZ_RAM_LOAD?xz_ram_request(deck):command==XZ_RAM_CANCEL?xz_ram_cancel(deck):xz_ram_release(deck);
        result=rc?XZ_RAM_REFUSED:XZ_RAM_ACCEPTED;
    }
    const char *message=result==XZ_RAM_ACCEPTED?(command==XZ_RAM_LOAD?"RAM COPY QUEUED":command==XZ_RAM_CANCEL?"COPY CANCELLATION REQUESTED":"RAM RELEASE REQUESTED"):
        result==XZ_RAM_ALREADY_HELD?"RAM ATTACHMENT COMPLETED; COPY RETAINED":result==XZ_RAM_STALE?"TRACK CHANGED; CHECK THE SELECTED DECK":
        result==XZ_RAM_ROUTE_DOWN?"CONNECT THE FOUR-DECK AUDIO ROUTE":result==XZ_RAM_SOURCE_MISSING?"LOAD A CURRENT USB TRACK":"RAM REQUEST REFUSED; CHECK STATUS";
    snprintf(ui.notice,sizeof(ui.notice),"DECK %d: %s",deck+1,message);
    ram_refresh(deck);
}

static uint64_t network_request_id;
static void network_apply(const struct xz_ui_action *a) {
    if(a->phase!=XZ_UI_PRESS)return;
    struct xz_net_command command={.request_id=++network_request_id};
    if(a->kind==XZ_UI_NETWORK_DETECT)command.kind=XZ_NET_CMD_DETECT;
    else if(a->kind==XZ_UI_NETWORK_APPLY){
        if(a->network_revision!=ui.network.revision){snprintf(ui.notice,sizeof ui.notice,"Network draft changed; review again");return;}
        command.kind=XZ_NET_CMD_APPLY_TRIAL;
        if(!xz_ui_network_take_apply(&ui,&model,a,&command.body.apply)){snprintf(ui.notice,sizeof ui.notice,"Network review paint/gesture changed; review again");return;}
    }else if(a->kind==XZ_UI_NETWORK_REVERT){command.kind=XZ_NET_CMD_REVERT;command.body.trial_id=model.network.trial_id;}
    else if(a->kind==XZ_UI_NETWORK_CANCEL){command.kind=XZ_NET_CMD_CANCEL;command.body.trial_id=model.network.trial_id;}
    else if(a->kind==XZ_UI_NETWORK_STEP&&a->index==XZ_NETWORK_VERIFY){command.kind=XZ_NET_CMD_VERIFY;command.body.trial_id=model.network.trial_id;}
    else return;
    enum xz_net_result result=xz_net_runtime_submit?xz_net_runtime_submit(&command):XZ_NET_NEEDS_BACKEND;
    if(result!=XZ_NET_OK)snprintf(ui.notice,sizeof ui.notice,"%s",xz_net_result_text(result));
    else if(a->kind==XZ_UI_NETWORK_REVERT||a->kind==XZ_UI_NETWORK_APPLY){
        int dhcp=0;
        if(a->kind==XZ_UI_NETWORK_APPLY)for(unsigned i=0;i<command.body.apply.policy.count;i++)
            if(command.body.apply.policy.order[i].mode==XZ_NET_DHCP)dhcp=1;
        saved_network_dhcp=dhcp;if(xz_net_runtime_set_dhcp)xz_net_runtime_set_dhcp(dhcp);settings_queue();
    }
}
static void support_refresh(void) {
    if (xz_support_read) xz_support_read(&model.support, 0);
}
/* What REPORT AN ISSUE adds to the DJ's answers: the interface, the screen under MODS, the deck view, the error codes
   on screen and the settings with the diary's fingerprint of them. Enums and numbers only. */
static void support_context_locked(struct xz_support_report *r){
    struct xz_settings s=settings_snapshot();
    r->ui_interface=model.ui_interface==XZ_UI_INTERFACE_MODERN;
    r->before=report_before;
    r->deck_view=model.deck_view>=0&&model.deck_view<=2?model.deck_view:0;
    unsigned errors=xz_ui_counter_errors(&model);
    for(int d=0;d<2;d++)r->alert[d]=(errors>>d&1)&&xz_diary_error_code?xz_diary_error_code(model.counter_error[d].code):0;
    r->alert[2]=xz_ui_stock_window_notice(&model)?stock_window_code(model.stock_window):0;
    r->have_settings=1;
    r->settings[0]=!!s.stems;r->settings[1]=!!s.gate;r->settings[2]=s.ui_interface;r->settings[3]=s.classic_theme;
    r->settings[4]=s.deck_view;r->settings[5]=!!s.browse_preview;
    char text[1024];int n=xz_settings_format(&s,text,sizeof text);
    if(n>0&&sha256_init&&sha256_update&&sha256_final){
        SHA256_CTX hash;unsigned char digest[32];static const char hex[]="0123456789abcdef";
        sha256_init(&hash);sha256_update(&hash,(unsigned char *)text,(size_t)n);sha256_final(&hash,digest);
        for(int i=0;i<32;i++){r->settings_sha256[2*i]=hex[digest[i]>>4];r->settings_sha256[2*i+1]=hex[digest[i]&15];}
        r->settings_sha256[64]=0;
    }
}
static void support_apply(const struct xz_ui_action *a) {
    struct xz_support_request_args req;
    if (!xz_ui_support_take_request(&ui, &model, a, &req)) return;
    if (req.op == XZ_SUPPORT_OP_REPORT) support_context_locked(&req.report);
    if (!xz_support_request || xz_support_request(&req) != 0) {
        if (xz_support_read) xz_support_read(&model.support, 0);
        if (model.support.status[0]) snprintf(ui.notice, sizeof ui.notice, "%.95s", model.support.status);
    } else if (xz_support_read) {
        xz_support_read(&model.support, 0);
    }
}
static void deck_view_apply(int view);
enum game { GAME_NONE, GAME_LAB, GAME_RIDER, GAME_ARCADE };
static enum game game_locked(void);
static void apply(void *context, const struct xz_ui_action *actions, size_t count) {
    if(count){__atomic_add_fetch(&xz_mods_touch_diagnostic_v1.actions,(uint32_t)count,__ATOMIC_RELAXED);
        __atomic_store_n(&xz_mods_touch_diagnostic_v1.last_action,(uint32_t)actions[count-1].kind,__ATOMIC_RELAXED);}

    (void)context;
    for (size_t i = 0; i < count; i++) {
        const struct xz_ui_action *a = &actions[i];
        if(a->kind==XZ_UI_PRO_DJ_LINK){
            model.pro_dj_link_decks=a->value!=0;
            if(xz_djlink_runtime_set_enabled)xz_djlink_runtime_set_enabled(model.pro_dj_link_decks);
            settings_queue();continue;
        }
        if(a->kind==XZ_UI_ABLETON_LINK){
            model.ableton_link=a->value!=0?XZ_ABLETON_LINK_SEND:XZ_ABLETON_LINK_OFF;
            if(xz_link_runtime_set_enabled)xz_link_runtime_set_enabled(model.ableton_link);
            settings_queue();continue;
        }
        if(xz_ui_network_kind(a->kind)){network_apply(a);continue;}
        if(xz_ui_support_kind(a->kind)){support_apply(a);continue;}
        if (xz_sdk_ui_kind(a->kind)) { sdk_apply(a); continue; }
        if (sdk_refuses_game(a)) continue;
        /* Games are an optional extra (games_gate.h). Not installed: say so, start nothing. */
        if(!XZ_GAMES_ON()&&(a->kind==XZ_UI_GAME_SELECT||a->kind==XZ_UI_MYHOUSE_CHECK||a->kind==XZ_UI_GLYPH_RUN_OPEN||
           a->kind==XZ_UI_RHYTHM_LAB_OPEN||a->kind==XZ_UI_WAVE_RIDER_OPEN||a->kind==XZ_UI_ARCADE_OPEN||a->kind==XZ_UI_WAD_SCAN||
           a->kind==XZ_UI_DOOM_CHECK||a->kind==XZ_UI_DOOM_START||a->kind==XZ_UI_MYHOUSE_START)){
            snprintf(ui.notice,sizeof(ui.notice),"GAMES ARE NOT INSTALLED");
        }else
        switch (a->kind) {
        case XZ_UI_ROUTE_RESCAN:
            /* Wakes the connector only (D10); its status says SCANNING at once, so the menus show it now. */
            if(xz_extra_decks_rescan)xz_extra_decks_rescan();
            route_refresh_locked();
            break;
        case XZ_UI_PC_SETUP:case XZ_UI_PC_CHECK:case XZ_UI_PC_TEST:case XZ_UI_PC_CONFIRM:case XZ_UI_PC_TOGGLE:
            pc_apply(a);break;
        case XZ_UI_PROFILE:
            /* Opening the list reads the USBs again so a just-inserted stick shows. */
            if(a->value&&xz_dj_runtime_rescan)xz_dj_runtime_rescan();
            break;
        case XZ_UI_PROFILE_CHECK:
            if(xz_dj_runtime_rescan)xz_dj_runtime_rescan();
            break;
        case XZ_UI_PROFILE_PICK:
            if(xz_dj_runtime_pick)xz_dj_runtime_pick(a->index);
            break;
        /* The editor: the image list follows the USB it saves to; a picked image is rendered for review. */
        case XZ_UI_PROFILE_EDIT_OPEN:case XZ_UI_LOGO_RESCAN:
            if(xz_dj_runtime_images)xz_dj_runtime_images(ui.edit_usb);
            break;
        case XZ_UI_EDIT_STEP:
            if(a->index==XZ_UI_EDIT_LOGO&&model.dj&&model.dj->images_usb!=ui.edit_usb&&xz_dj_runtime_images)xz_dj_runtime_images(ui.edit_usb);
            break;
        case XZ_UI_LOGO_PICK:
            if(a->index>=0&&xz_dj_runtime_preview)xz_dj_runtime_preview(a->index);
            break;
        case XZ_UI_PROFILE_SAVE:
            if(xz_dj_runtime_save)xz_dj_runtime_save(&ui);
            break;
        case XZ_UI_METRICS_TOGGLE:
            model.metrics_enabled=!model.metrics_enabled;
            memset(&model.metrics,0,sizeof(model.metrics));
            if(xz_metrics_enable)xz_metrics_enable(model.metrics_enabled);
            xz_native_skin_request_repaint();
            break;
        case XZ_UI_METRICS_SETUP_OPEN:
            xz_ui_navigate(&ui,XZ_UI_METRICS_SETUP);ui.metrics_step=0;
            panel_show_locked();break;
        case XZ_UI_METRICS_CHECK:
            if(!xz_metrics_start||xz_metrics_start()){
                snprintf(ui.notice,sizeof(ui.notice),"SAMPLER MISSING: REBUILD USB LOADER WITH CURRENT XZ MODS");break;
            }
            model.metrics_enabled=1;if(xz_metrics_enable)xz_metrics_enable(1);
            if(ui.metrics_step<3){ui.metrics_step++;break;}
            if(xz_metrics_snapshot)xz_metrics_snapshot(&model.metrics);
            if(xz_metrics_fresh(&model.metrics,xz_game_milliseconds())&&(model.metrics.valid&3)==3){
                snprintf(ui.notice,sizeof(ui.notice),model.metrics.valid&4?"CPU / RAM / SOC SENSOR LIVE":"CPU / RAM LIVE; SOC SENSOR NOT EXPOSED");
                panel_hide_locked(0);
            }else snprintf(ui.notice,sizeof(ui.notice),"WAIT ONE SECOND, THEN LIVE VERIFY AGAIN");
            break;
        case XZ_UI_LOCAL_STEM_SETUP_OPEN:
            xz_ui_navigate(&ui,XZ_UI_LOCAL_STEM_SETUP);ui.deck=a->deck>=0&&a->deck<2?a->deck:0;
            refresh_local();ui.stem_setup_step=!audio_available?0:(model.enabled&XZ_UI_STEM)?2:1;
            panel_show_locked();inline_layout_publish();break;
        case XZ_UI_LOCAL_STEM_SETUP_STEP: {
            int deck=ui.deck>=0&&ui.deck<2?ui.deck:0;
            if(model.deck[deck].pc_stems.source!=XZ_UI_SOURCE_LOCAL){xz_ui_navigate(&ui,XZ_UI_PC_STEMS);break;}
            refresh_local();
            if(!audio_available){snprintf(ui.notice,sizeof(ui.notice),"STEM ENGINE MISSING / UPDATE USB LOADER IN XZ MODS");break;}
            if(a->index==0){ui.stem_setup_step=(model.enabled&XZ_UI_STEM)?2:1;snprintf(ui.notice,sizeof(ui.notice),"%s",xz_ui_usb_next_step(xz_ui_usb_blocked(&model,deck)));}
            else if(a->index==1){requested_stems=1;model.enabled|=XZ_UI_STEM;stems_set_enabled(1);levels(0);levels(1);ui.stem_setup_step=2;settings_queue();refresh_local();}
            /* Live verify means a prepared track is actually playing stems, not just an engine present. */
            else if((model.deck[deck].ready&XZ_UI_STEM)&&audio_status[deck].prepared&&audio_status[deck].state==XZ_AUDIO_EXPERIMENTAL_READY){panel_hide_locked(1);inline_redraw_pending=1;}
            else snprintf(ui.notice,sizeof(ui.notice),"%s",model.deck[deck].stem_error&&*model.deck[deck].stem_error?
                model.deck[deck].stem_error:xz_ui_usb_next_step(xz_ui_usb_blocked(&model,deck)));
            inline_layout_publish();break;
        }
        case XZ_UI_UNAVAILABLE:
            if(a->index==XZ_UI_STEM){xz_ui_navigate(&ui,XZ_UI_LOCAL_STEM_SETUP);ui.stem_setup_step=0;panel_show_locked();inline_layout_publish();}
            if(a->index&(XZ_UI_KEY|XZ_UI_KEYSYNC)){
                if(takeover_on_screen()||game_locked()!=GAME_NONE){
                    snprintf(ui.notice,sizeof(ui.notice),"LEAVE VJ.TOOLS VIEW TO SET UP KEYS");
                    break;
                }
                if(touch.visible||(xz_shell_runtime_mods_open&&xz_shell_runtime_mods_open())){
                    panel_hide_locked(1);inline_layout_publish();xz_native_skin_request_repaint();
                }
                play_key_open_locked(a->deck>=0&&a->deck<4?a->deck:0);play_key.setup=1;play_key.down=0;
                play_key_dirty=1;__atomic_store_n(&play_key_visible,1,__ATOMIC_RELEASE);
            }
            break;
        case XZ_UI_GAME_SELECT:
            if(a->index==0){xz_ui_navigate(&ui,XZ_UI_DOOM_FILES);xz_doom_browser_scan();}
            else if(xz_doom_choose_game(1)==0)xz_ui_navigate(&ui,XZ_UI_DOOM);
            else {xz_ui_navigate(&ui,XZ_UI_DOOM_FILES);snprintf(ui.notice,sizeof(ui.notice),"DOWNLOAD %s IN THE WINDOWS APP, THEN COPY TO USB",a->index==1?"CHEX QUEST":"DOOM");}
            break;
        case XZ_UI_MYHOUSE_CHECK: {
            struct stat engine;
            int found=stat("/dev/shm/gzdoom-xz",&engine)==0&&S_ISREG(engine.st_mode);
            snprintf(ui.notice,sizeof(ui.notice),"%s",found?"NATIVE ENGINE FOUND / SELECT GAME DATA ON USB":"NATIVE GZDOOM ENGINE IS NOT INSTALLED YET");
            break;
        }
        case XZ_UI_GLYPH_RUN_OPEN:
        case XZ_UI_RHYTHM_LAB_OPEN:
            if(xz_doom_running()){snprintf(ui.notice,sizeof(ui.notice),"EXIT DOOM BEFORE RHYTHM LAB");break;}
            play_key.open=0;play_key_dirty=1;__atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);
            lab_previous_takeover=model.fb_takeover;model.fb_takeover=0;
            __atomic_store_n(&fb_takeover_active,0,__ATOMIC_RELEASE);xz_game_nav_reset(&game_nav);if(a->kind==XZ_UI_GLYPH_RUN_OPEN)xz_rhythm_lab_open_glyph(xz_game_milliseconds());else xz_rhythm_lab_open(xz_game_milliseconds());
            arcade_input_publish_locked();xz_native_touch_visible(&touch,1);__atomic_store_n(&visible,1,__ATOMIC_RELEASE);break;
        case XZ_UI_WAVE_RIDER_OPEN:
            if(xz_doom_running()){snprintf(ui.notice,sizeof(ui.notice),"EXIT DOOM BEFORE STARTING WAVE RIDER");break;}
            play_key.open=0;play_key_dirty=1;__atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);
            wave_rider_previous_takeover=model.fb_takeover;model.fb_takeover=0;
            __atomic_store_n(&fb_takeover_active,0,__ATOMIC_RELEASE);
            xz_game_nav_reset(&game_nav);xz_wave_rider_open(xz_game_milliseconds());arcade_input_publish_locked();
            xz_native_touch_visible(&touch,1);__atomic_store_n(&visible,1,__ATOMIC_RELEASE);
            break;
        case XZ_UI_ARCADE_OPEN:
            if(xz_doom_running()){snprintf(ui.notice,sizeof(ui.notice),"EXIT DOOM BEFORE STARTING BEAT ARCADE");break;}
            play_key.open=0;play_key_dirty=1;__atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);
            if(!arcade.initialized)xz_arcade_init(&arcade,xz_game_milliseconds());
            arcade.last_ms=xz_game_milliseconds();
            arcade_previous_takeover=model.fb_takeover;model.fb_takeover=0;
            __atomic_store_n(&fb_takeover_active,0,__ATOMIC_RELEASE);
            arcade_present=1;arcade_input_publish_locked();arcade_opening_touch=1;arcade.touch_down=1;xz_game_nav_reset(&game_nav);
            xz_native_touch_visible(&touch,1);__atomic_store_n(&visible,1,__ATOMIC_RELEASE);
            break;
        case XZ_UI_PANEL:
            xz_native_skin_request_repaint();
            if(ui.page==XZ_UI_DOOM_FILES)xz_doom_browser_scan();
            break;
        case XZ_UI_WAD_SCAN:xz_doom_browser_scan();break;
        case XZ_UI_WAD_SELECT:xz_doom_browser_select(a->index,ui.notice);break;
        case XZ_UI_WAD_CLEAR:xz_doom_browser_clear_map();break;
        case XZ_UI_WAD_PAGE:
            ui.wad_offset+=a->index*6;if(ui.wad_offset<0)ui.wad_offset=0;
            break;
        case XZ_UI_UPDATE_CHECK:
            xz_update_read(&model.update);
    support_refresh();
            if(!model.update.ready || (ui.page!=XZ_UI_UPDATE_SETUP&&model.update.phase==XZ_UPDATE_ERROR)){xz_ui_navigate(&ui,XZ_UI_UPDATE_SETUP);snprintf(ui.notice,sizeof(ui.notice),"DETECT THE UPDATE SERVER IN SETUP");}
            else xz_update_request(0);
            break;
        case XZ_UI_UPDATE_INSTALL:
            xz_update_read(&model.update);
    support_refresh();
            if(model.update.phase==XZ_UPDATE_AVAILABLE)xz_update_request(1);
            else snprintf(ui.notice,sizeof(ui.notice),"CHECK FOR AN AVAILABLE UPDATE FIRST");
            break;
        case XZ_UI_UPDATE_ROLLBACK:xz_update_request(2);break;
        case XZ_UI_DOOM_CHECK:
            model.doom_ready=xz_doom_ready();
            snprintf(ui.notice,sizeof(ui.notice),"%s",model.doom_ready?"ENGINE + WAD FOUND / READY TO START":"GAME FILES MISSING / REBUILD YOUR DOOM USB");
            break;
        case XZ_UI_DOOM_START:
            if(!xz_doom_ready()) { xz_ui_navigate(&ui,XZ_UI_DOOM_SETUP); break; }
            if(xz_doom_launch()) { snprintf(ui.notice,sizeof(ui.notice),"DOOM COULD NOT START / CHECK USB"); break; }
            doom_previous_takeover=model.fb_takeover; doom_phase=1; doom_launched_at=xz_game_milliseconds();
            model.fb_takeover=1; __atomic_store_n(&fb_takeover_active,1,__ATOMIC_RELEASE);
            xz_native_touch_visible(&touch,0); __atomic_store_n(&visible,0,__ATOMIC_RELEASE);
            break;
        case XZ_UI_STEMS_OVERLAY:
            /* The STEMS button in a 4 DECKS view steps the stem buttons' place: panel, each waveform, hidden; the
               2 DECKS layout stays as it is (wave_viewport.h xz_stems_press). */
            if(a->index==XZ_UI_STEMS_BUTTON){
                enum xz_stems_press press=xz_stems_press(model.ui_interface==XZ_UI_INTERFACE_MODERN,
                    xz_deck_layout_get()!=XZ_LAYOUT_TWO,(modern_display.hidden_parts&XZ_HIDE_FOUR_STEMS)!=0,
                    (modern_display.hidden_parts&XZ_FOUR_STEMS_LANES)!=0);
                if(press!=XZ_STEMS_PRESS_STEP){
                    int shows=press==XZ_STEMS_PRESS_PANEL||press==XZ_STEMS_PRESS_LANES;
                    if(shows||press==XZ_STEMS_PRESS_HIDE)modern_display.hidden_parts=
                        (modern_display.hidden_parts&~(XZ_HIDE_FOUR_STEMS|XZ_FOUR_STEMS_LANES))|
                        (press==XZ_STEMS_PRESS_HIDE?XZ_HIDE_FOUR_STEMS:press==XZ_STEMS_PRESS_LANES?XZ_FOUR_STEMS_LANES:0);
                    stems_notice_locked(shows&&!requested_stems&&!pc_present?
                        "STEM ROWS SHOW ONCE STEMS ARE ON IN MODS":xz_stems_press_notice(press));
                    xz_native_skin_request_repaint();
                    break;
                }
            }
            /* MODERN has its own layout (the shell draws it); CLASSIC's native rows keep stems_overlay. */
            /* A MODERN layout picture carries its layout (value = layout + 1); the STEMS button steps. */
            if(model.ui_interface==XZ_UI_INTERFACE_MODERN){
                int pick=(int)a->value-1;
                model.modern_stems=pick>=0&&xz_modern_stems_position(pick)>=0?pick:xz_modern_stems_next(model.modern_stems);
                break;
            }
            model.stems_overlay=xz_wave_layout_next(model.stems_overlay);
            stem_layout_actions++;stem_layout_revision++;stem_layout_origin="layout-control";
            inline_redraw_pending=1;
            if(inline_contact){
                struct xz_ui_action ignored[XZ_UI_ACTIONS];xz_ui_cancel(&inline_ui,ignored);inline_cancelled=1;
            }
            inline_layout_publish();
            break;
        case XZ_UI_STEM_ORDER:
            model.stem_order=(model.stem_order+1)%XZ_STEM_ORDER_COUNT;pads.order=model.stem_order;
            inline_redraw_pending=1;
            if(inline_contact){
                struct xz_ui_action ignored[XZ_UI_ACTIONS];xz_ui_cancel(&inline_ui,ignored);inline_cancelled=1;
            }
            snprintf(ui.notice,sizeof(ui.notice),"STEM ORDER: %s%s",xz_stem_order_name(model.stem_order),
                model.deck[0].stem_count==4||model.deck[1].stem_count==4?" +BASS":"");
            break;
        case XZ_UI_CLOSE:
            if(xz_shell_runtime_close_mods)xz_shell_runtime_close_mods();
            ui.history_count=0;
            xz_native_skin_request_repaint();
            xz_native_touch_visible(&touch, 0);
            shell_return_arm_locked();
            __atomic_store_n(&visible, 0, __ATOMIC_RELEASE);
            break;
        case XZ_UI_RAM_DECK:
            if(a->index>=0&&a->index<4)ui.ram_deck=a->index;
            break;
        case XZ_UI_RAM_SETUP_STEP:
            for(int deck=0;deck<4;deck++)ram_refresh(deck);
            break;
        case XZ_UI_RAM_CHOOSE:
            if(xz_shell_runtime_key_setup_load&&xz_shell_runtime_key_setup_load(a->deck)){
                shell_key_setup_active=1;
                xz_native_touch_visible(&touch,0);shell_return_arm_locked();__atomic_store_n(&visible,0,__ATOMIC_RELEASE);
                ui.ram_setup=1;ui.ram_step=1;
            }else snprintf(ui.notice,sizeof(ui.notice),"Track browser unavailable; check the loaded source.");
            break;
        case XZ_UI_DECK:
            if (a->index >= 0 && a->index < 2) { ui.deck = a->index; inline_ui.deck = a->index; }
            break;
        case XZ_UI_RAM_REQUEST:
        case XZ_UI_RAM_CANCEL:
        case XZ_UI_RAM_RELEASE:
            ram_action(a);
            break;
        case XZ_UI_ENABLE:
            if (a->index == XZ_UI_TRACKLIST) { tracklist_apply_locked(a->value != 0); break; }
            if (a->index == XZ_UI_LIVE_STEMS) { live_stems_apply_locked(a->value != 0); break; }
            if (a->index == XZ_UI_GATE || a->index == XZ_UI_SMART ||
                (a->index == XZ_UI_STEM && audio_available)) {
                uint32_t next = a->value != 0 ? model.enabled | (uint32_t)a->index : model.enabled & ~(uint32_t)a->index;
                if (a->index == XZ_UI_STEM) {
                    requested_stems = a->value != 0;
                    stems_set_enabled(a->value != 0); model.enabled = next;
                    if (a->value != 0) { levels(0); levels(1); }
                    for(int deck=0;deck<2;deck++)model.deck[deck].usb_reason=usb_stem_reason(&audio_status[deck]);
                }
                else if (xz_runtime_set_cues(!!(next & XZ_UI_GATE), !!(next & XZ_UI_SMART)) == 0) model.enabled = next;
            }
            break;
        case XZ_UI_STEM_PAD_CONFIG:
            if(a->index>=0&&a->index<8){model.stem_bank=a->index/4;pads.bank=model.stem_bank;}break;
        case XZ_UI_STEM_BANK:
            if(a->index>=0&&a->index<=1){model.stem_bank=a->index;pads.bank=a->index;}break;
        case XZ_UI_LEVEL:
            if (extra_stem_control(a->deck,XZ_UI_LEVEL,a->index,a->value)) break;
            if (local_stem_source(a->deck) && a->index >= 0 && a->index < xz_stem_count(model.deck[a->deck].stem_count)) {
                if (a->value > 0) {
                    pads.muted[a->deck] &= ~(1u << a->index);
                    model.deck[a->deck].muted = pads.muted[a->deck];
                }
                model.deck[a->deck].levels[a->index] = a->value; levels(a->deck);
                inline_redraw_pending=1;
            }
            break;
        case XZ_UI_MUTE:
            if (a->deck>=2) { if (a->phase == XZ_UI_PRESS) (void)extra_stem_control(a->deck,XZ_UI_MUTE,a->index,0); break; }
            if (local_stem_source(a->deck) && a->index >= 0 && a->index < xz_stem_count(model.deck[a->deck].stem_count)) {
                if (a->phase != XZ_UI_PRESS) break;
                pads.muted[a->deck] ^= 1u << a->index;
                model.deck[a->deck].muted = pads.muted[a->deck];
                levels(a->deck);
                inline_redraw_pending=1;
            }
            break;
        case XZ_UI_BYPASS:
            if (extra_stem_control(a->deck,XZ_UI_BYPASS,0,a->value)) break;
            if (local_stem_source(a->deck)) { model.deck[a->deck].bypass = a->value != 0; levels(a->deck); inline_redraw_pending=1; }
            break;
        case XZ_UI_BAND_COLOR:
            if(a->index>=0&&a->index<3&&a->value>=0&&a->value<XZ_BAND_COLOR_CHOICES){
                model.band_colors[a->index]=(int)a->value;wave_configure();
            }
            break;
        case XZ_UI_BAND_COLORS_RESET:
            memset(model.band_colors,0,sizeof model.band_colors);wave_configure();break;
        case XZ_UI_SHELL_BROWSE_COLUMNS:
            if(a->value>=0&&a->value<=4095&&a->value==(int)a->value)modern_browse_columns=(int)a->value;
            break;
        case XZ_UI_SHELL_DISPLAY: {
            int value=(int)a->value;
            if(a->value!=value||value<0)break;
            switch(a->index){
            case XZ_SHELL_SET_WAVE_COLOR:if(value<=3)modern_display.modern_wave_color=value;break;
            case XZ_SHELL_SET_WAVE_POSITION:if(value<=1)modern_display.wave_position=value;break;
            case XZ_SHELL_ITEM_KEY_DISPLAY:if(value<=2)modern_display.key_display=value;break;
            case XZ_SHELL_ITEM_WAVE_ZOOM:if(value<=6)modern_display.wave_zoom=value;break;
            case XZ_SHELL_ITEM_USB_COLORS:if(value<=2)modern_display.usb_colors=value;break;
            case XZ_SHELL_ITEM_MODE_LAMPS:case XZ_SHELL_ITEM_QUANTIZE_LAMP:
            case XZ_SHELL_ITEM_BYPASS_BUTTON:case XZ_SHELL_ITEM_WAVE_TITLES:
            case XZ_SHELL_ITEM_ARTWORK: {
                int bit=a->index==XZ_SHELL_ITEM_MODE_LAMPS?0:a->index==XZ_SHELL_ITEM_QUANTIZE_LAMP?1:
                    a->index==XZ_SHELL_ITEM_BYPASS_BUTTON?2:a->index==XZ_SHELL_ITEM_WAVE_TITLES?3:5;
                if(value<=1)modern_display.hidden_parts=(modern_display.hidden_parts&~(1<<bit))|(value<<bit);
                break;}
            default:break;
            }
            break;}
        case XZ_UI_STEM_COLOR:
            if(a->index>=0&&a->index<3&&a->value>=0&&a->value<XZ_STEM_COLOR_CHOICES){
                model.stem_colors[a->index]=(int)a->value;wave_configure();
            }
            break;
        case XZ_UI_STEM_COLORS_RESET:
            memset(model.stem_colors,0,sizeof(model.stem_colors));wave_configure();break;
        case XZ_UI_SET_THEME:
            if (a->index >= 0 && a->index < XZ_CLASSIC_THEME_COUNT) {model.classic_theme = a->index;appearance_changed();}
            break;
        case XZ_UI_SET_INTERFACE:
            if (a->index == XZ_INTERFACE_CLASSIC || a->index == XZ_INTERFACE_MODERN) {
                model.ui_interface = a->index;appearance_changed();
                snprintf(ui.notice, sizeof(ui.notice), "%s", a->index == XZ_INTERFACE_MODERN ? "INTERFACE: MODERN" : "INTERFACE: CLASSIC");
            }
            break;
        case XZ_UI_SET_MODERN_THEME:
            if (a->index >= 0 && a->index < XZ_MODERN_THEME_COUNT) model.modern_theme = a->index;
            break;
        case XZ_UI_FOUR_WAVE_ORDER: /* retired rows: DECK VIEW replaced them; 0 number order, 1 mixer order */
            if(a->value==0||a->value==1){
                deck_view_apply(a->value!=0?XZ_LAYOUT_MIXER:XZ_LAYOUT_FOUR);
                snprintf(ui.notice,sizeof(ui.notice),"DECK VIEW: %s",xz_deck_layout_name(model.deck_view));
            }
            break;
        case XZ_UI_LANGUAGE:
            if(a->value>=0&&a->value<15&&(float)(int)a->value==a->value){model.controller_locale=(unsigned)a->value;settings_queue();}
            break;
        case XZ_UI_DECK_VIEW:
            if(a->value>=0&&a->value<XZ_DECK_VIEW_COUNT&&(float)(int)a->value==a->value){
                deck_view_apply((int)a->value);
                snprintf(ui.notice,sizeof(ui.notice),"DECK VIEW: %s",xz_deck_layout_name(model.deck_view));
            }
            break;
        case XZ_UI_SHELL_LOOK:{
            /* A MODERN play-screen part the shell owns: it applies and saves it; WAVEFORM COLOURS also sets the
               panel's own waveform mode (STOCK and RGB follow the player's colour, 3-BAND and STEMS are MODS's). */
            int choice=(int)a->value;
            if(!xz_shell_runtime_look_set||!xz_shell_runtime_look_set(a->index,choice)){snprintf(ui.notice,sizeof(ui.notice),"%s","THAT PART DID NOT CHANGE");break;}
            if(a->index==XZ_UI_LOOK_WAVE_COLOR){
                model.wave_mode=choice==XZ_UI_WAVE_STEMS?2:choice==XZ_UI_WAVE_3BAND?1:0;wave_configure();settings_queue();
                static const char *const names[XZ_UI_WAVE_COLORS]={"STOCK","RGB","3-BAND","STEMS"};
                snprintf(ui.notice,sizeof(ui.notice),"WAVEFORM: %s",choice>=0&&choice<XZ_UI_WAVE_COLORS?names[choice]:"STOCK");
            }
            if(xz_shell_runtime_look)xz_shell_runtime_look(&model.modern_look);
            break;}
        case XZ_UI_OPEN_UTILITY:
            /* The player's own settings: MODS steps aside (it reopens where it was) and the shell shows UTILITY. */
            if(!xz_shell_runtime_show_utility||!xz_shell_runtime_show_utility()){snprintf(ui.notice,sizeof(ui.notice),"%s","UTILITY IS NOT AVAILABLE NOW");break;}
            xz_native_touch_visible(&touch,0);shell_return_arm_locked();__atomic_store_n(&visible,0,__ATOMIC_RELEASE);
            xz_native_skin_request_repaint();
            break;
        case XZ_UI_BROWSE_PREVIEW:
            if(a->value==0||a->value==1){
                model.browse_preview=(int)a->value;settings_queue();xz_native_skin_request_repaint();
            }
            break;
        case XZ_UI_WAVE_MODE:
            if (a->index >= 0 && a->index < XZ_WAVE_MODE_COUNT) {
                model.wave_mode = a->index;
                if(a->index>0)modern_display.modern_wave_color=a->index==2?3:2;
                wave_configure();
                snprintf(ui.notice, sizeof(ui.notice), "WAVEFORM: %s", a->index == 2 ? "STEMS" : a->index == 1 ? "3-BAND" : "STOCK");
            }
            break;
        case XZ_UI_JUMP_ENABLE:
            model.jump.enabled=a->value!=0;
            break;
        case XZ_UI_JUMP_SHIFT: model.jump.shift_page=1; break;
        case XZ_UI_JUMP_STEP: {
            int slot=ui.jump_edit_page*4+ui.jump_edit_pair;
            model.jump.sizes[slot]=xz_jump_step_size(model.jump.sizes[slot],a->index);
            break;
        }
        case XZ_UI_JUMP_SIZE:
            if(a->index>=0&&a->index<8&&a->value>=0&&a->value<XZ_JUMP_SIZES)
                model.jump.sizes[a->index]=(int)a->value;
            break;
        case XZ_UI_STEM_PAGE:
            if (a->index >= 0 && a->index < 4) model.stem_page = a->index;
            break;
        case XZ_UI_SHIFT_PAGES: model.shift_pages = 1; break;
        case XZ_UI_PAD_FEEDBACK: model.pad_feedback = a->value != 0; break;
        case XZ_UI_SHIFT_KEYSYNC: model.shift_keysync = 1; break;
        case XZ_UI_KEY_CHECK: {
            if(!play_key.open){
                if(takeover_on_screen()||game_locked()!=GAME_NONE){
                    snprintf(ui.notice,sizeof ui.notice,"LEAVE VJ.TOOLS VIEW TO SET UP KEYS");
                    break;
                }
                if(touch.visible||(xz_shell_runtime_mods_open&&xz_shell_runtime_mods_open())){
                    panel_hide_locked(1);inline_layout_publish();xz_native_skin_request_repaint();
                }
                play_key_open_locked(a->deck);play_key.down=0;play_key.setup=1;play_key.step=0;
                xz_play_key_changed(&play_key);play_key_dirty=1;__atomic_store_n(&play_key_visible,1,__ATOMIC_RELEASE);
            }
            struct xz_deck_key k;int have=deck_key_read(a->deck,&k,NULL);
            if(play_key.step==3&&(!have||!k.metadata_valid)){
                struct xz_extra_route r=xz_extra_decks_route?xz_extra_decks_route():(struct xz_extra_route){0};
                play_key.open=0;
                if(a->deck>=2&&!r.route_up){xz_ui_navigate(&ui,XZ_UI_FOUR_DECKS);panel_show_locked();}
                else if(xz_shell_runtime_key_setup_load&&xz_shell_runtime_key_setup_load(a->deck)){
                    shell_key_setup_active=1;
                    xz_native_touch_visible(&touch,0);shell_return_arm_locked();__atomic_store_n(&visible,0,__ATOMIC_RELEASE);
                }else {play_key.open=1;snprintf(ui.notice,sizeof ui.notice,"TRACK BROWSER UNAVAILABLE / RETRY");}
                play_key_dirty=1;__atomic_store_n(&play_key_visible,play_key.open,__ATOMIC_RELEASE);
            }
            int live=have&&k.playing_valid&&k.audio_state==XZ_KEY_AUDIO_APPLIED&&
                k.applied_revision==k.request_revision&&abs(k.desired_cents-k.applied_cents)<=1;
            snprintf(ui.notice,sizeof ui.notice,"%s",live?"PROCESSED KEY VERIFIED":
                have?"KEY PREPARED / PLAY TO VERIFY REQUEST":"CONNECT ROUTE / LOAD ANALYZED TRACK");
            if(live&&play_key.step==3){play_key.setup=0;xz_play_key_changed(&play_key);}
            break;
        }
        case XZ_UI_KEY_SYNC: sync_key(a->deck); break;
        case XZ_UI_BROWSE_COLUMN:
            if (!xz_key_browser_column_choose(model.browse_columns, a->index/4, a->index%4))
                snprintf(ui.notice, sizeof(ui.notice), "BROWSE COLUMNS UNCHANGED");
            break;
        case XZ_UI_BROWSE_KEY_PREFIX: model.browse_key_prefix = a->value != 0; break;
        case XZ_UI_BROWSE_TRAFFIC: model.browse_traffic = a->value != 0; break;
        case XZ_UI_KEY_FORMAT: if (a->index >= 0 && a->index <= 2){model.key_format = a->index;modern_display.key_display=a->index;} break;
        case XZ_UI_RAM_DEBUG:
            model.ram_debug=a->value!=0;
            __atomic_store_n(&xz_mods_ram_debug_v1.enabled,model.ram_debug,__ATOMIC_RELEASE);
            xz_native_skin_request_repaint();
            break;
        case XZ_UI_REKORDBOX_KEY: /* the retired switch: on = MODS MENU, off = the stock action */
            model.rekordbox_assign[0] = a->value != 0 ? XZ_REKORDBOX_MODS : XZ_REKORDBOX_STOCK;
            snprintf(ui.notice, sizeof(ui.notice), "BUTTON ABOVE LINK: %s", xz_ui_rekordbox_choice_name(model.rekordbox_assign[0]));
            break;
        case XZ_UI_REKORDBOX_ASSIGN: {
            int choice = (int)a->value;
            if ((a->index == 0 || a->index == 1) && choice >= 0 && choice < XZ_REKORDBOX_ACTIONS && (float)choice == a->value) {
                model.rekordbox_assign[a->index] = choice;
                snprintf(ui.notice, sizeof(ui.notice), "%s: %s", a->index ? "SHIFT + BUTTON ABOVE LINK" : "BUTTON ABOVE LINK", xz_ui_rekordbox_choice_name(choice));
            }
            break;
        }
        case XZ_UI_KEY_FEEDBACK:
            model.key_feedback = a->value != 0;
            __atomic_store_n(&xz_mods_key_feedback_proof_v1.enabled,model.key_feedback,__ATOMIC_RELEASE);
            break;
        case XZ_UI_KEY_SHIFT:
            key_request_locked(a->deck,a->index?XZ_KEY_STEP:XZ_KEY_RESET,a->index);
            break;
        case XZ_UI_TAKEOVER_TOGGLE:
            model.fb_takeover = !model.fb_takeover;
            __atomic_store_n(&fb_takeover_active, model.fb_takeover, __ATOMIC_RELEASE);
            snprintf(ui.notice, sizeof(ui.notice), "VJ.TOOLS VIEW %s", model.fb_takeover ? "ENABLED" : "DISABLED");
            break;
        case XZ_UI_TAKEOVER_ASSIGN:
            /* REKORDBOX (1) is retired: CONTROLS > BUTTONS gives that key VJ.TOOLS SCREEN. */
            if (a->index == XZ_TAKEOVER_LINK || a->index == XZ_TAKEOVER_ONSCREEN) {
                model.takeover_assign = a->index;
                snprintf(ui.notice, sizeof(ui.notice), "TAKEOVER KEY: %s", model.takeover_assign == XZ_TAKEOVER_LINK ? "LINK" : "ONSCREEN");
            }
            break;
        default:
            break; /* Unconnected capabilities remain disabled by the model. */
        }
        if (a->kind == XZ_UI_BAND_COLOR || a->kind == XZ_UI_BAND_COLORS_RESET || a->kind == XZ_UI_SHELL_DISPLAY || a->kind == XZ_UI_SHELL_BROWSE_COLUMNS || a->kind == XZ_UI_METRICS_TOGGLE || a->kind == XZ_UI_METRICS_CHECK || a->kind == XZ_UI_STEM_ORDER || a->kind == XZ_UI_STEM_COLOR || a->kind == XZ_UI_STEM_COLORS_RESET || a->kind == XZ_UI_STEM_PAD_CONFIG || a->kind == XZ_UI_STEMS_OVERLAY || a->kind == XZ_UI_STEM_BANK || a->kind == XZ_UI_JUMP_STEP || a->kind == XZ_UI_JUMP_ENABLE || a->kind == XZ_UI_JUMP_SHIFT || a->kind == XZ_UI_JUMP_SIZE || a->kind == XZ_UI_ENABLE || a->kind == XZ_UI_SET_THEME || a->kind == XZ_UI_SET_INTERFACE || a->kind == XZ_UI_SET_MODERN_THEME || a->kind == XZ_UI_WAVE_MODE ||
            a->kind == XZ_UI_STEM_PAGE || a->kind == XZ_UI_SHIFT_PAGES ||
            a->kind == XZ_UI_PAD_FEEDBACK || a->kind == XZ_UI_SHIFT_KEYSYNC || a->kind == XZ_UI_KEY_CHECK ||
            a->kind == XZ_UI_TAKEOVER_TOGGLE || a->kind == XZ_UI_TAKEOVER_ASSIGN ||
            a->kind == XZ_UI_BROWSE_COLUMN || a->kind == XZ_UI_BROWSE_KEY_PREFIX || a->kind == XZ_UI_BROWSE_TRAFFIC ||
            a->kind == XZ_UI_KEY_FORMAT || a->kind == XZ_UI_KEY_FEEDBACK || a->kind == XZ_UI_RAM_DEBUG ||
            a->kind == XZ_UI_REKORDBOX_KEY || a->kind == XZ_UI_REKORDBOX_ASSIGN) settings_queue(); /* DECK VIEW saves in deck_view_apply */
    }
}

/* Full-screen games take the same hardware keys as the menu: the encoder moves
   a focus ring over the game's on-screen controls and a push taps the focused
   one, BACK steps back inside the game and the menu key leaves it for MODS.
   Doom runs in its own process and receives these as queued menu keys. */
static enum game game_locked(void){
    if(xz_rhythm_lab_present())return GAME_LAB;
    if(xz_wave_rider_present())return GAME_RIDER;
    return arcade_present?GAME_ARCADE:GAME_NONE;
}
static void game_touch_locked(enum game g,int x,int y,int down,uint32_t now){
    if(g==GAME_LAB)xz_rhythm_lab_touch(x,y,down,now);
    else if(g==GAME_RIDER)xz_wave_rider_touch(x,y,down,now);
    else if(g==GAME_ARCADE)xz_arcade_touch(&arcade,x,y,down,now);
}
/* Leaves the game when the last input asked to, as the touch path does. */
static void game_settle_locked(enum game g,int arcade_was_music){
    if(g==GAME_LAB&&xz_rhythm_lab_leave_requested())rhythm_lab_to_dj();
    else if(g==GAME_RIDER&&xz_wave_rider_leave_requested())wave_rider_to_dj();
    else if(g==GAME_ARCADE&&arcade_leaving(arcade_was_music))arcade_to_dj();
}
static void game_push_locked(enum game g){
    int x,y,was_music=arcade.phase==XZ_ARCADE_MUSIC;uint32_t now=xz_game_milliseconds();
    if(!xz_game_nav_point(&game_nav,&x,&y))return;
    /* A release first clears the latch a game holds for the finger that opened
       it, which never lifts when the encoder opened the game. */
    game_touch_locked(g,-1,-1,0,now);
    if(g==GAME_ARCADE){arcade_opening_touch=0;arcade_touch_owned=0;}
    game_touch_locked(g,x,y,1,now);game_touch_locked(g,x,y,0,now);
    game_settle_locked(g,was_music);
}
static void game_back_locked(enum game g){
    int was_music=arcade.phase==XZ_ARCADE_MUSIC;uint32_t now=xz_game_milliseconds();
    if(g==GAME_LAB)xz_rhythm_lab_back(now);
    else if(g==GAME_RIDER)xz_wave_rider_back(now);
    else if(g==GAME_ARCADE)xz_arcade_back(&arcade,now);
    game_settle_locked(g,was_music);
}
static void game_to_menu_locked(enum game g){
    if(g==GAME_LAB)rhythm_lab_to_dj();
    else if(g==GAME_RIDER)wave_rider_to_dj();
    /* Same as DJ VIEW: the round is kept for when the game reopens. */
    else{xz_arcade_key(&arcade,0,XZ_ARCADE_PAUSE_KEY,xz_game_milliseconds());arcade_to_dj();}
}

static unsigned shell_ui_refresh_pending;
static uint32_t shell_ui_owner_ms;
static unsigned shell_ui_owner_seen;
static uint32_t shell_ui_refreshed_ms; /* last UI model refresh while the shell owned the screen */
/* The last frame input built under ui_mutex. Only the presenter thread renders, so it alone reads and
   writes this: a frame whose UI lock is busy reuses it instead of skipping a vblank. */
static struct xz_shell_runtime_frame_input shell_input_cache;
static int shell_input_cached;
static int shell_active_locked(void){
    return model.ui_interface==XZ_UI_INTERFACE_MODERN||
        (xz_shell_runtime_mods_open&&xz_shell_runtime_mods_open())||
        shell_key_setup_active;
}
/* The shell may own the screen only while MODS, a game, Doom and the VJ takeover leave it free. */
static int shell_eligible_locked(void){
    /* MODS (the shell's own in MODERN) opens over the VJ takeover, as the panel does in CLASSIC. */
    return !xz_mods_is_off()&&!touch.visible&&game_locked()==GAME_NONE&&!xz_doom_running()&&
        (!takeover_on_screen()||(xz_shell_runtime_mods_open&&xz_shell_runtime_mods_open()));
}
static int shell_owns_locked(void){return xz_shell_runtime_owns&&shell_eligible_locked()&&shell_active_locked()&&xz_shell_runtime_owns();}
static void shell_frame_input_locked(struct xz_shell_runtime_frame_input *in){
    memset(in,0,sizeof(*in));in->eligible=shell_eligible_locked()&&shell_active_locked();in->theme=model.theme;in->key_controls_open=play_key.open;
    in->controller_locale=model.controller_locale;
    in->browse_preview=model.browse_preview;
    in->stems_known=1;in->stems_on=model.modern_stems!=XZ_STEM_LAYOUT_HIDDEN;
    for(int d=0;d<2;d++){
        /* Local playback only: with PC stems the bits mean something else. */
        in->stem_muted_known[d]=(model.deck[d].ready&XZ_UI_STEM)&&model.deck[d].pc_stems.source==XZ_UI_SOURCE_LOCAL;
        in->stem_count[d]=(unsigned char)xz_stem_count(model.deck[d].stem_count);
        in->stem_muted[d]=model.deck[d].muted;in->stem_bypass[d]=model.deck[d].bypass!=0;
        in->stem_state[d]=model.deck[d].pc_stems.source==XZ_UI_SOURCE_LOCAL?shell_stem_state(&audio_status[d]):XZ_SHELL_STEMS_NONE;
    }
    if(xz_extra_stems_controls)for(int d=0;d<2;d++){
        struct xz_extra_stem_controls c;
        if(!xz_extra_stems_controls(d,&c))continue;
        struct xz_audio_status es={.state=c.state};
        in->stem_state[d+2]=shell_stem_state(&es);
        /* No buttons while the track is looked up, as on decks 1 and 2: the row says LOADING, and how many stems there are is
           not known yet. The pads work already. */
        if(!c.on_track||c.state==XZ_AUDIO_LOADING_TRACK)continue;
        in->stem_muted_known[d+2]=in->stem_level_known[d+2]=1;
        in->stem_count[d+2]=(unsigned char)xz_stem_count((int)c.stems);
        in->stem_muted[d+2]=c.muted;in->stem_bypass[d+2]=c.bypass;
        for(int i=0;i<4;i++)in->stem_level[d+2][i]=c.level[i];
    }
    in->stem_rgb_known=1;for(int i=0;i<4;i++)in->stem_rgb[i]=xz_ui_model_local_stem_color(&model,i);
    in->four_decks_attention=xz_ui_four_decks_attention(&model);
    in->look_known=1;in->ui_interface=model.ui_interface;in->modern_theme=model.modern_theme;in->wave_mode=model.wave_mode;
    in->cue_modes_known=1;in->gate_cue=!!(model.enabled&XZ_UI_GATE);in->smart_cue=!!(model.enabled&XZ_UI_SMART);
    /* The page xz_stem_control_event answers on, 0..3 in the pad mode buttons' order; BEAT JUMP's own sizes come first. */
    in->pad_stems_mode=(model.enabled&XZ_UI_STEM)&&model.stem_page>=0&&model.stem_page<4&&!(model.stem_page==3&&model.jump.enabled)?1+model.stem_page:0;
    in->stem_order=model.stem_order;in->key_format=model.key_format;in->key_feedback=model.key_feedback;in->browse_traffic=model.browse_traffic;
    for(int i=0;i<3;i++){in->stem_colors[i]=model.stem_colors[i];in->band_colors[i]=model.band_colors[i];}
    in->modern_browse_columns=modern_browse_columns;
    in->modern_wave_color=modern_display.modern_wave_color;in->wave_position=modern_display.wave_position;
    in->key_display=modern_display.key_display;in->wave_zoom=modern_display.wave_zoom;
    in->usb_colors=modern_display.usb_colors;in->hidden_parts=modern_display.hidden_parts;
    in->stems_overlay=model.modern_stems;
    in->rekordbox_known=1;in->rekordbox_assign[0]=model.rekordbox_assign[0];in->rekordbox_assign[1]=model.rekordbox_assign[1];
    for(int d=0;d<2;d++){in->stem_level_known[d]=in->stem_muted_known[d];for(int i=0;i<4;i++)in->stem_level[d][i]=model.deck[d].levels[i];}
    /* DJ profiles for the shell's MY SETTINGS panel, copied (the view changes under this lock). */
    if(model.dj){
        if(xz_shell_runtime_dj_logo)for(int slot=0;slot<2;slot++)
            xz_shell_runtime_dj_logo(slot,model.dj->usb_logo_revision[slot],model.dj->usb_logo[slot]);
        in->dj_known=1;in->dj_count=model.dj->count<XZ_SHELL_RUNTIME_DJ?model.dj->count:XZ_SHELL_RUNTIME_DJ;
        for(int i=0;i<in->dj_count;i++){
            const struct xz_ui_dj_entry *e=&model.dj->entry[i];struct xz_shell_runtime_dj *o=&in->dj[i];
            snprintf(o->name,sizeof(o->name),"%s",e->name?e->name:"");
            o->usb=e->usb;o->stick_active=e->stick_active;o->locked=e->locked;o->damaged=e->damaged;
            o->has_accent=e->has_accent;o->accent=e->accent;
        }
    }
    for(int deck=0;deck<2;deck++){
        if(!key_valid[deck])continue;
        struct xz_shell_runtime_key *k=&in->key[deck];int other=1-deck,cents=0,other_cents=0;
        int format=model.key_format==1?XZ_KEY_CLASSIC:model.key_format==2?XZ_KEY_CAMELOT:key_snapshot[deck].format;
        xz_music_key_format(key_snapshot[deck].original,format,k->original);
        if(!model.key_feedback){
            memcpy(k->text,k->original,sizeof k->text);k->valid=1;
            continue;
        }
        if(key_available)xz_key_get_applied_cents(deck,key_snapshot[deck].epoch,&cents);
        k->shift=(int)round(cents*.01);
        struct xz_playing_key mine,master;
        if(!xz_key_playing(&key_snapshot[deck],cents,&mine))continue;
        xz_music_key_format(mine.key,format,k->text);k->valid=1;
        k->cents=mine.cents;k->synced=key_sync[deck].valid;
        if(key_valid[other]&&key_snapshot[other].master&&!key_snapshot[deck].master){
            if(key_available)xz_key_get_applied_cents(other,key_snapshot[other].epoch,&other_cents);
            k->matches_master=xz_key_playing(&key_snapshot[deck],cents,&mine)&&
                xz_key_playing(&key_snapshot[other],other_cents,&master)&&xz_key_match(mine,master)==XZ_KEY_COMPATIBLE;
        }
    }
}
/* ---- DECK VIEW (ui/deck_view.h, ui/route_card.h) ----
   deck_view_apply is the one entry point every view change takes: the picker's tiles and its encoder and
   the decks 3 and 4 card's TWO DECKS, in both interfaces (MODERN reaches it through XZ_SHELL_UI_DECK_VIEW,
   taken just below on the same input thread), MODS DECK VIEW, the button next to LINK and the retired wave
   order rows. Called with ui_mutex held. It applies the saved deck_view setting (deck_view_save_locked):
   xz_deck_layout_get() returns the new view from the next frame on, and settings_queue saves it.
   CLASSIC keeps its picker and the encoder's focus here. badge() paints the button and the picker; the wave
   transaction (native_wave_runtime.c) paints the card and publishes it for touch. */
enum { DV_FOCUS_NONE, DV_FOCUS_PRIMARY, DV_FOCUS_TWO, DV_FOCUS_BUTTON };
static struct { int open,tile,focus,contact,back_contact,painted,painted_open,painted_view; uint32_t input_at; } dv;
static void dv_publish_card(void){
    if(xz_native_four_card_input)xz_native_four_card_input(dv.input_at,
        dv.focus==DV_FOCUS_PRIMARY?XZ_ROUTE_CARD_HIT_PRIMARY:dv.focus==DV_FOCUS_TWO?XZ_ROUTE_CARD_HIT_TWO:-1);
}
static void dv_input(uint32_t now){dv.input_at=now?now:1;dv_publish_card();}
static int dv_recent(uint32_t now){return dv.input_at&&now-dv.input_at<(uint32_t)XZ_DECK_VIEW_PICKER_TIMEOUT_MS;}
static int dv_picker_live(uint32_t now){return dv.open&&dv_recent(now);}
static int dv_focus_live(uint32_t now){return !dv.open&&dv.focus!=DV_FOCUS_NONE&&dv_recent(now);}
static int deck_view_encoder_locked(int delta,int push,int press);
static void deck_view_apply(int view){
    if((unsigned)view>=XZ_LAYOUT_COUNT)return;
    deck_view_save_locked(view);
    dv.open=0;dv.focus=DV_FOCUS_NONE;dv_publish_card();
    xz_native_skin_request_repaint();
}
static void shell_ui_requests_locked(void){
    unsigned requests=xz_shell_runtime_take_ui_requests?xz_shell_runtime_take_ui_requests():0;
    if((requests&XZ_SHELL_UI_DECK_VIEW)&&xz_shell_runtime_take_deck_view){
        int view=xz_shell_runtime_take_deck_view();
        if(view>=0)deck_view_apply(view);
    }
    if(requests&XZ_SHELL_UI_TOGGLE_STEMS){
        int two=xz_deck_layout_get()==XZ_LAYOUT_TWO;
        struct xz_ui_action act={.kind=XZ_UI_STEMS_OVERLAY,.index=XZ_UI_STEMS_BUTTON};apply(NULL,&act,1);
        /* The layout changes as on the stock button, but rows only appear once stems are on. (4 DECKS: the
           press said what it did itself.) */
        if(two&&!requested_stems&&!pc_present&&xz_shell_runtime_notice)xz_shell_runtime_notice("STEM ROWS SHOW ONCE STEMS ARE ON IN MODS");
    }
    /* The shell's stem mute buttons: through the pads' own mute toggle, so the stem engine and the
       hot cue mute preservation see exactly what a pad press does. */
    /* The shell's APPEARANCE tab: the MODS panel's own actions (side effects and settings save included).
       An INTERFACE switch to CLASSIC stops the shell from inside apply(); nothing below needs it. */
    if((requests&XZ_SHELL_UI_ACTION)&&xz_shell_runtime_take_ui_action){
        int kind,deck,index;float value;
        while(xz_shell_runtime_take_ui_action(&kind,&deck,&index,&value)){
            struct xz_ui_action act={.kind=(enum xz_ui_action_kind)kind,.phase=XZ_UI_PRESS,.deck=deck,.index=index,.value=value};apply(NULL,&act,1);
        }
    }
    /* The shell's DJ PROFILE row: the same pick the MODS panel's DJ PROFILE page makes. */
    if((requests&XZ_SHELL_UI_DJ_PICK)&&xz_shell_runtime_take_dj_pick){
        int entry=xz_shell_runtime_take_dj_pick();
        if(entry>=0&&model.dj&&entry<model.dj->count&&xz_dj_runtime_pick)xz_dj_runtime_pick(entry);
    }
    if((requests&XZ_SHELL_UI_STEM_MUTE)&&xz_shell_runtime_take_stem_mute){
        int deck,stem,value;
        while(xz_shell_runtime_take_stem_mute(&deck,&stem,&value)){
            if(deck<0||deck>3||stem<0||stem>3)continue;
            struct xz_extra_stem_controls c={0};
            if(deck>1&&(!xz_extra_stems_controls||!xz_extra_stems_controls(deck-2,&c)))continue;
            int muted=(int)(((deck>1?c.muted:(unsigned)model.deck[deck].muted)>>stem)&1u);
            if(muted!=value){struct xz_ui_action act={.kind=XZ_UI_MUTE,.phase=XZ_UI_PRESS,.deck=deck,.index=stem};apply(NULL,&act,1);}
        }
    }
    /* MODS from the shell: the MODS key, MENU or the MODS button (the page MODS was last on), or a MODS section
       on UTILITY's rail (that section, focus on its first control). The opening contact stays the shell's. */
    int mods_page=(requests&XZ_SHELL_UI_OPEN_MODS)&&xz_shell_runtime_take_mods_page?xz_shell_runtime_take_mods_page():-1;
    if((requests&XZ_SHELL_UI_OPEN_MODS)&&!touch.visible){
        refresh_local();sdk_refresh();
        if(mods_page>=0){xz_ui_navigate(&ui,(enum xz_ui_page)mods_page);ui.focus_kind=XZ_UI_NONE;}
        else if(sdk_session.active&&ui.page!=XZ_UI_APPS_SETUP)xz_ui_navigate(&ui,XZ_UI_APPS);
        panel_show_locked();
        inline_layout_publish();xz_native_skin_request_repaint();
    }
}
static int shell_touch_locked(void *self,const struct xz_touch_status *status,const void *mode){
    if(!xz_shell_runtime_touch)return 0;
    struct xz_touch_status previous;memcpy(&previous,(const char *)self+4,sizeof(previous));
    int route=xz_shell_runtime_touch(shell_eligible_locked(),model.theme,(int)status->x,(int)status->y,!!status->down,!!previous.down);
    if(route==XZ_SHELL_TOUCH_TO_STOCK)return 0;
    /* A stock gesture in progress ends before the shell takes the contact. */
    if(route==XZ_SHELL_TOUCH_TAKEN_RELEASE_STOCK){previous.down=0;stock_touch(self,&previous,mode);}
    shell_ui_requests_locked();
    return 1;
}
static void (*stock_global_key)(void *,const void *);
/* REKORDBOX (key code 0x202): the press decided at the onKey hook, for the handler hook that follows it. */
#define REKORDBOX_KEY_CODE 0x202u
#define LINK_KEY_CODE 0x205u
static struct { int valid, action; uint32_t at; } rekordbox_latch;
static int rekordbox_shift_native(void){
    for(int deck=0;deck<2;deck++){
        /* PlayerInnards +0x34 is SHIFT, as SHIFT + MASTER TEMPO reads it. */
        const unsigned char *innards=key_player(deck);unsigned char shift=0;
        if(innards&&!xz_read_memory((uint32_t)(uintptr_t)innards+0x34,&shift,1)&&shift)return 1;
    }
    return 0;
}
static int (*rekordbox_shift_held)(void)=rekordbox_shift_native;
static int rekordbox_decide_locked(void){
    int action=model.rekordbox_assign[rekordbox_shift_held()?1:0];
    return action>=0&&action<XZ_REKORDBOX_ACTIONS?action:XZ_REKORDBOX_STOCK;
}
static int menu_back_contact;
/* MENU pressed while MODS showed in MODERN: 1 until it is held or let go, 2 once the hold opened UTILITY. */
static int modern_menu_contact;
/* CLASSIC MENU (key 0x20b), decided at the press by ui/menu_key.h: 1 opens MODS and 2 closes it at a short
   release; 0 leaves the press to stock (its own job there), and a hold always does. */
#define MENU_KEY_CODE 0x20bu
static int classic_menu_contact;
/* Rotary selector push (0x4207, channel 0, op 0..3) intercepted on UiMain (IKeyManager::onKey):
   0 = passed to stock, 1 = owned by panel/game/Doom/play_key/deck_view, 2 = owned by MODERN shell. */
#define SELECTOR_PUSH_KEY_CODE 0x4207u
enum { SELECTOR_PUSH_NONE = 0, SELECTOR_PUSH_UI = 1, SELECTOR_PUSH_SHELL = 2 };
static int selector_push_contact;
static int selector_push_on_key(unsigned operation);
static void selector_push_cancel_shell_locked(void){
    if(selector_push_contact==SELECTOR_PUSH_SHELL){
        if(xz_shell_runtime_selector_push)
            xz_shell_runtime_selector_push(0,model.theme,(int)XZ_PUSH_UP_HELD);
        selector_push_contact=SELECTOR_PUSH_UI;
    }
}
static void mods_panel_open_locked(void);
static enum game game_locked(void);
/* Where a CLASSIC short MENU lands: MODS, a game, the VJ view, then the stock screen. The stock probe (shell
   runtime) says the play screen shows with no stock menu over it; GRID ADJUST cannot be read, so the play
   screen counts as PLAY (menu_key.h flags that row for the owner to confirm). */
static enum xz_menu_place classic_menu_place_locked(void){
    if(touch.visible)return XZ_MENU_AT_MODS;
    if(xz_shell_runtime_mods_open&&xz_shell_runtime_mods_open())return XZ_MENU_AT_UTILITY;
    if(game_locked()!=GAME_NONE||xz_doom_running())return XZ_MENU_AT_GAME;
    if(takeover_on_screen())return XZ_MENU_AT_TAKEOVER;
    if(!xz_native_play_visible())return XZ_MENU_AT_OTHER;
    int play=xz_shell_runtime_stock_play?xz_shell_runtime_stock_play():-1;
    return play==0?XZ_MENU_AT_STOCK_MENU:XZ_MENU_AT_PLAY;
}
static int menu_owns_keys_locked(void);
static int rekordbox_run_locked(int action);
/* A live player window takes CLASSIC's keys, but never the jobs XZ Mods gives the button above LINK: INTERFACE and
   MODS stay the way out (owner 2026-10-29: "stuck in classic mode view"). Its stock job, and SHIFT's by default,
   still goes to the player. Decided at the press; the rest of that contact follows it. 1 = the key is taken. */
static int rekordbox_window_contact;
/* Stock's TRACK SEARCH back goes up now, with the DJ's finger still on it (shell_runtime.h xz_shrt_ts_*). IKeyManager::sendKey
   (0x2ea3f8) sends every key as the same object, filled in anew: code +8, operation +11 (low nibble), value +12, speed +16 and
   position +20. This jog turn's object is filled in the same way, given to stock's onKey, and put back. */
static void stock_track_back_up(void *self,void *input){
    unsigned char *key=input,was[24];uint16_t code=0x4213;
    memcpy(was+8,key+8,16);
    memcpy(key+8,&code,2);key[11]=(unsigned char)((key[11]&0xf0u)|2u);memset(key+12,0,12);
    stock_global_key(self,input);
    memcpy(key+8,was+8,16);
}
static int rekordbox_over_window(const void *input){
    if(!input||!__atomic_load_n(&started,__ATOMIC_ACQUIRE))return 0;
    uint16_t key;memcpy(&key,(const unsigned char *)input+8,2);
    if(key!=REKORDBOX_KEY_CODE)return 0;
    unsigned operation=((const unsigned char *)input)[11]&15;
    pthread_mutex_lock(&ui_mutex);
    int taken=rekordbox_window_contact;
    if(operation==0){
        int action=rekordbox_decide_locked();
        int own=xz_mods_is_off()?(action==XZ_REKORDBOX_MODS_OFF):(action!=XZ_REKORDBOX_STOCK);
        taken=rekordbox_window_contact=own;
        if(taken){rekordbox_latch.valid=0;rekordbox_run_locked(action);}
    }else if(operation>=2)rekordbox_window_contact=0;
    pthread_mutex_unlock(&ui_mutex);
    return taken;
}
static void menu_back_key_hook(void *self,const void *input){
    /* The power switch is a key (off_guard.c): told before anything here can keep it or wait. */
    extern void xz_off_guard_key(unsigned code,unsigned operation) __attribute__((weak));
    if(input&&xz_off_guard_key){uint16_t power_key;memcpy(&power_key,(const unsigned char *)input+8,2);if(power_key==0x8001u)xz_off_guard_key(power_key,((const unsigned char *)input)[11]&15u);}
    if(stock_dialog_up()){
        if(input&&__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
            uint16_t k=0;memcpy(&k,(const unsigned char *)input+8,2);
            unsigned ch=((const unsigned char *)input)[10],op=((const unsigned char *)input)[11]&15;
            if(k==SELECTOR_PUSH_KEY_CODE&&ch==0&&op<=3){
                pthread_mutex_lock(&ui_mutex);
                int owned=0;
                if(op==0){
                    selector_push_cancel_shell_locked();
                    selector_push_contact=SELECTOR_PUSH_NONE;
                }else if(selector_push_contact!=SELECTOR_PUSH_NONE){
                    owned=1;
                    selector_push_cancel_shell_locked();
                    if(op==2||op==3)selector_push_contact=SELECTOR_PUSH_NONE;
                }
                pthread_mutex_unlock(&ui_mutex);
                if(owned)return;
            }
        }
        if(!rekordbox_over_window(input))stock_global_key(self,input);
        return;
    }
    /* A contact that began over a window keeps its owner when the window goes before the release. */
    if(rekordbox_window_contact&&rekordbox_over_window(input))return;
    uint16_t key=0;unsigned operation=0;
    if(input){memcpy(&key,(const unsigned char *)input+8,2);operation=((const unsigned char *)input)[11]&15;}
    int consumed=0;
    /* Every key passes here (jog included), so only keys in the shell's table take the lock. */
    unsigned channel=input?((const unsigned char *)input)[10]:0;
    if(input && channel>=1 && channel<=2 && xz_runtime_deck_early_key && xz_runtime_deck_early_key(key) && xz_runtime_deck_global_input &&
       xz_runtime_deck_global_input(xz_runtime_deck_games_pending&&xz_runtime_deck_games_pending()?key_player((int)channel-1):NULL,input)) return;
    int off=xz_mods_is_off();
    /* A side driving DECK 3 / 4: its TIME MODE and QUANTIZE reach neither the shell nor stock; its LOAD goes to
       the software deck through the shell (here) or the classic divert (passed on to stock). */
    int deck_key=!off&&input&&xz_runtime_deck_global_key?xz_runtime_deck_global_key(key,channel,operation):0;
    if(deck_key>=XZ_RUNTIME_KEY_SHELL_LOAD){
        if(xz_shell_runtime_extra_load_key&&__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
            pthread_mutex_lock(&ui_mutex);
            xz_shell_runtime_extra_load_key(shell_eligible_locked(),model.theme,deck_key-XZ_RUNTIME_KEY_SHELL_LOAD);
            shell_ui_requests_locked();
            pthread_mutex_unlock(&ui_mutex);
        }
        return;
    }
    if(deck_key)return;
    /* TRACK SEARCH (and its jog / platter touch) on DECK 1/2 over MODERN's list, for a track MODERN loaded from a list. */
    if(!off&&input&&channel>=1&&channel<=2&&(key==0x4212||key==0x4213||key==0x4305||key==0x4306)&&xz_shell_runtime_track_search){
        int32_t delta=0;if(key==0x4305)memcpy(&delta,(const unsigned char *)input+12,4);
        int taken=xz_shell_runtime_track_search(key,channel,operation,delta);
        if(taken==XZ_SHELL_TS_TAKEN_RELEASE&&stock_global_key)stock_track_back_up(self,(void *)(uintptr_t)input);
        if(taken)return;
    }
    /* REKORDBOX: decided once, here at the press (SHIFT read now), for both the shell and the handler hook. */
    int rekordbox_press=input&&key==REKORDBOX_KEY_CODE&&operation==0&&__atomic_load_n(&started,__ATOMIC_ACQUIRE);
    if(rekordbox_press){
        pthread_mutex_lock(&ui_mutex);
        int action=rekordbox_decide_locked();
        if(!off||action==XZ_REKORDBOX_MODS_OFF){
            rekordbox_latch.action=action;rekordbox_latch.at=xz_game_milliseconds();rekordbox_latch.valid=1;
            if(!off&&xz_shell_runtime_rekordbox_action)xz_shell_runtime_rekordbox_action(rekordbox_latch.action);
        }else rekordbox_latch.valid=0;
        pthread_mutex_unlock(&ui_mutex);
    }
    if(off){
        if(input&&key==SELECTOR_PUSH_KEY_CODE&&channel==0&&operation<=3&&__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
            pthread_mutex_lock(&ui_mutex);
            int owned=0;
            if(operation==0){
                selector_push_cancel_shell_locked();
                selector_push_contact=SELECTOR_PUSH_NONE;
            }else if(selector_push_contact!=SELECTOR_PUSH_NONE){
                owned=1;
                selector_push_cancel_shell_locked();
                if(operation==2||operation==3)selector_push_contact=SELECTOR_PUSH_NONE;
            }
            pthread_mutex_unlock(&ui_mutex);
            if(owned)return;
        }
        if(stock_global_key)stock_global_key(self,input);
        return;
    }
    /* MODERN with MODS open: the screen keys the shell owns leave MODS and do their job on the screen under it,
       in the same press (as they did from MODERN's own MODS screen); a short MENU closes MODS, a held MENU opens
       UTILITY. BACK stays the menu's, the button next to LINK has its own path. */
    if(input&&xz_shrt_key_lookup&&__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
        const struct xz_shrt_key_map *map=xz_shrt_key_lookup(key,channel);
        if(map&&map->key!=XZ_SHELL_KEY_BACK&&key!=REKORDBOX_KEY_CODE){
            pthread_mutex_lock(&ui_mutex);
            int menu=map->key==XZ_SHELL_KEY_MENU,own=model.ui_interface==XZ_UI_INTERFACE_MODERN&&menu_owns_keys_locked();
            if(menu&&(own||modern_menu_contact)){
                if(operation==0)modern_menu_contact=1;
                else if(operation==1&&modern_menu_contact==1){
                    modern_menu_contact=2;
                    struct xz_ui_action open={.kind=XZ_UI_OPEN_UTILITY,.phase=XZ_UI_PRESS,.deck=-1};apply(NULL,&open,1);
                }else if(operation>=2){
                    if(modern_menu_contact==1&&touch.visible){struct xz_ui_action close={.kind=XZ_UI_CLOSE};apply(NULL,&close,1);}
                    modern_menu_contact=0;
                }
                xz_native_skin_request_repaint();pthread_mutex_unlock(&ui_mutex);return;
            }
            if(own&&operation==0){
                struct xz_ui_action release[XZ_UI_ACTIONS];size_t n=xz_ui_cancel(&ui,release);apply(NULL,release,n);
                struct xz_ui_action close={.kind=XZ_UI_CLOSE};apply(NULL,&close,1);
                inline_layout_publish();xz_native_skin_request_repaint();
            }
            pthread_mutex_unlock(&ui_mutex);
        }
    }
    /* CLASSIC: a short MENU opens and closes MODS where it has no stock job (ui/menu_key.h, the table MODERN's
       shell reads too). The key always reaches stock whole, so its own jobs run and a held MENU opens stock's
       UTILITY with no extra press (and closes MODS, just below). */
    if(input&&key==MENU_KEY_CODE&&__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
        pthread_mutex_lock(&ui_mutex);
        if(model.ui_interface!=XZ_UI_INTERFACE_CLASSIC)classic_menu_contact=0;
        else if(operation==0){
            enum xz_menu_job job=xz_menu_rule(classic_menu_place_locked())->job;
            classic_menu_contact=job==XZ_MENU_JOB_MODS?1:job==XZ_MENU_JOB_CLOSE_MODS?2:0;
        }else if(operation==1)classic_menu_contact=0;
        else{
            if(classic_menu_contact==1&&!touch.visible&&game_locked()==GAME_NONE)mods_panel_open_locked();
            else if(classic_menu_contact==2&&touch.visible){struct xz_ui_action close={.kind=XZ_UI_CLOSE};apply(NULL,&close,1);}
            if(classic_menu_contact){inline_layout_publish();xz_native_skin_request_repaint();}
            classic_menu_contact=0;
        }
        pthread_mutex_unlock(&ui_mutex);
    }
    if(key==0x20b&&operation==1){
        pthread_mutex_lock(&ui_mutex);
        enum game game=game_locked();
        if(model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&(touch.visible||game!=GAME_NONE)){
            if(game!=GAME_NONE)game_to_menu_locked(game);
            struct xz_ui_action release[XZ_UI_ACTIONS];size_t n=xz_ui_cancel(&ui,release);apply(NULL,release,n);
            panel_hide_locked(0);inline_layout_publish();xz_native_skin_request_repaint();
        }
        pthread_mutex_unlock(&ui_mutex);
    }
    if(key==0x4208){
        pthread_mutex_lock(&ui_mutex);
        uint32_t now=xz_game_milliseconds();
        if(dv.back_contact){consumed=1;if(operation==2||operation==3)dv.back_contact=0;}
        else if(operation==0&&model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&
                (dv_picker_live(now)||(dv.painted&&dv.painted_open)||dv_focus_live(now))){
            dv.open=0;dv.focus=DV_FOCUS_NONE;dv_publish_card();dv.back_contact=consumed=1;xz_native_skin_request_repaint();
        }
        pthread_mutex_unlock(&ui_mutex);if(consumed)return;
    }
    if(key==0x4208){
        pthread_mutex_lock(&ui_mutex);
        if(play_key_back_contact){consumed=1;if(operation==2||operation==3)play_key_back_contact=0;}
        else if(operation==0&&play_key.open){
            if(play_key.setup){play_key.setup=0;xz_play_key_changed(&play_key);}else play_key.open=0;
            __atomic_store_n(&play_key_visible,play_key.open,__ATOMIC_RELEASE);
            play_key_dirty=1;play_key_back_contact=consumed=1;xz_native_skin_request_repaint();
        }
        pthread_mutex_unlock(&ui_mutex);if(consumed)return;
    }
    if(operation==0&&xz_shrt_key_lookup&&xz_shrt_key_lookup(key,channel)){
        pthread_mutex_lock(&ui_mutex);
        if(play_key.open){play_key.open=0;play_key_dirty=1;__atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);xz_native_skin_request_repaint();}
        pthread_mutex_unlock(&ui_mutex);
    }
    if(input&&xz_shell_runtime_key&&xz_shrt_key_lookup&&xz_shrt_key_lookup(key,channel)&&__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
        pthread_mutex_lock(&ui_mutex);
        consumed=xz_shell_runtime_key(shell_eligible_locked(),model.theme,key,channel,operation);
        /* The shell ran this press itself (MODS, STEMS): stock and the handler hook never see it. */
        if(consumed&&rekordbox_press)rekordbox_latch.valid=0;
        shell_ui_requests_locked();
        pthread_mutex_unlock(&ui_mutex);
        /* MODERN's LINK opens its SOURCE screen and stock's LINK handler (whose hook switches the VJ.Tools screen
           when MODS gives LINK that job) does not run: switch it here, once per press, as that hook would. */
        if(consumed&&key==LINK_KEY_CODE&&operation==0)xz_ui_runtime_on_source_key(0);
        if(consumed)return;
    }
    if(input&&key==SELECTOR_PUSH_KEY_CODE&&channel==0&&operation<=3&&__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
        if(selector_push_on_key(operation))return;
    }
    if(key==0x4208){
        pthread_mutex_lock(&ui_mutex);
        int live=operation==0&&__atomic_load_n(&started,__ATOMIC_ACQUIRE);
        if(menu_back_contact){consumed=1;if(operation==2||operation==3)menu_back_contact=0;}
        else if(live&&game_locked()!=GAME_NONE){
            menu_back_contact=consumed=1;game_back_locked(game_locked());xz_native_skin_request_repaint();
        }
        else if(live&&!touch.visible&&xz_doom_nav(XZ_GAME_NAV_BACK))menu_back_contact=consumed=1;
        else if(live&&touch.visible){
            struct xz_ui_action actions[XZ_UI_ACTIONS];int contact=ui.down||touch.capture;
            menu_back_contact=1;consumed=1;size_t n=xz_ui_back(&ui,actions);apply(NULL,actions,n);
            if(contact)touch.opening_contact=1;
            inline_layout_publish();xz_native_skin_request_repaint();
        }
        pthread_mutex_unlock(&ui_mutex);
    }
    if(!consumed&&stock_global_key)stock_global_key(self,input);
}
/* Hardware navigation. While MODS is open the browse encoder belongs to it:
   turning moves focus (or edits a value), pushing activates. A running game
   gets the same keys (see game_locked); otherwise they go to the firmware. */
static int menu_owns_keys_locked(void){
    return touch.visible&&game_locked()==GAME_NONE;
}
/* The MODS panel by hardware: a running game or Doom is left first (Doom exits on its own; MODS opens on the
   next press), an open panel closes, otherwise it opens. */
static void mods_panel_open_locked(void){
    refresh_local();sdk_refresh();
    panel_show_locked();
}
static void mods_panel_toggle_locked(void){
    enum game game=game_locked();
    if(!touch.visible&&game==GAME_NONE&&xz_doom_nav(XZ_GAME_NAV_QUIT)){}
    else if(game!=GAME_NONE){game_to_menu_locked(game);mods_panel_open_locked();inline_layout_publish();}
    else if(touch.visible){struct xz_ui_action close={.kind=XZ_UI_CLOSE};apply(NULL,&close,1);}
    else{
        mods_panel_open_locked();
        if(sdk_session.active&&ui.page!=XZ_UI_APPS_SETUP)xz_ui_navigate(&ui,XZ_UI_APPS);
        inline_layout_publish();
    }
    xz_native_skin_request_repaint();
}
/* ---- REKORDBOX button: one decider ----
   rekordbox_decide_locked picks the slot (either deck's SHIFT held: SHIFT + PRESS) and its action. The onKey
   hook decides at the press and latches it; in MODERN it gives that action to the shell first, which
   swallows only its own actions (MODS, STEMS: they run there and nothing else sees the key) and hands the
   screen to stock visibly for the stock action. Every other press reaches UiKey_rekordbox, whose hook runs
   the latched action once and calls stock only for the stock action. In CLASSIC the shell is stopped, so the
   hook alone acts. Without the onKey hook (or a stale latch) the handler hook decides itself. */
static int mods_off_clear_bar;
extern int xz_shell_runtime_needle_locked(void) __attribute__((weak));
static void mods_off_set_locked(int off){
    off=!!off;
    if(__atomic_load_n(&mods_off,__ATOMIC_ACQUIRE)==off)return;
    if(off){
        __atomic_store_n(&mods_off_clear_bar,model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&!takeover_on_screen(),__ATOMIC_RELEASE);
        enum game game=game_locked();
        if(game!=GAME_NONE)game_to_menu_locked(game);
        xz_doom_nav(XZ_GAME_NAV_QUIT);
        if(touch.visible){
            struct xz_ui_action release[XZ_UI_ACTIONS];
            size_t n=xz_ui_cancel(&ui,release);
            apply(NULL,release,n);
            panel_hide_locked(0);
        }
        play_key.open=0;play_key.down=0;play_key_raw_down=0;play_key_dirty=1;
        __atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);
        __atomic_store_n(&classic_key_visible,0,__ATOMIC_RELEASE);
        dv.open=0;dv.focus=DV_FOCUS_NONE;dv_publish_card();
        if(xz_native_four_detail&&xz_native_four_set_detail&&xz_native_four_detail()>=0)xz_native_four_set_detail(-1);
        if(xz_classic_mixer_runtime_hide)xz_classic_mixer_runtime_hide();
        touch.capture=touch.opening_contact=0;ui.down=0;
        dv.contact=0;inline_contact=inline_wave_contact=four_contact=0;
        memset(&mixer_contact,0,sizeof mixer_contact);panel_contact=0;classic_menu_contact=0;selector_push_cancel_shell_locked();
        __atomic_store_n(&fb_takeover_active,0,__ATOMIC_RELEASE);
        if(xz_metrics_enable)xz_metrics_enable(0);
        __atomic_store_n(&xz_mods_ram_debug_v1.enabled,0,__ATOMIC_RELEASE);
        if(audio_available)stems_set_enabled(0);
        __atomic_store_n(&mods_off,1,__ATOMIC_RELEASE);
        interface_publish_locked();
        shell_follow_interface_locked();
        xz_native_skin_request(0);
        wave_configure();
        inline_layout_publish();
    }else{
        __atomic_store_n(&mods_off,0,__ATOMIC_RELEASE);
        interface_publish_locked();
        __atomic_store_n(&fb_takeover_active,model.fb_takeover,__ATOMIC_RELEASE);
        if(xz_metrics_enable)xz_metrics_enable(model.metrics_enabled);
        __atomic_store_n(&xz_mods_ram_debug_v1.enabled,model.ram_debug,__ATOMIC_RELEASE);
        if(audio_available)stems_set_enabled(requested_stems);
        shell_follow_interface_locked();
        xz_native_skin_request(native_skin_theme_locked());
        wave_configure();
        inline_layout_publish();
    }
    xz_native_skin_request_repaint();
}
/* Runs one REKORDBOX action under ui_mutex; 1 = the caller runs stock's own handler. */
static int rekordbox_run_locked(int action){
    if(action==XZ_REKORDBOX_MODS_OFF){
        mods_off_set_locked(!__atomic_load_n(&mods_off,__ATOMIC_ACQUIRE));
        return 0;
    }
    if(__atomic_load_n(&mods_off,__ATOMIC_ACQUIRE))return 1;
    if(action==XZ_REKORDBOX_NOTHING)return 0;
    /* A full-screen game or Doom owns the screen: the key leaves it for MODS, as it always has. */
    if(game_locked()!=GAME_NONE||(!touch.visible&&xz_doom_running())){mods_panel_toggle_locked();return 0;}
    int modern=model.ui_interface==XZ_UI_INTERFACE_MODERN;
    switch(action){
    case XZ_REKORDBOX_MODS:
        /* The one MODS menu, in both interfaces: opens it on the page it was last on, or closes it. */
        mods_panel_toggle_locked();return 0;
    case XZ_REKORDBOX_INTERFACE:{
        struct xz_ui_action act={.kind=XZ_UI_SET_INTERFACE,.phase=XZ_UI_PRESS,.deck=-1,
            .index=modern?XZ_UI_INTERFACE_CLASSIC:XZ_UI_INTERFACE_MODERN};
        apply(NULL,&act,1);xz_native_skin_request_repaint();return 0;}
    case XZ_REKORDBOX_VJ_SCREEN:{
        const struct xz_ui_connection *v=&model.connection;
        if(!model.fb_takeover&&!(v->ready&&v->enabled&&v->connected)){
            /* Nothing to show: say so where the DJ is looking; on the classic screen, on the VJ.TOOLS page. */
            const char *why=!v->ready||!v->enabled?"VJ.TOOLS LINK IS OFF":"VJ.TOOLS IS NOT CONNECTED";
            if(modern&&!touch.visible&&shell_owns_locked()&&xz_shell_runtime_notice)xz_shell_runtime_notice(why);
            else{
                xz_ui_navigate(&ui,XZ_UI_CONNECTION);
                if(!touch.visible)mods_panel_open_locked();
                snprintf(ui.notice,sizeof(ui.notice),"%s",why);
                inline_layout_publish();xz_native_skin_request_repaint();
            }
            return 0;
        }
        struct xz_ui_action act={.kind=XZ_UI_TAKEOVER_TOGGLE,.phase=XZ_UI_PRESS,.deck=-1};
        apply(NULL,&act,1);xz_native_skin_request_repaint();return 0;}
    case XZ_REKORDBOX_DECK_VIEW:{
        /* 2 -> 4 (1 2 3 4) -> 4 (3 1 2 4) -> 2, saved, and said where the DJ is looking. */
        struct xz_ui_action act={.kind=XZ_UI_DECK_VIEW,.phase=XZ_UI_PRESS,.deck=-1,.value=(float)xz_deck_layout_next(model.deck_view)};
        apply(NULL,&act,1);
        char text[64];snprintf(text,sizeof(text),"DECK VIEW: %s",xz_deck_layout_name(model.deck_view));
        if(modern&&!touch.visible&&xz_shell_runtime_notice)xz_shell_runtime_notice(text);
        else{xz_ui_notice_set(&async_notice,text,xz_game_milliseconds());snprintf(ui.notice,sizeof ui.notice,"%s",async_notice.text);}
        xz_native_skin_request_repaint();
        return 0;}
    case XZ_REKORDBOX_STEMS:{
        /* The STEMS button's own press (a layout step, or show / hide in 4 DECKS), and the shell header's note
           when rows cannot show yet. */
        int two=xz_deck_layout_get()==XZ_LAYOUT_TWO;
        struct xz_ui_action act={.kind=XZ_UI_STEMS_OVERLAY,.index=XZ_UI_STEMS_BUTTON};apply(NULL,&act,1);
        if(two&&modern&&!requested_stems&&!pc_present&&xz_shell_runtime_notice)xz_shell_runtime_notice("STEM ROWS SHOW ONCE STEMS ARE ON IN MODS");
        xz_native_skin_request_repaint();return 0;}
    default:return 1; /* the stock action */
    }
}
static int uikey_rekordbox_hook(void *arg0,void *arg1,void *arg2,void *arg3) {
    if(stock_dialog_up())return stock_uikey_rekordbox?stock_uikey_rekordbox(arg0,arg1,arg2,arg3):0;
    int stock=1;
    if(__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
        pthread_mutex_lock(&ui_mutex);
        int fresh=rekordbox_latch.valid&&(uint32_t)(xz_game_milliseconds()-rekordbox_latch.at)<2000u;
        int action=fresh?rekordbox_latch.action:rekordbox_decide_locked();
        rekordbox_latch.valid=0;
        stock=rekordbox_run_locked(action);
        pthread_mutex_unlock(&ui_mutex);
    }
    if(!stock)return 1;
    return stock_uikey_rekordbox ? stock_uikey_rekordbox(arg0,arg1,arg2,arg3) : 0;
}
static int (*stock_encoder_rotate)(int);
static int encoder_rotate_hook(int delta) {
    if(xz_mods_is_off()||stock_dialog_up())return stock_encoder_rotate?stock_encoder_rotate(delta):0;
    if(__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
        pthread_mutex_lock(&ui_mutex);
        if(play_key.open){pthread_mutex_unlock(&ui_mutex);return 1;}
        if(deck_view_encoder_locked(delta,0,0)){pthread_mutex_unlock(&ui_mutex);return 1;}
        int owned=menu_owns_keys_locked(),shell=0;
        if(owned&&delta){
            struct xz_ui_action actions[XZ_UI_ACTIONS];
            size_t n=xz_ui_encoder_turn(&ui,&model,delta,actions);
            if(n)apply(NULL,actions,n);
            inline_layout_publish();
        }
        else if(game_locked()!=GAME_NONE){owned=1;if(delta)xz_game_nav_turn(&game_nav,delta);}
        else if(!touch.visible&&delta&&xz_shell_runtime_encoder_turn&&
                xz_shell_runtime_encoder_turn(shell_eligible_locked(),model.theme,delta))shell=1;
        else if(!touch.visible&&delta){
            /* One Doom menu step per detent, bounded like the menu's own turn. */
            int steps=delta<0?-delta:delta;if(steps>4)steps=4;
            for(int i=0;i<steps;i++)owned|=xz_doom_nav(delta>0?XZ_GAME_NAV_DOWN:XZ_GAME_NAV_UP);
        }
        if(shell)shell_ui_requests_locked();
        pthread_mutex_unlock(&ui_mutex);
        /* The shell redraws itself; a stock repaint would only cost a full native redraw. */
        if(shell)return 1;
        if(owned){xz_native_skin_request_repaint();return 1;}
    }
    return stock_encoder_rotate?stock_encoder_rotate(delta):0;
}
/* Rotary selector push (0x4207, channel 0, op 0..3) on UiMain (IKeyManager::onKey): bypasses stock's
   BrowseUiIfDpl::onKey -> UiKey_KeyPush -> Ui_EventTask -> UiKey_EncoderPush queue so pushes work
   immediately after boot whenever MODERN, MODS, a game, Doom, play_key or Classic DECK VIEW owns input.
   Contacts not owned at press pass whole to stock_global_key; owned contacts stay swallowed through hold
   and release so stock never sees a half contact and encoder_push_hook never double-delivers. */
static int selector_push_on_key(unsigned operation){
    int consumed=0,shell=0,repaint=0;
    pthread_mutex_lock(&ui_mutex);
    if(selector_push_contact!=SELECTOR_PUSH_NONE){
        consumed=1;
        if(operation==1){
            if(selector_push_contact==SELECTOR_PUSH_SHELL&&!touch.visible&&
               xz_shell_runtime_selector_push&&shell_eligible_locked()){
                shell=xz_shell_runtime_selector_push(1,model.theme,(int)XZ_PUSH_HOLD);
                if(shell)shell_ui_requests_locked();
            }else{
                selector_push_cancel_shell_locked();
            }
        }else if(operation==2||operation==3){
            int owner=selector_push_contact;
            selector_push_contact=SELECTOR_PUSH_NONE;
            if(owner==SELECTOR_PUSH_SHELL&&xz_shell_runtime_selector_push){
                int eligible=!touch.visible&&shell_eligible_locked();
                shell=xz_shell_runtime_selector_push(eligible,model.theme,(int)XZ_PUSH_UP);
                if(shell)shell_ui_requests_locked();
            }
        }
        pthread_mutex_unlock(&ui_mutex);
        if(shell){
            int which=xz_shell_runtime_take_stock_key?xz_shell_runtime_take_stock_key():-1;
            if(which>=0){
                int ran=xz_ui_runtime_stock_source_key(which,1);
                if(xz_shell_runtime_stock_key_ran)xz_shell_runtime_stock_key_ran(which,ran);
            }
        }
        return consumed;
    }
    if(operation!=0){
        pthread_mutex_unlock(&ui_mutex);
        return 0;
    }
    if(play_key.open){
        selector_push_contact=SELECTOR_PUSH_UI;consumed=1;
    }else if(deck_view_encoder_locked(0,1,1)){
        selector_push_contact=SELECTOR_PUSH_UI;consumed=1;
    }else if(menu_owns_keys_locked()){
        struct xz_ui_action actions[XZ_UI_ACTIONS];
        size_t n=xz_ui_encoder_push(&ui,&model,actions);
        if(n)apply(NULL,actions,n);
        inline_layout_publish();
        selector_push_contact=SELECTOR_PUSH_UI;consumed=1;repaint=1;
    }else if(game_locked()!=GAME_NONE){
        game_push_locked(game_locked());
        selector_push_contact=SELECTOR_PUSH_UI;consumed=1;repaint=1;
    }else if(!touch.visible&&xz_shell_runtime_selector_push&&shell_eligible_locked()){
        shell=xz_shell_runtime_selector_push(1,model.theme,(int)XZ_PUSH_DOWN);
        if(shell){
            selector_push_contact=SELECTOR_PUSH_SHELL;consumed=1;
            shell_ui_requests_locked();
        }else if(xz_doom_nav(XZ_GAME_NAV_ENTER)){
            selector_push_contact=SELECTOR_PUSH_UI;consumed=1;repaint=1;
        }
    }else if(!touch.visible&&xz_doom_nav(XZ_GAME_NAV_ENTER)){
        selector_push_contact=SELECTOR_PUSH_UI;consumed=1;repaint=1;
    }
    pthread_mutex_unlock(&ui_mutex);
    if(shell){
        int which=xz_shell_runtime_take_stock_key?xz_shell_runtime_take_stock_key():-1;
        if(which>=0){
            int ran=xz_ui_runtime_stock_source_key(which,1);
            if(xz_shell_runtime_stock_key_ran)xz_shell_runtime_stock_key_ran(which,ran);
        }
    }else if(repaint)xz_native_skin_request_repaint();
    return consumed;
}
static int (*stock_encoder_push)(void *,void *,void *,void *);
/* A pass the mods take: the state goes back as stock's own handler leaves it (encoder_push.h). Only into
   stock's entry for the selector (kind 8 of the table at 0x22518e0); host tests point this at their own. */
static uintptr_t push_entry_address=0x22518e0u+8u*16u;
static void push_entry_taken(void *entry,const struct xz_push_step *step,uint32_t state){
    if(entry&&(uintptr_t)entry==push_entry_address&&step->state!=state)memcpy((unsigned char *)entry+8,&step->state,sizeof(step->state));
}
static int encoder_push_hook(void *arg0,void *arg1,void *arg2,void *arg3) {
    if(xz_mods_is_off()||stock_dialog_up())return stock_encoder_push?stock_encoder_push(arg0,arg1,arg2,arg3):0;
    if(__atomic_load_n(&started,__ATOMIC_ACQUIRE)){
        /* arg0 is stock's browse key entry {flags, 0, state, handler}; encoder_push.h reads its phases. Stock
           calls this on the press, the hold and the release (and on later passes while the state stays set).
           The panel, games, Doom and DECK VIEW act on the press only and swallow the rest; the shell gets
           every phase. A taken pass writes the state back, or the next press would start no pass and be
           lost until a turn cleared it. A contact whose press the mods took stays theirs to the release. */
        uint32_t flags=1,state=0;
        if(arg0){memcpy(&flags,arg0,sizeof(flags));memcpy(&state,(const unsigned char *)arg0+8,sizeof(state));}
        struct xz_push_step step=xz_push_read(flags,state);
        int press=step.phase==XZ_PUSH_DOWN;
        pthread_mutex_lock(&ui_mutex);
        if(play_key.open){push_entry_taken(arg0,&step,state);pthread_mutex_unlock(&ui_mutex);return 1;}
        int owned=menu_owns_keys_locked(),shell=0;
        if(deck_view_encoder_locked(0,1,press)){push_entry_taken(arg0,&step,state);pthread_mutex_unlock(&ui_mutex);return 1;}
        if(owned){
            if(press){
                struct xz_ui_action actions[XZ_UI_ACTIONS];
                size_t n=xz_ui_encoder_push(&ui,&model,actions);
                if(n)apply(NULL,actions,n);
                inline_layout_publish();
            }
        }
        else if(game_locked()!=GAME_NONE){owned=1;if(press)game_push_locked(game_locked());}
        else if(!touch.visible&&arg0&&xz_shell_runtime_selector_push&&shell_eligible_locked()){
            shell=xz_shell_runtime_selector_push(1,model.theme,(int)step.phase);
            if(!shell)owned=press?xz_doom_nav(XZ_GAME_NAV_ENTER):xz_doom_running();
        }
        else if(!touch.visible)owned=press?xz_doom_nav(XZ_GAME_NAV_ENTER):xz_doom_running();
        /* The press went to the mods and the screen changed owner since: the rest of the contact is still
           theirs, never a half contact for stock's hidden browser. */
        if(!owned&&!shell&&xz_push_marked(state))owned=1;
        if(owned||shell)push_entry_taken(arg0,&step,state);
        if(shell)shell_ui_requests_locked();
        pthread_mutex_unlock(&ui_mutex);
        if(shell){
            /* A SOURCE LINK / REKORDBOX / USB select that opens in the CLASSIC browser: stock's key for it, here on the native key task (this
               handler runs from BrowseKeyProcessing), with no lock held. */
            int which=xz_shell_runtime_take_stock_key?xz_shell_runtime_take_stock_key():-1;
            if(which>=0){int ran=xz_ui_runtime_stock_source_key(which,1);if(xz_shell_runtime_stock_key_ran)xz_shell_runtime_stock_key_ran(which,ran);}
            return 1;
        }
        if(owned){xz_native_skin_request_repaint();return 1;}
    }
    return stock_encoder_push?stock_encoder_push(arg0,arg1,arg2,arg3):0;
}

/* Called under ui_mutex before a physical stem action as well as rendering.
   A late render must never erase a new-track pad press after the engine accepted it. */
static void stem_generation_sync_locked(int deck,const struct xz_audio_status *status){
    int count=xz_stem_count((int)status->stem_count);
    int new_generation=displayed_generation[deck]!=status->generation;
    if(!new_generation&&xz_stem_count(model.deck[deck].stem_count)==count)return;
    displayed_generation[deck]=status->generation;
    struct xz_ui_action cancelled[XZ_UI_ACTIONS];
    if(inline_contact&&inline_contact_deck==deck){xz_ui_cancel(&inline_ui,cancelled);inline_cancelled=1;}
    if(ui.deck==deck){xz_ui_cancel(&ui,cancelled);if(touch.capture)touch.opening_contact=1;}
    model.deck[deck].stem_count=pads.count[deck]=count;
    if(new_generation){
        pads.muted[deck]=model.deck[deck].muted=0;
        for(unsigned role=0;role<4;role++)model.deck[deck].levels[role]=1;
        model.deck[deck].bypass=0;
    }else{
        /* The final 4-stem publication may follow a provisional 3-stem row.
           Preserve controls on roles that still exist; retire only missing bass. */
        pads.muted[deck]&=(1u<<(unsigned)count)-1u;
        model.deck[deck].muted=pads.muted[deck];
        if(count==3)model.deck[deck].levels[3]=1;
    }
    levels(deck);
}

static void refresh_local(void) {
    deck_status_refresh_locked();
    model.settings_flash=settings_flash_at&&(uint32_t)(xz_game_milliseconds()-settings_flash_at)<3000u;
    model.doom_ready=xz_doom_ready();
    xz_doom_browser_read(ui.wad_offset,&model.doom);ui.wad_offset=model.doom.offset;
    xz_update_read(&model.update);
    support_refresh();
    if(!doom_phase && xz_doom_running()) {
        doom_previous_takeover=model.fb_takeover; doom_phase=2; model.fb_takeover=1;
        __atomic_store_n(&fb_takeover_active,1,__ATOMIC_RELEASE);
    }
    if(doom_phase) {
        int running=xz_doom_running();
        if(running) doom_phase=2;
        if(!running && (doom_phase==2 || (uint32_t)(xz_game_milliseconds()-doom_launched_at)>5000)) {
            doom_phase=0; model.fb_takeover=doom_previous_takeover;
            __atomic_store_n(&fb_takeover_active,model.fb_takeover,__ATOMIC_RELEASE);
        }
    }
    model.theme_status=xz_native_skin_status();
    model.key_browser_status=xz_key_browser_status();
    if(model.dj&&xz_dj_runtime_current&&xz_dj_runtime_usb_of){
        /* The header shows the profile of the stick the master deck plays from. */
        int master=-1,playing=-1;
        for(int deck=0;deck<2;deck++){
            int usb=xz_dj_runtime_usb_of(audio_status[deck].path);
            if(usb<0)continue;
            if(key_valid[deck]&&key_snapshot[deck].master)master=usb;
            else if(playing<0)playing=usb;
        }
        xz_dj_runtime_current(master,playing,xz_ui_runtime_profile_selected());
        /* The DJ PROFILE page and the editor show one profile's full logo. */
        if(touch.visible&&(ui.page==XZ_UI_PROFILE_SETUP||ui.page==XZ_UI_PROFILE_EDIT)&&xz_dj_runtime_detail){
            int shown=xz_ui_profile_shown(&ui,&model);
            if(shown>=0)xz_dj_runtime_detail(shown);
        }
        /* A logo copied into DJPROFILE/LOGOS is picked for a new profile. */
        int logo=xz_ui_profile_autopick(&ui,&model);
        if(logo>=0&&xz_dj_runtime_preview)xz_dj_runtime_preview(logo);
    }
    (void)browse_context();
    inline_layout_publish();
    __atomic_add_fetch(&xz_prepared_proof_v1.sequence,1,__ATOMIC_SEQ_CST);
    __atomic_add_fetch(&xz_mods_key_proof_v1.sequence,1,__ATOMIC_SEQ_CST);
    for(int deck=0;deck<4;deck++)ram_refresh(deck);
    /* CLASSIC's wave surface: the decks playing their whole track from RAM since the music USB went out. */
    if(xz_native_ram_notice_set){
        unsigned ram_only=0;
        for(int deck=0;deck<4;deck++)if(model.deck[deck].ram.state==XZ_UI_RAM_DETACHED)ram_only|=1u<<deck;
        xz_native_ram_notice_set(ram_only);
    }
    for (int deck = 0; deck < 2; deck++) {
        if(model.deck[deck].pc_stems.source!=XZ_UI_SOURCE_LOCAL){key_valid[deck]=0;continue;}
        model.deck[deck].ready = XZ_UI_GATE | XZ_UI_SMART | XZ_UI_THEME;
        model.deck[deck].usb_reason = XZ_UI_USB_WHY_ENGINE;
        key_valid[deck]=xz_key_native_snapshot((unsigned)deck,&key_snapshot[deck]);
        if(key_sync[deck].valid&&key_valid[deck]&&key_snapshot[deck].epoch!=key_sync[deck].epoch){
            /* The new epoch already resets audio cents; never reset a new track's request. */
            if(key_sync_end(deck,key_player(deck),0)&&key_valid[deck])
                key_valid[deck]=xz_key_native_snapshot((unsigned)deck,&key_snapshot[deck]);
        }
        int cents=0,applied_cents=0;
        if (key_available&&key_valid[deck]) {
            model.deck[deck].ready |= XZ_UI_KEY;
            xz_key_get_desired_cents(deck,key_snapshot[deck].epoch,&cents);
            model.deck[deck].key_semitones=(int)round(cents*.01);
            /* Displays and colours follow what the audio actually plays, not a pending request. */
            xz_key_get_applied_cents(deck,key_snapshot[deck].epoch,&applied_cents);
        }
        struct xz_key_snapshot shown=key_snapshot[deck];
        if(model.key_format==1)shown.format=XZ_KEY_CLASSIC;else if(model.key_format==2)shown.format=XZ_KEY_CAMELOT;
        xz_key_readout(key_valid[deck]?&shown:NULL,applied_cents,model.deck[deck].key_readout,sizeof(model.deck[deck].key_readout));
        /* Effective key: original + applied shift + tempo transpose unless Master Tempo holds it. */
        struct xz_playing_key playing={0};int valid=key_valid[deck]&&xz_key_playing(&key_snapshot[deck],applied_cents,&playing);
        if(key_sync[deck].valid&&valid&&key_snapshot[deck].epoch==key_sync[deck].epoch&&cents!=key_sync[deck].cents)
            key_sync_end(deck,key_player(deck),0);
        if(key_sync[deck].valid)__atomic_fetch_or(&key_sync_led_mask,1u<<deck,__ATOMIC_RELEASE);
        else __atomic_fetch_and(&key_sync_led_mask,~(1u<<deck),__ATOMIC_RELEASE);
        model.deck[deck].key_synced=key_sync[deck].valid;
        char line[32]="";
        if(valid&&(playing.shift_cents||key_sync[deck].valid)){
            /* Follows the stock key text in its own format: "> 9A -22c" when the key moved, "+16c" when only tuned. */
            char now[8];xz_music_key_format(playing.key,key_snapshot[deck].format,now);int n=0;
            if(playing.key.root!=key_snapshot[deck].original.root)n=snprintf(line,sizeof(line),"> %s",now);
            if(playing.cents&&n>=0&&(size_t)n<sizeof(line))n+=snprintf(line+n,sizeof(line)-(size_t)n,"%s%+dc",n?" ":"",playing.cents);
            if(key_sync[deck].valid&&n>=0&&(size_t)n<sizeof(line))snprintf(line+n,sizeof(line)-(size_t)n,"%sKEY SYNC",n?"  ":"");
        }
        xz_key_line_publish(deck,line);
        {
            /* Deck strip: original key, what the deck plays now, and KEY SYNC or its error. */
            struct xz_key_strip_deck *s=&key_strip[deck];memset(s,0,sizeof(*s));
            s->valid=valid;s->synced=key_sync[deck].valid;
            if(valid){
                xz_music_key_format(key_snapshot[deck].original,shown.format,s->original);
                xz_music_key_format(playing.key,shown.format,s->effective);
                s->cents=playing.cents;
                s->moved=playing.key.root!=key_snapshot[deck].original.root||playing.key.minor!=key_snapshot[deck].original.minor;
            }
            if(strip_error_until[deck]&&(int32_t)(xz_game_milliseconds()-strip_error_until[deck])<0)
                memcpy(s->error,strip_error[deck],sizeof(s->error));
            else strip_error_until[deck]=0;
        }
        xz_mods_key_proof_v1.deck[deck]=(struct xz_key_ui_deck_proof){valid,key_snapshot[deck].epoch,
            valid?(uint32_t)key_snapshot[deck].original.root:UINT32_MAX,valid?(uint32_t)key_snapshot[deck].original.minor:0,
            valid?(uint32_t)playing.key.root:UINT32_MAX,valid?(uint32_t)key_snapshot[deck].master:0,
            valid?(uint32_t)key_snapshot[deck].master_tempo:0,valid?playing.cents:0,cents};
        model.deck[deck].key_color=key_valid[deck]&&key_snapshot[deck].master?0x52d794:0xa8b2bf;
        if (audio_available) {
            model.deck[deck].ready |= XZ_UI_STEM;
            if (xz_audio_get_status(deck, &audio_status[deck]) == 0) {
                struct xz_audio_status *s = &audio_status[deck];
                model.deck[deck].usb_reason = usb_stem_reason(s);
                {
                    char line[64];
                    model.deck[deck].live_level = xz_live_stems_note
                        ? xz_live_stems_note(deck, line, sizeof line, model.deck[deck].live_brief, sizeof model.deck[deck].live_brief) : 0;
                    if (!model.deck[deck].live_level) model.deck[deck].live_brief[0] = 0;
                    struct xz_live_progress p;
                    memset(&model.deck[deck].live, 0, sizeof model.deck[deck].live);
                    model.deck[deck].live.eta_s = -1;
                    if (xz_live_stems_progress && xz_live_stems_progress(deck, &p))
                        model.deck[deck].live = (struct xz_ui_live){p.stage, p.indeterminate, p.fill, p.whole, p.eta_s};
                    if (deck == 0) {
                        struct xz_live_server server;
                        model.live_server = xz_live_stems_server ? xz_live_stems_server(&server) : 0;
                        model.live_sign = xz_live_stems_sign ? xz_live_stems_sign() : model.live_server;
                        if (model.live_server) {
                            memcpy(model.live_server_ip, server.ip, 4);
                            memcpy(model.live_server_name, server.name, sizeof model.live_server_name);
                            model.live_server_flags = (unsigned char)((server.broadcast ? 1 : 0) | (server.several ? 2 : 0));
                        }
                    }
                }
                stem_generation_sync_locked(deck,s);
                model.deck[deck].stem_format=s->format_name[0]?s->format_name:NULL;
                model.deck[deck].stem_error=s->error[0]?s->error:NULL;
                if(s->state!=XZ_AUDIO_EXPERIMENTAL_READY&&s->state!=XZ_AUDIO_PREPARED_ALIGNING&&s->state!=XZ_AUDIO_PREPARED_BUFFERING)
                    model.deck[deck].ready&=~XZ_UI_STEM;
                xz_prepared_proof_v1.deck[deck] = (struct prepared_proof_deck){s->state,s->reader_rate,s->reader_frames,s->mixed_blocks,s->skipped_blocks,s->alignment_frames,s->alignment_correlation};
                if (s->prepared && s->state == XZ_AUDIO_EXPERIMENTAL_READY && reported_generation[deck] != s->generation) {
                    char line[160];snprintf(line,sizeof(line),"PREPARED_STEMS_READY: deck=%d rate=%u frames=%u lag=%d correlation=%.6f",deck+1,s->reader_rate,s->reader_frames,s->alignment_frames,s->alignment_correlation);
                    xz_log(line);reported_generation[deck] = s->generation;
                }
                /* UI refresh thread only. Immediate run/state changes, <=4 Hz duration updates. */
                {
                    static uint32_t generation[2],runs[2],last[2],mode[2],logged_at[2];
                    uint32_t now=xz_game_milliseconds();
                    if(generation[deck]!=s->generation){generation[deck]=s->generation;runs[deck]=last[deck]=mode[deck]=0;}
                    if(s->starve_runs&&(runs[deck]!=s->starve_runs||mode[deck]!=s->starvation||
                        (last[deck]!=s->starve_last_frames&&(uint32_t)(now-logged_at[deck])>=250))){
                        char line[192];snprintf(line,sizeof(line),"STEM_STARVE: deck=%d runs=%u last_ms=%u max_ms=%u last_frames=%u max_frames=%u fallback=%s",
                            deck+1,s->starve_runs,s->starve_last_ms,s->starve_max_ms,s->starve_last_frames,s->starve_max_frames,
                            s->starve_fallback==XZ_OC_STARVE_UNITY?"unity":"held");
                        xz_log(line);runs[deck]=s->starve_runs;last[deck]=s->starve_last_frames;mode[deck]=s->starvation;logged_at[deck]=now;
                    }
                }
                const char *path = audio_status[deck].path;
                const char *name = strrchr(path, '/');
                model.deck[deck].track = path[0] ? (name ? name + 1 : path) : "NO TRACK CAPTURED";
                model.deck[deck].status = xz_audio_state_name(audio_status[deck].state);
                model.deck[deck].stem_loading = s->state==XZ_AUDIO_PREPARED_ALIGNING || s->state==XZ_AUDIO_PREPARED_BUFFERING;
                model.deck[deck].wave_peaks = NULL; model.deck[deck].wave_count = 0;
                if (xz_audio_waveform(deck, 2, overview[deck], sizeof(overview[deck]), NULL)) {
                    for (unsigned i=0;i<sizeof(overview[deck]);i++) overview[deck][i]=(unsigned char)(overview[deck][i]*255/31);
                    model.deck[deck].wave_peaks=overview[deck];model.deck[deck].wave_count=sizeof(overview[deck]);
                }
            }
        }
    }
    struct xz_master_observation authority=key_master();
    struct xz_deck_key views[4];memset(views,0,sizeof views);
    for(int d=0;d<4;d++)(void)deck_key_read(d,&views[d],NULL);
    struct xz_deck_key master;int have_master=key_master_shown_locked(&authority,views,&master);
    pthread_mutex_lock(&key_projection_mutex);
    key_projection.master=master;key_projection.deck=authority.deck;
    key_projection.format=model.key_format==2?XZ_KEY_CAMELOT:model.key_format==1?XZ_KEY_CLASSIC:
        key_valid[0]?key_snapshot[0].format:key_valid[1]?key_snapshot[1].format:XZ_KEY_CLASSIC;key_projection.feedback=model.key_feedback;
    key_projection.traffic=model.browse_traffic;key_projection.at=xz_game_milliseconds();
    pthread_mutex_unlock(&key_projection_mutex);
    for(int d=0;d<4;d++){
        struct xz_ui_deck *u=&model.deck[d];const struct xz_deck_key *k=&views[d];
        if(d>=2){
            u->ready&=~(XZ_UI_KEY|XZ_UI_KEYSYNC);u->key_synced=k->engaged;u->key_semitones=(int)round(k->desired_cents*.01);
            if(k->engine_ready&&k->metadata_valid&&k->audio_state!=XZ_KEY_AUDIO_EMERGENCY)u->ready|=XZ_UI_KEY;
            char original[8],playing[8];int format=key_projection.format;
            xz_music_key_format(k->original,format,original);xz_music_key_format(k->playing.key,format,playing);
            if(!k->metadata_valid)snprintf(u->key_readout,sizeof u->key_readout,"KEY --");
            else if(k->playing_valid&&k->request_revision!=k->applied_revision)
                snprintf(u->key_readout,sizeof u->key_readout,"%s > %s %+dc / REQ %+dc",original,playing,k->playing.cents,k->desired_cents);
            else if(k->playing_valid)snprintf(u->key_readout,sizeof u->key_readout,"%s > %s %+dc",original,playing,k->playing.cents);
            else snprintf(u->key_readout,sizeof u->key_readout,"TRACK %s / REQUEST %+dc",original,k->desired_cents);
        }
        u->ready&=~XZ_UI_KEYSYNC;u->key_master=have_master&&authority.deck==d;
        if(k->engine_ready&&(k->engaged||(have_master&&authority.deck!=d&&k->metadata_valid))&&
            (d>=2||native_master_tempo_on))u->ready|=XZ_UI_KEYSYNC;
        u->key_color=0xa8b2bf;
        if(have_master&&d!=authority.deck&&k->playing_valid){
            enum xz_key_match match=xz_key_match(k->playing,master.playing);
            u->key_color=match==XZ_KEY_COMPATIBLE?0x52d794:match==XZ_KEY_DETUNED?0xffbd59:0xa8b2bf;
        }
    }
    for(int d=0;d<2;d++){
        key_strip[d].sync_master=have_master&&authority.deck==d;
        key_strip[d].match_color=model.browse_traffic?model.deck[d].key_color:0;
    }
    classic_cost_master(have_master);
    xz_key_browser_master(have_master?&master.playing:NULL,model.key_format==2?XZ_KEY_CAMELOT:XZ_KEY_CLASSIC);
    xz_key_traffic_master(have_master?&master.playing:NULL);
    xz_key_browser_configure(model.browse_columns,model.browse_key_prefix,model.browse_traffic,model.key_format);
    int focus=xz_native_focus_deck();
    if(focus!=native_focus){native_focus=focus;followed_generation=0;}
    int pc_contact=inline_contact&&model.deck[inline_contact_deck].pc_stems.source==XZ_UI_SOURCE_PC;
    if(!pc_contact&&focus>=0&&focus<2&&model.deck[focus].pc_stems.source==XZ_UI_SOURCE_LOCAL&&audio_status[focus].prepared&&
       audio_status[focus].generation!=followed_generation){
        followed_generation=audio_status[focus].generation;
        if(inline_ui.deck!=focus){
            struct xz_ui_action cancelled[XZ_UI_ACTIONS];xz_ui_cancel(&inline_ui,cancelled);
            inline_cancelled=inline_contact;inline_ui.deck=focus;
            if(!touch.visible)ui.deck=focus;
        }
    }
    __atomic_add_fetch(&xz_prepared_proof_v1.sequence,1,__ATOMIC_SEQ_CST);
    __atomic_add_fetch(&xz_mods_key_proof_v1.sequence,1,__ATOMIC_SEQ_CST);
}
/* ---- Gather-outside-ui_mutex refresh for owner_tick (and shared commit path) ----
   On the XDJ-XZ, xz_ui_runtime_owner_tick() runs on gui_task (RR 24 on CPU 1), while the display presenter
   xz-present runs at FIFO 26 on the same core. Holding ui_mutex across ~1.5 ms of external provider reads
   (native memory reads, audio/live-stems/extra-decks mutexes, support/update/doom syscalls, overview scans)
   meant ~9% of owner ticks were preempted mid-hold by xz-present for its 8-14 ms copy+prepare burst, leaving
   ui_mutex held 7-18 ms. Gathering all external snapshots outside ui_mutex shrinks the critical section to a
   pure in-memory model commit (~20-40 us) and flushes external notifications/logs after unlock. */
struct ui_refresh_cfg {
    int touch_visible, sdk_started, audio_available, key_available, dj_present;
    int ram_debug, metrics_enabled, wad_offset, shell_background;
    int key_format, key_feedback, browse_traffic;
    int need_ram_debug_sample, need_aux;
    uint32_t now_ms;
};
struct ui_refresh_snap {
    uint32_t now_ms;
    int shell_background;
    int key_format_used, proj_format_used;
    enum xz_net_result net_result;
    struct xz_net_view net_view;
    int has_djlink, has_ablink;
    struct xz_djlink_status djlink;
    struct xz_link_status ablink;
    int sdk_ran, sdk_fresh;
    struct xz_sdk_snapshot sdk_read;
    unsigned pc_available_roles;
    int pc_link, pc_valid[2];
    struct xz_pc_stem_source pc_src[2];
    int has_modern_look;
    struct xz_ui_modern_look modern_look;
    int extra_jump_page[2];
    struct xz_extra_route_status route;
    int has_stock_window, hub_calm;
    char stock_window[XZ_STOCK_WINDOW_TEXT];
    int doom_running, has_aux, doom_ready, has_support;
    struct xz_doom_browser doom;
    struct xz_update_model update;
    struct xz_support_model support;
    const char *theme_status, *key_browser_status;
    uint32_t list_generation;
    int native_play_visible, native_focus;
    int ram_ok[4];
    struct xz_ram_status ram[4];
    char ram_msg[4][sizeof(model.deck[0].ram.message)];
    uint64_t ram_retained_stems[4];
    int audio_ok[2];
    struct xz_audio_status audio[2];
    int live_level[2];
    char live_brief[2][64];
    int has_live_progress[2];
    struct xz_live_progress live_progress[2];
    int live_server, live_sign;
    struct xz_live_server live_srv;
    int overview_ran[2], overview_ok[2];
    unsigned char overview[2][192];
    int dj_usb[2];
    int key_valid[2], desired_cents[2], applied_cents[2], applied_ok[2], has_applied[2];
    int key_semitones[2], playing_valid[2], key_moved[2];
    struct xz_key_snapshot key_snap[2];
    struct xz_playing_key playing[2];
    char key_readout[2][sizeof(model.deck[0].key_readout)];
    char key_orig_str[2][8], key_eff_str[2][8];
    int extra_ok;
    struct xz_extra_decks extra;
    char extra_key_readout[2][sizeof(model.deck[2].key_readout)];
    struct xz_master_observation authority;
    int ram_debug_sampled, ram_debug_valid;
    struct sysinfo sys_info;
    int has_metrics;
    struct xz_metrics_sample metrics;
};
struct ui_refresh_post {
    int hub_calm_changed, hub_calm;
    int has_ram_only;
    unsigned ram_only;
    int key_line_set[2];
    char key_line[2][32];
    int have_master, master_format;
    struct xz_playing_key master_key;
    int browse_columns[3], browse_key_prefix, browse_traffic, key_format;
    unsigned log_count;
    char logs[4][192];
};
static struct ui_refresh_snap owner_snap, locked_snap;
static struct ui_refresh_post owner_post;
/* Lock-free 4-state handoff between gui_task (RR 24) and xz-present (FIFO 26):
   0 = IDLE, 1 = GATHERING (gui_task writes owner_snap), 2 = READY_TO_COMMIT (xz-present commits owner_snap
   under ui_mutex and writes owner_post), 3 = READY_TO_FLUSH (gui_task flushes owner_post outside ui_mutex). */
enum { OWNER_IDLE = 0, OWNER_GATHERING = 1, OWNER_READY_COMMIT = 2, OWNER_READY_FLUSH = 3 };
static int owner_handoff;
static uint32_t aux_poll_ms;
static uint64_t (*ui_next_present_us)(void);
static uint64_t ui_wall_us(void){
    struct timeval tv;gettimeofday(&tv,NULL);
    return (uint64_t)tv.tv_sec*1000000u+(uint64_t)tv.tv_usec;
}
/* True when the FIFO 26 presenter is due to wake within margin_us, so RR 24 gui_task must not take ui_mutex. */
static int ui_vblank_imminent(uint32_t margin_us){
    if(!ui_next_present_us)return 0;
    uint64_t next=ui_next_present_us();
    if(!next)return 0;
    uint64_t now=ui_wall_us();
    return next<=now||(next-now)<=(uint64_t)margin_us;
}
static void ui_post_log(struct ui_refresh_post *post,const char *line){
    if(post->log_count<4){snprintf(post->logs[post->log_count],sizeof post->logs[0],"%s",line);post->log_count++;}
}
static struct ui_refresh_cfg ui_refresh_cfg_locked(uint32_t now,int shell_background,int allow_aux){
    struct ui_refresh_cfg cfg={0};
    cfg.touch_visible=touch.visible;
    cfg.sdk_started=sdk_started;
    cfg.audio_available=audio_available;
    cfg.key_available=key_available;
    cfg.dj_present=model.dj!=NULL;
    cfg.ram_debug=model.ram_debug;
    cfg.metrics_enabled=model.metrics_enabled;
    cfg.wad_offset=ui.wad_offset;
    cfg.shell_background=shell_background&&!touch.visible;
    cfg.key_format=model.key_format;
    cfg.key_feedback=model.key_feedback;
    cfg.browse_traffic=model.browse_traffic;
    cfg.now_ms=now;
    cfg.need_ram_debug_sample=model.ram_debug&&(!xz_mods_ram_debug_v1.samples||(uint32_t)(now-ram_debug_sample_ms)>=1000u);
    cfg.need_aux=allow_aux&&(touch.visible||!aux_poll_ms||(uint32_t)(now-aux_poll_ms)>=2000u);
    return cfg;
}
static void ui_refresh_gather(struct ui_refresh_snap *s,const struct ui_refresh_cfg *cfg){
    memset(s,0,sizeof *s);
    s->now_ms=cfg->now_ms;
    s->shell_background=cfg->shell_background;
    s->key_format_used=cfg->key_format;
    s->net_result=xz_net_runtime_read?xz_net_runtime_read(&s->net_view):XZ_NET_NEEDS_BACKEND;
    s->has_djlink=xz_djlink_runtime_status&&xz_djlink_runtime_status(&s->djlink);
    s->has_ablink=xz_link_runtime_status&&xz_link_runtime_status(&s->ablink);
    if(cfg->sdk_started){
        s->sdk_ran=1;
        s->sdk_fresh=xz_sdk_host_read&&xz_sdk_host_read(&s->sdk_read)==0;
    }
    s->pc_available_roles=xz_pc_wave_available_roles();
    s->pc_link=xz_pc_stems_native_ready();
    for(unsigned d=0;d<2;d++)s->pc_valid[d]=pc_source(d,&s->pc_src[d]);
    s->has_modern_look=xz_shell_runtime_look&&xz_shell_runtime_look(&s->modern_look);
    for(int d=2;d<4;d++)s->extra_jump_page[d-2]=extra_jump_page(d);
    if(xz_extra_decks_route_status)s->route=xz_extra_decks_route_status();
    s->has_stock_window=xz_stock_window_text&&xz_stock_window_text(s->stock_window);
    s->hub_calm=xz_stock_usb_hub_text&&xz_stock_usb_hub_text()!=NULL;
    s->doom_running=xz_doom_running();
    if(cfg->need_aux){
        s->has_aux=1;
        s->doom_ready=xz_doom_ready();
        xz_doom_browser_read(cfg->wad_offset,&s->doom);
        xz_update_read(&s->update);
        if(xz_support_read){xz_support_read(&s->support,0);s->has_support=1;}
    }
    s->theme_status=xz_native_skin_status();
    s->key_browser_status=xz_key_browser_status();
    s->list_generation=xz_key_browser_list_generation();
    s->native_play_visible=xz_native_play_visible();
    s->native_focus=xz_native_focus_deck();
    for(int d=0;d<4;d++){
        if(xz_ram_deck_status_try)s->ram_ok[d]=xz_ram_deck_status_try((unsigned)d,&s->ram[d]);
        else if(xz_ram_deck_status){xz_ram_deck_status((unsigned)d,&s->ram[d]);s->ram_ok[d]=1;}
        else if(d<2){xz_ram_status(d,&s->ram[d]);s->ram_ok[d]=1;}
    }
    s->dj_usb[0]=s->dj_usb[1]=-1;
    int any_local_audio=0;
    for(int d=0;d<2;d++){
        int local=s->pc_valid[d]&&!s->pc_src[d].pc;
        if(!local)continue;
        s->key_valid[d]=xz_key_native_snapshot((unsigned)d,&s->key_snap[d]);
        if(cfg->key_available&&s->key_valid[d]){
            xz_key_get_desired_cents(d,s->key_snap[d].epoch,&s->desired_cents[d]);
            s->key_semitones[d]=(int)round(s->desired_cents[d]*.01);
            s->applied_ok[d]=xz_key_get_applied_cents(d,s->key_snap[d].epoch,&s->applied_cents[d])==0;
            s->has_applied[d]=xz_key_has_applied&&xz_key_has_applied(d,s->key_snap[d].epoch);
        }
        /* Pre-format key readout and strip strings outside ui_mutex. */
        struct xz_key_snapshot shown=s->key_snap[d];
        if(cfg->key_format==1)shown.format=XZ_KEY_CLASSIC;else if(cfg->key_format==2)shown.format=XZ_KEY_CAMELOT;
        xz_key_readout(s->key_valid[d]?&shown:NULL,s->applied_cents[d],s->key_readout[d],sizeof s->key_readout[d]);
        s->playing_valid[d]=s->key_valid[d]&&xz_key_playing(&s->key_snap[d],s->applied_cents[d],&s->playing[d]);
        if(s->playing_valid[d]){
            xz_music_key_format(s->key_snap[d].original,shown.format,s->key_orig_str[d]);
            xz_music_key_format(s->playing[d].key,shown.format,s->key_eff_str[d]);
            s->key_moved[d]=s->playing[d].key.root!=s->key_snap[d].original.root||s->playing[d].key.minor!=s->key_snap[d].original.minor;
        }
        int need_audio=cfg->audio_available||(s->ram_ok[d]&&(s->ram[d].state==XZ_RAM_READY||s->ram[d].state==XZ_RAM_DETACHED));
        if(need_audio&&xz_audio_get_status(d,&s->audio[d])==0){
            s->audio_ok[d]=1;
            if(cfg->audio_available){
                any_local_audio=1;
                char tmp_line[64];
                s->live_level[d]=xz_live_stems_note
                    ?xz_live_stems_note(d,tmp_line,sizeof tmp_line,s->live_brief[d],sizeof s->live_brief[d]):0;
                if(!s->live_level[d])s->live_brief[d][0]=0;
                s->has_live_progress[d]=xz_live_stems_progress&&xz_live_stems_progress(d,&s->live_progress[d]);
                if(cfg->touch_visible){
                    s->overview_ran[d]=1;
                    s->overview_ok[d]=xz_audio_waveform(d,2,s->overview[d],sizeof s->overview[d],NULL);
                }
            }
            if(cfg->dj_present&&xz_dj_runtime_usb_of)s->dj_usb[d]=xz_dj_runtime_usb_of(s->audio[d].path);
        }
    }
    /* Pre-format RAM status strings outside ui_mutex. */
    for(int d=0;d<4;d++){
        if(!s->ram_ok[d])continue;
        s->ram[d].message[sizeof(s->ram[d].message)-1]=0;
        size_t mlen=strnlen(s->ram[d].message,sizeof s->ram_msg[d]-1);
        memcpy(s->ram_msg[d],s->ram[d].message,mlen);s->ram_msg[d][mlen]=0;
        if(d<2&&(s->ram[d].state==XZ_RAM_READY||s->ram[d].state==XZ_RAM_DETACHED)){
            struct xz_audio_status local={0};
            const struct xz_audio_status *a=s->audio_ok[d]?&s->audio[d]:NULL;
            if(!a){xz_audio_get_status(d,&local);a=&local;}
            s->ram_retained_stems[d]=a->stems_whole?a->retained_stems_bytes:0;
            snprintf(s->ram_msg[d],sizeof s->ram_msg[d],"ORIGINAL IN RAM / %s",
                s->ram_retained_stems[d]?"PREPARED STEMS IN RAM":"STEMS STILL NEED USB");
        }
    }
    if(cfg->audio_available&&any_local_audio){
        s->live_server=xz_live_stems_server?xz_live_stems_server(&s->live_srv):0;
        s->live_sign=xz_live_stems_sign?xz_live_stems_sign():s->live_server;
    }
    s->extra_ok=xz_extra_decks_snapshot&&xz_extra_decks_snapshot(&s->extra);
    s->proj_format_used=cfg->key_format==2?XZ_KEY_CAMELOT:cfg->key_format==1?XZ_KEY_CLASSIC:
        s->key_valid[0]?s->key_snap[0].format:s->key_valid[1]?s->key_snap[1].format:XZ_KEY_CLASSIC;
    /* Pre-format DECK 3/4 key readouts outside ui_mutex. */
    for(int d=2;d<4;d++){
        struct xz_deck_key k={0};
        if(s->extra_ok){
            const struct xz_extra_deck *ed=&s->extra.deck[d-2];
            if(ed->loaded&&(ed->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY_STATE))&&ed->key_state.engine_ready)k=ed->key_state;
        }
        char original[8],playing_str[8];
        xz_music_key_format(k.original,s->proj_format_used,original);
        xz_music_key_format(k.playing.key,s->proj_format_used,playing_str);
        if(!k.metadata_valid)snprintf(s->extra_key_readout[d-2],sizeof s->extra_key_readout[d-2],"KEY --");
        else if(k.playing_valid&&k.request_revision!=k.applied_revision)
            snprintf(s->extra_key_readout[d-2],sizeof s->extra_key_readout[d-2],"%s > %s %+dc / REQ %+dc",original,playing_str,k.playing.cents,k.desired_cents);
        else if(k.playing_valid)snprintf(s->extra_key_readout[d-2],sizeof s->extra_key_readout[d-2],"%s > %s %+dc",original,playing_str,k.playing.cents);
        else snprintf(s->extra_key_readout[d-2],sizeof s->extra_key_readout[d-2],"TRACK %s / REQUEST %+dc",original,k.desired_cents);
    }
    s->authority=(struct xz_master_observation){.deck=XZ_MASTER_UNKNOWN};
    if(xz_sync_link_runtime_master_observe){
        /* Aged against the clock read after the copy, as key_master() does. cfg->now_ms is the start of this
           refresh: every provider read above lies between it and the copy, and on CLASSIC's worker (normal
           priority) so does any time the worker was kept off its core. Stock's sync pass publishes a newer
           observation in that time, and the unsigned age of one stamped after cfg->now_ms wrapped past the limit:
           a healthy master read as lost for one refresh. That took MASTER off the key readout and, through
           ui_refresh_post_flush (xz_key_browser_master), made the stock interface thread repaint its whole
           screen, twice: once for the loss and once for the return. */
        if(!xz_sync_link_runtime_master_observe(&s->authority)||!s->authority.revision||!s->authority.operator_epoch||
           (uint32_t)(xz_game_milliseconds()-s->authority.observed_ms)>XZ_MASTER_MAX_AGE_MS)
            s->authority=(struct xz_master_observation){.deck=XZ_MASTER_UNKNOWN};
    }else if(!(xz_extra_decks_route&&xz_extra_decks_route().available)){
        for(int d=0;d<2;d++){
            if(s->key_valid[d]&&s->key_snap[d].master){
                if(s->authority.deck>=0){s->authority=(struct xz_master_observation){.deck=XZ_MASTER_UNKNOWN};break;}
                s->authority.deck=d;s->authority.revision=s->key_snap[d].epoch;s->authority.operator_epoch=1;
            }
        }
    }
    if(cfg->need_ram_debug_sample){
        s->ram_debug_sampled=1;
        s->ram_debug_valid=sysinfo(&s->sys_info)==0;
    }
    if(cfg->metrics_enabled&&xz_metrics_snapshot){
        xz_metrics_snapshot(&s->metrics);
        s->has_metrics=1;
    }
}
static void ui_refresh_commit_locked(const struct ui_refresh_snap *s,struct ui_refresh_post *post){
    memset(post,0,sizeof *post);
    /* Network */
    if(s->net_result==XZ_NET_OK)model.network=s->net_view;
    else if(s->net_result==XZ_NET_NEEDS_BACKEND){
        model.network.result=s->net_result;model.network.phase=XZ_NET_NEEDS_SETUP;
        snprintf(model.network.detail,sizeof model.network.detail,"Start the network worker in this RAM loader, then detect again");
    }
    if(s->has_djlink)model.djlink=s->djlink;
    if(s->has_ablink)model.ablink=s->ablink;
    /* SDK */
    if(s->sdk_ran&&sdk_started){
        if(s->sdk_fresh)sdk_read=s->sdk_read;
        xz_sdk_ui_model_read(&model.sdk,s->sdk_fresh?&sdk_read:NULL,sdk_display_busy());
        struct xz_sdk_ui_change change=xz_sdk_ui_session_step(&sdk_session,model.sdk.foreground,model.fb_takeover);
        sdk_takeover(change);
        if(change.close_panel&&touch.visible){xz_native_touch_visible(&touch,0);shell_return_arm_locked();__atomic_store_n(&visible,0,__ATOMIC_RELEASE);}
    }
    /* PC stems commit (no native memory reads under ui_mutex) */
    pc_available_roles=s->pc_available_roles;
    {
        int connected[4]={0};uint32_t epochs[4]={0};
        pthread_mutex_lock(&pc_mutex);
        if(pc_last_link&&!s->pc_link){memset(pc_map_confirmed,0,sizeof(pc_map_confirmed));pc_link_epoch++;}
        pc_last_link=s->pc_link;
        for(unsigned d=0;d<2;d++){
            if(s->pc_valid[d]&&s->pc_src[d].pc&&s->pc_src[d].slot>=0){
                unsigned target=(unsigned)s->pc_src[d].slot;
                epochs[target]=s->pc_src[d].epoch;
                connected[target]=s->pc_link&&pc_observing&&s->pc_src[d].linked&&s->pc_src[d].rekordbox&&s->pc_src[d].loaded;
            }
        }
        for(unsigned target=0;target<4;target++){
            xz_pc_stems_session(&pc_stems,target,connected[target],((uint64_t)pc_link_epoch<<32)|epochs[target]);
            if(connected[target]&&pc_map_confirmed[target])xz_pc_stems_verify(&pc_stems,target);
        }
        xz_pc_stems_tick(&pc_stems,s->now_ms);
        pc_present=0;
        for(unsigned d=0;d<2;d++){
            int kind=s->pc_valid[d]?(s->pc_src[d].pc?XZ_UI_SOURCE_PC:XZ_UI_SOURCE_LOCAL):XZ_UI_SOURCE_UNKNOWN;
            int target=s->pc_valid[d]?s->pc_src[d].slot:-1;
            uint32_t epoch=s->pc_valid[d]?s->pc_src[d].epoch:0;
            if(pc_previous_source[d]!=kind||pc_previous_target[d]!=target||pc_previous_epoch[d]!=epoch){
                struct xz_ui_action cancelled[XZ_UI_ACTIONS];
                if(inline_contact&&inline_contact_deck==(int)d){xz_ui_cancel(&inline_ui,cancelled);inline_cancelled=1;}
                if(ui.deck==(int)d){xz_ui_cancel(&ui,cancelled);if(touch.capture)touch.opening_contact=1;}
                pc_test[d].valid=0;
                pc_previous_source[d]=kind;pc_previous_target[d]=target;pc_previous_epoch[d]=epoch;
                if(kind!=XZ_UI_SOURCE_LOCAL)pc_setup_step[d]=XZ_UI_PC_STEP_DETECT;
            }
            struct xz_ui_pc_stems *out=&model.deck[d].pc_stems;
            *out=(struct xz_ui_pc_stems){.source=kind,.target=target,.epoch=epoch,.available=pc_available_roles,.setup_step=pc_setup_step[d]};
            if(kind!=XZ_UI_SOURCE_LOCAL)pc_present=1;
            if(target>=0&&target<4){
                struct xz_pc_stem_state *state=&pc_stems.deck[target];
                out->connected=state->connected;out->verified=state->verified;out->caps=state->caps;
                out->known=state->known;out->active=state->active;out->pending=state->pending;
            }
            if(!s->pc_valid[d])out->reason="PLAYER SOURCE IS NOT READABLE";
            else if(kind==XZ_UI_SOURCE_PC&&!pc_observing)out->reason="PC SOURCE OBSERVER IS UNAVAILABLE";
            else if(kind==XZ_UI_SOURCE_PC&&!s->pc_src[d].linked)out->reason="RECONNECT THE COMPUTER BY USB";
            else if(kind==XZ_UI_SOURCE_PC&&!s->pc_src[d].rekordbox)out->reason="OPEN THE DJ SOFTWARE IN PERFORMANCE MODE";
            else if(kind==XZ_UI_SOURCE_PC&&!s->pc_src[d].loaded)out->reason="LOAD AN ANALYZED TRACK IN THE DJ SOFTWARE";
            else if(kind==XZ_UI_SOURCE_PC&&!out->verified)out->reason="IMPORT THE XZ STEMS MAP AND RUN THE LIVE TEST";
        }
        pthread_mutex_unlock(&pc_mutex);
    }
    /* Deck status */
    deck_view_follow_locked();
    if(s->has_modern_look)model.modern_look=s->modern_look;
    else memset(&model.modern_look,0,sizeof model.modern_look);
    for(int d=0;d<4;d++)model.jump_page[d]=d<2?jump_state.page[d]:s->extra_jump_page[d-2];
    model.route.state=(int)s->route.state;model.route.fail_part=(int)s->route.fail_part;
    memcpy(model.route.reason,s->route.reason,sizeof model.route.reason);
    model.route.reason[sizeof model.route.reason-1]=0;
    model.route.checked_at_ms=s->route.checked_at_ms;model.route.revision=s->route.revision;
    model.route.ready_revision=s->route.ready_revision;
    if(s->has_stock_window){memcpy(stock_window_copy,s->stock_window,sizeof stock_window_copy);model.stock_window=stock_window_copy;}
    else model.stock_window=NULL;
    if(s->hub_calm!=hub_calm_shown){
        hub_calm_shown=s->hub_calm;
        post->hub_calm_changed=1;post->hub_calm=s->hub_calm;
    }
    model.settings_flash=settings_flash_at&&(uint32_t)(s->now_ms-settings_flash_at)<3000u;
    if(s->has_aux){
        aux_poll_ms=s->now_ms?s->now_ms:1u;
        model.doom_ready=s->doom_ready;
        model.doom=s->doom;ui.wad_offset=model.doom.offset;
        model.update=s->update;
        if(s->has_support)model.support=s->support;
    }
    if(!doom_phase&&s->doom_running){
        doom_previous_takeover=model.fb_takeover;doom_phase=2;model.fb_takeover=1;
        __atomic_store_n(&fb_takeover_active,1,__ATOMIC_RELEASE);
    }
    if(doom_phase){
        if(s->doom_running)doom_phase=2;
        if(!s->doom_running&&(doom_phase==2||(uint32_t)(s->now_ms-doom_launched_at)>5000u)){
            doom_phase=0;model.fb_takeover=doom_previous_takeover;
            __atomic_store_n(&fb_takeover_active,model.fb_takeover,__ATOMIC_RELEASE);
        }
    }
    model.theme_status=s->theme_status;
    model.key_browser_status=s->key_browser_status;
    if(model.dj&&xz_dj_runtime_current){
        int master=-1,playing=-1;
        for(int deck=0;deck<2;deck++){
            int usb=s->dj_usb[deck];
            if(usb<0)continue;
            if(s->key_valid[deck]&&s->key_snap[deck].master)master=usb;
            else if(playing<0)playing=usb;
        }
        xz_dj_runtime_current(master,playing,xz_ui_runtime_profile_selected());
        if(touch.visible&&(ui.page==XZ_UI_PROFILE_SETUP||ui.page==XZ_UI_PROFILE_EDIT)&&xz_dj_runtime_detail){
            int shown=xz_ui_profile_shown(&ui,&model);
            if(shown>=0)xz_dj_runtime_detail(shown);
        }
        int logo=xz_ui_profile_autopick(&ui,&model);
        if(logo>=0&&xz_dj_runtime_preview)xz_dj_runtime_preview(logo);
    }
    if(s->native_play_visible)play_list_generation=s->list_generation;
    if(!s->shell_background||__atomic_load_n(&inline_requested,__ATOMIC_ACQUIRE)!=XZ_STEM_LAYOUT_HIDDEN||
       (xz_native_four_detail&&xz_native_four_detail()>=0)||
       (xz_classic_mixer_runtime_visible&&xz_classic_mixer_runtime_visible()))
        inline_layout_publish();
    __atomic_add_fetch(&xz_prepared_proof_v1.sequence,1,__ATOMIC_SEQ_CST);
    __atomic_add_fetch(&xz_mods_key_proof_v1.sequence,1,__ATOMIC_SEQ_CST);
    for(int deck=0;deck<4;deck++){
        if(!s->ram_ok[deck])continue;
        const struct xz_ram_status *rs=&s->ram[deck];
        struct xz_ui_ram *r=&model.deck[deck].ram;
        switch(rs->state){
        case XZ_RAM_EMPTY:r->state=XZ_UI_RAM_EMPTY;break;
        case XZ_RAM_LOADING:r->state=XZ_UI_RAM_LOADING;break;
        case XZ_RAM_READY:r->state=XZ_UI_RAM_READY;break;
        case XZ_RAM_ERROR:r->state=XZ_UI_RAM_ERROR;break;
        case XZ_RAM_DETACHED:r->state=XZ_UI_RAM_DETACHED;break;
        default:r->state=XZ_UI_RAM_UNAVAILABLE;break;}
        r->copied=rs->copied;r->bytes=rs->bytes;r->retained_stems_bytes=s->ram_retained_stems[deck];
        r->reason=rs->reason;r->phase=rs->phase;r->key=rs->key;r->supported=rs->supported;
        r->route_up=rs->route_up;r->source_current=rs->source_current;r->can_request=rs->can_request;r->can_release=rs->can_release;
        r->retained_assets=rs->retained_assets;r->software=deck>=2;
        memcpy(r->message,s->ram_msg[deck],sizeof r->message);
    }
    if(xz_native_ram_notice_set){
        unsigned ram_only=0;
        for(int deck=0;deck<4;deck++)if(model.deck[deck].ram.state==XZ_UI_RAM_DETACHED)ram_only|=1u<<deck;
        post->has_ram_only=1;post->ram_only=ram_only;
    }
    struct xz_deck_key views[4];memset(views,0,sizeof views);
    for(int deck=0;deck<2;deck++){
        if(model.deck[deck].pc_stems.source!=XZ_UI_SOURCE_LOCAL){key_valid[deck]=0;continue;}
        model.deck[deck].ready=XZ_UI_GATE|XZ_UI_SMART|XZ_UI_THEME;
        model.deck[deck].usb_reason=XZ_UI_USB_WHY_ENGINE;
        key_valid[deck]=s->key_valid[deck];
        if(key_valid[deck])key_snapshot[deck]=s->key_snap[deck];
        int cents=s->desired_cents[deck],applied_cents=s->applied_cents[deck];
        int applied_ok=s->applied_ok[deck],has_applied=s->has_applied[deck];
        int key_recompute=(model.key_format!=s->key_format_used);
        if(key_sync[deck].valid&&key_valid[deck]&&key_snapshot[deck].epoch!=key_sync[deck].epoch){
            /* The new epoch already resets audio cents; never reset a new track's request. */
            if(key_sync_end(deck,key_player(deck),0)&&key_valid[deck]){
                key_valid[deck]=xz_key_native_snapshot((unsigned)deck,&key_snapshot[deck]);
                key_recompute=1;
                if(key_available&&key_valid[deck]){
                    cents=applied_cents=0;
                    xz_key_get_desired_cents(deck,key_snapshot[deck].epoch,&cents);
                    applied_ok=xz_key_get_applied_cents(deck,key_snapshot[deck].epoch,&applied_cents)==0;
                    has_applied=xz_key_has_applied&&xz_key_has_applied(deck,key_snapshot[deck].epoch);
                }
            }
        }
        if(key_available&&key_valid[deck]){
            model.deck[deck].ready|=XZ_UI_KEY;
            model.deck[deck].key_semitones=key_recompute?(int)round(cents*.01):s->key_semitones[deck];
        }else{cents=applied_cents=0;applied_ok=0;has_applied=0;}
        struct xz_playing_key playing={0};int valid=0;
        if(!key_recompute){
            memcpy(model.deck[deck].key_readout,s->key_readout[deck],sizeof model.deck[deck].key_readout);
            valid=s->playing_valid[deck];playing=s->playing[deck];
        }else{
            struct xz_key_snapshot shown=key_snapshot[deck];
            if(model.key_format==1)shown.format=XZ_KEY_CLASSIC;else if(model.key_format==2)shown.format=XZ_KEY_CAMELOT;
            xz_key_readout(key_valid[deck]?&shown:NULL,applied_cents,model.deck[deck].key_readout,sizeof(model.deck[deck].key_readout));
            valid=key_valid[deck]&&xz_key_playing(&key_snapshot[deck],applied_cents,&playing);
        }
        if(key_sync[deck].valid&&valid&&key_snapshot[deck].epoch==key_sync[deck].epoch&&cents!=key_sync[deck].cents)
            key_sync_end(deck,key_player(deck),0);
        if(key_sync[deck].valid)__atomic_fetch_or(&key_sync_led_mask,1u<<deck,__ATOMIC_RELEASE);
        else __atomic_fetch_and(&key_sync_led_mask,~(1u<<deck),__ATOMIC_RELEASE);
        model.deck[deck].key_synced=key_sync[deck].valid;
        post->key_line_set[deck]=1;post->key_line[deck][0]=0;
        if(valid&&(playing.shift_cents||key_sync[deck].valid)){
            char now_k[8];xz_music_key_format(playing.key,key_snapshot[deck].format,now_k);int n=0;
            if(playing.key.root!=key_snapshot[deck].original.root)n=snprintf(post->key_line[deck],sizeof(post->key_line[deck]),"> %s",now_k);
            if(playing.cents&&n>=0&&(size_t)n<sizeof(post->key_line[deck]))n+=snprintf(post->key_line[deck]+n,sizeof(post->key_line[deck])-(size_t)n,"%s%+dc",n?" ":"",playing.cents);
            if(key_sync[deck].valid&&n>=0&&(size_t)n<sizeof(post->key_line[deck]))snprintf(post->key_line[deck]+n,sizeof(post->key_line[deck])-(size_t)n,"%sKEY SYNC",n?"  ":"");
        }
        {
            struct xz_key_strip_deck *ks=&key_strip[deck];memset(ks,0,sizeof(*ks));
            ks->valid=valid;ks->synced=key_sync[deck].valid;
            if(valid){
                if(!key_recompute){
                    memcpy(ks->original,s->key_orig_str[deck],sizeof ks->original);
                    memcpy(ks->effective,s->key_eff_str[deck],sizeof ks->effective);
                    ks->moved=s->key_moved[deck];
                }else{
                    struct xz_key_snapshot shown=key_snapshot[deck];
                    if(model.key_format==1)shown.format=XZ_KEY_CLASSIC;else if(model.key_format==2)shown.format=XZ_KEY_CAMELOT;
                    xz_music_key_format(key_snapshot[deck].original,shown.format,ks->original);
                    xz_music_key_format(playing.key,shown.format,ks->effective);
                    ks->moved=playing.key.root!=key_snapshot[deck].original.root||playing.key.minor!=key_snapshot[deck].original.minor;
                }
                ks->cents=playing.cents;
            }
            if(strip_error_until[deck]&&(int32_t)(s->now_ms-strip_error_until[deck])<0)
                memcpy(ks->error,strip_error[deck],sizeof(ks->error));
            else strip_error_until[deck]=0;
        }
        xz_mods_key_proof_v1.deck[deck]=(struct xz_key_ui_deck_proof){valid,key_snapshot[deck].epoch,
            valid?(uint32_t)key_snapshot[deck].original.root:UINT32_MAX,valid?(uint32_t)key_snapshot[deck].original.minor:0,
            valid?(uint32_t)playing.key.root:UINT32_MAX,valid?(uint32_t)key_snapshot[deck].master:0,
            valid?(uint32_t)key_snapshot[deck].master_tempo:0,valid?playing.cents:0,cents};
        model.deck[deck].key_color=key_valid[deck]&&key_snapshot[deck].master?0x52d794:0xa8b2bf;
        if(key_valid[deck]){
            struct xz_deck_key *v=&views[deck];
            v->owner.native_epoch=key_snapshot[deck].epoch;v->original=key_snapshot[deck].original;v->metadata_valid=1;
            v->engine_ready=key_available;v->master_tempo=key_snapshot[deck].master_tempo;
            v->engaged=key_sync[deck].valid;v->target_deck=key_sync[deck].target_deck;
            v->desired_cents=cents;v->applied_cents=applied_cents;
            v->playing_valid=applied_ok&&valid;v->playing=playing;
            v->audio_state=v->playing_valid&&has_applied?XZ_KEY_AUDIO_APPLIED:XZ_KEY_AUDIO_PREPARED;
            if(v->audio_state==XZ_KEY_AUDIO_PREPARED&&v->desired_cents)v->playing_valid=0;
        }
        if(audio_available){
            model.deck[deck].ready|=XZ_UI_STEM;
            if(s->audio_ok[deck]){
                audio_status[deck]=s->audio[deck];
                struct xz_audio_status *as=&audio_status[deck];
                model.deck[deck].usb_reason=usb_stem_reason(as);
                model.deck[deck].live_level=s->live_level[deck];
                memcpy(model.deck[deck].live_brief,s->live_brief[deck],sizeof model.deck[deck].live_brief);
                memset(&model.deck[deck].live,0,sizeof model.deck[deck].live);
                model.deck[deck].live.eta_s=-1;
                if(s->has_live_progress[deck]){
                    const struct xz_live_progress *p=&s->live_progress[deck];
                    model.deck[deck].live=(struct xz_ui_live){p->stage,p->indeterminate,p->fill,p->whole,p->eta_s};
                }
                if(deck==0){
                    model.live_server=s->live_server;
                    model.live_sign=s->live_sign;
                    if(model.live_server){
                        memcpy(model.live_server_ip,s->live_srv.ip,4);
                        memcpy(model.live_server_name,s->live_srv.name,sizeof model.live_server_name);
                        model.live_server_flags=(unsigned char)((s->live_srv.broadcast?1:0)|(s->live_srv.several?2:0));
                    }
                }
                stem_generation_sync_locked(deck,as);
                model.deck[deck].stem_format=as->format_name[0]?as->format_name:NULL;
                model.deck[deck].stem_error=as->error[0]?as->error:NULL;
                if(as->state!=XZ_AUDIO_EXPERIMENTAL_READY&&as->state!=XZ_AUDIO_PREPARED_ALIGNING&&as->state!=XZ_AUDIO_PREPARED_BUFFERING)
                    model.deck[deck].ready&=~XZ_UI_STEM;
                xz_prepared_proof_v1.deck[deck]=(struct prepared_proof_deck){as->state,as->reader_rate,as->reader_frames,as->mixed_blocks,as->skipped_blocks,as->alignment_frames,as->alignment_correlation};
                if(as->prepared&&as->state==XZ_AUDIO_EXPERIMENTAL_READY&&reported_generation[deck]!=as->generation){
                    char line[160];snprintf(line,sizeof(line),"PREPARED_STEMS_READY: deck=%d rate=%u frames=%u lag=%d correlation=%.6f",deck+1,as->reader_rate,as->reader_frames,as->alignment_frames,as->alignment_correlation);
                    ui_post_log(post,line);reported_generation[deck]=as->generation;
                }
                {
                    static uint32_t generation[2],runs[2],last[2],mode[2],logged_at[2];
                    if(generation[deck]!=as->generation){generation[deck]=as->generation;runs[deck]=last[deck]=mode[deck]=0;}
                    if(as->starve_runs&&(runs[deck]!=as->starve_runs||mode[deck]!=as->starvation||
                        (last[deck]!=as->starve_last_frames&&(uint32_t)(s->now_ms-logged_at[deck])>=250u))){
                        char line[192];snprintf(line,sizeof(line),"STEM_STARVE: deck=%d runs=%u last_ms=%u max_ms=%u last_frames=%u max_frames=%u fallback=%s",
                            deck+1,as->starve_runs,as->starve_last_ms,as->starve_max_ms,as->starve_last_frames,as->starve_max_frames,
                            as->starve_fallback==XZ_OC_STARVE_UNITY?"unity":"held");
                        ui_post_log(post,line);runs[deck]=as->starve_runs;last[deck]=as->starve_last_frames;mode[deck]=as->starvation;logged_at[deck]=s->now_ms;
                    }
                }
                const char *path=audio_status[deck].path;
                const char *name=strrchr(path,'/');
                model.deck[deck].track=path[0]?(name?name+1:path):"NO TRACK CAPTURED";
                model.deck[deck].status=xz_audio_state_name(audio_status[deck].state);
                model.deck[deck].stem_loading=as->state==XZ_AUDIO_PREPARED_ALIGNING||as->state==XZ_AUDIO_PREPARED_BUFFERING;
                if(s->overview_ran[deck]){
                    model.deck[deck].wave_peaks=NULL;model.deck[deck].wave_count=0;
                    if(s->overview_ok[deck]){
                        for(unsigned i=0;i<sizeof(overview[deck]);i++)overview[deck][i]=(unsigned char)(s->overview[deck][i]*255/31);
                        model.deck[deck].wave_peaks=overview[deck];model.deck[deck].wave_count=sizeof(overview[deck]);
                    }
                }
            }
        }
    }
    if(s->extra_ok){
        for(int d=2;d<4;d++){
            const struct xz_extra_deck *ed=&s->extra.deck[d-2];
            if(ed->loaded&&(ed->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY_STATE))&&ed->key_state.engine_ready)
                views[d]=ed->key_state;
        }
    }
    struct xz_master_observation authority=s->authority;
    struct xz_deck_key master;int have_master=key_master_shown_locked(&authority,views,&master);
    pthread_mutex_lock(&key_projection_mutex);
    key_projection.master=master;key_projection.deck=authority.deck;
    key_projection.format=model.key_format==2?XZ_KEY_CAMELOT:model.key_format==1?XZ_KEY_CLASSIC:
        key_valid[0]?key_snapshot[0].format:key_valid[1]?key_snapshot[1].format:XZ_KEY_CLASSIC;key_projection.feedback=model.key_feedback;
    key_projection.traffic=model.browse_traffic;key_projection.at=s->now_ms;
    int proj_format=key_projection.format;
    pthread_mutex_unlock(&key_projection_mutex);
    for(int d=0;d<4;d++){
        struct xz_ui_deck *u=&model.deck[d];const struct xz_deck_key *k=&views[d];
        if(d>=2){
            u->ready&=~(XZ_UI_KEY|XZ_UI_KEYSYNC);u->key_synced=k->engaged;u->key_semitones=(int)round(k->desired_cents*.01);
            if(k->engine_ready&&k->metadata_valid&&k->audio_state!=XZ_KEY_AUDIO_EMERGENCY)u->ready|=XZ_UI_KEY;
            if(proj_format==s->proj_format_used){
                memcpy(u->key_readout,s->extra_key_readout[d-2],sizeof u->key_readout);
            }else{
                char original[8],playing_str[8];
                xz_music_key_format(k->original,proj_format,original);xz_music_key_format(k->playing.key,proj_format,playing_str);
                if(!k->metadata_valid)snprintf(u->key_readout,sizeof u->key_readout,"KEY --");
                else if(k->playing_valid&&k->request_revision!=k->applied_revision)
                    snprintf(u->key_readout,sizeof u->key_readout,"%s > %s %+dc / REQ %+dc",original,playing_str,k->playing.cents,k->desired_cents);
                else if(k->playing_valid)snprintf(u->key_readout,sizeof u->key_readout,"%s > %s %+dc",original,playing_str,k->playing.cents);
                else snprintf(u->key_readout,sizeof u->key_readout,"TRACK %s / REQUEST %+dc",original,k->desired_cents);
            }
        }
        u->ready&=~XZ_UI_KEYSYNC;u->key_master=have_master&&authority.deck==d;
        if(k->engine_ready&&(k->engaged||(have_master&&authority.deck!=d&&k->metadata_valid))&&
            (d>=2||native_master_tempo_on))u->ready|=XZ_UI_KEYSYNC;
        u->key_color=0xa8b2bf;
        if(have_master&&d!=authority.deck&&k->playing_valid){
            enum xz_key_match match=xz_key_match(k->playing,master.playing);
            u->key_color=match==XZ_KEY_COMPATIBLE?0x52d794:match==XZ_KEY_DETUNED?0xffbd59:0xa8b2bf;
        }
    }
    for(int d=0;d<2;d++){
        key_strip[d].sync_master=have_master&&authority.deck==d;
        key_strip[d].match_color=model.browse_traffic?model.deck[d].key_color:0;
    }
    post->have_master=have_master;classic_cost_master(have_master);
    if(have_master)post->master_key=master.playing;
    post->master_format=model.key_format==2?XZ_KEY_CAMELOT:XZ_KEY_CLASSIC;
    memcpy(post->browse_columns,model.browse_columns,sizeof post->browse_columns);
    post->browse_key_prefix=model.browse_key_prefix;
    post->browse_traffic=model.browse_traffic;
    post->key_format=model.key_format;
    if(s->native_focus!=native_focus){native_focus=s->native_focus;followed_generation=0;}
    int pc_contact=inline_contact&&model.deck[inline_contact_deck].pc_stems.source==XZ_UI_SOURCE_PC;
    if(!pc_contact&&s->native_focus>=0&&s->native_focus<2&&model.deck[s->native_focus].pc_stems.source==XZ_UI_SOURCE_LOCAL&&
       audio_status[s->native_focus].prepared&&audio_status[s->native_focus].generation!=followed_generation){
        followed_generation=audio_status[s->native_focus].generation;
        if(inline_ui.deck!=s->native_focus){
            struct xz_ui_action cancelled[XZ_UI_ACTIONS];xz_ui_cancel(&inline_ui,cancelled);
            inline_cancelled=inline_contact;inline_ui.deck=s->native_focus;
            if(!touch.visible)ui.deck=s->native_focus;
        }
    }
    __atomic_add_fetch(&xz_prepared_proof_v1.sequence,1,__ATOMIC_SEQ_CST);
    __atomic_add_fetch(&xz_mods_key_proof_v1.sequence,1,__ATOMIC_SEQ_CST);
    /* RAM debug & Metrics */
    if(s->ram_debug_sampled&&model.ram_debug){
        model.ram_debug_valid=s->ram_debug_valid;ram_debug_sample_ms=s->now_ms;
        if(model.ram_debug_valid)model.ram_free_mib=(uint32_t)(((uint64_t)s->sys_info.freeram*s->sys_info.mem_unit)>>20);
        __atomic_store_n(&xz_mods_ram_debug_v1.free_mib,model.ram_free_mib,__ATOMIC_RELAXED);
        __atomic_store_n(&xz_mods_ram_debug_v1.valid,model.ram_debug_valid,__ATOMIC_RELAXED);
        __atomic_add_fetch(&xz_mods_ram_debug_v1.samples,1,__ATOMIC_RELAXED);
    }
    if(s->has_metrics&&model.metrics_enabled)model.metrics=s->metrics;
}
static void ui_refresh_post_flush(const struct ui_refresh_post *post){
    if(post->hub_calm_changed){
        if(xz_native_raw_skin_hub_calm)xz_native_raw_skin_hub_calm(post->hub_calm);
        xz_native_skin_request_repaint();
    }
    if(post->has_ram_only&&xz_native_ram_notice_set)xz_native_ram_notice_set(post->ram_only);
    for(int d=0;d<2;d++)if(post->key_line_set[d])xz_key_line_publish(d,post->key_line[d]);
    xz_key_browser_master(post->have_master?&post->master_key:NULL,post->master_format);
    xz_key_traffic_master(post->have_master?&post->master_key:NULL);
    xz_key_browser_configure(post->browse_columns,post->browse_key_prefix,post->browse_traffic,post->key_format);
    for(unsigned i=0;i<post->log_count;i++)xz_log(post->logs[i]);
}
static void ui_lock_proof_note(uint32_t where,uint32_t t0,uint32_t t1,int count_refresh){
    uint32_t us=t1-t0;
    struct xz_ui_lock_proof *p=&xz_mods_ui_lock_proof_v1;
    if(count_refresh){if(where==1)p->refresh_owner++;else p->refresh_frame++;}
    if(us>p->refresh_max_us)p->refresh_max_us=us;
    if(us>=XZ_UI_SLOW_REFRESH_US){
        uint32_t i=p->slow_ring_head++%XZ_UI_LOCK_RING;
        p->slow_at[i]=t1;p->slow_us[i]=us;p->slow_where[i]=where;p->refresh_slow++;
    }
}
static void refresh_mode_locked(int shell_background,int allow_aux){
    struct ui_refresh_cfg cfg=ui_refresh_cfg_locked(xz_game_milliseconds(),shell_background,allow_aux);
    struct ui_refresh_post post;
    ui_refresh_gather(&locked_snap,&cfg);
    ui_refresh_commit_locked(&locked_snap,&post);
    ui_refresh_post_flush(&post);
}
static void refresh(void){refresh_mode_locked(0,1);}
/* refresh() with its time kept in xz_mods_ui_lock_proof_v1 (caller holds ui_mutex). where: 1 owner tick, 2 presenter. */
static int classic_refresh_closed_locked(void);
static int classic_refresh_served_locked(uint32_t now);
static void classic_refresh_frame_note(uint32_t us);
static void refresh_timed(uint32_t where,int shell_background){
    /* A closed CLASSIC frame draws from the model its worker keeps (below) and reads no provider here. */
    int closed=where==2&&!shell_background&&classic_refresh_closed_locked();
    if(closed&&classic_refresh_served_locked(xz_game_milliseconds()))return;
    uint32_t t0=ui_lock_mono_us();refresh_mode_locked(shell_background,!shell_background);ui_lock_proof_note(where,t0,ui_lock_mono_us(),1);
    if(closed)classic_refresh_frame_note(ui_lock_mono_us()-t0);
}

/* ---- CLASSIC's closed frame: the model is refreshed off the stock interface thread ----
   With no panel open the mods draw CLASSIC from inside stock's own calls on its interface thread (gui_task, RR 24
   on core 1): the controls from its primary Flip (render_mods_frame_mode) and the stem rows from its waveform
   unlock (render_inline). Both refreshed the model there: every provider read of ui_refresh_gather, about 1.5 ms
   (ui_refresh_cfg), under ui_mutex, on each paint of the controls and at 20 Hz for the stem rows, and the PC
   source reads on every waveform frame. So some of stock's frames took a model refresh longer to draw than the
   others, ten to thirty times a second; the unmodded player does none of this work.
   While closed CLASSIC frames keep asking, a normal-priority worker (cores 0 and 2, xz_thread.h) gathers outside
   ui_mutex and commits under it (20 to 40 us), the split the native owner uses for MODERN
   (xz_ui_runtime_owner_tick). A frame whose model the worker committed less than FRESH ago draws from it. A frame
   that finds it older (the worker is not running, was kept off its cores or out of the lock) refreshes itself as
   before, so the model is never older than it was. ui_mutex is priority-inheriting (xz_mutex.h): the stock thread
   waits no longer than the worker's commit.
   xz_mods_classic_cost_v1, for the display bridge's statistics line: [2] worker refreshes, [3] their summed us,
   [4] refreshes a closed frame still ran itself, [5] their summed us, [6] frames the worker's model served,
   [7] refreshes that found the key master gained or lost (each makes stock redraw its whole screen once, through
   xz_key_browser_master), [8] whole-screen redraws the mods asked of stock (ui/native_skin_runtime.c
   native_repaint), [9] refreshes that showed the held key master (key_master_shown_locked), [10] redraws for the
   browse list's colours not asked because the play screen showed. With a track playing and nothing pressed [7] and
   [8] stay at 0; [9] and [10] count the blinks that no longer happen. */
#define XZ_CLASSIC_REFRESH_PERIOD_MS 50u /* the closed frame's 20 Hz */
#define XZ_CLASSIC_REFRESH_FRESH_MS 150u
#define XZ_CLASSIC_REFRESH_IDLE_MS 400u  /* no closed frame asked for this long: the worker rests */
enum { XZ_CLASSIC_COST_WORKER=2,XZ_CLASSIC_COST_WORKER_US,XZ_CLASSIC_COST_FRAME,XZ_CLASSIC_COST_FRAME_US,
       XZ_CLASSIC_COST_SERVED,XZ_CLASSIC_COST_MASTER,XZ_CLASSIC_COST_REPAINT,XZ_CLASSIC_COST_HELD,
       XZ_CLASSIC_COST_SKIPPED,XZ_CLASSIC_COST_WORDS };
__attribute__((visibility("default"),used)) uint32_t xz_mods_classic_cost_v1[XZ_CLASSIC_COST_WORDS]={1,XZ_CLASSIC_COST_WORDS};
/* ui_mutex held (refresh_local, ui_refresh_commit_locked): the model's key master was gained or lost. */
static void classic_cost_master(int have_master){
    static int had=-1;
    if(had>=0&&had!=!!have_master)__atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_MASTER],1,__ATOMIC_RELAXED);
    had=!!have_master;
}
/* ui_mutex held. The key master a refresh shows, and its key: the observed one or, for up to HOLD, the last confirmed
   one while this refresh could not tell. One refresh can miss a healthy master: stock's sync pass is later than
   XZ_MASTER_MAX_AGE_MS or was publishing during the copy, a pass is invalidated, or the master deck's key read tore.
   Shown as a loss, that took MASTER off the key readout for a refresh. A pass that names another deck, no master or
   an external one is an answer and applies at once. Display only: KEY SYNC's actions read key_master(), never this.
   The clock is read here, under the lock, so a refresh kept waiting never ages the hold against an older clock. */
#define XZ_KEY_MASTER_HOLD_MS 500u /* three of the closed frame's oldest models (FRESH) */
static int key_master_shown_locked(struct xz_master_observation *authority,const struct xz_deck_key views[4],
                                   struct xz_deck_key *master){
    static struct { struct xz_deck_key key;int valid,deck;uint32_t at; } held;
    uint32_t now=xz_game_milliseconds();int deck=authority->deck;
    if(deck>=0&&deck<4&&views[deck].playing_valid){
        held.key=*master=views[deck];held.deck=deck;held.at=now;held.valid=1;return 1;
    }
    if(held.valid&&(deck==XZ_MASTER_UNKNOWN||deck==held.deck)&&(uint32_t)(now-held.at)<XZ_KEY_MASTER_HOLD_MS){
        /* A readable key is newer than the held one; held.at stays, so the bound counts from the last confirmation. */
        *master=views[held.deck].playing_valid?views[held.deck]:held.key;authority->deck=held.deck;
        __atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_HELD],1,__ATOMIC_RELAXED);
        return 1;
    }
    held.valid=0;memset(master,0,sizeof *master);return 0;
}
/* Stock interface thread (ui/native_skin_runtime.c browse_redraw_due). */
void xz_ui_runtime_browse_redraw_skipped(void){
    __atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_SKIPPED],1,__ATOMIC_RELAXED);
}
/* Stock interface thread: the mods made stock redraw its whole screen (ui/native_skin_runtime.c). */
void xz_ui_runtime_stock_repainted(void){
    __atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_REPAINT],1,__ATOMIC_RELAXED);
}
static struct ui_refresh_snap classic_snap; /* the worker's own, as owner_snap is the owner's */
static struct ui_refresh_post classic_post;
/* Wakes the resting worker. The stock interface thread (RR 24) sets it from a frame: never a condition variable,
   see xz_wake.h. */
static struct xz_wake classic_refresh_wake;
static pthread_t classic_refresh_thread;
static int classic_refresh_running,classic_refresh_created,classic_refresh_resting;
static uint32_t classic_refresh_want_ms; /* the last closed frame that asked, 0 none */
static uint32_t classic_refresh_done_ms; /* the worker's last commit, 0 none */
static void classic_refresh_frame_note(uint32_t us){
    __atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_FRAME],1,__ATOMIC_RELAXED);
    __atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_FRAME_US],us,__ATOMIC_RELAXED);
}
/* True when the worker has not been asked for at least IDLE_MS. Signed difference prevents a frame timestamp 1 ms
   ahead of the worker's clock from underflowing to >= IDLE_MS and putting an active worker to sleep for 1 s. */
static int classic_refresh_idle_at(uint32_t now,uint32_t asked){
    return !asked||(int32_t)(now-asked)>=(int32_t)XZ_CLASSIC_REFRESH_IDLE_MS;
}
/* ui_mutex held. The frame the worker serves: MODERN's model belongs to the native owner, and the open panel, the
   key controls, the games and the VJ or Doom screen refresh on their own frames with their own needs
   (ui_refresh_cfg). */
static int classic_refresh_closed_locked(void){
    return !touch.visible&&!play_key.open&&game_locked()==GAME_NONE&&!takeover_on_screen()&&!shell_owns_locked();
}
/* ui_mutex held, on the thread drawing a closed CLASSIC frame: 1 when the worker's model serves this frame. */
static int classic_refresh_served_locked(uint32_t now){
    if(!__atomic_load_n(&classic_refresh_running,__ATOMIC_ACQUIRE)||!classic_refresh_closed_locked())return 0;
    uint32_t asked=__atomic_exchange_n(&classic_refresh_want_ms,now?now:1u,__ATOMIC_SEQ_CST);
    int was_resting=__atomic_exchange_n(&classic_refresh_resting,0,__ATOMIC_SEQ_CST);
    if(classic_refresh_idle_at(now,asked)||was_resting)xz_wake_set(&classic_refresh_wake); /* it rests */
    uint32_t done=__atomic_load_n(&classic_refresh_done_ms,__ATOMIC_ACQUIRE);
    if(!done||(uint32_t)(now-done)>=XZ_CLASSIC_REFRESH_FRESH_MS)return 0;
    __atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_SERVED],1,__ATOMIC_RELAXED);
    return 1;
}
/* The worker's one refresh: 1 when it committed. Not on a real-time thread. */
static int classic_refresh_step(uint32_t now){
    pthread_mutex_lock(&ui_mutex);
    int eligible=__atomic_load_n(&started,__ATOMIC_ACQUIRE)&&!xz_mods_is_off()&&classic_refresh_closed_locked();
    struct ui_refresh_cfg cfg={0};
    if(eligible)cfg=ui_refresh_cfg_locked(now,0,1);
    pthread_mutex_unlock(&ui_mutex);
    if(!eligible)return 0;
    uint32_t t0=ui_lock_mono_us();
    ui_refresh_gather(&classic_snap,&cfg);
    pthread_mutex_lock(&ui_mutex);
    /* The panel, a game or MODERN may have taken the screen during the reads: their frames refresh for themselves. */
    int committed=__atomic_load_n(&started,__ATOMIC_ACQUIRE)&&!xz_mods_is_off()&&classic_refresh_closed_locked();
    if(committed){
        ui_refresh_commit_locked(&classic_snap,&classic_post);
        uint32_t done=xz_game_milliseconds();
        __atomic_store_n(&classic_refresh_done_ms,done?done:1u,__ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&ui_mutex);
    if(!committed)return 0;
    ui_refresh_post_flush(&classic_post);
    /* The four-deck band's own model of decks 1 and 2, for the paints that ask (ui/classic_mixer_runtime.c). */
    if(xz_classic_mixer_runtime_refresh)(void)xz_classic_mixer_runtime_refresh(xz_game_milliseconds());
    __atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_WORKER],1,__ATOMIC_RELAXED);
    __atomic_add_fetch(&xz_mods_classic_cost_v1[XZ_CLASSIC_COST_WORKER_US],ui_lock_mono_us()-t0,__ATOMIC_RELAXED);
    return 1;
}
static void *classic_refresher(void *unused){
    (void)unused;
    uint32_t refreshed=0;int due=1; /* the model is refreshed every PERIOD; a paint's band is drawn when it asks */
    while(__atomic_load_n(&classic_refresh_running,__ATOMIC_ACQUIRE)){
        uint32_t ticket=xz_wake_ticket(&classic_refresh_wake);
        if(xz_classic_mixer_runtime_draw&&xz_classic_mixer_runtime_draw())continue;
        uint32_t asked=__atomic_load_n(&classic_refresh_want_ms,__ATOMIC_ACQUIRE),now=xz_game_milliseconds();
        if(classic_refresh_idle_at(now,asked)){
            __atomic_store_n(&classic_refresh_resting,1,__ATOMIC_SEQ_CST);
            if(__atomic_load_n(&classic_refresh_running,__ATOMIC_SEQ_CST)&&
               __atomic_load_n(&classic_refresh_want_ms,__ATOMIC_SEQ_CST)==asked)
                xz_wake_wait(&classic_refresh_wake,ticket,1000);
            __atomic_store_n(&classic_refresh_resting,0,__ATOMIC_RELEASE);
            due=1;continue;
        }
        uint32_t waited=ui_lock_mono_us()/1000u-refreshed;
        if(due||waited>=XZ_CLASSIC_REFRESH_PERIOD_MS){
            classic_refresh_step(now);refreshed=ui_lock_mono_us()/1000u;due=0;continue;
        }
        xz_wake_wait(&classic_refresh_wake,ticket,XZ_CLASSIC_REFRESH_PERIOD_MS-waited);
    }
    return NULL;
}
/* The worker exists where the runtime places its workers (xz_thread.h): a unit test that links this file alone has
   no worker, keeps every frame's own refresh, and drives classic_refresh_step itself. */
static void classic_refresh_start(void){
    __atomic_store_n(&classic_refresh_want_ms,0,__ATOMIC_RELEASE);
    __atomic_store_n(&classic_refresh_done_ms,0,__ATOMIC_RELEASE);
    __atomic_store_n(&classic_refresh_resting,0,__ATOMIC_RELEASE);
    if(!xz_worker_create)return;
    __atomic_store_n(&classic_refresh_running,1,__ATOMIC_RELEASE);
    if(xz_worker_create(&classic_refresh_thread,classic_refresher,NULL))__atomic_store_n(&classic_refresh_running,0,__ATOMIC_RELEASE);
    else classic_refresh_created=1;
}
/* Not under ui_mutex: the worker takes it. */
static void classic_refresh_stop(void){
    __atomic_store_n(&classic_refresh_running,0,__ATOMIC_SEQ_CST);
    xz_wake_set(&classic_refresh_wake);
    if(classic_refresh_created){classic_refresh_created=0;pthread_join(classic_refresh_thread,NULL);}
    __atomic_store_n(&classic_refresh_resting,0,__ATOMIC_RELEASE);
    __atomic_store_n(&classic_refresh_want_ms,0,__ATOMIC_RELEASE);
    __atomic_store_n(&classic_refresh_done_ms,0,__ATOMIC_RELEASE);
}

/* Native event owner only, after the shell owner command pass has released its mutex.
   Coalesce display requests and never wait behind a UI action. External provider reads and string
   formatting run outside ui_mutex; if the FIFO 26 presenter's vblank is imminent or ui_mutex is busy,
   owner_snap hands off lock-free (OWNER_READY_COMMIT) so xz-present commits it in ~20 us without
   ever preempting gui_task mid-lock or discarding the gathered snapshot. */
void xz_ui_runtime_owner_tick(void){
    if(!__atomic_load_n(&started,__ATOMIC_ACQUIRE))return;
    uint32_t now=xz_game_milliseconds();
    __atomic_store_n(&shell_ui_owner_ms,now,__ATOMIC_RELEASE);
    __atomic_store_n(&shell_ui_owner_seen,1,__ATOMIC_RELEASE);
    if(__atomic_load_n(&owner_handoff,__ATOMIC_ACQUIRE)==OWNER_READY_FLUSH){
        ui_refresh_post_flush(&owner_post);
        __atomic_store_n(&owner_handoff,OWNER_IDLE,__ATOMIC_RELEASE);
    }
    if(!__atomic_load_n(&shell_ui_refresh_pending,__ATOMIC_ACQUIRE))return;
    if(ui_vblank_imminent(600u))return;
    int expected=OWNER_IDLE;
    if(!__atomic_compare_exchange_n(&owner_handoff,&expected,OWNER_GATHERING,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return;
    if(pthread_mutex_trylock(&ui_mutex)){
        __atomic_store_n(&owner_handoff,OWNER_IDLE,__ATOMIC_RELEASE);
        return;
    }
    uint32_t t0=ui_lock_mono_us();
    int eligible=__atomic_load_n(&started,__ATOMIC_ACQUIRE)&&shell_owns_locked();
    struct ui_refresh_cfg cfg={0};
    if(eligible)cfg=ui_refresh_cfg_locked(now,1,1);
    else __atomic_store_n(&shell_ui_refresh_pending,0,__ATOMIC_RELEASE);
    ui_lock_proof_note(1,t0,ui_lock_mono_us(),0);
    pthread_mutex_unlock(&ui_mutex);
    if(!eligible){
        __atomic_store_n(&owner_handoff,OWNER_IDLE,__ATOMIC_RELEASE);
        return;
    }
    ui_refresh_gather(&owner_snap,&cfg);
    if(!ui_vblank_imminent(1500u)&&!pthread_mutex_trylock(&ui_mutex)){
        int committed=0;
        uint32_t c0=ui_lock_mono_us();
        if(__atomic_load_n(&started,__ATOMIC_ACQUIRE)&&shell_owns_locked()){
            ui_refresh_commit_locked(&owner_snap,&owner_post);
            uint32_t cnow=xz_game_milliseconds();
            shell_ui_refreshed_ms=cnow?cnow:1;
            committed=1;
        }
        __atomic_store_n(&shell_ui_refresh_pending,0,__ATOMIC_RELEASE);
        ui_lock_proof_note(1,c0,ui_lock_mono_us(),committed);
        pthread_mutex_unlock(&ui_mutex);
        if(committed)ui_refresh_post_flush(&owner_post);
        __atomic_store_n(&owner_handoff,OWNER_IDLE,__ATOMIC_RELEASE);
    }else{
        /* Hand off the already-gathered snapshot so xz-present commits it on the imminent frame (~20 us). */
        __atomic_store_n(&owner_handoff,OWNER_READY_COMMIT,__ATOMIC_RELEASE);
    }
}
static int inline_enabled(void) { return __atomic_load_n(&started,__ATOMIC_ACQUIRE)?__atomic_load_n(&inline_requested,__ATOMIC_ACQUIRE):XZ_STEM_LAYOUT_HIDDEN; }
/* What the stem rows are drawn from, as of the rows a frame may show again (render_inline). */
#define XZ_INLINE_ROWS_MS 100u /* the needle under a stem moves a pixel in seconds */
struct inline_rows_input { struct xz_ui_deck deck[2]; struct xz_ui ui; int stem_colors[3], theme, stem_order, stem_bank; unsigned enabled; };
static unsigned inline_rows_drawn; /* rows drawn rather than shown again: ui/test_classic_refresh.c */
static void inline_rows_input_locked(struct inline_rows_input *in) {
    memset(in,0,sizeof *in);
    memcpy(in->deck,model.deck,sizeof in->deck);memcpy(&in->ui,&inline_ui,sizeof in->ui);
    memcpy(in->stem_colors,model.stem_colors,sizeof in->stem_colors);
    in->theme=model.theme;in->stem_order=model.stem_order;in->stem_bank=model.stem_bank;in->enabled=(unsigned)model.enabled;
}
/* Rows with a moving bar (stems loading or arriving) are drawn every frame. */
static int inline_rows_still_locked(void) {
    for(int d=0;d<2;d++)if(model.deck[d].live_level||model.deck[d].stem_loading)return 0;
    return 1;
}
/* The last stem rows a wave-drawing thread painted, repeated while the model is busy or unchanged (xz_draw_slots.h). */
struct inline_cache {
    uint16_t pixels[536*XZ_WAVE_INLINE_HEIGHT];
    int valid,height,layout;
    struct inline_rows_input drawn_from,input;
    uint32_t drawn_ms;
};
XZ_DRAW_SLOT_POOL(struct inline_cache,inline_cache)
static int render_inline(void *context,uint16_t *pixels,size_t count,size_t stride,int width,int height) {
    (void)context;
    if(!xz_ui_runtime_native_wave_visible())return 0;
    if (!pixels || width!=536 || (height!=XZ_WAVE_INLINE_HEIGHT&&height!=XZ_WAVE_HALF_CONTROL_HEIGHT*2) || stride<536 || stride>count/(size_t)height) return 0;
    struct inline_cache *cache=inline_cache();
    if (pthread_mutex_trylock(&ui_mutex) != 0) {
        if (!cache || !cache->valid || cache->layout!=inline_enabled() || cache->height!=height) return 0;
        for (int y=0;y<height;y++) memcpy(pixels+y*stride,cache->pixels+y*536,536*sizeof(*pixels));
        return 1;
    }
    /* This runs inside stock's waveform draw. While the closed frame's worker keeps the model (SDK, PC sources and
       every provider, classic_refresh_step), none of it is read here. */
    int served=classic_refresh_served_locked(xz_game_milliseconds());
    if(!served){sdk_refresh();pc_refresh_locked();}
    if(!served&&(model.deck[0].pc_stems.source!=XZ_UI_SOURCE_PC||model.deck[1].pc_stems.source!=XZ_UI_SOURCE_PC)){
        /* Every provider read (about 1.5 ms, see ui_refresh_cfg) at the closed frame's 20 Hz, not once per stock
           waveform frame: this runs inside stock's draw. Touch and pads change the model directly. */
        static _Thread_local uint32_t local_ms;uint32_t now=xz_game_milliseconds();
        if(!local_ms||(uint32_t)(now-local_ms)>=50u){refresh_local();local_ms=now?now:1;}
    }
    struct xz_wave_layout geometry;
    if (!xz_wave_layout_get(model.stems_overlay,&geometry)||height!=(int)geometry.control_height*2||touch.visible || (!requested_stems && !pc_present) || !model.stems_overlay) { pthread_mutex_unlock(&ui_mutex); return 0; }
    model.clock_ms=xz_game_milliseconds(); /* live stems' moving bar */
    /* The rows cost a million instructions, inside stock's waveform draw, and look the same for minutes. While
       nothing they show changed they are drawn ten times a second and copied in between; a mute, a level, a touch or
       another track differs in the input and is drawn at once. */
    int still=cache && inline_rows_still_locked();
    if(still)inline_rows_input_locked(&cache->input);
    if(still&&cache->valid&&cache->drawn_ms&&cache->layout==model.stems_overlay&&cache->height==height&&
       (uint32_t)(model.clock_ms-cache->drawn_ms)<XZ_INLINE_ROWS_MS&&!memcmp(&cache->drawn_from,&cache->input,sizeof cache->input)){
        for(int y=0;y<height;y++)memcpy(pixels+y*stride,cache->pixels+y*536,536*sizeof *pixels);
        pthread_mutex_unlock(&ui_mutex);return 1;
    }
    inline_rows_drawn++;
    int result=xz_ui_inline_render(&inline_ui,&model,pixels,count,stride,width,height);
    struct xz_ui_widget widgets[XZ_UI_WIDGETS];
    size_t widget_count=xz_ui_inline_layout(&inline_ui,&model,width,height,widgets);
    if(result)for(size_t column=0;column<widget_count;column++){
        struct xz_ui_widget widget=widgets[column];
        if(widget.kind!=XZ_UI_MUTE||widget.h<32||model.deck[widget.deck].stem_loading)continue;
        unsigned role=(unsigned)widget.index;
        int left=widget.x+4,right=widget.x+widget.w-4;
        unsigned char peaks[256];float progress=0;
        size_t n=(size_t)(right-left);if(n>sizeof(peaks))n=sizeof(peaks);
        if(!xz_audio_waveform(widget.deck,role,peaks,n,&progress))continue;
        uint32_t rgb=xz_ui_model_local_stem_color(&model,(int)role);
        uint16_t color=(uint16_t)(((rgb>>19)&31)<<11|((rgb>>10)&63)<<5|((rgb>>3)&31));
        float gain=model.deck[widget.deck].muted&(1u<<role)?0:model.deck[widget.deck].levels[role];
        int center=widget.y+26;
        for(size_t x=0;x<n;x++){
            int amplitude=(int)(peaks[x]*gain*3/31);if(amplitude>3)amplitude=3;
            /* Preserve the percentage fill under the miniature waveform. */
            for(int y=center-amplitude;y<=center+amplitude;y++)pixels[(size_t)y*stride+(size_t)left+x]=gain?color:0x3186;
        }
        int needle=left+(int)(progress*(float)(n-1));
        for(int y=center-4;y<=center+4;y++)pixels[(size_t)y*stride+(size_t)needle]=0xffff;
    }
    if (cache && result) {
        for (int y=0;y<height;y++) memcpy(cache->pixels+y*536,pixels+y*stride,536*sizeof(*pixels));
        cache->valid=1;cache->height=height;cache->layout=model.stems_overlay;
        cache->drawn_ms=still?(model.clock_ms?model.clock_ms:1u):0u;
        if(still)cache->drawn_from=cache->input;
    } else if (cache) cache->valid=0;
    pthread_mutex_unlock(&ui_mutex);return result;
}

/* The track on this deck has stems: being loaded, decoded or ready to play (audio/runtime.h). A track without
   stems (or whose stems cannot play) keeps the player's own pads, so stock hot cues A-D set, play and light as
   on a stock XZ (manual pp.52-55) instead of becoming stem pads that mute nothing. */
static int stems_on_track(enum xz_audio_state s) {
    return s==XZ_AUDIO_LOADING_TRACK||s==XZ_AUDIO_DECODING||s==XZ_AUDIO_EXPERIMENTAL_READY||
           s==XZ_AUDIO_PREPARED_ALIGNING||s==XZ_AUDIO_PREPARED_BUFFERING;
}
static int stem_controls_active(int deck) {
    return deck>=0 && deck<2 && audio_available && (model.enabled & XZ_UI_STEM) && stems_on_track(audio_status[deck].state);
}

int xz_ui_runtime_pad(const struct xz_cue_event *event,unsigned *trace_flags) {
    *trace_flags = 0;
    if (!__atomic_load_n(&started, __ATOMIC_ACQUIRE) || xz_mods_is_off()) return 0;
    pthread_mutex_lock(&ui_mutex);
    pc_refresh_locked();
    if(event->deck>=0&&event->deck<2&&model.deck[event->deck].pc_stems.source!=XZ_UI_SOURCE_LOCAL){
        pthread_mutex_unlock(&ui_mutex);return 0;
    }
    if(audio_available&&event->deck>=0&&event->deck<2){
        struct xz_audio_status status;
        /* The press decides stem pad or hot cue on the track loaded now, not the last 10 Hz refresh. */
        if(!xz_audio_get_status(event->deck,&status)){stem_generation_sync_locked(event->deck,&status);audio_status[event->deck].state=status.state;}
    }
    if (event->deck >= 0 && event->deck < 2) __atomic_store_n(&deck_page[event->deck],event->pad_page,__ATOMIC_RELEASE);
    if (event->sync && event->deck >= 0 && event->deck < 2) {
        unsigned bit = 1u << event->deck;
        int owned = !!(sync_owned & bit);
        if (event->operation == 2 || event->operation == 3) {
            sync_down &= ~bit; sync_owned &= ~bit;
        } else if (event->operation == 0 && !(sync_down & bit)) {
            sync_down |= bit;
            if (event->shift) {
                /* Shift+Sync always belongs to KEY SYNC, with its repeats and release, so the
                   stock release toggle never fires. Plain Sync stays with the firmware. */
                sync_owned |= bit; owned = 1;
                /* The gesture enables key sync directly. An old saved checkbox
                   never gates a working track/master pair behind a setup page. */
                model.shift_keysync=1;
                int done = sync_key(event->deck);
                /* A failure is shown inline on the deck strip. Only a missing key engine,
                   which no gesture can fix, opens its setup page. */
                if (!done && !key_available) xz_native_skin_request_repaint();
            }
        }
        pthread_mutex_unlock(&ui_mutex); return owned;
    }
    *trace_flags = 1u | (touch.visible ? 2u : 0) | (ui.page == XZ_UI_STEMS ? 4u : 0) |
        (ui.deck == event->deck ? 8u : 0) | (model.enabled & XZ_UI_STEM ? 16u : 0) |
        (audio_available ? 32u : 0) | (event->hotcue_mode ? 64u : 0);
    int toggle,beats=0,jump_failed=0;
    int shifted_mode=event->shift&&event->mode_button>=0&&event->mode_button<3;
    int active=stem_controls_active(event->deck)||(audio_available&&shifted_mode);
    int jump_mode=event->mode_button==3;
    if(jump_mode||((model.jump.enabled||(event->deck>=0&&event->deck<2&&jump_state.page[event->deck]))&&event->pad_page==3&&event->pad>=0))active=0;
    /* Both handlers see releases, including after settings change while held. */
    int consumed=xz_stem_control_event(&pads,event,active,model.stem_page,model.shift_pages,&toggle);
    int stem_mode_press=consumed&&event->mode_button>=0&&event->operation==0;
    int jump_consumed=stem_mode_press?0:xz_jump_event(&jump_state,&model.jump,event,&beats);
    if(jump_consumed){
        *trace_flags|=16384u;
        if(beats&&!xz_runtime_beat_jump(event->deck,beats)){
            jump_failed=1;
            xz_ui_notice_set(&async_notice,"JUMP UNAVAILABLE: TRACK EDGE, BUFFER OR DECK STATE",xz_game_milliseconds());
            snprintf(ui.notice,sizeof ui.notice,"%s",async_notice.text);
        }
    }
    if (consumed) *trace_flags |= 128u;
    if (toggle >= 0) *trace_flags |= 256u;
    if (toggle >= 0) {
        int deck = event->deck;
        /* An explicit unused-combo action activates the same stem state. An
           automatic-on-load preference must not silently defeat this gesture. */
        if(!(model.enabled&XZ_UI_STEM)){
            requested_stems=1;model.enabled|=XZ_UI_STEM;stems_set_enabled(1);
            levels(1-deck);settings_queue();
        }
        model.deck[deck].muted = pads.muted[deck];
        if (toggle == XZ_STEM_PAD_BYPASS) model.deck[deck].bypass = !model.deck[deck].bypass;
        levels(deck);
    }
    if (event->deck >= 0 && event->deck < 2) {
        if (model.deck[event->deck].bypass) *trace_flags |= 512u;
        *trace_flags |= (model.deck[event->deck].muted & 7u) << 10;
        if(model.deck[event->deck].muted&8u)*trace_flags|=32768u;
        if (audio_status[event->deck].state == XZ_AUDIO_EXPERIMENTAL_READY) *trace_flags |= 8192u;
    }
    pthread_mutex_unlock(&ui_mutex);
    if(jump_failed){
        xz_native_skin_request_repaint();
        if(xz_shell_runtime_notice)xz_shell_runtime_notice("JUMP UNAVAILABLE: TRACK EDGE, BUFFER OR DECK STATE");
    }
    return consumed||jump_consumed;
}

/* DECK 3/4's pads and pad mode buttons, on their way to the player (runtime.c deck_outcome): the same rules as
   xz_ui_runtime_pad. The deck's track has stems and the pads show the stem page: they mute. SHIFT + a pad mode button
   mutes on any page. 1: a stem control took it, and the player never sees the press nor its release. */
int xz_ui_runtime_extra_pad(const struct xz_extra_deck_event *e) {
    if(!e||e->deck<0||e->deck>1||(e->kind!=XZ_EXTRA_IN_HOT_CUE&&e->kind!=XZ_EXTRA_IN_PAD_MODE)||!xz_extra_stems_controls||
       !__atomic_load_n(&started,__ATOMIC_ACQUIRE)||xz_mods_is_off())return 0;
    struct xz_extra_decks extra;
    int mode=xz_extra_decks_snapshot&&xz_extra_decks_snapshot(&extra)?extra.deck[e->deck].pad_mode:-1;
    struct xz_cue_event event={.deck=e->deck,.pad=-1,.mode_button=-1,.pad_page=mode>=0&&mode<4?mode:-1,.shift=e->shift,
        .operation=!e->pressed?2:e->held?1:0};
    if(e->kind==XZ_EXTRA_IN_HOT_CUE)event.pad=e->hot_cue;else event.mode_button=e->hot_cue;
    pthread_mutex_lock(&ui_mutex);
    /* A route that went took its releases with it. */
    uint32_t epoch=xz_extra_decks_epoch?xz_extra_decks_epoch():0;
    if(epoch!=extra_pads_epoch){extra_pads_epoch=epoch;memset(&extra_pads,0,sizeof extra_pads);}
    struct xz_extra_stem_controls c={0};
    int have=xz_extra_stems_controls(e->deck,&c),toggle=-1;
    int active=have&&c.on_track&&(model.enabled&XZ_UI_STEM)&&event.mode_button!=3&&
        !(model.jump.enabled&&event.pad_page==3&&event.pad>=0);
    extra_pads.bank=model.stem_bank;extra_pads.order=model.stem_order;extra_pads.count[e->deck]=have?xz_stem_count((int)c.stems):3;
    if(have)extra_pads.muted[e->deck]=c.muted;
    int consumed=xz_stem_control_event(&extra_pads,&event,active,model.stem_page,model.shift_pages,&toggle);
    if(have&&toggle==XZ_STEM_PAD_BYPASS)(void)xz_extra_stems_set_bypass(e->deck,c.generation,!c.bypass);
    else if(have&&toggle>=0)(void)xz_extra_stems_set_mute(e->deck,c.generation,(unsigned)toggle,(extra_pads.muted[e->deck]>>toggle)&1u);
    pthread_mutex_unlock(&ui_mutex);
    return consumed;
}
/* The stem lamp of a DECK 3/4 pad (0..7) while the deck's pads are on page; 0: not a stem pad. The LED hook's thread
   only, which never waits here: while a lock is busy a pad keeps its last answer for that page (pad_answer below). */
static struct { int page,answer,lit,valid; unsigned rgb; } extra_pad_answer[2][8];
int xz_ui_runtime_extra_pad_color(int deck,int page,int pad,unsigned *rgb,int *lit) {
    if(!__atomic_load_n(&started,__ATOMIC_ACQUIRE)||xz_mods_is_off()||deck<0||deck>1||pad<0||pad>7||!xz_extra_stems_controls_try)return 0;
    struct xz_extra_stem_controls c;int answer=0,l=0,have=0;unsigned r=0;
    if(!pthread_mutex_trylock(&ui_mutex)){
        if((have=xz_extra_stems_controls_try(deck,&c))){
            int slot=pad-(model.stem_bank==1?4:0);
            if(slot>=0&&slot<4&&c.on_track&&(model.enabled&XZ_UI_STEM)&&model.pad_feedback&&page==model.stem_page&&
               !(model.jump.enabled&&page==3))
                answer=xz_stem_pad_led(xz_stem_pad_role(model.stem_order,(int)c.stems,slot),model.stem_colors,c.muted,c.level,c.bypass,&r,&l);
        }
        pthread_mutex_unlock(&ui_mutex);
    }
    if(!have){
        if(!extra_pad_answer[deck][pad].valid||extra_pad_answer[deck][pad].page!=page)return 0;
        *rgb=extra_pad_answer[deck][pad].rgb;*lit=extra_pad_answer[deck][pad].lit;return extra_pad_answer[deck][pad].answer;
    }
    extra_pad_answer[deck][pad].page=page;extra_pad_answer[deck][pad].answer=answer;extra_pad_answer[deck][pad].rgb=r;
    extra_pad_answer[deck][pad].lit=l;extra_pad_answer[deck][pad].valid=1;
    *rgb=r;*lit=l;return answer;
}
/* The pad colour the LED hook asked for last, per pad, with the pad page it was worked out for. When ui_mutex is
   busy (a UI refresh holds it, on the owner tick or on the presenter), the hook gets this answer again instead of 0:
   0 handed the pad back to stock's own colour for that LED packet, and a stem pad blinked to its hot cue colour
   (owner 2026-11-28: "one of the stems buttons on the performance pads flickers" at the moment the waveforms
   tore). Only the LED hook's thread asks (ui/native_led.c), so the cache is that thread's alone; a page change
   since the answer drops it. */
static struct { int page, answer, lit, valid; unsigned rgb; } pad_answer[2][8];
static int pad_color_locked(int deck,int pad,int page,unsigned *rgb,int *lit);
int xz_ui_runtime_pad_color(int deck,int pad,unsigned *rgb,int *lit) {
    if (!__atomic_load_n(&started,__ATOMIC_ACQUIRE) || xz_mods_is_off() || deck < 0 || deck > 1 || pad < 0 || pad > 7) return 0;
    struct xz_ui_lock_proof *proof=&xz_mods_ui_lock_proof_v1;
    __atomic_add_fetch(&proof->pad_calls,1u,__ATOMIC_RELAXED);
    int page=__atomic_load_n(&deck_page[deck],__ATOMIC_ACQUIRE);
    if (pthread_mutex_trylock(&ui_mutex)) {
        int cached=pad_answer[deck][pad].valid&&pad_answer[deck][pad].page==page;
        __atomic_add_fetch(cached?&proof->pad_busy_cached:&proof->pad_busy_stock,1u,__ATOMIC_RELAXED);
        uint32_t at=proof->pad_ring_head++%XZ_UI_LOCK_RING;
        proof->pad_ring[at]=(ui_lock_mono_us()&~1u)|(cached?0u:1u);
        if(!cached)return 0;
        *rgb=pad_answer[deck][pad].rgb;*lit=pad_answer[deck][pad].lit;return pad_answer[deck][pad].answer;
    }
    unsigned r=0;int l=0;
    int answer=pad_color_locked(deck,pad,page,&r,&l);
    pthread_mutex_unlock(&ui_mutex);
    pad_answer[deck][pad].page=page;pad_answer[deck][pad].answer=answer;pad_answer[deck][pad].rgb=r;
    pad_answer[deck][pad].lit=l;pad_answer[deck][pad].valid=1;
    *rgb=r;*lit=l;return answer;
}
static int pad_color_locked(int deck,int pad,int page,unsigned *rgb,int *lit) {
    if(xz_rhythm_lab_pad(deck,pad,rgb,lit))return 1;
    if(xz_wave_rider_pad(deck,pad,rgb,lit))return 1;
    if(arcade_present) {
        *rgb=pad==3?0xd992f2:pad==7?0xffb95c:deck?0xffb95c:0x54ebed;
        unsigned cost=pad==1?3:pad==2?4:pad==3?6:0;
        *lit=!cost||arcade.player[deck].energy>=cost;
        double beat_phase=arcade.clock-floor(arcade.clock);
        if(pad==0)*lit=beat_phase<.24||arcade.note_flash>arcade.clock;
        if(pad==3&&arcade.drop_pending)*lit=beat_phase<.5;
        if(pad==3&&arcade.drop_visual_until>arcade.beat)*lit=1;
        if(pad==7){*rgb=arcade.phase_aligned?0x54ebed:0xffb95c;*lit=beat_phase<.24;}
        return 1;
    }
    struct xz_pc_stem_source pad_source;
    if(!pc_source((unsigned)deck,&pad_source)||pad_source.pc)return 0;
    if(jump_state.page[deck]==1&&page==3){
        *rgb=xz_jump_page2_color(pad);*lit=1;
        return XZ_LED_HUE;
    }
    int slot=pad-(model.stem_bank==1?4:0);
    int active = !((model.jump.enabled||jump_state.page[deck])&&page==3) && slot>=0&&slot<4&&stem_controls_active(deck) && model.pad_feedback && page == model.stem_page;
    if (active) {
        int stem=xz_stem_pad_role(model.stem_order,model.deck[deck].stem_count,slot);
        xz_stem_pad_led(stem,model.stem_colors,model.deck[deck].muted,model.deck[deck].levels,model.deck[deck].bypass,rgb,lit);
    }
    return active;
}
/* The LED hook's thread (stock's, real-time) reports the pad page with every LED packet: one atomic store, never
   a wait for ui_mutex (it used to block here behind a whole UI refresh). */
void xz_ui_runtime_pad_native_page(int deck,int page) {
    if (deck < 0 || deck > 1) return;
    __atomic_store_n(&deck_page[deck],page,__ATOMIC_RELEASE);
}

static int shortcut_touch(void *self, const struct xz_touch_status *status, const void *mode, int previous_down);
/* Browse header cells. The header is touchable only while the last frame drew it,
   so a tap there on any other screen still reaches the firmware. */
__attribute__((visibility("default"),used)) struct {
    uint32_t version,releases;
    int32_t down_x,down_y,up_x,up_y;
} xz_mods_browse_tap_proof_v1={1,0,0,0,0,0};
static int head_shown, head_contact = -1, head_pressed = -1, head_cancelled;
static uint32_t head_notice_until;
static int browse_head_touch(const struct xz_touch_status *status, int previous_down) {
    if (head_contact < 0) {
        if(status->y<XZ_TOP_BAR_TOUCH_H&&((status->x>=XZ_METRICS_X&&status->x<XZ_METRICS_X+XZ_METRICS_W)||
           (model.metrics_enabled&&status->x>=XZ_METRICS_READOUT_X&&status->x<XZ_METRICS_X)))return 0;
        if (previous_down || !status->down || touch.visible || touch.capture || !head_shown || !xz_native_browse_open_sort) return 0;
        head_contact = xz_browse_head_hit((int)status->x, (int)status->y);
        if (head_contact < 0) return 0;
        head_cancelled = 0;
        __atomic_add_fetch(&xz_mods_key_strip_proof_v1.head_taps, 1, __ATOMIC_RELAXED);
    }
    if (status->down) {
        xz_mods_browse_tap_proof_v1.down_x=(int32_t)status->x;
        xz_mods_browse_tap_proof_v1.down_y=(int32_t)status->y;
        if (xz_browse_head_hit((int)status->x,(int)status->y)!=head_contact) head_cancelled=1;
        head_pressed=head_cancelled?-1:head_contact;
    }
    if (!status->down) {
        xz_mods_browse_tap_proof_v1.up_x=(int32_t)status->x;
        xz_mods_browse_tap_proof_v1.up_y=(int32_t)status->y;
        __atomic_add_fetch(&xz_mods_browse_tap_proof_v1.releases,1,__ATOMIC_RELAXED);
        /* Native releases may clear the coordinates. The captured down contact owns
           the click; a down move off the original cell cancels it permanently. */
        if ((status->x||status->y)&&xz_browse_head_hit((int)status->x,(int)status->y)!=head_contact) head_cancelled=1;
        if (!head_cancelled) {
            if (xz_native_browse_open_sort() > 0) __atomic_add_fetch(&xz_mods_key_strip_proof_v1.head_opened, 1, __ATOMIC_RELAXED);
            else {
                __atomic_add_fetch(&xz_mods_key_strip_proof_v1.head_failed, 1, __ATOMIC_RELAXED);
                head_notice_until = xz_game_milliseconds() + 2500u; if (!head_notice_until) head_notice_until = 1;
            }
        }
        head_contact = head_pressed = -1;head_cancelled=0;
    }
    return 1;
}
static int classic_native_two(void){return model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&xz_native_four_order()<0;}
/* CLASSIC 2 DECKS: the sides whose half shows DECK 3 or 4 now (bit 0 left, bit 1 right), as the wave last painted
   them; 0 in four-deck views, MODERN or without the wave transaction. The column, panels, key slots and touch
   all follow this one value, so a half switches as a whole. */
static unsigned classic_pair(void){
    /* The wave publishes a pair only for 2 DECKS frames; the view test keeps a stale one out of a four-deck view. */
    return model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&xz_native_two_pair&&xz_deck_layout_get()==XZ_LAYOUT_TWO?xz_native_two_pair()&3u:0u;
}
/* The software decks the CLASSIC key slots address: every side's in a four-deck view; in 2 DECKS only a side whose
   half shows its software deck, so the slot over a stock half stays that native deck's. */
static const struct xz_extra_decks *classic_key_extra(struct xz_extra_decks *extra,int have){
    if(!have)return NULL;
    if(!classic_native_two())return extra;
    unsigned pair=classic_pair();if(!pair)return NULL;
    extra->left_on_3=extra->left_on_3&&(pair&1u);extra->right_on_4=extra->right_on_4&&(pair&2u);
    return extra;
}
/* The card the wave transaction last painted, hit in its surface (screen 131,18). word: what was painted. */
static int dv_card_hit(int x,int y,uint32_t *word_out){
    uint32_t word=xz_native_four_card?xz_native_four_card():0;
    *word_out=word;
    struct xz_four_layout g;
    if(!(word&XZ_NATIVE_CARD_SHOWN)||!xz_four_layout_get(XZ_NATIVE_CARD_ORDER(word),&g))return XZ_ROUTE_CARD_HIT_NONE;
    struct xz_route_card_input in={0};in.state=XZ_NATIVE_CARD_STATE(word);in.focus=-1;
    if(word&XZ_NATIVE_CARD_SUCCESS){in.state=XZ_EXTRA_ROUTE_READY;in.ready_at_ms=in.now_ms=1;}
    return xz_route_card_hit(&xz_route_card_classic,(int)g.lane_y[2],(int)g.lane_y[3],&in,x-131,y-18);
}
/* The painted card still shows this view and this route state; otherwise the next frame repaints it first. */
static int dv_card_current(uint32_t word,int view){
    if(view==XZ_LAYOUT_TWO||XZ_NATIVE_CARD_ORDER(word)!=(view==XZ_LAYOUT_MIXER?XZ_FOUR_MIXER:XZ_FOUR_STACKED))return 0;
    if(word&XZ_NATIVE_CARD_SUCCESS)return 1;
    int state=xz_extra_decks_route_status?(int)xz_extra_decks_route_status().state:XZ_EXTRA_ROUTE_NO_ENGINE;
    if(state==XZ_EXTRA_ROUTE_READY)state=XZ_EXTRA_ROUTE_STARTING;
    return state==XZ_NATIVE_CARD_STATE(word);
}
static int dv_eligible(void){
    return model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&!touch.visible&&!takeover_on_screen()&&game_locked()==GAME_NONE&&xz_native_play_visible();
}
/* The deck whose stem row lies under (x,y) on the two-deck play screen, else -1. OUTER layouts put deck 1's
   row at the top of the waveform, under the DECKS button's touch band; the row keeps its touches there. */
static int stem_row_at_locked(int x,int y){
    if(touch.visible||(model.fb_takeover&&model.connection.connected)||!xz_native_inline_active()||
       xz_native_four_order()>=0||x<131||x>=667)return -1;
    struct xz_wave_layout g;
    int deck=xz_wave_layout_get(model.stems_overlay,&g)?xz_wave_layout_control_at(&g,y-18):-1;
    /* A half showing DECK 3 or 4 has no stem rows. */
    return deck>=0&&(classic_pair()&(1u<<deck))?-1:deck;
}
/* DECK VIEW touch in CLASSIC, before every other play-screen owner: the open picker takes any touch (a tile
   applies, outside closes), the button opens it, the card's RESCAN / TRY AGAIN wakes the connector and its
   TWO DECKS applies 2 DECKS. The contact stays owned until release. */
static int deck_view_touch_locked(const struct xz_touch_status *status,int fresh){
    if(dv.contact){if(!status->down)dv.contact=0;return 1;}
    if(!fresh||!status->down||!dv_eligible()||play_key.open||mixer_contact.active||four_contact||inline_contact||
       inline_wave_contact||touch.capture)return 0;
    uint32_t now=xz_game_milliseconds(),word=0;int x=(int)status->x,y=(int)status->y;
    int open=dv.painted&&dv.painted_open,button=dv.painted&&xz_deck_view_button_hit(&xz_deck_view_classic,x,y)&&
        (y<XZ_TOP_BAR_H||stem_row_at_locked(x,y)<0);
    int card=open||button?XZ_ROUTE_CARD_HIT_NONE:dv_card_hit(x,y,&word);
    if(!open&&!button&&card==XZ_ROUTE_CARD_HIT_NONE){
        /* Any other touch on the play screen wakes the card's motion and gives the encoder back. */
        if(dv.focus!=DV_FOCUS_NONE){dv.focus=DV_FOCUS_NONE;xz_native_skin_request_repaint();}
        dv_input(now);return 0;
    }
    dv.contact=1;
    int view=xz_deck_view_valid(xz_deck_layout_get());
    if((open||button)&&dv.painted_view!=view)return 1;
    if(card!=XZ_ROUTE_CARD_HIT_NONE&&!dv_card_current(word,view))return 1;
    dv.focus=DV_FOCUS_NONE;dv_input(now);
    if(open){
        int hit=xz_deck_view_picker_hit(&xz_deck_view_classic,x,y);
        if(hit>=0)deck_view_apply(hit);
        else if(hit==XZ_DECK_VIEW_HIT_OUTSIDE){dv.open=0;xz_native_skin_request_repaint();}
        else dv.open=1;
        return 1;
    }
    if(button){dv.open=1;dv.tile=view;xz_native_skin_request_repaint();return 1;}
    if(card==XZ_ROUTE_CARD_HIT_PRIMARY){if(xz_extra_decks_rescan)xz_extra_decks_rescan();xz_native_skin_request_repaint();}
    else if(card==XZ_ROUTE_CARD_HIT_TWO)deck_view_apply(XZ_LAYOUT_TWO);
    return 1;
}
/* The encoder in CLASSIC. While the picker is open it owns turn and push. While the card shows, a push
   focuses its first button (RESCAN or TRY AGAIN, else TWO DECKS); turn then moves across the card's buttons
   and the DECK VIEW button, push presses, BACK or six idle seconds give the encoder back to the player.
   Without the card the encoder stays the player's. Returns 1 when it took the event (every push phase). */
static int deck_view_encoder_locked(int delta,int push,int press){
    if(!dv_eligible()||play_key.open)return 0;
    uint32_t now=xz_game_milliseconds();
    if(dv_picker_live(now)||(dv.painted&&dv.painted_open)){
        if(delta){dv.tile=xz_deck_view_focus_step(dv.tile,delta);dv.open=1;dv_input(now);xz_native_skin_request_repaint();}
        else if(push&&press){dv_input(now);deck_view_apply(dv.tile);}
        return delta||push;
    }
    uint32_t word=xz_native_four_card?xz_native_four_card():0;
    int view=xz_deck_view_valid(xz_deck_layout_get());
    int card=(word&XZ_NATIVE_CARD_SHOWN)&&!(word&XZ_NATIVE_CARD_SUCCESS)&&dv_card_current(word,view);
    int list[3],n=0;
    if(card){
        struct xz_route_card_input in={0};in.state=XZ_NATIVE_CARD_STATE(word);in.focus=-1;int order[2];
        int k=xz_route_card_focus_order(&in,order);
        for(int i=0;i<k;i++)list[n++]=order[i]==XZ_ROUTE_CARD_HIT_PRIMARY?DV_FOCUS_PRIMARY:DV_FOCUS_TWO;
    }
    list[n++]=DV_FOCUS_BUTTON;
    if(!n){dv.focus=DV_FOCUS_NONE;return 0;}
    if(dv_focus_live(now)){
        int at=0;for(int i=0;i<n;i++)if(list[i]==dv.focus)at=i;
        if(delta){at+=delta<-3?-3:delta>3?3:delta;at=at<0?0:at>=n?n-1:at;dv.focus=list[at];dv_input(now);xz_native_skin_request_repaint();}
        else if(push&&press){
            int focus=list[at];dv.focus=DV_FOCUS_NONE;dv_input(now);
            if(focus==DV_FOCUS_BUTTON){dv.open=1;dv.tile=view;xz_native_skin_request_repaint();}
            else if(focus==DV_FOCUS_PRIMARY){if(xz_extra_decks_rescan)xz_extra_decks_rescan();xz_native_skin_request_repaint();}
            else deck_view_apply(XZ_LAYOUT_TWO);
        }
        return delta||push;
    }
    if(card&&push){if(press){dv.focus=list[0];dv_input(now);xz_native_skin_request_repaint();}return 1;}
    return 0;
}
static int play_key_extra_locked(struct xz_extra_decks *out){
    return xz_extra_decks_snapshot&&xz_extra_decks_snapshot(out);
}
static void play_key_view_locked(struct xz_play_key_view *out){
    xz_play_key_view(&play_key,&model,ui.notice,out);out->native_engine=!!key_available;
    out->native_sync=key_available&&native_master_tempo_on;
    if(play_key.deck>=2&&play_key.deck<4&&xz_extra_decks_snapshot){
        struct xz_extra_decks extra={0};
        if(xz_extra_decks_snapshot(&extra)&&extra.notice_seq!=key_notice_seen[play_key.deck-2]&&
           (uint32_t)(xz_game_milliseconds()-extra.notice_at_ms)<3500u)
            snprintf(out->notice,sizeof out->notice,"%s",extra.notice);
    }
    struct xz_deck_key k;
    if(deck_key_read(play_key.deck,&k,NULL))out->live_verified=k.audio_state==XZ_KEY_AUDIO_APPLIED&&
        k.playing_valid&&k.applied_revision==k.request_revision&&abs(k.desired_cents-k.applied_cents)<=1;

}
static int play_key_binding_valid(const struct xz_play_key *key){
    if(!key->open)return 1;
    if(key->source_frame&&(!xz_shell_runtime_key_frame||xz_shell_runtime_key_frame()!=key->source_frame))return 0;
    /* Projection 1 is a validated native-only frame; software players are optional. */
    if(key->source_frame==1u)return key->deck<2&&key->selected_deck==key->classic_side;
    if(key->classic_side>=0){
        struct xz_extra_decks extra;int have=play_key_extra_locked(&extra);
        if(!have&&(key->source_frame||xz_native_four_order()>=0))return 0;
        if(xz_classic_key_target(classic_key_extra(&extra,have),key->classic_side)!=key->selected_deck)return 0;
    }
    return 1;
}
static int play_key_source_valid_locked(void){
    return play_key_binding_valid(&play_key)&&(!play_key.open||
        (!touch.visible&&game_locked()==GAME_NONE&&!takeover_on_screen()&&
         (play_key.source_frame?shell_owns_locked():play_key.classic_side<0||model.ui_interface!=XZ_UI_INTERFACE_MODERN)));
}
static int play_key_touch_locked(void *self,const struct xz_touch_status *status,int fresh){
    int previous_down=((const unsigned char *)self)[4]!=0,deck=-1,side=-1;
    uint32_t source_frame=0;
    struct xz_extra_decks extra;int have_extra=play_key_extra_locked(&extra);
    if(!play_key_source_valid_locked()){
        play_key.open=0;play_key.down=!!status->down;play_key_dirty=1;
        __atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);xz_native_skin_request_repaint();return 1;
    }
    if(!play_key.open&&!play_key.down){
        if(touch.visible||takeover_on_screen()||game_locked()!=GAME_NONE||!fresh||previous_down||
           inline_contact||inline_wave_contact||four_contact||mixer_contact.active||touch.capture)return 0;
        if(shell_owns_locked()){
            if(xz_shell_runtime_key_hit)deck=xz_shell_runtime_key_hit((int)status->x,(int)status->y,&source_frame);
            if(deck==-2){play_key.down=1;play_key_dirty=1;return 1;}
            if(deck>=0){
                side=deck&1;
                if(source_frame!=1u&&(!have_extra||xz_classic_key_target(&extra,side)!=xz_shell_key_frame_selected(source_frame,side))){
                    play_key.down=1;play_key_dirty=1;return 1;
                }
            }
        }
        else if(xz_native_play_visible()&&(xz_native_inline_active()||xz_native_four_order()>=0)){
            side=xz_classic_key_slot_at(&classic_keys,(int)status->x,(int)status->y);
            if(side>=0){
                int target=xz_classic_key_target(classic_key_extra(&extra,have_extra),side);
                if((!have_extra&&xz_native_four_order()>=0)||target!=classic_keys.deck[side]){
                    play_key.down=1;classic_keys.shown=0;xz_native_skin_request_repaint();return 1;
                }
                deck=target;
            }
        }
        if(deck<0)return 0;
        play_key_open_locked(deck);play_key.classic_side=side;play_key.source_frame=source_frame;
        play_key.selected_deck=source_frame?xz_shell_key_frame_selected(source_frame,side):deck;ui.notice[0]=0;
    }else if(!play_key.open){if(!status->down)play_key.down=0;return 1;}
    struct xz_ui_action action;
    if(xz_play_key_touch(&play_key,&model,(int)status->x,(int)status->y,!!status->down,&action))apply(NULL,&action,1);
    __atomic_store_n(&play_key_visible,play_key.open,__ATOMIC_RELEASE);
    play_key_dirty=1;xz_native_skin_request_repaint();return 1;
}
/* The MODS header strip over the wave surface's top rows (metrics readout, METRICS) keeps its own
   touches whichever lane lies underneath. Same tests as xz_native_touch_dispatch. */
static int four_header_strip(const struct xz_touch_status *s) {
    return s->y<XZ_TOP_BAR_TOUCH_H&&(xz_metrics_hit((int)s->x,(int)s->y)||
        (model.metrics_enabled&&s->x>=XZ_METRICS_READOUT_X&&s->x<XZ_METRICS_X));
}
/* Needle search from the panel's strip (ui_mutex held; the players only enqueue). The deck must be loaded,
   its length known and paused or physically held: stock NEEDLE LOCK still blocks released platter coast.
   One search per strip column; a refusal raises its notice once per contact. */
enum { SEEK_PANEL, SEEK_MIXER, SEEK_HALF };
static void four_seek(int deck, int x, int mixer) {
    struct xz_extra_detail_box b=xz_extra_detail_box(XZ_EXTRA_DETAIL_OVERVIEW);
    if(mixer==SEEK_MIXER){struct xz_classic_mixer_rect r=xz_classic_mixer_overview_rect(mixer_contact.layout,deck+2);b=(struct xz_extra_detail_box){r.x,r.y,r.w,r.h};}
    if(mixer==SEEK_HALF){struct xz_classic_mixer_rect r=xz_classic_half_overview_rect(deck);b=(struct xz_extra_detail_box){r.x,r.y,r.w,r.h};}
    int column=x<b.x?b.x:x>=b.x+b.w?b.x+b.w-1:x;
    if(column==four_seek_column)return;
    four_seek_column=column;
    int refusal=XZ_EXTRA_DETAIL_NOTICE_UNAVAILABLE;
    struct xz_extra_decks now;
    if(deck>=0&&deck<XZ_EXTRA_DECKS&&xz_extra_decks_snapshot&&xz_extra_deck_input&&xz_extra_decks_snapshot(&now)){
        int lock=!xz_shell_runtime_needle_locked||xz_shell_runtime_needle_locked();
        refusal=xz_extra_detail_seek_refusal_mode(&now.deck[deck],lock);
        if(refusal==XZ_EXTRA_DETAIL_NOTICE_NONE){
            struct xz_extra_deck_event event;memset(&event,0,sizeof(event));
            event.deck=deck;event.kind=XZ_EXTRA_IN_SEEK;event.pressed=1;
            event.seek_ms=mixer==SEEK_HALF?xz_classic_half_seek_ms(deck,column,now.deck[deck].total_ms):
                          mixer?xz_classic_mixer_seek_ms(mixer_contact.layout,deck+2,column,now.deck[deck].total_ms):
                               xz_extra_detail_seek_ms(column,now.deck[deck].total_ms);
            if(xz_extra_deck_input(&event))return;
            refusal=XZ_EXTRA_DETAIL_NOTICE_REFUSED;
        }
    }
    if(!four_seek_noticed){
        if(xz_native_four_detail_notice)xz_native_four_detail_notice(refusal);
        if(mixer){
            char line[64];const char *message=xz_extra_detail_notice_text?
                xz_extra_detail_notice_text(refusal,(unsigned)deck+3,line,sizeof line):"NEEDLE LOCK: PAUSE THE DECK TO SEARCH";
            xz_ui_notice_set(&async_notice,message,xz_game_milliseconds());
        }
        four_seek_noticed=1;
    }
}
/* The panel's DECK SELECT, after ui_mutex is released: the side switches only while it drives the other deck. */
static void four_side_select(int side, int want_extra) {
    if((!xz_runtime_deck_select_target||xz_runtime_deck_select_target(side,want_extra)!=1)&&xz_native_four_detail_notice)
        xz_native_four_detail_notice(XZ_EXTRA_DETAIL_NOTICE_SELECT_FAILED);
}
/* Bottom channels keep the logical deck of the initial contact, even across channel boundaries. */
static int mixer_touch(void *self,const struct xz_touch_status *status,const void *mode,int active,int previous_down){
    int x=(int)status->x,y=(int)status->y;
    if(!mixer_contact.active){
        if(!active||!status->down||previous_down||four_contact||inline_contact||inline_wave_contact||touch.capture)return 0;
        mixer_contact.layout=xz_deck_layout_get();
        if(!xz_classic_mixer_runtime_layout||xz_classic_mixer_runtime_layout()!=mixer_contact.layout)return 0;
        int deck=xz_classic_mixer_channel_at(mixer_contact.layout,x,y),column=-1;
        if(deck<0)deck=column=xz_classic_column_deck_at(mixer_contact.layout,x,y);
        if(deck<0)return 0;
        struct xz_classic_mixer_rect r=xz_classic_mixer_overview_rect(mixer_contact.layout,deck);
        mixer_contact.active=1;mixer_contact.deck=deck;mixer_contact.cancelled=0;mixer_contact.native_down=0;
        mixer_contact.kind=column>=0?3:x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h?1:deck>=2&&y<336?2:0;
        four_seek_column=-1;four_seek_noticed=0;
        if(deck<2)ui.deck=inline_ui.deck=deck;
        /* A tag for DECK 1 or 2 is the stock column's own tap at that deck's point (60,40) or (60,180). */
        if(mixer_contact.kind==3&&deck<2){
            struct xz_touch_status mapped=*status;mapped.x=60;mapped.y=deck?180:40;
            stock_touch(self,&mapped,mode);mixer_contact.native_down=1;mixer_contact.last_x=60;mixer_contact.last_y=deck?180:40;
        }
    }
    if(!active||mixer_contact.layout!=xz_deck_layout_get())mixer_contact.cancelled=1;
    int deck=mixer_contact.deck;
    if(mixer_contact.kind==2&&(status->down||status->x||status->y)&&
       (xz_classic_mixer_channel_at(mixer_contact.layout,x,y)!=deck||y>=336))mixer_contact.cancelled=1;
    if(mixer_contact.kind==3&&(status->down||status->x||status->y)&&xz_classic_column_deck_at(mixer_contact.layout,x,y)!=deck)
        mixer_contact.cancelled=1;
    if(mixer_contact.kind==1&&!mixer_contact.cancelled&&status->down){
        if(deck>=2)four_seek(deck-2,x,SEEK_MIXER);
        else{
            struct xz_classic_mixer_rect r=xz_classic_mixer_overview_rect(mixer_contact.layout,deck);
            if(x<r.x)x=r.x;else if(x>=r.x+r.w)x=r.x+r.w-1;
            if(y<r.y)y=r.y;else if(y>=r.y+r.h)y=r.y+r.h-1;
            int local_x,local_y,stock_x,stock_y;
            if(xz_classic_mixer_native_point(mixer_contact.layout,deck,x,y,&local_x,&local_y)&&xz_classic_mixer_runtime_native_point&&
               xz_classic_mixer_runtime_native_point(deck,local_x,local_y,&stock_x,&stock_y)){
                struct xz_touch_status mapped=*status;mapped.x=(uint32_t)stock_x;mapped.y=(uint32_t)stock_y;
                stock_touch(self,&mapped,mode);mixer_contact.native_down=1;
                mixer_contact.last_x=stock_x;mixer_contact.last_y=stock_y;
            }else{
                mixer_contact.cancelled=1;
                xz_ui_notice_set(&async_notice,"WAIT FOR THE NATIVE WAVEFORM TO REFRESH",xz_game_milliseconds());
            }
        }
    }
    if(mixer_contact.native_down&&(!status->down||mixer_contact.cancelled)){
        struct xz_touch_status up={0};up.x=(uint32_t)mixer_contact.last_x;up.y=(uint32_t)mixer_contact.last_y;
        stock_touch(self,&up,mode);mixer_contact.native_down=0;
    }
    if(!status->down){
        /* DECK 3 or 4 open their detail from the tag as from their channel title; not while NOT CONNECTED. */
        uint32_t card=xz_native_four_card?xz_native_four_card():0;
        if(!mixer_contact.cancelled&&mixer_contact.kind==3&&deck>=2&&!(card&XZ_NATIVE_CARD_SHOWN)&&xz_native_four_set_detail){
            int current=xz_native_four_detail?xz_native_four_detail():-1;
            xz_native_four_set_detail(current==deck-2?-1:deck-2);
        }
        if(!mixer_contact.cancelled&&mixer_contact.kind==2&&xz_native_four_set_detail){
            int current=xz_native_four_detail?xz_native_four_detail():-1;
            xz_native_four_set_detail(current==deck-2?-1:deck-2);
        }
        mixer_contact.active=0;
    }
    return 1;
}
/* CLASSIC 2 DECKS: a side whose half shows DECK 3 or 4 owns every contact that begins on that half: its wave half,
   its half of the side column and its bottom panel. Stock never sees such a contact as a DECK 1 or 2 touch. The
   panel's overview searches the software deck under the NEEDLE LOCK rule (a refusal says why); the key slot went
   to the key controls before this; the rest of the half is inert. The contact keeps its side and stays owned to
   its release, also when the half returns to stock under the finger (a switch, route loss). */
static struct { int active,side,seek; } pair_contact;
static int pair_half_at(const struct xz_touch_status *s){
    int x=(int)s->x,y=(int)s->y;
    if(x>=131&&x<131+XZ_WAVE_WIDTH&&y>=18&&y<18+XZ_WAVE_HEIGHT)
        return four_header_strip(s)?-1:y-18>=XZ_WAVE_SECOND_LANE_Y; /* the right half from the separator row */
    int side=xz_classic_column_half_at(x,y);
    return side>=0?side:xz_classic_half_panel_at(x,y);
}
static int pair_touch(const struct xz_touch_status *status,int previous_down){
    if(!pair_contact.active){
        if(!status->down||previous_down||touch.visible||(model.fb_takeover&&model.connection.connected)||
           game_locked()!=GAME_NONE||play_key.open||touch.capture||inline_contact||inline_wave_contact||four_contact||
           mixer_contact.active)return 0;
        unsigned pair=classic_pair();int side=pair?pair_half_at(status):-1;
        if(side<0||!(pair&(1u<<side))||!xz_native_play_visible())return 0;
        struct xz_classic_mixer_rect r=xz_classic_half_overview_rect(side);
        pair_contact.active=1;pair_contact.side=side;four_seek_column=-1;four_seek_noticed=0;
        pair_contact.seek=(int)status->x>=r.x&&(int)status->x<r.x+r.w&&(int)status->y>=r.y&&(int)status->y<r.y+r.h;
    }
    if(pair_contact.seek&&status->down&&(classic_pair()&(1u<<pair_contact.side)))four_seek(pair_contact.side,(int)status->x,SEEK_HALF);
    if(!status->down)pair_contact.active=0;
    return 1;
}
static int stock_dialog_contact;
static void touch_hook_impl(void *self, const struct xz_touch_status *status, const void *mode) {
    if (!__atomic_load_n(&started, __ATOMIC_ACQUIRE)) { stock_touch(self, status, mode); return; }
    int off=xz_mods_is_off();
    unsigned counter_mask=off?0:stock_counter_mask(NULL);int counter_touch=0;
    if(counter_mask){
        pthread_mutex_lock(&ui_mutex);
        counter_touch=model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&status->down&&!play_key_raw_down&&!touch.capture&&!ui.down&&!inline_contact&&!inline_wave_contact&&!four_contact&&!pair_contact.active&&xz_stock_counter_hit(counter_mask,status->x,status->y);
        pthread_mutex_unlock(&ui_mutex);
    }
    if(off||stock_dialog_up()||stock_dialog_contact||counter_touch){
        pthread_mutex_lock(&ui_mutex);
        stock_dialog_contact=!!status->down;
        /* Revoke all mod contact owners before stock receives the unchanged contact. */
        touch.capture=touch.opening_contact=0;ui.down=0;play_key.down=0;play_key_raw_down=0;
        dv.contact=0;inline_contact=inline_wave_contact=four_contact=0;pair_contact.active=0;
        memset(&mixer_contact,0,sizeof mixer_contact);arcade_touch_owned=arcade_opening_touch=0;panel_contact=0;
        pthread_mutex_unlock(&ui_mutex);
        stock_touch(self,status,mode);return;
    }
    pthread_mutex_lock(&ui_mutex);
    int fresh=status->down&&!play_key_raw_down;play_key_raw_down=!!status->down;
    /* A touch that closes MODS (CLOSE, UTILITY, a setup that ends on the play screen) keeps the rest
       of its contact: the shell under it never sees it as a tap on its own MODS button. */
    if(fresh)panel_contact=touch.visible;
    /* The release that ended the last contact may not have reached the shell: below, MODS keeps the one of the touch
       that closed it, and a game keeps its own. The shell would take this press for more of that
       contact and drop it, so tell it that a new one begins. */
    if(fresh&&xz_shell_runtime_touch_begin)xz_shell_runtime_touch_begin();
    /* The same for MODS: it never saw the release of the touch that closed it, and a track loaded since would make it
       take its next first tap for the rest of that one. */
    if(fresh)touch.capture=touch.opening_contact=0;
    /* A game left on the press (its on-screen exit) still owns this contact: hand it the release here, or it
       keeps the contact and swallows the next tap on the MODERN screen. */
    if(panel_contact&&!touch.visible){
        if(!status->down){
            panel_contact=0;
            if(!xz_rhythm_lab_present())xz_rhythm_lab_touch((int)status->x,(int)status->y,0,xz_game_milliseconds());
            if(!xz_wave_rider_present())xz_wave_rider_touch((int)status->x,(int)status->y,0,xz_game_milliseconds());
            if(!arcade_present)arcade_touch_owned=0;
        }
        pthread_mutex_unlock(&ui_mutex);return;
    }
    if(!status->down)panel_contact=0;
    if(mixer_contact.active&&(play_key.open||play_key.down||dv.contact||touch.visible||model.ui_interface==XZ_UI_INTERFACE_MODERN||
       (model.fb_takeover&&model.connection.connected)||game_locked()!=GAME_NONE||
       !xz_native_play_visible()||xz_native_four_order()<0||mixer_contact.layout!=xz_deck_layout_get())){
        mixer_touch(self,status,mode,0,0);pthread_mutex_unlock(&ui_mutex);return;
    }
    if(game_locked()!=GAME_NONE)game_nav.visible=0;
    if(xz_rhythm_lab_touch((int)status->x,(int)status->y,!!status->down,xz_game_milliseconds())) {
        touch.capture=0;touch.opening_contact=0;
        if(xz_rhythm_lab_leave_requested())rhythm_lab_to_dj();
        pthread_mutex_unlock(&ui_mutex);return;
    }
    if(xz_wave_rider_touch((int)status->x,(int)status->y,!!status->down,xz_game_milliseconds())) {
        if(!status->down){touch.capture=0;touch.opening_contact=0;}
        if(xz_wave_rider_leave_requested())wave_rider_to_dj();
        pthread_mutex_unlock(&ui_mutex);return;
    }
    if(arcade_present||arcade_touch_owned){
        int was_music=arcade.phase==XZ_ARCADE_MUSIC;
        if(arcade_present){
            arcade_touch_owned=!!status->down;
            if(arcade_opening_touch){if(!status->down){arcade_opening_touch=0;arcade.touch_down=0;touch.capture=0;touch.opening_contact=0;}}
            else xz_arcade_touch(&arcade,(int)status->x,(int)status->y,!!status->down,xz_game_milliseconds());
            if(arcade_leaving(was_music))arcade_to_dj();
        }else if(!status->down)arcade_touch_owned=0;
        pthread_mutex_unlock(&ui_mutex);return;
    }
    if(deck_view_touch_locked(status,fresh)){pthread_mutex_unlock(&ui_mutex);return;}
    if(play_key_touch_locked(self,status,fresh)){pthread_mutex_unlock(&ui_mutex);return;}
    if(shell_touch_locked(self,status,mode)){pthread_mutex_unlock(&ui_mutex);return;}
    sdk_refresh();pc_refresh_locked();
    if(touch.visible||model.deck[0].pc_stems.source!=XZ_UI_SOURCE_PC||model.deck[1].pc_stems.source!=XZ_UI_SOURCE_PC)refresh_local();
    touch.vj_btn_w=(takeover_on_screen()||xz_native_play_visible())?XZ_TOP_VJ_W:0;
    touch.reach=xz_native_play_visible()&&!takeover_on_screen()?XZ_TOP_BAR_DEEP_H:XZ_TOP_BAR_TOUCH_H;
    int previous_down=((const unsigned char *)self)[4]!=0;
    if(shortcut_touch(self,status,mode,previous_down)){pthread_mutex_unlock(&ui_mutex);return;}
    if(browse_head_touch(status,previous_down)){pthread_mutex_unlock(&ui_mutex);return;}
    if(pair_touch(status,previous_down)){pthread_mutex_unlock(&ui_mutex);return;}
    /* Stock DECK 1 / DECK 2 select ({0,18,115,140} and {0,161,115,140}); VJ.TOOLS ends above it. */
    if(!touch.visible&&!previous_down&&status->down&&status->x<115&&status->y>=XZ_TOP_BAR_H&&xz_native_four_order()<0){
        if(status->y>=18&&status->y<159)ui.deck=inline_ui.deck=0;
        else if(status->y>=161&&status->y<302)ui.deck=inline_ui.deck=1;
    }
    int stock_screen=!touch.visible&&!(model.fb_takeover&&model.connection.connected);
    int active=stock_screen&&xz_native_inline_active();
    int four=stock_screen?xz_native_four_order():-1;
    int mixer=stock_screen&&!play_key.open&&four>=0&&xz_classic_mixer_runtime_visible&&xz_classic_mixer_runtime_visible();
    if(mixer_touch(self,status,mode,mixer,previous_down)){
        inline_layout_publish();pthread_mutex_unlock(&ui_mutex);xz_native_skin_request_repaint();return;
    }
    /* The detail panel lives on the four-deck surface: MODS, a takeover or a revoked layout closes it. */
    int detail=xz_native_four_detail?xz_native_four_detail():-1,four_repaint=0,four_select=-1;
    if(four<0&&detail>=0){if(xz_native_four_set_detail)xz_native_four_set_detail(-1);detail=-1;four_repaint=1;}
    /* A revoked layout retires native-lane mapping; a contact the mod owns stays owned until release. */
    if(four<0&&four_contact&&four_contact_deck>=0&&four_contact_deck<2&&four_panel_hit<0)four_contact=0;
    /* A resized/modal/browse scene owns raw coordinates. Retire only the wave
     * mapping; a captured mod control consumes its cancelled up event. */
    if(!active){
        inline_wave_contact=0;
        if(inline_contact&&!inline_cancelled){
            struct xz_ui_action ignored[XZ_UI_ACTIONS];
            xz_ui_cancel(&inline_ui,ignored);inline_cancelled=1;
        }
    }
    struct xz_wave_layout geometry;
    if(!xz_wave_layout_get(model.stems_overlay,&geometry))xz_wave_layout_get(XZ_STEM_LAYOUT_HIDDEN,&geometry);
    int pressed_deck=stem_row_at_locked((int)status->x,(int)status->y);
    if(!inline_contact&&!previous_down&&status->down&&pressed_deck>=0){
        inline_contact=1;inline_contact_deck=pressed_deck;inline_cancelled=0;inline_gesture_layout=model.stems_overlay;
    }
    int owned,pc_redraw=inline_contact&&model.deck[inline_contact_deck].pc_stems.source==XZ_UI_SOURCE_PC;
    if(inline_contact){
        struct xz_ui_action actions[XZ_UI_ACTIONS];
        struct xz_wave_layout captured;
        int valid=xz_wave_layout_get(inline_gesture_layout,&captured)&&captured.control_height;
        if((!valid||model.stems_overlay!=inline_gesture_layout)&&!inline_cancelled){
            xz_ui_cancel(&inline_ui,actions);inline_cancelled=1;
        }
        if(valid&&!inline_cancelled){
            int row_y=(int)status->y-18-(int)captured.control_y[inline_contact_deck];
            if(row_y<0)row_y=0;else if(row_y>=(int)captured.control_height)row_y=(int)captured.control_height-1;
            size_t n=xz_ui_inline_touch(&inline_ui,&model,536,(int)captured.control_height*2,(int)status->x-131,row_y+inline_contact_deck*(int)captured.control_height,!!status->down,actions);
            if(n)apply(NULL,actions,n);
        }
        if(!status->down){inline_contact=0;inline_cancelled=0;}
        owned=1;
    }else{
        struct xz_four_layout four_geometry;
        int sx=(int)status->x-131,sy=(int)status->y-18;
        /* Stock never sees an owned contact, so its previous-down byte stays clear: four_contact,
           not previous_down, says whether this contact already began. */
        if(!previous_down&&status->down&&!four_contact){
            four_contact=four>=0&&sx>=0&&sx<XZ_WAVE_WIDTH&&sy>=0&&sy<XZ_WAVE_HEIGHT&&!four_header_strip(status)&&
                xz_four_layout_get(four,&four_geometry);
            four_contact_order=four;four_panel_hit=four_panel_deck=-1;four_tap=0;four_seek_column=-1;four_seek_noticed=0;
            if(four_contact){
                four_contact_deck=xz_four_layout_lane_at(&four_geometry,sy);
                if(detail>=0)four_panel_hit=xz_extra_detail_hit(sx,sy);
                if(four_panel_hit>=0)four_panel_deck=detail;
                four_tap=four_panel_hit<0&&(four_contact_deck==2||four_contact_deck==3);
            }
        }
        if(!previous_down&&status->down){
            inline_wave_deck=xz_wave_layout_lane_at(&geometry,(int)status->y-18);
            inline_gesture_layout=model.stems_overlay;
            inline_wave_contact=!four_contact&&active&&status->x>=131&&status->x<667&&inline_wave_deck>=0;
        }
        struct xz_touch_status mapped=*status;
        /* DECK 3/4 lanes, the gaps between lanes and the open panel are mod surface: never a native deck touch. */
        int four_owned=four_contact&&(four_panel_hit>=0||four_contact_deck<0||four_contact_deck>=2);
        /* Cleared release coordinates keep the last point. A supplied endpoint must still match the control. */
        if(four_contact&&four!=four_contact_order){
            four_tap=0;
            if(four_panel_hit>=0)four_panel_hit=XZ_EXTRA_DETAIL_PANEL;
        }
        if(four_contact&&(status->down||status->x||status->y)){
            if(four_panel_hit==XZ_EXTRA_DETAIL_OVERVIEW&&four_panel_deck==detail&&status->down){
                four_seek(four_panel_deck,sx,SEEK_PANEL);four_repaint=1;
            }
            else if(four_panel_hit>XZ_EXTRA_DETAIL_PANEL&&four_panel_hit!=XZ_EXTRA_DETAIL_OVERVIEW&&
                    xz_extra_detail_hit(sx,sy)!=four_panel_hit)four_panel_hit=XZ_EXTRA_DETAIL_PANEL;
            if(four_tap&&(sx<0||sx>=XZ_WAVE_WIDTH||sy<0||sy>=XZ_WAVE_HEIGHT||four!=four_contact_order||
               !xz_four_layout_get(four_contact_order,&four_geometry)||xz_four_layout_lane_at(&four_geometry,sy)!=four_contact_deck))
                four_tap=0;
        }
        /* A release acts once: a panel key still under the finger, or a lane tap on the order it began on. */
        if(four_contact&&!status->down){
            if(four_panel_hit>XZ_EXTRA_DETAIL_PANEL&&four_panel_deck>=0&&four_panel_deck==detail){
                if(four_panel_hit==XZ_EXTRA_DETAIL_CLOSE&&xz_native_four_set_detail){xz_native_four_set_detail(-1);four_repaint=1;}
                else if(four_panel_hit==XZ_EXTRA_DETAIL_NATIVE_SIDE||four_panel_hit==XZ_EXTRA_DETAIL_EXTRA_SIDE){
                    four_select=four_panel_deck*2+(four_panel_hit==XZ_EXTRA_DETAIL_EXTRA_SIDE);four_repaint=1;
                }
            }else if(four_tap&&four>=0&&four==four_contact_order&&xz_native_four_set_detail){
                int index=four_contact_deck-2;
                xz_native_four_set_detail(detail==index?-1:index);four_repaint=1;
            }
            four_panel_hit=four_panel_deck=-1;four_tap=0;
        }
        if(four_contact&&!four_owned&&(status->down||status->x||status->y)&&xz_four_layout_get(four_contact_order,&four_geometry)){
            int row=(int)mapped.y-18-(int)four_geometry.lane_y[four_contact_deck];
            if(row<0)row=0;else if(row>=XZ_FOUR_LANE_HEIGHT)row=XZ_FOUR_LANE_HEIGHT-1;
            mapped.y=18+xz_four_layout_source_row(&four_geometry,(unsigned)row+four_geometry.lane_y[four_contact_deck]);
        }
        else if(inline_wave_contact&&(status->down||status->x||status->y)){
            struct xz_wave_layout captured;xz_wave_layout_get(inline_gesture_layout,&captured);
            int row=(int)mapped.y-18-(int)captured.lane_y[inline_wave_deck];
            if(row<0)row=0;else if(row>=(int)captured.lane_height)row=(int)captured.lane_height-1;
            mapped.y=18+xz_wave_layout_source_row(&captured,(unsigned)row+captured.lane_y[inline_wave_deck]);
        }
        int was_visible=touch.visible;
        owned=four_owned||xz_native_touch_dispatch(&touch,self,&mapped,mode,stock_touch);
        /* Keep SDK app-session navigation; table editing stays in the browse header. */
        if(!was_visible&&touch.visible&&sdk_session.active&&ui.page!=XZ_UI_APPS_SETUP)
            xz_ui_navigate(&ui,XZ_UI_APPS);
        if(!status->down)inline_wave_contact=four_contact=0;
    }
    __atomic_store_n(&visible, touch.visible, __ATOMIC_RELEASE);
    inline_layout_publish();
    if ((owned || !model.fb_takeover || !model.connection.connected) && forwarded_down && forward_touch) {
        forward_touch(0, (int)status->x, (int)status->y); forwarded_down = 0;
    } else if (!owned && model.fb_takeover && model.connection.connected && forward_touch && !!status->down != forwarded_down) {
        forwarded_down = !!status->down;
        forward_touch(forwarded_down, (int)status->x, (int)status->y);
    }
    if(inline_redraw_pending){pc_redraw=1;inline_redraw_pending=0;}
    pthread_mutex_unlock(&ui_mutex);
    if(four_select>=0)four_side_select(four_select>>1,four_select&1);
    if(pc_redraw||four_repaint)xz_native_skin_request_repaint();
}

static void touch_hook(void *self,const struct xz_touch_status *status,const void *mode){
 if(!__atomic_load_n(&started,__ATOMIC_ACQUIRE)){touch_hook_impl(self,status,mode);return;}
 struct xz_touch_diagnostic *d=&xz_mods_touch_diagnostic_v1;
 uint32_t words[3],previous;memcpy(words,status,sizeof words);memcpy(&previous,(const unsigned char *)self+4,4);
 __atomic_add_fetch(&xz_mods_touch_words_v1[2],1,__ATOMIC_RELAXED);
 __atomic_or_fetch(&xz_mods_touch_words_v1[3],words[0],__ATOMIC_RELAXED);
 __atomic_store_n(&xz_mods_touch_words_v1[4],words[0],__ATOMIC_RELAXED);
 __atomic_store_n(&xz_mods_touch_words_v1[5],previous,__ATOMIC_RELAXED);
 __atomic_store_n(&xz_mods_touch_words_v1[6],words[1],__ATOMIC_RELAXED);
 __atomic_store_n(&xz_mods_touch_words_v1[7],words[2],__ATOMIC_RELAXED);
 __atomic_store_n(&xz_mods_touch_words_v1[8],(uint32_t)(uintptr_t)mode,__ATOMIC_RELAXED);
 __atomic_add_fetch(&d->received,1,__ATOMIC_RELAXED);
 __atomic_add_fetch(status->down?&d->downs:&d->ups,1,__ATOMIC_RELAXED);
 __atomic_store_n(&d->last_down,!!status->down,__ATOMIC_RELAXED);
 __atomic_store_n(&d->last_x,status->x,__ATOMIC_RELAXED);__atomic_store_n(&d->last_y,status->y,__ATOMIC_RELAXED);
 uint32_t start=xz_game_milliseconds();touch_hook_impl(self,status,mode);
 uint32_t elapsed=xz_game_milliseconds()-start,maximum=__atomic_load_n(&d->max_ms,__ATOMIC_RELAXED);
 while(elapsed>maximum&&!__atomic_compare_exchange_n(&d->max_ms,&maximum,elapsed,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED)){}
 __atomic_store_n(&d->last_ms,elapsed,__ATOMIC_RELAXED);__atomic_add_fetch(&d->completed,1,__ATOMIC_RELEASE);
}

/* One contact of the developer bridge (dev_bridge.h), on its own thread: the touch hook as TouchPanel::commRxDataProc
   (0x25ef34) calls it, for the stock TouchPanel (UiObjectManager +0x74, set at 0x293a38): handler +0x354, mode +0x40.
   A release carries 0,0, as stock's. Refused while a finger is down and in the calibration modes. */
int xz_ui_runtime_dev_touch(int down,unsigned x,unsigned y){
 static uint32_t held;                                  /* the bridge's thread only */
 uint32_t manager,vptr,mode;unsigned char contact;
 if(!__atomic_load_n(&started,__ATOMIC_ACQUIRE)||!stock_touch)return -EAGAIN;
 if(!down){
  if(!held)return 0;
  uint32_t panel=held;held=0;struct xz_touch_status up;memset(&up,0,sizeof up);
  touch_hook((void *)(uintptr_t)(panel+0x354u),&up,(void *)(uintptr_t)(panel+0x40u));return 0;
 }
 uint32_t panel;
 if(held||xz_read_memory(0x1c8a308u,&manager,4)||manager<0x10000u||xz_read_memory(manager+0x74u,&panel,4)||panel<0x10000u||(panel&3u)||
    xz_read_memory(panel,&vptr,4)||vptr!=0x474ea8u||xz_read_memory(panel+0x40u,&mode,4)||xz_read_memory(panel+0x358u,&contact,1))return -EAGAIN;
 if(mode>1u||contact)return -EBUSY;
 held=panel;struct xz_touch_status press;memset(&press,0,sizeof press);press.down=1;press.x=x;press.y=y;
 touch_hook((void *)(uintptr_t)(panel+0x354u),&press,(void *)(uintptr_t)(panel+0x40u));return 0;
}

int xz_ui_runtime_native_wave_visible(void){
    if(!__atomic_load_n(&started,__ATOMIC_ACQUIRE)||xz_mods_is_off())return 1;
    return !__atomic_load_n(&visible,__ATOMIC_ACQUIRE)&&!takeover_on_screen()&&
        !(xz_shell_runtime_owns&&xz_shell_runtime_owns());
}
/* The receiver treats a shell-owned screen exactly like the open panel.
   The three questions below are asked by the receiver on every stock Flip (stock interface thread) and at every
   vertical blank (its presenter, FIFO 26 on the same core, which preempts that thread to ask). Until 2026-12-26 each
   looked at the stock windows first (stock_dialog.c: 9 guarded reads, 18 system calls, held 4 ms per thread) and
   only then at what it was asked about. With CLASSIC closed (no panel, no shell, no VJ picture; CLASSIC's play_key
   paints directly onto stock's backbuffer via classic_primary_flip) the answer is 0 whatever stock has up, so
   nothing is observed: the paint of the controls (ten or more a second), the waveform hooks while the mods draw
   there, and touch and the encoder still look, each for itself. */
__attribute__((visibility("default"))) int xz_mods_visible_v1(void) {
    if(xz_mods_is_off())return 0;
    int vis=__atomic_load_n(&visible, __ATOMIC_ACQUIRE);
    int returning=__atomic_load_n(&shell_returning,__ATOMIC_ACQUIRE);
    int owns=xz_shell_runtime_owns&&xz_shell_runtime_owns();
    return vis||returning||owns;
}
/* Lock-free: the next xz_mods_render_v1 that draws writes every pixel (the shell owns the screen, or
   MODS is open in MODERN), so the receiver can skip copying its base frame under it. */
__attribute__((visibility("default"))) int xz_mods_full_frame_v1(void) {
    if(xz_mods_is_off()||takeover_on_screen())return 0;
    if(__atomic_load_n(&visible, __ATOMIC_ACQUIRE))
        return !__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE);
    if(__atomic_load_n(&shell_returning,__ATOMIC_ACQUIRE))return 1;
    return xz_shell_runtime_owns&&xz_shell_runtime_owns();
}

__attribute__((visibility("default"))) int xz_mods_native_touch_v1(void) {
    return __atomic_load_n(&started, __ATOMIC_ACQUIRE);
}

__attribute__((visibility("default"))) int xz_mods_takeover_v1(void) {
    if(xz_mods_is_off()||!takeover_link_shown())return 0;
    if(__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE)&&stock_dialog_up())return 0;
    return 1;
}

/* Native Shortcut screen: window index 29 with the shortcut controller alive. */
static int shortcut_contact = -1;
static int shortcut_cancelled;
static int shortcut_visible(void) {
    uint32_t index, controller;
    return !touch.visible && !xz_read_memory(0x3c6fc7c, &index, 4) && index == 29 &&
           !xz_read_memory(0x1c888d0, &controller, 4) && controller;
}
/* Stock per-media waveform colour bytes (3 RGB, 1 BLUE) for player 0, media slots 1-5. */
static int shortcut_stock_rgb(void) {
    for (uint32_t slot = 1; slot <= 5; slot++) {
        uint8_t value;
        if (!xz_read_memory(0x222e36c + slot * 0xbc + 0xe, &value, 1) && value == 3) return 1;
    }
    return 0;
}
static void shortcut_wave(uint16_t *pixels, uint32_t stride) {
    if (!shortcut_visible()) return;
    uint32_t colors[3];
    for (int i = 0; i < 3; i++) colors[i] = xz_ui_model_stem_color(&model, i);
    int selected = model.wave_mode == 2 ? 3 : model.wave_mode == 1 ? 2 : shortcut_stock_rgb();
    xz_ui_render_shortcut_wave(pixels, stride, selected, colors);
}
/* Taps on the redrawn group. BLUE/RGB go to the stock buttons underneath, so the
 * stock setting and its saving stay native; 3BAND/STEMS switch the layered mode. */
static int shortcut_touch(void *self, const struct xz_touch_status *status, const void *mode, int previous_down) {
    if (shortcut_contact < 0) {
        if (previous_down || !status->down || !shortcut_visible()) return 0;
        shortcut_contact = xz_ui_shortcut_wave_hit((int)status->x, (int)status->y);
        if (shortcut_contact < 0) return 0;
        shortcut_cancelled=0;
    }
    int segment = shortcut_contact;
    if(!shortcut_visible()||
       ((status->down||status->x||status->y)&&xz_ui_shortcut_wave_hit((int)status->x,(int)status->y)!=segment))
        shortcut_cancelled=1;
    if (segment < 2) {
        struct xz_touch_status mapped = *status;
        if(!shortcut_cancelled){mapped.x = segment ? 455 : 385; mapped.y = 252;}
        stock_touch(self, &mapped, mode);
    }
    if (!status->down) {
        int wanted = segment >= 2 ? segment - 1 : XZ_WAVE_STOCK;
        if (!shortcut_cancelled&&wanted != model.wave_mode) {
            struct xz_ui_action action = { .kind = XZ_UI_WAVE_MODE, .index = wanted };
            apply(NULL, &action, 1);
            xz_native_skin_request_repaint();
        }
        shortcut_contact = -1;
        shortcut_cancelled=0;
    }
    return 1;
}
/* What the closed CLASSIC frame painted, for the receiver's partial flips (mods_bridge.h xz_mods_overlay_rects_v1).
   Every draw below marks its bounds; tests/test_classic_overlay_rects.c compares the marks with the pixels that
   changed. Thread local, like the frame caches: the receiver asks on the thread that rendered. extent: 1 the marks
   are the whole paint, 0 a panel, game or shell frame whose extent is not tracked. */
struct overlay_marks { int extent,count; uint32_t owned; struct xz_mods_rect rect[XZ_MODS_OVERLAY_RECTS]; };
static _Thread_local struct overlay_marks overlay_now,overlay_last,overlay_before;
/* owned: the frame painted every pixel of the rectangle from its own model, whatever stock had drawn there (the
   four-deck band and side column, a DECK 3/4 half): nothing of stock's shows in it (xz_mods_overlay_owned_v1). */
static void overlay_mark_as(int x,int y,int w,int h,int owned){
    if(w<=0||h<=0)return;
    int64_t x1=x,y1=y,x2=(int64_t)x+(int64_t)w-1,y2=(int64_t)y+(int64_t)h-1;
    if(x2<0||y2<0||x1>=800||y1>=480)return;
    struct xz_mods_rect r={(int32_t)(x1<0?0:x1),(int32_t)(y1<0?0:y1),(int32_t)(x2>799?799:x2),(int32_t)(y2>479?479:y2)};
    if(r.x1>r.x2||r.y1>r.y2)return;
    if(overlay_now.count>=XZ_MODS_OVERLAY_RECTS){overlay_now.extent=0;return;}
    if(owned)overlay_now.owned|=1u<<overlay_now.count;
    overlay_now.rect[overlay_now.count++]=r;
}
static void overlay_mark(int x,int y,int w,int h){overlay_mark_as(x,y,w,h,0);}
static void overlay_mark_keys(const uint16_t *pixels,uint32_t stride,int theme){
    struct xz_key_strip_box box;
    for(int d=0;d<2;d++)if(xz_key_strip_area(pixels,stride,theme,d,&box))overlay_mark(box.x,box.y,box.w,box.h);
}
static void overlay_mark_picker(void){
    const struct xz_dv_rect p=xz_deck_view_classic.picker;overlay_mark(p.x-1,p.y-1,p.w+2,p.h+2);
}
/* The four-deck band and side column, or in 2 DECKS the halves of the sides on DECK 3 or 4. */
static void overlay_mark_mixer(int layout,unsigned pair){
    /* The band, a half and the column are cleared and drawn whole from the mods' own model on every paint
       (ui/classic_mixer.c, ui/classic_column.c; ui/test_classic_mixer_runtime.c paints each over two different
       stock frames and compares): stock's deck panels under them never show. */
    if(layout!=XZ_LAYOUT_TWO){
        overlay_mark_as(0,XZ_CLASSIC_HALF_PANEL_Y,800,480-XZ_CLASSIC_HALF_PANEL_Y,1);
        overlay_mark_as(XZ_CLASSIC_COLUMN_X,XZ_CLASSIC_COLUMN_Y,XZ_CLASSIC_COLUMN_W,XZ_CLASSIC_COLUMN_H,1);
    }else for(int side=0;side<2;side++){
        if(!(pair>>side&1u))continue;
        overlay_mark_as(xz_classic_half_panel_x(side),XZ_CLASSIC_HALF_PANEL_Y,400,480-XZ_CLASSIC_HALF_PANEL_Y,1);
        overlay_mark_as(XZ_CLASSIC_COLUMN_X,xz_classic_column_half_y(side),XZ_CLASSIC_COLUMN_W,xz_classic_column_half_h(side),1);
    }
}
static void badge(uint16_t *pixels, uint32_t stride) {
    struct badge_covered *covered=badge_covered();
    if(!covered)return; /* nowhere to keep the pixels it covers: the stock band stays */
    int shown=takeover_on_screen();
    /* The top bar's controls, notices, readouts and their restores all stay on its rows (top_bar.h). */
    overlay_now.extent=1;overlay_mark(0,0,800,XZ_TOP_BAR_H);
    if(shortcut_visible())overlay_mark(350,226,248,53); /* shortcut_wave.c */
    /* The REC mark's last paint comes off first, so nothing else this frame is compared against it. */
    xz_rec_band_restore(&covered->rec_band,pixels,stride);
    xz_play_notice_restore(&covered->play_notice,pixels,stride);
    __atomic_store_n(&xz_mods_key_feedback_proof_v1.enabled,!!model.key_feedback,__ATOMIC_RELAXED);
    shortcut_wave(pixels, stride);
    int play=xz_native_play_visible();
    if(model.theme==XZ_THEME_LCARS&&play&&!shown)xz_ui_render_lcars_play_header(pixels,stride);
    if(!shown){
        /* Each surface draws only when its stock pixels are on this frame (see key_strip.h). */
        for(int deck=0;deck<2;deck++) {
            if(xz_key_strip_render_deck(pixels,stride,model.theme,deck,&key_strip[deck],model.key_feedback)) {
                __atomic_add_fetch(&xz_mods_key_strip_proof_v1.drawn[deck],1,__ATOMIC_RELAXED);
                struct xz_key_strip_box box;
                if(xz_key_strip_area(pixels,stride,model.theme,deck,&box)){
                    overlay_mark(box.x,box.y,box.w,box.h);
                    __atomic_add_fetch(box.kind==XZ_KEY_STRIP_PLAY?&xz_mods_key_feedback_proof_v1.play_drawn[deck]:&xz_mods_key_feedback_proof_v1.browse_drawn[deck],1,__ATOMIC_RELAXED);
                }
            }
        }
        /* Browse header: native mode 2..9 except 6, the stock sort screen itself. Without
           the mode reader the cells are labels only, still teaching TAP MENU. */
        unsigned browse_mode=xz_native_browse_mode?xz_native_browse_mode():0;
        int interactive=xz_native_browse_open_sort&&browse_mode>1&&browse_mode!=6;
        if(head_notice_until&&(int32_t)(xz_game_milliseconds()-head_notice_until)>=0)head_notice_until=0;
        struct xz_browse_head head={interactive,head_pressed,head_notice_until?"SORT MENU NOT AVAILABLE ON THIS LIST":NULL};
        head_shown=0;
        if(!play&&browse_mode!=6&&xz_browse_head_render(pixels,stride,model.theme,&head)){
            overlay_mark(XZ_BROWSE_HEAD_LEFT,0,XZ_BROWSE_HEAD_RIGHT-XZ_BROWSE_HEAD_LEFT+1,XZ_BROWSE_HEAD_Y+XZ_BROWSE_HEAD_H+2);
            head_shown=interactive;__atomic_add_fetch(&xz_mods_key_strip_proof_v1.head_drawn,1,__ATOMIC_RELAXED);
        }
    }else head_shown=0;
    if(!shown)xz_ui_render_ram_debug(pixels,stride,model.theme,model.ram_debug&&!model.metrics_enabled,model.ram_debug_valid,model.ram_free_mib);
    xz_ui_notice_restore(&covered->notice,pixels,stride);
    xz_ui_render_native_buttons(pixels,stride,model.theme,xz_classic_stems_lamp(model.stems_overlay,xz_deck_layout_get()!=XZ_LAYOUT_TWO),
        model.connection.enabled&&model.connection.connected&&(shown||play),shown);
    xz_ui_render_live_dot(pixels,stride,model.theme,model.live_sign);
    badge_frame_cache.live=model.live_sign;
    badge_frame_cache.notice=async_notice;
    if(!shown)xz_ui_notice_badge(pixels,stride,model.theme,&async_notice,xz_game_milliseconds(),&covered->notice);
    xz_metrics_draw(pixels,stride,model.theme,model.metrics_enabled,&model.metrics,xz_game_milliseconds());
    struct xz_extra_decks extra;int have_extra=play_key_extra_locked(&extra);
    {   /* CLASSIC play: the route-up or players' notice over the METRICS readout, not over the lanes. */
        char said[XZ_NATIVE_PLAY_NOTICE_BYTES];uint32_t now=xz_game_milliseconds();
        const char *text=play&&!shown&&model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&xz_native_play_notice?
            xz_native_play_notice(have_extra?&extra:NULL,now,said):NULL;
        snprintf(play_notice_cache.text,sizeof play_notice_cache.text,"%s",text?text:"");
        play_notice_cache.at=now;play_notice_cache.theme=model.theme;
        xz_play_notice_draw(pixels,stride,model.theme,text,&covered->play_notice);
    }
    xz_classic_key_render(&classic_keys,&model,classic_key_extra(&extra,have_extra),play&&!shown,
        xz_native_four_order(),pixels,stride);
    for(int side=0;side<2;side++)if(classic_keys.painted>>side&1u){
        struct xz_key_strip_box box=xz_classic_key_box(side);overlay_mark(box.x,box.y,box.w,box.h);
    }
    dv.painted=0;badge_frame_cache.dv=0;
    if(play&&!shown&&model.ui_interface==XZ_UI_INTERFACE_CLASSIC){
        /* DECK VIEW: the button in every view, decks 3 and 4 grey while their route is down; the open picker. */
        uint32_t now=xz_game_milliseconds();
        int view=xz_deck_view_valid(xz_deck_layout_get()),ready=have_extra&&extra.route_up;
        if(!dv_picker_live(now))dv.open=0;
        if(dv.focus!=DV_FOCUS_NONE&&!dv_focus_live(now)){dv.focus=DV_FOCUS_NONE;dv_publish_card();}
        struct xz_canvas c={pixels,stride,800,480,model.theme};
        int pair=view==XZ_LAYOUT_TWO?(int)classic_pair():0;
        xz_deck_view_button_draw(c,&xz_deck_view_classic,view,ready,pair,dv.open,dv.focus==DV_FOCUS_BUTTON);
        if(dv.open){overlay_mark_picker();xz_deck_view_picker_draw(c,&xz_deck_view_classic,view,ready,dv.tile);}
        dv.painted=1;dv.painted_open=dv.open;dv.painted_view=view;
        badge_frame_cache.dv=1;badge_frame_cache.dv_view=view;badge_frame_cache.dv_ready=ready;badge_frame_cache.dv_pair=pair;
        badge_frame_cache.dv_open=dv.open;badge_frame_cache.dv_tile=dv.tile;badge_frame_cache.dv_focus=dv.focus==DV_FOCUS_BUTTON;
    }
    /* REC, last on the band, on every stock-drawn screen and over the VJ screen too: left of DECKS's column, after
       VJ.TOOLS while it shows (ui/rec_mark.h). Drawn on the frames stock presents; it asks for none. */
    {
        uint32_t now=xz_game_milliseconds();
        badge_frame_cache.rec=xz_recorder_reading(now);
        struct xz_rec_view v=xz_rec_view_at(&badge_frame_cache.rec,now);
        xz_rec_band_draw(pixels,stride,model.theme,model.connection.enabled&&model.connection.connected&&(shown||play),&v,&covered->rec_band);
    }
    /* A busy frame can replay the key strip but not a slot's own tile: only painted slots keep the frame back. */
    __atomic_store_n(&classic_key_visible,!!classic_keys.painted,__ATOMIC_RELEASE);
}

void xz_ui_runtime_profile_usb(unsigned slot) {
    if (slot < 2 && __atomic_exchange_n(&profile_slot,slot,__ATOMIC_RELAXED)!=slot)
        xz_wake_set(&settings_changed);
}
int xz_ui_runtime_profile_selected(void) {
    unsigned slot = __atomic_load_n(&profile_slot, __ATOMIC_RELAXED);
    return slot < 2 ? (int)slot : -1;
}
void xz_ui_runtime_profile_snapshot(struct xz_settings *out) {
    if (!out) return;
    pthread_mutex_lock(&ui_mutex); *out = settings_snapshot(); pthread_mutex_unlock(&ui_mutex);
}
static void profile_apply_locked(const struct xz_settings *saved,const char *origin) {
    int previous_theme=model.theme,previous_interface=model.ui_interface,previous_skin=native_skin_theme_locked();
    settings_revision++;settings_profile_applies++;settings_owner_valid=0;
    model.settings_status="PROFILE APPLIED / NOT SAVED";
    if(model.stems_overlay!=saved->stems_overlay){stem_layout_revision++;stem_layout_origin=origin;}
    model.jump = saved->jump; model.jump.shift_page=1; model.stems_overlay = saved->stems_overlay; model.wave_mode = saved->wave_mode;
    model.modern_stems = (unsigned)saved->modern_stems < XZ_MODERN_STEMS_COUNT ? saved->modern_stems : XZ_MODERN_STEMS_PADS;
    requested_stems = saved->stems; model.stem_page = saved->stem_page;
    model.ui_interface = saved->ui_interface; model.classic_theme = saved->classic_theme; model.modern_theme = saved->modern_theme;
    model.theme = xz_settings_look(model.ui_interface, model.classic_theme);
    interface_publish_locked();
    shell_follow_interface_locked();
    model.shift_pages = 1; model.pad_feedback = saved->pad_feedback;
    model.shift_keysync = 1; model.takeover_assign = saved->takeover_assign == XZ_TAKEOVER_REKORDBOX ? XZ_TAKEOVER_LINK : saved->takeover_assign;
    model.rekordbox_assign[0] = (unsigned)saved->rekordbox_press < XZ_REKORDBOX_ACTIONS ? saved->rekordbox_press : XZ_REKORDBOX_INTERFACE;
    model.rekordbox_assign[1] = (unsigned)saved->rekordbox_shift < XZ_REKORDBOX_ACTIONS ? saved->rekordbox_shift : XZ_REKORDBOX_STOCK;
    model.deck_view = (unsigned)saved->deck_view < XZ_DECK_VIEW_COUNT ? saved->deck_view : XZ_DECK_VIEW_TWO;
    model.four_wave_mixer = model.deck_view == XZ_DECK_VIEW_MIXER;
    xz_deck_layout_load(model.deck_view); layout_seen = xz_deck_layout_revision();
    model.stem_bank = saved->stem_bank; pads.bank = saved->stem_bank;
    model.stem_order = (unsigned)saved->stem_order < XZ_STEM_ORDER_COUNT ? saved->stem_order : 0; pads.order = model.stem_order;
    browse_settings(saved);
    memcpy(model.stem_colors,saved->stem_colors,sizeof(model.stem_colors));
    memcpy(model.band_colors,saved->band_colors,sizeof model.band_colors);
    modern_browse_columns=saved->modern_browse_columns;
    model.controller_locale=(unsigned)saved->controller_locale;
    modern_display.modern_wave_color=saved->modern_wave_color;modern_display.wave_position=saved->wave_position;
    modern_display.key_display=saved->key_display;modern_display.wave_zoom=saved->wave_zoom;
    modern_display.usb_colors=saved->usb_colors;modern_display.hidden_parts=saved->hidden_parts;
    xz_runtime_set_cues(saved->gate, saved->smart);
    model.enabled = xz_runtime_cue_flags();performance_publish_locked();
    tracklist_apply_locked(saved->recording_tracklist);
    live_stems_apply_locked(xz_live_stems_setting_on(saved->live_stems));
    if (audio_available) { stems_set_enabled(xz_mods_is_off()?0:saved->stems); if (saved->stems) model.enabled |= XZ_UI_STEM; }
    model.fb_takeover=xz_sdk_ui_session_profile(&sdk_session,saved->fb_takeover);
    __atomic_store_n(&fb_takeover_active,xz_mods_is_off()?0:model.fb_takeover,__ATOMIC_RELEASE);
    int next_skin=native_skin_theme_locked();
    if(!xz_mods_is_off()&&started&&(next_skin!=previous_skin||previous_theme!=model.theme||previous_interface!=model.ui_interface))
        xz_native_skin_request(next_skin);
    wave_configure();
    inline_layout_publish();
}
void xz_ui_runtime_profile_apply(const struct xz_settings *saved) {
    if (!saved) return;
    pthread_mutex_lock(&ui_mutex); profile_apply_locked(saved,"explicit-profile"); pthread_mutex_unlock(&ui_mutex);
}

void xz_ui_runtime_on_source_key(int source) {
    if (!__atomic_load_n(&started, __ATOMIC_ACQUIRE)||xz_mods_is_off()) return;
    pthread_mutex_lock(&ui_mutex);
    if (model.takeover_assign == source) {
        struct xz_ui_action act = { .kind = XZ_UI_TAKEOVER_TOGGLE };
        apply(NULL, &act, 1);
    }
    pthread_mutex_unlock(&ui_mutex);
}

static int classic_mixer_present(uint16_t *pixels,size_t stride,size_t count,int eligible,int theme,
                                const struct xz_key_strip_deck keys[2],int *out_layout,unsigned *out_pair) {
    if(!xz_classic_mixer_runtime_frame&&!xz_classic_mixer_runtime_pair_frame)return 0;
    struct xz_classic_mixer_key names[2];memset(names,0,sizeof names);
    for(int d=0;d<2;d++)if(keys&&keys[d].valid){
        names[d].valid=1;names[d].cents=keys[d].cents;
        snprintf(names[d].effective,sizeof names[d].effective,"%s",keys[d].effective);
        snprintf(names[d].original,sizeof names[d].original,"%s",keys[d].original);
    }
    int layout=xz_deck_layout_get(),order=xz_native_four_order();
    if(layout==XZ_LAYOUT_TWO&&xz_classic_mixer_runtime_pair_frame){
        unsigned pair=eligible?classic_pair():0u;
        if(pair&&!xz_native_play_visible())pair=0;
        int drawn=xz_classic_mixer_runtime_pair_frame(pixels,stride,count,eligible&&pair,theme,xz_game_milliseconds(),names,pair);
        if(drawn){
            if(out_layout)*out_layout=XZ_LAYOUT_TWO;
            if(out_pair)*out_pair=xz_classic_mixer_runtime_pair?xz_classic_mixer_runtime_pair():pair;
        }
        return drawn;
    }
    if(!xz_classic_mixer_runtime_frame)return 0;
    eligible=eligible&&xz_native_play_visible()&&layout!=XZ_LAYOUT_TWO&&
        order==(layout==XZ_LAYOUT_MIXER?XZ_FOUR_MIXER:XZ_FOUR_STACKED);
    int drawn=xz_classic_mixer_runtime_frame(pixels,stride,count,eligible,theme,xz_game_milliseconds(),names);
    if(xz_classic_mixer_runtime_asked&&xz_classic_mixer_runtime_asked()&&__atomic_load_n(&classic_refresh_running,__ATOMIC_ACQUIRE))
        xz_wake_set(&classic_refresh_wake);
    if(drawn){
        if(out_layout)*out_layout=layout;
        if(out_pair)*out_pair=0u;
    }
    return drawn;
}
/* MODERN's MODS dock keeps a known counter error in view (stock errors are never covered); CLASSIC leaves the stock
   deck area visible instead. Unknown, failed or torn reads show nothing. */
static void counter_errors_locked(void){
    uint32_t ids[2]={0};unsigned mask=model.ui_interface==XZ_UI_INTERFACE_MODERN?stock_counter_mask(ids):0;
    for(int d=0;d<2;d++){
        struct xz_shell_alert a={0};
        if(!(mask>>d&1u)||!xz_stock_counter_alert(ids[d],&a))a.code=a.text=NULL;
        model.counter_error[d]=(struct xz_ui_counter_error){a.code,a.text};
    }
}
static int render_mods_frame_mode(uint16_t *pixels, uint32_t width,
        uint32_t height, uint32_t stride, const struct xz_vj_connection_v1 *connection,int full_only) {
    if (!__atomic_load_n(&started, __ATOMIC_ACQUIRE) || !pixels || width != 800 || height != 480 || stride < 800 || stride > 16384)
        return 0;
    if(xz_mods_is_off())return 0;
    /* MODERN PLAY polls stock_dialog inside shell_runtime's 33 ms refresh; skip the redundant
       per-frame syscall poll here unless CLASSIC, MODS panel, or non-shell ownership is active. */
    if((__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE)||__atomic_load_n(&visible,__ATOMIC_ACQUIRE)||
        !(xz_shell_runtime_owns&&xz_shell_runtime_owns()))&&stock_dialog_up())return 0;
    struct xz_ram_usage ram_usage={0};
    if(xz_ram_usage)xz_ram_usage(&ram_usage);
    if (pthread_mutex_trylock(&ui_mutex) != 0) {
        if(__atomic_load_n(&play_key_visible,__ATOMIC_ACQUIRE)||__atomic_load_n(&classic_key_visible,__ATOMIC_ACQUIRE))return 0;
        __atomic_add_fetch(&xz_mods_key_present_proof_v1.busy,1,__ATOMIC_RELAXED);
        /* The shell needs nothing from the UI model for one frame: draw it from the previous input. */
        if(shell_input_cached&&xz_shell_runtime_frame&&xz_shell_runtime_owns&&xz_shell_runtime_owns()&&
           !__atomic_load_n(&visible,__ATOMIC_ACQUIRE)&&!takeover_on_screen()){
            shell_input_cache.cached=1;
            return xz_shell_runtime_frame(pixels,stride,&shell_input_cache)>0;
        }
        if(full_only)return 0;
        if(!__atomic_load_n(&visible,__ATOMIC_ACQUIRE)&&!__atomic_load_n(&shell_returning,__ATOMIC_ACQUIRE)&&
           !takeover_on_screen()&&!(xz_shell_runtime_owns&&xz_shell_runtime_owns())) {
            int drawn=0,mixer_layout=XZ_LAYOUT_TWO;unsigned mixer_pair=0;
            uint32_t scene;struct badge_covered *covered=badge_covered_held();
            overlay_now.extent=1;
            if(covered&&badge_frame_cache.valid&&!xz_read_memory(0x3c6fc7c,&scene,4)&&scene==badge_frame_cache.scene) {
                overlay_mark(0,0,800,XZ_TOP_BAR_H); /* as badge() */
                if(badge_frame_cache.shortcut)overlay_mark(350,226,248,53);
                xz_rec_band_restore(&covered->rec_band,pixels,stride); /* first, as badge() */
                xz_play_notice_restore(&covered->play_notice,pixels,stride);
                if(badge_frame_cache.shortcut)
                    xz_ui_render_shortcut_wave(pixels,stride,badge_frame_cache.selected,badge_frame_cache.colors);
                xz_ui_notice_restore(&covered->notice,pixels,stride);
                xz_ui_render_native_buttons(pixels,stride,badge_frame_cache.theme,badge_frame_cache.layout,
                    badge_frame_cache.vj,badge_frame_cache.takeover);
                xz_ui_render_live_dot(pixels,stride,badge_frame_cache.theme,badge_frame_cache.live);
                xz_ui_notice_badge(pixels,stride,badge_frame_cache.theme,&badge_frame_cache.notice,xz_game_milliseconds(),&covered->notice);
                xz_metrics_draw(pixels,stride,badge_frame_cache.theme,badge_frame_cache.metrics_enabled,&badge_frame_cache.metrics,xz_game_milliseconds());
                if(play_notice_cache.text[0]&&xz_game_milliseconds()-play_notice_cache.at<250u)
                    xz_play_notice_draw(pixels,stride,play_notice_cache.theme,play_notice_cache.text,&covered->play_notice);
                if(badge_frame_cache.dv){
                    struct xz_canvas c={pixels,stride,800,480,badge_frame_cache.theme};
                    xz_deck_view_button_draw(c,&xz_deck_view_classic,badge_frame_cache.dv_view,badge_frame_cache.dv_ready,badge_frame_cache.dv_pair,
                        badge_frame_cache.dv_open,badge_frame_cache.dv_focus);
                    if(badge_frame_cache.dv_open)overlay_mark_picker();
                    if(badge_frame_cache.dv_open)xz_deck_view_picker_draw(c,&xz_deck_view_classic,badge_frame_cache.dv_view,
                        badge_frame_cache.dv_ready,badge_frame_cache.dv_tile);
                }
                if(__atomic_load_n(&xz_mods_ram_debug_v1.enabled,__ATOMIC_ACQUIRE))
                    xz_ui_render_ram_debug(pixels,stride,badge_frame_cache.theme,badge_frame_cache.ram_debug&&!badge_frame_cache.metrics_enabled,badge_frame_cache.ram_valid,badge_frame_cache.ram_free_mib);
                {   /* The REC mark from the cached reading: no seam read while the UI lock is busy. */
                    struct xz_rec_view v=xz_rec_view_at(&badge_frame_cache.rec,xz_game_milliseconds());
                    xz_rec_band_draw(pixels,stride,badge_frame_cache.theme,badge_frame_cache.vj,&v,&covered->rec_band);
                }
                drawn=1;
            }
            if(__atomic_load_n(&xz_mods_key_feedback_proof_v1.enabled,__ATOMIC_ACQUIRE)&&
               xz_key_frame_cache_draw(&key_frame_cache,pixels,stride)){
                drawn=1;overlay_mark_keys(pixels,stride,key_frame_cache.theme);
            }
            if(classic_mixer_present(pixels,stride,(size_t)stride*height,badge_frame_cache.valid,
                                     badge_frame_cache.theme,key_frame_cache.valid?key_frame_cache.deck:NULL,
                                     &mixer_layout,&mixer_pair)){
                drawn=1;overlay_mark_mixer(mixer_layout,mixer_pair);
            }
            if(drawn){__atomic_add_fetch(&xz_mods_key_present_proof_v1.cached,1,__ATOMIC_RELAXED);return 1;}
        }
        return 0;
    }
    model.ram_original_bytes=ram_usage.original_pending+ram_usage.original_held;
    model.ram_asset_bytes=ram_usage.assets_pending+ram_usage.assets_held;
    /* Between shell frames there is nothing to refresh or draw; the receiver keeps the last frame. */
    int shell_path=xz_shell_runtime_frame&&shell_owns_locked();
    if(full_only&&(!shell_path||play_key.open||touch.visible||takeover_on_screen())){pthread_mutex_unlock(&ui_mutex);return 0;}
    /* Commit a snapshot handed off by owner_tick right here at FIFO 26 (~20 us, zero provider calls). */
    if(__atomic_load_n(&owner_handoff,__ATOMIC_ACQUIRE)==OWNER_READY_COMMIT){
        uint32_t c0=ui_lock_mono_us();
        int committed=0;
        if(shell_path){
            ui_refresh_commit_locked(&owner_snap,&owner_post);
            uint32_t cnow=xz_game_milliseconds();
            shell_ui_refreshed_ms=cnow?cnow:1;
            committed=1;
        }
        __atomic_store_n(&shell_ui_refresh_pending,0,__ATOMIC_RELEASE);
        ui_lock_proof_note(1,c0,ui_lock_mono_us(),committed);
        __atomic_store_n(&owner_handoff,committed?OWNER_READY_FLUSH:OWNER_IDLE,__ATOMIC_RELEASE);
    }
    if(!play_key_source_valid_locked()){
        int was_open=play_key.open;
        play_key.open=0;play_key_dirty=1;__atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);
        if(was_open)xz_native_skin_request_repaint();
    }
    if(shell_path){classic_keys.shown=classic_keys.painted=0;__atomic_store_n(&classic_key_visible,0,__ATOMIC_RELEASE);}
    if(shell_path&&!play_key.open&&!play_key_dirty&&xz_shell_runtime_idle&&xz_shell_runtime_idle()){pthread_mutex_unlock(&ui_mutex);return 0;}
    /* MODERN requests the broad model on the native event owner, then renders its
       copied input. Missing/stalled owners retain the previous 200 ms refresh bound. */
    {
        uint32_t now=xz_game_milliseconds(),age=now-shell_ui_refreshed_ms;
        uint32_t owner=__atomic_load_n(&shell_ui_owner_ms,__ATOMIC_ACQUIRE);
        int owner_stale=!__atomic_load_n(&shell_ui_owner_seen,__ATOMIC_ACQUIRE)||now-owner>=200u;
        int fallback_due=age>=100u&&!(xz_shell_runtime_will_refresh&&xz_shell_runtime_will_refresh());
        int classic_idle=!shell_path&&!touch.visible&&!play_key.open&&!arcade_present&&!xz_rhythm_lab_present()&&!xz_wave_rider_present();
        int classic_due=!shell_path&&(!classic_idle||age>=50u);
        if(classic_due||!shell_ui_refreshed_ms||age>=200u||(shell_path&&owner_stale&&fallback_due)){
            refresh_timed(2,shell_path);shell_ui_refreshed_ms=now?now:1;
            __atomic_store_n(&shell_ui_refresh_pending,0,__ATOMIC_RELEASE);
        }else if(shell_path&&age>=75u)__atomic_store_n(&shell_ui_refresh_pending,1,__ATOMIC_RELEASE);
    }
    if (connection && connection->version == 1 && connection->size == sizeof(*connection)) {
        memcpy(device_ip, connection->ipv4, sizeof(device_ip)); device_ip[15] = 0;
        model.connection.ready = 1;
        model.connection.enabled = connection->listening != 0;
        model.connection.connected = link_hold_step(&link_hold,connection->listening&&connection->connected,link_clock());
        __atomic_store_n(&network_enabled, model.connection.enabled, __ATOMIC_RELEASE);
        __atomic_store_n(&network_connected, model.connection.connected, __ATOMIC_RELEASE);
        model.connection.discoverable = connection->discovery != 0;
        model.connection.device_ip = device_ip;
        model.connection.port = XZ_PORT_RECEIVER;
        model.connection.protocol = "VJFS / VJVP / VJTE + VJXZ";
        model.connection.stats_valid = connection->stats_valid != 0;
        model.connection.frame_hz = connection->frame_hz_milli / 1000.0f;
        model.connection.status = "CONNECTION SERVICE CONFIGURED BY THE MOD LOADER";
    }
    /* The link coming or going moves the screen between the takeover and MODERN or CLASSIC: stock repaints the
       whole frame it gets back (the shell's own hand-back does the same in set_owns). */
    {
        static int shown_before;int shown=takeover_on_screen();
        if(shown!=shown_before){shown_before=shown;xz_native_skin_request_repaint();}
    }
    if(shell_path){
        /* The shell renders under its own mutex only: pads, keys, the encoder and touch never wait
           on ui_mutex for a frame. 0 = it gave the screen up during this call; draw the usual way. */
        struct xz_shell_runtime_frame_input in;shell_frame_input_locked(&in);
        shell_input_cache=in;shell_input_cached=1;
        struct xz_play_key key_frame=play_key;struct xz_play_key_view key_view;
        if(key_frame.open)play_key_view_locked(&key_view);play_key_dirty=0;
        pthread_mutex_unlock(&ui_mutex);
        int drawn=xz_shell_runtime_frame(pixels,stride,&in);
        if(drawn){
            __atomic_store_n(&shell_returning,0,__ATOMIC_RELEASE);
            int valid=play_key_binding_valid(&key_frame);
            if(drawn>0&&key_frame.open){
                if(valid)xz_play_key_render(&key_frame,&key_view,pixels,stride);
                if(!pthread_mutex_trylock(&ui_mutex)){
                    if(valid&&play_key_binding_valid(&play_key))xz_play_key_published(&play_key,&key_frame);
                    else if(play_key.instance==key_frame.instance&&play_key.revision==key_frame.revision){
                        int was_open=play_key.open;
                        play_key.open=0;play_key_dirty=1;__atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);
                        if(was_open)xz_native_skin_request_repaint();
                    }
                    pthread_mutex_unlock(&ui_mutex);
                }
            }
            return drawn>0;
        }
        if(full_only)return 0;
        if(pthread_mutex_trylock(&ui_mutex)!=0)return 0;
        if(shell_key_setup_active&&(!xz_shell_runtime_owns||!xz_shell_runtime_owns()))shell_key_setup_active=0;
    }
    int result,shell=0,classic=0,was_returning=__atomic_load_n(&shell_returning,__ATOMIC_ACQUIRE);
    if(touch.visible||!shell_eligible_locked()){
        if(was_returning)__atomic_store_n(&shell_returning,0,__ATOMIC_RELEASE);
        was_returning=0;
    }
    key_frame_cache.enabled=0;
    badge_frame_cache.valid=0;
    game_frame.count=0;
    struct xz_shell_runtime_frame_input shell_input;
    int shell_may_draw=0;
    if(xz_shell_runtime_frame&&(shell_active_locked()||!xz_shell_runtime_owns||xz_shell_runtime_owns())){
        shell_frame_input_locked(&shell_input);
        shell_may_draw=shell_input.eligible;
        /* Tell the shell it lost the screen to MODS, CLASSIC or a game once, so it stops claiming it
           without hitting shell_runtime's mutex on every subsequent Classic Flip(). */
        if(!shell_input.eligible&&(!xz_shell_runtime_owns||xz_shell_runtime_owns()))
            xz_shell_runtime_frame(pixels,stride,&shell_input);
    }
    if(xz_rhythm_lab_present())result=xz_rhythm_lab_draw(pixels,(size_t)stride*height,stride,xz_game_milliseconds(),&game_frame);
    else if(xz_wave_rider_present())result=xz_wave_rider_draw(pixels,(size_t)stride*height,stride,xz_game_milliseconds(),&game_frame);
    else if(arcade_present){
        arcade_tick();
        if(arcade_present)result=xz_arcade_render_targets(&arcade,pixels,(size_t)stride*height,stride,&game_frame);
        else if(xz_shell_runtime_frame&&(shell_frame_input_locked(&shell_input),(shell=xz_shell_runtime_frame(pixels,stride,&shell_input))!=0)){
            __atomic_store_n(&shell_returning,0,__ATOMIC_RELEASE);result=shell>0;
        }else{
            int ret=__atomic_exchange_n(&shell_returning,0,__ATOMIC_ACQ_REL);
            if(ret&&!takeover_on_screen())result=0;
            else{badge(pixels,stride);result=1;}
        }
        xz_arcade_proof_v1.frames++;
        xz_arcade_proof_v1.phase=arcade.phase;xz_arcade_proof_v1.mode=arcade.mode;
        xz_arcade_proof_v1.live=arcade.live;xz_arcade_proof_v1.deck=arcade.clock_deck;
        xz_arcade_proof_v1.bpm=arcade.bpm;xz_arcade_proof_v1.x=arcade.x;xz_arcade_proof_v1.y=arcade.y;
    }
    else if (touch.visible) { model.clock_ms = xz_game_milliseconds(); model.recorder = xz_recorder_reading(model.clock_ms); counter_errors_locked(); result = xz_ui_render(&ui, &model, pixels, (size_t)stride * height, stride); }
    else if (shell_may_draw&&xz_shell_runtime_frame&&(shell=xz_shell_runtime_frame(pixels,stride,&shell_input))!=0) { __atomic_store_n(&shell_returning,0,__ATOMIC_RELEASE); result = shell>0; }
    else {
        if(shell_key_setup_active&&(!xz_shell_runtime_owns||!xz_shell_runtime_owns()))shell_key_setup_active=0;
        __atomic_store_n(&shell_returning,0,__ATOMIC_RELEASE);
        if(was_returning&&!takeover_on_screen()){
            result=0;
        }else{
            xz_key_frame_cache_store(&key_frame_cache,model.theme,model.key_feedback,takeover_on_screen(),key_strip);
            badge_frame_cache.valid=!takeover_on_screen()&&!xz_read_memory(0x3c6fc7c,&badge_frame_cache.scene,4);
            badge_frame_cache.ram_debug=model.ram_debug;badge_frame_cache.ram_valid=model.ram_debug_valid;
            badge_frame_cache.ram_free_mib=model.ram_free_mib;
            badge_frame_cache.metrics_enabled=model.metrics_enabled;badge_frame_cache.metrics=model.metrics;
            badge_frame_cache.theme=model.theme;badge_frame_cache.layout=xz_classic_stems_lamp(model.stems_overlay,xz_deck_layout_get()!=XZ_LAYOUT_TWO);
            badge_frame_cache.takeover=takeover_on_screen();
            badge_frame_cache.vj=model.connection.enabled&&model.connection.connected&&xz_native_play_visible();
            badge_frame_cache.shortcut=shortcut_visible();
            badge_frame_cache.selected=model.wave_mode==2?3:model.wave_mode==1?2:shortcut_stock_rgb();
            for(int i=0;i<3;i++)badge_frame_cache.colors[i]=xz_ui_model_stem_color(&model,i);
            badge(pixels,stride);result=1;
            classic=model.ui_interface==XZ_UI_INTERFACE_CLASSIC&&!takeover_on_screen();
            {
                int mixer_layout=XZ_LAYOUT_TWO;unsigned mixer_pair=0;
                if(classic_mixer_present(pixels,stride,(size_t)stride*height,classic,model.theme,key_strip,&mixer_layout,&mixer_pair)){
                    overlay_mark_mixer(mixer_layout,mixer_pair);
                    if(mixer_layout!=XZ_LAYOUT_TWO){
                        classic_keys.shown=classic_keys.painted=0;
                        __atomic_store_n(&classic_key_visible,0,__ATOMIC_RELEASE);
                    }
                }
            }
        }
    }
    if(!classic&&xz_classic_mixer_runtime_hide)xz_classic_mixer_runtime_hide();
    if(result&&!touch.visible&&game_locked()==GAME_NONE&&!takeover_on_screen()){
        if(!play_key_source_valid_locked()){
            int was_open=play_key.open;
            play_key.open=0;__atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);
            if(was_open)xz_native_skin_request_repaint();
        }
        struct xz_play_key_view view;play_key_view_locked(&view);
        if(play_key.open)overlay_mark(XZ_PLAY_KEY_X,XZ_PLAY_KEY_Y,XZ_PLAY_KEY_W,XZ_PLAY_KEY_H);
        xz_play_key_render(&play_key,&view,pixels,stride);
        xz_play_key_published(&play_key,&play_key);
    }
    if(game_locked()!=GAME_NONE&&result){
        xz_game_nav_frame(&game_nav,&game_frame);
        xz_game_nav_draw(&game_nav,pixels,stride,(int)width,(int)height);
    }
    pthread_mutex_unlock(&ui_mutex);
    return result;
}

/* The receiver supplies the stock backbuffer before any overlay/suppressed flip.
   A presenter frame can start from video pixels, so its native warning region
   must come from this capture, never from a previously composited mod frame. */
static pthread_mutex_t stock_counter_mutex=XZ_MUTEX_INITIALIZER;
static uint16_t stock_counter_pixels[2][XZ_STOCK_COUNTER_W*XZ_STOCK_COUNTER_H];
static uint32_t stock_counter_cached_ids[2];
static unsigned stock_counter_valid;
__attribute__((visibility("default"))) unsigned xz_mods_stock_counter_mask_v1(void){
    if(xz_mods_is_off()||!__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE))return 0;
    return stock_counter_mask(NULL);
}
__attribute__((visibility("default"))) void xz_mods_native_frame_v1(const uint16_t *pixels,uint32_t width,uint32_t height,uint32_t stride){
    if(!pixels||width!=800||height!=480||stride<800||stride>16384)return;
    uint32_t ids[2]={0};unsigned mask=stock_counter_mask(ids);
    pthread_mutex_lock(&stock_counter_mutex);
    stock_counter_valid=mask;
    for(unsigned d=0;d<2;d++)if(mask&(1u<<d)){
        for(unsigned y=0;y<XZ_STOCK_COUNTER_H;y++)memcpy(stock_counter_pixels[d]+y*400,
            pixels+(y+XZ_STOCK_COUNTER_Y)*(size_t)stride+d*400,400*sizeof *pixels);
        stock_counter_cached_ids[d]=ids[d];
    }
    pthread_mutex_unlock(&stock_counter_mutex);
}
/* Publishes this frame's marks once it drew; a frame that drew nothing leaves the last ones standing. */
static void overlay_commit(void){overlay_before=overlay_last;overlay_last=overlay_now;}
static int render_mods_frame(uint16_t *pixels,uint32_t width,uint32_t height,uint32_t stride,const struct xz_vj_connection_v1 *connection){
    overlay_now.extent=overlay_now.count=0;overlay_now.owned=0;
    int drawn=render_mods_frame_mode(pixels,width,height,stride,connection,0);
    if(drawn)overlay_commit();
    return drawn;
}
__attribute__((visibility("default"))) int xz_mods_overlay_rects_v1(struct xz_mods_rect *out,int capacity){
    if(!out||!overlay_last.extent||!overlay_before.extent)return -1;
    int n=0;
    const struct overlay_marks *const frames[2]={&overlay_last,&overlay_before};
    for(int f=0;f<2;f++)for(int i=0;i<frames[f]->count;i++){
        const struct xz_mods_rect r=frames[f]->rect[i];int held=0;
        for(int k=0;k<n&&!held;k++)held=out[k].x1<=r.x1&&out[k].y1<=r.y1&&out[k].x2>=r.x2&&out[k].y2>=r.y2;
        if(held)continue;
        if(n>=capacity)return -1;
        out[n++]=r;
    }
    return n;
}
/* Of the rectangles above, those the last frame painted whole and will paint whole again (mods_bridge.h): a stock
   flip that lies inside one shows nothing of stock's. Same thread as the render, like the rectangles. */
__attribute__((visibility("default"))) int xz_mods_overlay_owned_v1(struct xz_mods_rect *out,int capacity){
    if(!out||capacity<=0||!overlay_last.extent||!overlay_before.extent)return 0;
    int n=0;
    for(int i=0;i<overlay_last.count&&n<capacity;i++)if(overlay_last.owned>>i&1u)out[n++]=overlay_last.rect[i];
    return n;
}
/* Stem rows, four lanes or a DECK 3/4 half replace part of the stock waveform surface (native_wave_runtime.c). */
__attribute__((visibility("default"))) int xz_mods_overlay_wave_v1(struct xz_mods_rect *out){
    if(!out||!xz_ui_runtime_native_wave_visible()||xz_mods_is_off())return 0;
    if(inline_enabled()==XZ_STEM_LAYOUT_HIDDEN&&xz_deck_layout_get()==XZ_LAYOUT_TWO&&
       !(xz_classic_mixer_runtime_pair&&xz_classic_mixer_runtime_pair()))return 0;
    *out=(struct xz_mods_rect){131,18,131+536-1,18+268-1};
    return 1;
}
__attribute__((visibility("default"))) int xz_mods_pipeline_eligible_v1(void){
 /* A shell-owned MODERN frame makes stock_dialog_up false by contract; avoid its native poll on the consumer. */
 return __atomic_load_n(&started,__ATOMIC_ACQUIRE)&&!xz_mods_is_off()&&xz_shell_pipeline_allowed&&!__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE)&&!__atomic_load_n(&visible,__ATOMIC_ACQUIRE)&&!takeover_on_screen()&&!__atomic_load_n(&play_key_visible,__ATOMIC_ACQUIRE)&&!__atomic_load_n(&classic_key_visible,__ATOMIC_ACQUIRE)&&xz_shell_pipeline_allowed();
}
__attribute__((visibility("default"))) int xz_mods_pipeline_epoch_v1(uint32_t epoch,int active,int lost){return xz_shell_pipeline_epoch?xz_shell_pipeline_epoch(epoch,active,lost):0;}
__attribute__((visibility("default"))) int xz_mods_pipeline_prepare_v1(uint16_t *pixels,uint32_t width,uint32_t height,uint32_t stride,const struct xz_vj_connection_v1 *connection,const struct xz_pipeline_request_v1 *request){
 if(!pixels||width!=800||height!=480||stride<800||stride>16384||!request||request->version!=1||request->size!=sizeof *request||!request->token||!xz_shell_pipeline_begin||!xz_shell_pipeline_end||!xz_mods_pipeline_eligible_v1())return 0;
 xz_shell_pipeline_begin(request->token,request->epoch,request->target_wall_us);
 int drawn=render_mods_frame_mode(pixels,width,height,stride,connection,1),staged=xz_shell_pipeline_end();
 return drawn&&staged&&xz_mods_pipeline_eligible_v1();
}
__attribute__((visibility("default"))) int xz_mods_pipeline_accept_v1(uint32_t token,uint32_t epoch,uint64_t mono){return xz_shell_pipeline_accept&&xz_mods_pipeline_eligible_v1()&&xz_shell_pipeline_accept(token,epoch,mono);}
/* The stock error pixels put back over a CLASSIC frame, per presenting thread (xz_draw_slots.h). */
struct counter_saved { uint16_t pixels[2][XZ_STOCK_COUNTER_W*XZ_STOCK_COUNTER_H]; };
XZ_DRAW_SLOT_POOL(struct counter_saved,counter_saved)
__attribute__((visibility("default"))) int xz_mods_render_v1(uint16_t *pixels,uint32_t width,
        uint32_t height,uint32_t stride,const struct xz_vj_connection_v1 *connection){
    if(!__atomic_load_n(&started,__ATOMIC_ACQUIRE))return 0;
    if(xz_mods_is_off()){
        if(pixels&&width==800&&height==480&&stride>=800&&stride<=16384&&
           __atomic_exchange_n(&mods_off_clear_bar,0,__ATOMIC_ACQ_REL)){
            for(unsigned y=0;y<XZ_TOP_BAR_H;y++)memset(pixels+(size_t)y*stride,0,800*sizeof *pixels);
        }
        return 0;
    }
    if(!pixels||width!=800||height!=480||stride<800||stride>16384)return 0;
    int classic=__atomic_load_n(&stock_counter_classic,__ATOMIC_ACQUIRE);
    static _Thread_local unsigned previous_mask;
    if(!classic&&!__atomic_load_n(&visible,__ATOMIC_ACQUIRE)){
        if(previous_mask){
            pthread_mutex_lock(&stock_counter_mutex);stock_counter_valid=0;pthread_mutex_unlock(&stock_counter_mutex);
            previous_mask=0;
        }
        return render_mods_frame(pixels,width,height,stride,connection);
    }
    uint32_t ids[2]={0};unsigned mask=stock_counter_mask(ids);
    if(mask&&!pthread_mutex_trylock(&ui_mutex)){
        classic=model.ui_interface==XZ_UI_INTERFACE_CLASSIC;
        __atomic_store_n(&stock_counter_classic,classic,__ATOMIC_RELEASE);
        pthread_mutex_unlock(&ui_mutex);
    }
    if(!mask&&previous_mask){
        pthread_mutex_lock(&stock_counter_mutex);stock_counter_valid=0;pthread_mutex_unlock(&stock_counter_mutex);
    }
    previous_mask=mask;
    if(!mask||!classic)return render_mods_frame(pixels,width,height,stride,connection);
    struct counter_saved *own=counter_saved();
    if(!own)return 0; /* nowhere to keep the player's error pixels: leave the frame to it */
    uint16_t (*saved)[XZ_STOCK_COUNTER_W*XZ_STOCK_COUNTER_H]=own->pixels;
    pthread_mutex_lock(&stock_counter_mutex);
    for(unsigned d=0;d<2;d++)if(mask&(1u<<d)){
        if((stock_counter_valid&(1u<<d))&&stock_counter_cached_ids[d]==ids[d])memcpy(saved[d],stock_counter_pixels[d],sizeof saved[d]);
        else for(unsigned y=0;y<XZ_STOCK_COUNTER_H;y++)memcpy(saved[d]+y*400,
            pixels+(y+XZ_STOCK_COUNTER_Y)*(size_t)stride+d*400,400*sizeof *pixels);
    }
    pthread_mutex_unlock(&stock_counter_mutex);
    overlay_now.extent=overlay_now.count=0;overlay_now.owned=0;
    int drawn=render_mods_frame_mode(pixels,width,height,stride,connection,0);
    /* Even an idle/busy renderer must publish freshly captured native error pixels. */
    for(unsigned d=0;d<2;d++)if(mask&(1u<<d))for(unsigned y=0;y<XZ_STOCK_COUNTER_H;y++)
        memcpy(pixels+(y+XZ_STOCK_COUNTER_Y)*(size_t)stride+d*400,saved[d]+y*400,400*sizeof *pixels);
    if(stock_dialog_up())return 0;
    if(!drawn){overlay_now.extent=1;overlay_now.count=0;}
    /* A deck's counter error is stock's own picture, put back over whatever the frame painted there: no rectangle
       of this frame is the mods' alone. */
    overlay_now.owned=0;
    if(overlay_now.extent)for(unsigned d=0;d<2;d++)if(mask&(1u<<d))
        overlay_mark((int)(d*XZ_STOCK_COUNTER_W),XZ_STOCK_COUNTER_Y,XZ_STOCK_COUNTER_W,XZ_STOCK_COUNTER_H);
    overlay_commit();
    return drawn?drawn:1;
}

int xz_ui_runtime_start(int audio_ready, int key_ready, int stems_enabled) {
    /* Which computer made this loader, for ABOUT and REPORT AN ISSUE. Read once; older loaders have none. */
    if (xz_support_identity_load) xz_support_identity_load(getenv("XZ_MODS_USB"));
    static const unsigned char guard[8] = {0xf0,0x45,0x2d,0xe9,0x02,0x70,0xa0,0xe1};
    static const unsigned char link_guard[8] = {0x70,0x40,0x2d,0xe9,0x00,0x50,0xa0,0xe1};
    static const unsigned char rekordbox_guard[8] = {0x38,0x40,0x2d,0xe9,0x00,0x50,0xa0,0xe1};
    if (started) return 0;
    /* Here, not on the real-time drawing threads: the presenter and the stock interface thread both draw badges. */
    badge_covered_prepare(2);inline_cache_prepare(1);counter_saved_prepare(1);
    memset(&play_key,0,sizeof play_key);classic_keys.shown=classic_keys.painted=0;play_key_dirty=play_key_back_contact=play_key_raw_down=0;
    __atomic_store_n(&play_key_visible,0,__ATOMIC_RELEASE);__atomic_store_n(&classic_key_visible,0,__ATOMIC_RELEASE);
    __atomic_store_n(&shell_returning,0,__ATOMIC_RELEASE);
    settings_usb[0] = 0; settings_pending = settings_created = 0; settings_flash_at = 0;
    memset(&settings_profile,0,sizeof(settings_profile)); settings_slot=-1;
    __atomic_store_n(&profile_slot,~0u,__ATOMIC_RELAXED);
    receiver_vj_content = (int (*)(void))dlsym(RTLD_DEFAULT, "xz_receiver_vj_content_v1");
    forward_touch = (void (*)(int,int,int))dlsym(RTLD_DEFAULT, "xz_vj_touch_v1");
    if (!forward_touch) { xz_log("UI unavailable: receiver does not expose the optional display bridge"); return -1; }
    if(xz_classic_mixer_runtime_start&&xz_classic_mixer_runtime_start())
        xz_log("Classic four-channel readouts: snapshot allocation failed");
    audio_available = audio_ready;
    key_available = key_ready;
    if(xz_key_browser_start())xz_log("Key browser index worker unavailable");
    if(xz_key_traffic_start())xz_log("Effective-key traffic-light adapter unavailable: firmware guard rejected");
    memset(&model, 0, sizeof(model));
    shell_unavailable = 0;
    settings_owner_valid=settings_target_empty=0;
    model.jump=xz_jump_defaults();
    memset(&jump_state,0,sizeof(jump_state));
    model.pad_feedback = 1;
    model.shift_pages=model.shift_keysync=1;
    model.stems_overlay = 1;model.modern_stems = XZ_MODERN_STEMS_PADS;
    model.wave_mode = XZ_WAVE_THREE_BAND;
    model.fb_takeover = 0;
    model.takeover_assign = XZ_TAKEOVER_LINK;
    __atomic_store_n(&mods_off, 0, __ATOMIC_RELEASE);
    model.rekordbox_assign[0] = XZ_REKORDBOX_INTERFACE; model.rekordbox_assign[1] = XZ_REKORDBOX_STOCK;
    memset(&rekordbox_latch, 0, sizeof(rekordbox_latch));
    __atomic_store_n(&fb_takeover_active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&network_enabled, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&network_connected, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&owner_handoff, OWNER_IDLE, __ATOMIC_RELEASE);
    ui_next_present_us = (uint64_t(*)(void))dlsym(RTLD_DEFAULT, "xz_receiver_next_present_us_v1");
    memset(&link_hold, 0, sizeof(link_hold));
    requested_stems = !!stems_enabled;
    model.settings_status = xz_settings_internal_save ? "SETTINGS SAVE ON THIS XZ" : "SETTINGS NOT SAVED: START FROM USB";
    { struct xz_settings defaults; xz_settings_default(&defaults); browse_settings(&defaults);
      model.ui_interface = defaults.ui_interface; model.classic_theme = defaults.classic_theme; model.modern_theme = defaults.modern_theme;
      model.theme = xz_settings_look(model.ui_interface, model.classic_theme); interface_publish_locked(); }
    memset(key_sync, 0, sizeof(key_sync));
    __atomic_store_n(&key_sync_led_mask,0,__ATOMIC_RELEASE);
    master_tempo_down=master_tempo_owned=0;
    model.enabled = xz_runtime_cue_flags();
    if (audio_ready && stems_enabled) model.enabled |= XZ_UI_STEM;
    tracklist_apply_locked(XZ_RECORDING_TRACKLIST_DEFAULT);
    live_stems_default_locked();
    int restored = 0;
    if (xz_settings_internal_load) {
        struct xz_settings remembered, merged = settings_snapshot(); unsigned present = 0;
        if (xz_settings_internal_load(&remembered, &present) == XZ_INTERNAL_SETTINGS_OK &&
            !xz_settings_overlay(&merged, &remembered, present)) {
            profile_apply_locked(&merged,"boot-xz"); restored = 1;
            model.settings_status = "SETTINGS RESTORED ON THIS XZ";
        }
    }
    const char *usb = getenv("XZ_MODS_SETTINGS_USB");
    if(!usb||!usb[0])usb=getenv("XZ_MODS_USB");
    if(usb&&usb[0])settings_restore_usb_locked(usb,restored);
    if(xz_net_runtime_set_dhcp)xz_net_runtime_set_dhcp(saved_network_dhcp);
    if(xz_djlink_runtime_set_enabled)xz_djlink_runtime_set_enabled(model.pro_dj_link_decks);
    if(xz_link_runtime_set_enabled)xz_link_runtime_set_enabled(model.ableton_link);
    live_stems_apply_locked(!!(model.enabled & XZ_UI_LIVE_STEMS)); /* the default or what a restore applied */
    settings_readonly = !xz_mods_may_write();
    if (settings_readonly) model.settings_status = "CHANGES LAST UNTIL REBOOT";
    performance_publish_locked();wave_configure();
    if(audio_ready)stems_set_enabled(requested_stems);
    for(size_t i=0;i<sizeof pads.count/sizeof pads.count[0];i++)pads.count[i]=3;
    for(size_t i=0;i<sizeof model.deck/sizeof model.deck[0];i++) {
        model.deck[i].groove_active = model.deck[i].sample_active = -1;
        for(unsigned r=0;r<4;r++)model.deck[i].levels[r]=1;
        model.deck[i].stem_count=3;
        model.deck[i].sample_volume = 1;
        model.deck[i].track = i < 2 ? "NO TRACK CAPTURED" : "EXTERNAL USB AUDIO";
        model.deck[i].status = i < 2 ? "NATIVE ADAPTER EXPERIMENTAL" : "CONTROL IN DJ SOFTWARE";
    }
    pc_available_roles=0;
    xz_pc_stems_init(&pc_stems,xz_pc_stems_native_sink());
    pc_observing=xz_pc_stems_native_observe()==0;
    static const uint8_t midi_guard[8]={0x22,0x30,0xd0,0xe5,0xf0,0x47,0x2d,0xe9};
    if(xz_hook_arm(0x27a3f4,midi_guard,(void*)pc_midi_hook,(void**)&stock_pc_midi)){
        pc_observing=0;xz_log("PC STEMS: MIDI feedback hook unavailable");
    }
    xz_ui_init(&ui);
    xz_ui_init(&inline_ui);
    xz_native_touch_init(&touch, &ui, &model, apply, NULL);
    refresh();
    if (xz_hook_arm(0x2628b4, guard, (void *)touch_hook, (void **)&stock_touch) != 0) return -1;
    if(key_ready) {
        static const unsigned char mt_guard[8]={0x38,0x40,0x2d,0xe9,0x00,0x40,0xa0,0xe1};
        static const unsigned char mt_on_guard[8]={0x70,0x40,0x2d,0xe9,0x01,0x50,0xa0,0xe1};
        unsigned char actual[8];
        if(!xz_read_memory(0x289790,actual,sizeof(actual))&&!memcmp(actual,mt_on_guard,sizeof(actual))&&
           !xz_hook_arm(0x28bac4,mt_guard,(void*)master_tempo_key_hook,(void**)&stock_master_tempo_key))
            native_master_tempo_on=(int(*)(void*,int))(uintptr_t)0x289790;
        else xz_log("Master Tempo Key Sync reset unavailable: firmware guard rejected");
    }
    static const unsigned char back_guard[8]={0xf0,0x4f,0x2d,0xe9,0x01,0x40,0xa0,0xe1};
    if(xz_hook_arm(0x2eae50,back_guard,(void *)menu_back_key_hook,(void **)&stock_global_key))
        xz_log("Physical MODS Back hook unavailable");
    if (xz_hook_arm(0xdf994, link_guard, (void *)uikey_link_hook, (void **)&stock_uikey_link) != 0)
        xz_log("Source key LINK hook unavailable");
    if (xz_hook_arm(0xe0a50, rekordbox_guard, (void *)uikey_rekordbox_hook, (void **)&stock_uikey_rekordbox) != 0)
        xz_log("Source key REKORDBOX hook unavailable");
    stock_uikey_usb_resolve();
    settings_running = 1;
    if (XZ_WORKER_CREATE(&settings_thread,settings_writer,NULL)) {
        settings_running = 0; model.settings_status = "SETTINGS SAVE UNAVAILABLE";
    } else settings_created=1;
    if(xz_dj_runtime_start&&!xz_dj_runtime_start(&ui_mutex,&dj_view))model.dj=&dj_view;
    else xz_log("DJ Profile reader unavailable; the MODS header shows no profile");
    static const unsigned char encoder_guard[8]={0x08,0x40,0x2d,0xe9,0x02,0x30,0x80,0xe2};
    model.jump_encoder=xz_hook_arm(0xe15b0,encoder_guard,(void*)encoder_rotate_hook,(void**)&stock_encoder_rotate)==0;
    if(!model.jump_encoder)xz_log("MODS encoder turn unavailable; touch controls remain available");
    static const unsigned char encoder_push_guard[8]={0x70,0x40,0x2d,0xe9,0x00,0x40,0xa0,0xe1};
    if(xz_hook_arm(0xdec08,encoder_push_guard,(void*)encoder_push_hook,(void**)&stock_encoder_push))
        xz_log("MODS encoder push unavailable; touch controls remain available");
    __atomic_store_n(&started, 1, __ATOMIC_RELEASE);
    pthread_mutex_lock(&ui_mutex);shell_follow_interface_locked();pthread_mutex_unlock(&ui_mutex);
    sdk_start();
    if(!xz_metrics_start||xz_metrics_start())xz_log("Metrics sampler unavailable; top-bar setup remains available");
    if(model.metrics_enabled&&xz_metrics_enable)xz_metrics_enable(1);
    classic_refresh_start();
    if (xz_native_inline_start(inline_enabled,render_inline,NULL)) xz_log("Native inline stems unavailable: window ABI guard failed");
    if (xz_native_led_start()) xz_log("Native pad LED feedback unavailable");
    pthread_mutex_lock(&ui_mutex);int initial_skin=native_skin_theme_locked();pthread_mutex_unlock(&ui_mutex);
    if (xz_native_skin_start(initial_skin)) xz_log("Native whole-interface theme adapter unavailable");
    xz_log("UI touch adapter installed; MODS badge opens the panel");
    /* Private RAM acceptance can open the menu without synthesizing a DJ key.
       Ordinary USB boot never sets this flag. */
    const char *arcade_trial=getenv("XZ_MODS_ARCADE_TRIAL");
    if(arcade_trial&&(!strcmp(arcade_trial,"1")||!strcmp(arcade_trial,"wave-rider")||!strcmp(arcade_trial,"rhythm-lab")||!strcmp(arcade_trial,"static-surfer"))){
        pthread_mutex_lock(&ui_mutex);
        struct xz_ui_action action={.kind=!strcmp(arcade_trial,"static-surfer")?XZ_UI_GLYPH_RUN_OPEN:!strcmp(arcade_trial,"rhythm-lab")?XZ_UI_RHYTHM_LAB_OPEN:!strcmp(arcade_trial,"wave-rider")?XZ_UI_WAVE_RIDER_OPEN:XZ_UI_ARCADE_OPEN};apply(NULL,&action,1);
        if(action.kind==XZ_UI_RHYTHM_LAB_OPEN||action.kind==XZ_UI_GLYPH_RUN_OPEN)xz_rhythm_lab_touch(0,0,0,xz_game_milliseconds());
        if(action.kind==XZ_UI_WAVE_RIDER_OPEN)xz_wave_rider_touch(0,0,0,xz_game_milliseconds());
        arcade_opening_touch=0;arcade.touch_down=0;
        pthread_mutex_unlock(&ui_mutex);
    }
    return 0;
}

void xz_ui_runtime_stop(void) {
    classic_refresh_stop();
    if(xz_shell_runtime_stop)xz_shell_runtime_stop();
    if(xz_metrics_stop)xz_metrics_stop();
    sdk_stop();
    xz_key_browser_stop();
    xz_native_skin_stop();
    xz_native_led_stop();
    __atomic_store_n(&started, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&shell_ui_owner_seen,0,__ATOMIC_RELEASE);
    __atomic_store_n(&shell_ui_refresh_pending,0,__ATOMIC_RELEASE);
    __atomic_store_n(&owner_handoff,OWNER_IDLE,__ATOMIC_RELEASE);
    aux_poll_ms=0;
    __atomic_store_n(&shell_returning, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&visible, 0, __ATOMIC_RELEASE);
    if(xz_classic_mixer_runtime_stop)xz_classic_mixer_runtime_stop();
    pthread_mutex_lock(&ui_mutex);
    selector_push_contact=SELECTOR_PUSH_NONE;
    arcade_present=0;arcade_contact_count=0;memset(arcade_contacts,0,sizeof arcade_contacts);arcade_input_publish_locked();memset(&arcade_input,0,sizeof(arcade_input));
    xz_wave_rider_close();arcade_input_publish_locked();
    xz_rhythm_lab_close();arcade_input_publish_locked();
    int join = settings_created; settings_created=0;
    settings_running = 0; xz_wake_set(&settings_changed);
    int dj = model.dj!=NULL; model.dj=NULL; ui.profile_open=0;
    pthread_mutex_unlock(&ui_mutex);
    if (join) pthread_join(settings_thread,NULL);
    if (dj && xz_dj_runtime_stop) xz_dj_runtime_stop();
}


/* Diary worker only. All text is reduced to fixed codes before leaving this lock. */
int xz_ui_diary_snapshot(struct xz_diary_view *out) {
    if(!xz_diary_notice_code||!xz_diary_error_code||!__atomic_load_n(&started,__ATOMIC_ACQUIRE)||pthread_mutex_trylock(&ui_mutex))return 0;
    out->settings=settings_snapshot();out->have_settings=1;
    out->notice=xz_diary_notice_code(ui.notice);
    out->usb_error=stock_window_code(model.stock_window);
    for(unsigned i=0;i<4;i++) {
        static const unsigned states[]={XZ_DIARY_UNKNOWN,XZ_DIARY_EMPTY,XZ_DIARY_LOADING,XZ_DIARY_READY,XZ_DIARY_ERROR,XZ_DIARY_REMOVED};
        unsigned state=(unsigned)model.deck[i].ram.state;
        out->ram_state[i]=state<sizeof states/sizeof states[0]?states[state]:XZ_DIARY_UNKNOWN;
        switch(model.deck[i].ram.reason){
        case XZ_RAM_OK:out->ram_reason[i]=XZ_DIARY_NONE;break;
        case XZ_RAM_BUDGET_FULL:case XZ_RAM_FREE_LOW:out->ram_reason[i]=XZ_DIARY_SPACE_LOW;break;
        case XZ_RAM_SOURCE_CHANGED:out->ram_reason[i]=XZ_DIARY_SOURCE_CHANGED;break;
        default:out->ram_reason[i]=XZ_DIARY_OBSERVED;break;
        }
        if(i<2)out->error[i]=xz_diary_error_code(model.counter_error[i].code);
    }
    pthread_mutex_unlock(&ui_mutex);return 1;
}
