/* SPDX-License-Identifier: MIT */
/* FLAGSHIP shell device glue. See shell_runtime.h for the contract and
   VJToolsLibrary docs/research/2026-10-18-xz-shell-abi.md for every address.

   Threads and locks. `mutex` serialises the shell, the model and its storage
   (setters, refresh, input, render), the action queue and the published
   library results. ui_runtime.c already holds its own UI mutex when it calls
   in, so the order is always UI mutex -> mutex. The worker and the native
   owner tick take only `mutex`, and never call native code while holding it. */
#define _GNU_SOURCE
#include "diary/runtime.h"
#include "writes.h"
#pragma weak xz_diary_notice
#pragma weak xz_diary_notice_code
#pragma weak xz_diary_error_code
#include "sync_observation.h"
#include "shell_runtime.h"
#include "encoder_push.h"
#include "ui/l10n.h"
#include "ui/notice_policy.h"
#include "shell_model.h"
#include "stock_dialog.h"
#include "ram/decks.h"
#include "live_stems.h"
#include "live_progress.h"
#pragma weak xz_ram_deck_status
#pragma weak xz_ram_deck_status_try
#pragma weak xz_live_stems_note
#pragma weak xz_live_stems_progress
#pragma weak xz_live_stems_server
#pragma weak xz_live_stems_sign
#pragma weak xz_stock_dialog_active
#pragma weak xz_stock_window_text
#include "sync_native.h"
#include "clock_compat.h"
#include "audio/runtime.h"
#include "audio/stem_wave.h"
#pragma weak xz_audio_live_stem_wave
#pragma weak xz_audio_live_stem_wave_snapshot
#pragma weak xz_audio_live_stem_wave_wanted
#include "xz_bench_control.h"
#pragma weak xz_bench_control_tick
int xz_stock_needle_search(int deck, float position) __attribute__((weak)); /* bench_keys.c */
/* runtime.c: stock's play/pause facade, guarded (also the bench's op 1); TRACK SEARCH plays a playing deck's new track. */
extern int xz_runtime_bench_transport(int,int,int32_t) __attribute__((weak));
extern int xz_runtime_deck_sync(int deck,int on) __attribute__((weak));
#include "shell_library.h"
#include "shell_artwork.h"
#pragma weak xz_shart_create
#pragma weak xz_shart_destroy
#pragma weak xz_shart_invalidate_slot
#pragma weak xz_shart_clear
#pragma weak xz_shart_query
#pragma weak xz_shart_revision
#pragma weak xz_shart_on_file
#pragma weak xz_shart_file
#include "jog_display_runtime.h"
#pragma weak xz_jog_display_runtime_set_artwork
#pragma weak xz_jog_display_runtime_set_mode
#pragma weak xz_jog_display_runtime_set_lights
extern int xz_mods_is_off(void) __attribute__((weak));
#include "usb_folders.h"
#include "usb_file_info.h"
#include "onelib/onelib.h"
#include "plus_rows.h"
#pragma weak xz_plus_seam_ready
#pragma weak xz_plus_rows_put
#pragma weak xz_plus_row_build
#pragma weak xz_plus_rows_clear_slot
#pragma weak xz_plus_counters
int xz_plus_seam_ready(void);
#include "shell_media.h"
#include "usb_release.h"
#include "usb_stock.h"
#include "dj_profile.h"
#pragma weak xz_usb_stock_port
#pragma weak xz_usb_stock_handover
#pragma weak xz_usb_release_stick_gone
#pragma weak xz_usb_release_eject
#pragma weak xz_usb_release_mounted
#pragma weak xz_usb_release_mount_notice
#pragma weak xz_dj_stick_read
#include "shell_analysis.h"
#include "shell_playlists.h"
#include "shell_utility_table.h"
#include "shell_mysettings.h"
#include "shell/shell_browse.h"
#include "shell/shell_info.h"
#include "shell/shell_settings.h"
#include "shell/shell_source.h"
#include "runtime.h"
#include "deck_select.h"
#include "settings.h"
#include "audio/native_reader.h"
#include "arcade/native_clock.h"
#include "key/native_browse.h"
#include "ui/layered_wave_source.h"
#include "ui/native_skin_runtime.h"
#include "ui/native_wave_runtime.h"
#include "ui/themes.h"
#include "ui/ui.h"
#include "ui/layout_cycle.h"
#include "ui/deck_view.h"
#include "recorder_poll.h"
#include "extra_timeline_projection.h"
#include <dirent.h>
#include <errno.h>
#include <dlfcn.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include "xz_thread.h"
#include "xz_mutex.h"
#include "xz_wake.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define K(f) XZ_SHELL_KNOWN(XZ_SHELL_F_##f)
#define TOTAL_WK 0x2247cacu          /* stTotalWk: deck load records at +0x1610 + deck*0x60 */
#define PLAY_LIFECYCLE 0x1b31f4cu    /* st_ui_playmode_wave_data + 0x7c (mods/ui/NATIVE_LAYOUT.md) */
#define MENU_VISIBLE 0x224e608u      /* uiBrowse + 0x14, read by getBrowseMenuDispOn */
#define WAVE_SCROLL_CAP 32768u       /* shell_model.c keeps this many; bin before the hand-over */
#define WAVE_OVERVIEW 1024u
#define PWV7_PER_SECOND 150u         /* rekordbox detail waveform rate (inferred, as layered_wave) */
/* Reader arena per open USB. It holds the reader (two page buffers, three page
   bitmaps, 64 lookup slots) and one playlist's or history session's entries
   (8 bytes each): lists are built from the track table the library holds
   (GitHub #8), not in the arena. A playlist that does not fit grows the arena
   (shell_library.c, up to 48 MiB). Two USBs cost 2 MiB of arena. */
#define LIBRARY_ARENA ((size_t)1u<<20)

struct xz_shell_proof {
 uint32_t version, size, sequence;
 uint32_t enabled, load_enabled, owns, handed_off, caution_yield, caution, screen, capabilities;
 /* The last whole second. */
 uint32_t second_frames, second_render_calls, second_stock_flips, second_skipped, second_busy, second_pump, second_ticks;
 uint32_t second_render_avg_us, second_render_max_us, second_refresh_avg_us, second_refresh_max_us;
 /* Since start. */
 uint32_t frames, render_calls, stock_flips, keys_swallowed, keys_passed, key_hand_offs, touches, encoder_events, actions;
 uint32_t hand_offs, resumes, back_hold_resumes, commands_run, commands_refused, commands_dropped, command_latency_max_ms;
 uint32_t last_command, last_command_result;
 uint32_t guards;                     /* bit per verified contract, enum guard */
 uint32_t model_guard_failures[4];    /* R3, R4, R5, R6 */
 uint32_t wave_loads, wave_failures, grid_loads, library_tracks[2], library_errors, list_builds, list_errors, list_build_ms;
 /* Added for the 60 Hz pipeline (the struct reports its own size). Last whole second: */
 uint32_t second_refreshes, second_gap_max_us, second_late, second_tick_busy, second_clock_reads, second_moving;
 /* Since start: */
 uint32_t model_holds, fx_guard_failures, caution_filtered, ui_requests, menu_passes;
 /* Holds of swallowed keys the runtime timed itself (hold_tick_locked). */
 uint32_t timed_holds;
};
__attribute__((visibility("default"),used)) struct xz_shell_proof xz_mods_shell_proof_v1={.version=1,.size=sizeof(struct xz_shell_proof)};
enum guard { G_TIME_MODE, G_QUANTIZE, G_MENU, G_LOAD, G_PLAY_FLAG, G_MENU_VISIBLE, G_CLOCK, G_SETTINGS, G_ON_AIR, G_ON_AIR_4CH };

static pthread_mutex_t mutex=XZ_MUTEX_INITIALIZER;
/* Wakes the shell worker (normal priority). The display thread (MODERN frame, FIFO 26) and the stock interface
   thread (owner tick, RR 24) signal it while they hold mutex: never a condition variable, see xz_wake.h. */
static struct xz_wake wake;
static pthread_t worker_thread;
static int worker_created, running, enabled, load_enabled, debug;
static int interface_modern=1; /* drawing eligibility; the control worker is interface-independent */
static unsigned guards;
static int owns_flag, dirty_flag;
static uint32_t last_drawn_ms, period_ms=100;
static uint32_t shown_extra_revision, shown_extra_control;
static uint32_t native_input_at[2],native_input_revision,shown_native_input;
static uint32_t native_contact_down[2];
static struct xz_shell shell;
static int key_setup_browser; /* mutex; temporary browser, never a saved interface change */
static struct xz_shell_model model;
static int startup_track_seen;
static struct xz_shell_model_storage *storage;
static int refreshed;
static struct xz_shrt_handoff handoff;
static struct xz_shrt_contacts contacts;
static struct xz_shrt_load_taps load_taps; /* mutex */
static struct xz_shrt_touch touch_state;
static struct xz_shrt_push push_state;
static struct xz_shrt_queue queue;
static struct xz_shell_runtime_frame_input last_input;
static uint32_t last_call_ms, last_refresh_ms, last_pump_ms;
static struct { uint32_t start, frames, calls, flips, skipped, busy, pump, ticks, tick_busy, render_max, refresh_max, refreshes, clock_reads, moving, following, lock_waits, ui_cached,
 jitter_us_max, jitter_frames;
 uint64_t render_us, refresh_us; struct xz_shrt_frames shown; } sec;
/* Playhead and motion per deck (model thread), the caution debounce, header-button requests for
   ui_runtime.c, the MENU key passed to stock, and the LOAD confirmation read a second later. */
static struct xz_shrt_position position[XZ_SHELL_NATIVE_DECKS];
static struct xz_shrt_jog jog_view[XZ_SHELL_DECKS]; /* the drawn position of a deck moved by hand (shell_runtime.h) */
static uint32_t xp_revision=1,xp_source_fence[2];
static void xp_apply_locked(void);
static void xp_invalidate_locked(void);
static void xp_cancel_pending(void);
static void xp_update_allowed_locked(void);
static int xp_touch_allowed_locked(void);
static void xp_reset_observed(unsigned d){xp_invalidate_locked();xp_source_fence[d]++;xz_shrt_position_reset(position+d);}
static int32_t pitch_rate[XZ_SHELL_NATIVE_DECKS]; /* ppm; the speed the sound last had, 0 unknown */
static void xp_reset_position(unsigned d){xp_reset_observed(d);memset(jog_view+d,0,sizeof *jog_view);} /* another source: no movement carries over */
static struct xz_shrt_motion motion[XZ_SHELL_NATIVE_DECKS];
static struct xz_shrt_caution caution_state;
/* The audio engine's position and speed per deck, read in this refresh (model thread). */
#define ENGINE_AGREE_MS 1500
static struct { int ok; uint32_t position_ms,at_ms; float speed;
 uint32_t position_frames,observed_mono_ms;uint64_t observed_mono_us,observation_span_us;unsigned manual,transport; } engine[XZ_SHELL_NATIVE_DECKS];
static uint32_t sync_logged[XZ_SHELL_NATIVE_DECKS];
static unsigned follow_bits; /* decks whose playhead follows the engine readings (jog hold, scratch) */
#define FRAME_LOCK_US 4000u
/* The receiver's next vblank in gettimeofday microseconds (xz_directfb_hook.c), found at start. */
static uint64_t (*next_present)(void);
/* About half a frame from the vblank to the beam reaching the lanes (middle rows of 525 lines). */
#define SCANOUT_MID_US 8000u
/* One panel frame (61.58 Hz), rounded up. Every frame between two refreshes must be able to forecast to its own
   scan-out: the last read's greatest age, the lock wait, the vblank and the scan-out, plus 2 ms of rounding. */
#define PANEL_FRAME_US 16300u
_Static_assert(XZ_SHRT_DISPLAY_STEP_MS*1000u>=XZ_SHRT_REFRESH_MS*1000u+FRAME_LOCK_US+PANEL_FRAME_US+SCANOUT_MID_US+2000u,
 "a frame between refreshes must not reach the display-step limit");
/* Per-frame playhead step against the ideal (render clock delta x tempo), for the SHELL line. */
static struct { int32_t last[XZ_SHELL_NATIVE_DECKS]; uint32_t last_clock; int valid; } step;
static const int zoom_pps[XZ_SHELL_ZOOM_MAX+1]={32,48,64,96,128,192,256}; /* shell_play.c lane pixels per second */
static uint32_t last_caution_logged;
static unsigned ui_requests;
static int deck_view_request=-1; /* XZ_SHELL_UI_DECK_VIEW, under the mutex */
static int menu_passed;
static int quick_return; /* a key passed to stock that leaves stock on PLAY (TAG TRACK) */
/* One slot per stock deck: a DJ loads both decks seconds apart after putting a stick in. */
static struct { int pending, tries, attempt, ts; uint32_t id, before, at, generation; uint8_t device_kind; } load_check[XZ_SHELL_NATIVE_DECKS];
/* A newly mounted USB: the stock player takes about 30 s (measured, 1 TB stick) before it accepts a LOAD for
   it, and drops earlier requests without a word. A LOAD to an empty deck in that time is repeated every
   LOAD_AGAIN_MS until the deck takes it or LOAD_STARTING_MS have passed since the mount. Only an empty deck:
   a loaded deck can refuse for its own reasons (LOAD LOCK), and must not load later by surprise. A new LOAD
   from the DJ for the same deck replaces the repeat. The command's value counts the repeats (0: the DJ's). */
#define LOAD_STARTING_MS 90000u
#define LOAD_AGAIN_MS 2500u
#define LOAD_STARTING_TRIES 34
static struct { int pending; uint32_t at; struct xz_shrt_command command; } load_again[XZ_SHELL_NATIVE_DECKS];
static uint32_t usb_mounted_ms[XZ_SHMEDIA_SLOTS];   /* when this slot's current mount was first seen; 0 = none */
/* One-line feedback for actions the shell could not carry out (LOAD refused, not loaded, off). It is
   published to the renderer once shell.h has the notice fields (XZ_SHELL_NOTICE_MS), and logged. */
static char notice_text[64];
/* A track only in Device Library Plus (shell_library.h): stock loads decks 1/2 only by an export.pdb id. The row is
   given to stock first (plus_rows.h); this notice stays for a row stock cannot be given (the database seam did not
   arm, or a path longer than stock takes). */
#define PLUS_ONLY_NOTICE "NOT IN DEVICE LIBRARY: LOAD ON DECK 3 OR 4"
/* A file of a stick listed by folder that decks 1/2 cannot be given (its path is longer than stock takes, or the
   database seam is not armed on this firmware): decks 3 and 4 load it by path. */
#define FOLDER_FILE_NOTICE "DECKS 1/2 CANNOT LOAD THIS FILE: TRY DECK 3 OR 4"
/* Stock works from one stick per port: decks 1/2 take no track from the other sticks on a hub. */
#define HUB_DECK12_NOTICE "HUB DRIVE NEEDS DECK 3 OR 4"
static int folder_reading(int slot);
static uint32_t notice_at;
static int notice_pending;     /* raised since the last frame: stamped with that frame's clock */
static int menu_inert;         /* a short MENU asked for stock's menu popup and was kept inert (SHELL_KEY note) */
static uint32_t ui_requests_at;/* when header requests were raised; untaken after 500 ms they report a notice */
static uint32_t load_actions; /* LOAD actions the shell input produced (queued or refused) */
/* REKORDBOX: the action ui_runtime.c decided for the press now in the key path (enum xz_rekordbox_action). */
static int rekordbox_action=XZ_REKORDBOX_STOCK;
/* SOURCE tiles that open in the CLASSIC browser: the stock key a select queued (0 LINK, 1 REKORDBOX, 2 USB 1,
   3 USB 2, -1 none; under mutex), and whether the input being delivered is an encoder push (the native key task,
   where it can run). */
static int stock_key_pending=-1;
static int push_input;
/* ui_runtime.c: the stock LINK (0), REKORDBOX (1), USB 1 (2) or USB 2 (3) key handler. run 0: 1 when it can be
   called; run 1: calls it as a press and returns 0, or -1 when it is not there. Weak: host fixtures have no
   ui_runtime.c. */
extern int xz_ui_runtime_stock_source_key(int which, int run) __attribute__((weak));
extern void xz_link_runtime_glance(struct xz_link_glance *) __attribute__((weak));
static struct xz_shell_ableton ableton_glance(void) {
 if(!xz_link_runtime_glance)return xz_shrt_ableton(NULL);
 struct xz_link_glance g;xz_link_runtime_glance(&g);
 return xz_shrt_ableton(&g);
}
/* runtime.c: SHORTCUT DECK SELECT (runtime.h). Weak: host fixtures have no runtime.c. */
#pragma weak xz_runtime_deck_select_toggle
#pragma weak xz_runtime_deck_select_target
#pragma weak xz_extra_decks_route
#pragma weak xz_extra_decks_set_quantize_grid
#pragma weak xz_extra_decks_set_auto_play
#pragma weak xz_extra_decks_set_load_lock
#pragma weak xz_extra_decks_load_locked
#pragma weak xz_extra_decks_snapshot
#pragma weak xz_extra_decks_epoch
extern int xz_sync_link_runtime_master_committed(int deck_index) __attribute__((weak));
#pragma weak xz_extra_decks_set_hot_cue_auto_load
#pragma weak xz_extra_decks_set_auto_cue_level
extern void xz_native_led_set_hot_cue_color(int on) __attribute__((weak));
extern void xz_native_led_set_slip_flashing(int on) __attribute__((weak));
extern void xz_audio_hint_position(int,int32_t) __attribute__((weak));
extern void xz_audio_hint_paused(int,int) __attribute__((weak));
#pragma weak xz_extra_decks_route_status
#pragma weak xz_extra_decks_rescan
#pragma weak xz_extra_decks_needs_native_sync
extern void xz_classic_load_track_search(int deck,uint8_t device_kind,uint32_t track_id,int allow,uint32_t now_ms) __attribute__((weak));
static struct { uint32_t second, lines, dropped; } key_log;

/* ---- clocks and reads ---- */
static uint64_t now_us(void) { struct timeval t;gettimeofday(&t,NULL);return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_usec; }
static uint32_t now_ms(void) { return (uint32_t)(now_us()/1000u); }
/* Monotonic clock through the raw syscall: clock_gettime is GLIBC_2.17 in libc and librt is not a
   dependency the deck build allows. Falls back to the wall clock if the call fails. */
static uint64_t mono_checked_us(void) {
 struct timespec t;
 if(xz_clock_gettime_compat(CLOCK_MONOTONIC,&t)||t.tv_sec<0)return 0;
 return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u;
}
static uint64_t native_observation_us(void *unused){(void)unused;return mono_checked_us();}
static uint64_t mono_us(void) { uint64_t t=mono_checked_us();return t?t:now_us(); }
void xz_shell_runtime_native_input(int side,uint32_t at) {
 if((unsigned)side>=2||!at||!__atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE))return;
 xp_cancel_pending();
 uint32_t previous=__atomic_load_n(&native_input_at[side],__ATOMIC_ACQUIRE);
 for(unsigned attempt=0;attempt<4;attempt++){
  if(previous&&(int32_t)(at-previous)<=0)return;
  if(__atomic_compare_exchange_n(&native_input_at[side],&previous,at,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED)){
   __atomic_add_fetch(&native_input_revision,1u,__ATOMIC_RELEASE);return;
  }
 }
}
void xz_shell_runtime_native_contact(int side,uint32_t at,int pressed) {
 if((unsigned)side>=2||!at)return;
 xp_cancel_pending();
 uint32_t down=pressed!=0;
 if(__atomic_exchange_n(&native_contact_down[side],down,__ATOMIC_ACQ_REL)!=down){
  xz_shell_runtime_native_input(side,at);
  __atomic_add_fetch(&native_input_revision,1u,__ATOMIC_RELEASE);
 }
}
static unsigned native_input_mask_at(uint32_t at) {
 unsigned bits=0;
 for(unsigned d=0;d<2;d++){
  if(__atomic_load_n(&native_contact_down[d],__ATOMIC_ACQUIRE))bits|=1u<<d;
  uint32_t observed=__atomic_load_n(&native_input_at[d],__ATOMIC_ACQUIRE);
  if(!observed)continue;
  if((uint32_t)(at-observed)<=120u)bits|=1u<<d;
  else __atomic_compare_exchange_n(&native_input_at[d],&observed,0u,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED);
 }
 return bits;
}
static unsigned native_input_mask(void) {
 if(!__atomic_load_n(&native_input_at[0],__ATOMIC_ACQUIRE)&&!__atomic_load_n(&native_input_at[1],__ATOMIC_ACQUIRE)&&
    !__atomic_load_n(&native_contact_down[0],__ATOMIC_ACQUIRE)&&!__atomic_load_n(&native_contact_down[1],__ATOMIC_ACQUIRE))return 0;
 uint64_t at=mono_checked_us();return at?native_input_mask_at((uint32_t)(at/1000u)):0;
}
static void native_observed_position(int d,struct xz_shell_deck *deck,int32_t source_ms,uint32_t source_at,int32_t ui_ms) {
 int32_t clamped=source_ms;
 xp_reset_observed((unsigned)d); /* the same source: jog_view keeps the drawn position */
 position[d].valid=1;position[d].base_us=(int64_t)clamped*1000;position[d].base_at=source_at;
 position[d].read_at=source_at;position[d].read_ms=ui_ms;
 deck->elapsed_ms=clamped;deck->elapsed_fraction_ms=0;deck->elapsed_at_ms=0;
}
/* The stock UTILITY items (shell_utility.h). raw/known are written on the owner tick under the mutex.
   trial: a RAM trial (writes.h: read-only flag without the loader's boot marker), where nothing may be saved.
   A USB loader launch saves like stock: every UTILITY set goes to the player's own settings, as stock does.
   XZ_MODS_SHELL_UTILITY_WRITES=1 still opts a RAM trial in. */
static struct {
 int32_t raw[XZ_SHUT_DEFS];uint8_t known[XZ_SHUT_DEFS],get_ok[XZ_SHUT_DEFS],set_ok[XZ_SHUT_DEFS],apply_ok[XZ_SHUT_DEFS];
 int trial,version_ok,poll_now;uint32_t polled_ms;char version[24];const char *version_choice[1];
 uint32_t polls,sets,set_fails,changes;
} util;
/* MY SETTINGS per USB slot (shell_mysettings.h): read on the worker at mount, under the mutex here. A write
   is one pending job the worker runs (the newest replaces an older one). readonly: --ram-settings, where
   nothing is written to a stick. */
static struct xz_shms_files mys[XZ_SHMEDIA_SLOTS];
static int mys_readonly;
static struct { int pending, slot; unsigned kinds; struct xz_shms_files f; char done[48]; } mys_job;
static struct xz_shms_rows mys_rows;
static struct xz_shell_settings_model mys_stored;
static struct xz_shell_my_settings_model mys_model;
static struct xz_shell_dj_profile mys_profiles[XZ_SHELL_RUNTIME_DJ];
static int mys_profile_entry[XZ_SHELL_RUNTIME_DJ]; /* view entry of each published profile */
static int dj_pick=-1; /* under mutex */
/* The last LOAD per stick, for the panel: DONE or FAILED and its line. */
static enum xz_shell_my_state mys_state[XZ_SHMEDIA_SLOTS];
static char mys_result[XZ_SHMEDIA_SLOTS][48];
/* Who took the lock last (debug: the worst-frame line names what a frame waited for). */
static const char *lock_holder="none";
static void lock_as(const char *who) { pthread_mutex_lock(&mutex);__atomic_store_n(&lock_holder,who,__ATOMIC_RELAXED); }
static int model_read(uintptr_t a, void *out, size_t n) { return a>UINT32_MAX?-1:xz_read_memory((uint32_t)a,out,n); }
static int plain_read(void *c, uint32_t a, void *out, size_t n) { (void)c;return xz_read_memory(a,out,n); }
static int word(uint32_t a, uint32_t *v) { return !xz_read_memory(a,v,4); }
static int pointer(uint32_t p, size_t n) { return p>=0x10000u&&!(p&3u)&&(uint64_t)p+n<=UINT32_MAX; }
static int code_is(uint32_t a, const unsigned char *expected, size_t n) {
 unsigned char b[32];return n<=32&&!xz_read_memory(a,b,n)&&!memcmp(b,expected,n);
}
/* Prologues from docs/research/2026-10-18-xz-shell-abi/q7_prologues.py on the verified rbp. */
static const unsigned char set_time_mode_code[16]={0x01,0x20,0xa0,0xe1,0x30,0x10,0x9f,0xe5,0x00,0x00,0x50,0xe3,0x00,0x10,0x91,0xe5};
static const unsigned char set_quantize_code[16]={0x1c,0x30,0x9f,0xe5,0x00,0x10,0xa0,0xe1,0x00,0x30,0x93,0xe5,0x00,0x00,0x53,0xe3};
static const unsigned char menu_code[16]={0x70,0x40,0x2d,0xe9,0x00,0x50,0xa0,0xe1,0xa4,0xe8,0xff,0xeb,0x00,0x40,0xa0,0xe1};
static const unsigned char duplicate_code[32]={0x00,0x00,0x51,0xe2,0x08,0x40,0x2d,0xe9,0x02,0x00,0x00,0x0a,0x01,0x00,0x50,0xe3,
 0x00,0x00,0xe0,0x13,0x08,0x80,0xbd,0x18,0x30,0x30,0x9f,0xe5,0x80,0x20,0x80,0xe0}; /* DbIF::request_DuplicateLoad(int), 0xfcfe4 */
static const unsigned char load_code[16]={0xf0,0x41,0x2d,0xe9,0x00,0x40,0xa0,0xe1,0x48,0xd0,0x4d,0xe2,0x01,0x00,0xa0,0xe1};
static const unsigned char music_id_code[8]={0x04,0x30,0x90,0xe5,0x00,0x00,0x53,0xe3};
static const unsigned char menu_getter_code[16]={0xf4,0x35,0x0e,0xe3,0x24,0x32,0x40,0xe3,0x14,0x00,0x93,0xe5,0x1e,0xff,0x2f,0xe1};
static const unsigned char settings_code[16]={0x08,0x31,0x9f,0xe5,0x01,0x00,0x51,0xe3,0xf0,0x05,0x2d,0xe9,0x41,0x12,0xa0,0x13};
/* UiGetMixerOnAir (0xc8728), UiGetMixerOnAir4ch (0xc87bc) and ui::MixerCpuCom::getOnairState (0x25c8e0), firmware 1.26. */
static const unsigned char mixer_on_air_code[16]={0x88,0x30,0x9f,0xe5,0x10,0x40,0x2d,0xe9,0x00,0x40,0xa0,0xe1,0x00,0x00,0x93,0xe5};
static const unsigned char onair_state_code[16]={0x94,0x31,0x90,0xe5,0x00,0x00,0xa0,0xe3,0x08,0xd0,0x4d,0xe2,0x53,0x14,0xe7,0xe7};
/* UiGetMixerOnAir4ch: channel 0..3 loads byte 11, 10, 9, 8 of the stacked word (bytes 3..0). */
static const struct { uint32_t at; unsigned char code[4]; } onair_4ch_loads[4]={
 {0xc8838,{0x0b,0x00,0xdd,0xe5}},{0xc884c,{0x0a,0x00,0xdd,0xe5}},{0xc8874,{0x09,0x00,0xdd,0xe5}},{0xc8860,{0x08,0x00,0xdd,0xe5}}};
#define ON_AIR_ROOT 0x1c8981cu /* UiGetMixerOnAir's literal: the object whose +0x50 is the MixerCpuCom */
static void check_guards(void) {
 unsigned g=0;uint32_t literal;
 if(code_is(0xca308,set_time_mode_code,16))g|=1u<<G_TIME_MODE;
 if(code_is(0xc9304,set_quantize_code,16))g|=1u<<G_QUANTIZE;
 if(code_is(0xdf1e8,menu_code,16))g|=1u<<G_MENU;
 if(code_is(0x135728,load_code,16)&&code_is(0x13ba38,music_id_code,8))g|=1u<<G_LOAD;
 /* ui_PLAYMODE_Clear's literal pool names the play-mode object whose +0x7c is the lifecycle flag. */
 if(word(0x1fdc98,&literal)&&literal==PLAY_LIFECYCLE-0x7c)g|=1u<<G_PLAY_FLAG;
 if(code_is(0xd94a8,menu_getter_code,16))g|=1u<<G_MENU_VISIBLE;
 if(xz_arcade_native_clock_valid(plain_read,NULL))g|=1u<<G_CLOCK;
 if(code_is(0x2508dc,settings_code,16))g|=1u<<G_SETTINGS;
 if(code_is(0xc8728,mixer_on_air_code,16)&&code_is(0x25c8e0,onair_state_code,16)&&word(0xc87b8,&literal)&&literal==ON_AIR_ROOT){
  g|=1u<<G_ON_AIR;
  int ok4=1;
  for(int i=0;i<4;i++)if(!code_is(onair_4ch_loads[i].at,onair_4ch_loads[i].code,4)){ok4=0;break;}
  if(ok4)g|=1u<<G_ON_AIR_4CH;
 }
 guards=g;xz_mods_shell_proof_v1.guards=g;
 for(int i=0;i<XZ_SHUT_DEFS;i++){
  const struct xz_shut_def *d=&xz_shut_defs[i];
  util.get_ok[i]=d->get&&code_is(d->get,d->get_code,32);
  util.set_ok[i]=d->set&&code_is(d->set,d->set_code,32);
  util.apply_ok[i]=!d->apply||code_is(d->apply,d->apply_code,32);
  if(!util.apply_ok[i])util.set_ok[i]=0; /* stock applies before it stores: never store without the apply */
 }
 util.version_ok=code_is(XZ_SHUT_VERSION_GET,xz_shut_version_code,32);
}
static int has(enum guard g) { return (guards>>g)&1u; }

struct loaded { int known; uint32_t state, id; uint8_t device_kind; };
extern void xz_ram_track_loading_seen(void) __attribute__((weak));
extern void xz_ram_native_loads_settled(void) __attribute__((weak));
static struct loaded loaded[XZ_SHELL_NATIVE_DECKS];
/* The deck's load record: state at +0, music_id at +8 {node, device kind, browse kind, 0, id}. */
static struct loaded read_loaded(int deck) {
 struct loaded l={0,0,0,0};unsigned char a[16],b[16];
 uint32_t at=TOTAL_WK+0x1610u+(uint32_t)deck*0x60u;
 if(xz_read_memory(at,a,16)||xz_read_memory(at,b,16)||memcmp(a,b,16))return l;
 memcpy(&l.state,a,4);memcpy(&l.id,a+12,4);l.device_kind=a[9];l.known=1;
 return l;
}
static int settled(const struct loaded *l) { return l->known&&l->state!=7&&l->state!=9&&l->id&&l->id!=UINT32_MAX; }
/* Stock is on its play screen: lifecycle flag set, browse mode 1 and no menu popup. -1 when neither the
   flag nor the browse mode can be read. Either one alone decides when the other is unreadable, so a
   missing guard cannot keep the shell handed off for good. parts (debug): flag, mode, menu, or ~0u. */
struct stock_parts { uint32_t flag, mode, menu; };
static int stock_play_parts(struct stock_parts *p) {
 uint32_t flag=UINT32_MAX,menu=UINT32_MAX;
 int flag_known=has(G_PLAY_FLAG)&&word(PLAY_LIFECYCLE,&flag);
 if(!flag_known)flag=UINT32_MAX;
 unsigned mode=xz_native_browse_mode();
 if(!(has(G_MENU_VISIBLE)&&word(MENU_VISIBLE,&menu)))menu=UINT32_MAX;
 if(p){p->flag=flag;p->mode=mode;p->menu=menu;}
 if(!flag_known&&!mode)return -1;
 if(flag_known&&!flag)return 0;
 if(mode&&mode!=1)return 0;
 if(menu!=UINT32_MAX&&menu)return 0;
 return 1;
}
static int stock_play(void) { return stock_play_parts(NULL); }
int xz_shell_runtime_stock_play(void) { return stock_play_parts(NULL); }

/* ---- libraries ---- */
enum { USB_NONE, USB_LOADING, USB_READY, USB_ERROR };
static struct {
 struct xz_shlib *lib;
 int status, space_known, rdonly;
 uint64_t free_bytes, total_bytes;
 uint32_t tracks, generation;
 char root[1024];
 struct xz_shmedia media;
} usb[XZ_SHMEDIA_SLOTS];
/* Only control workers enter this lock; render/audio paths never probe media.
 * Shared between shell scan and extra-player resolver so neither can rebind a
 * stale FUSE mount to a recycled device name after the other observed it. */
static pthread_mutex_t media_lock=XZ_MUTEX_INITIALIZER;
static struct xz_shmedia_table media_table;
static struct xz_shmedia observed_media[XZ_SHMEDIA_SLOTS];
static uint32_t media_counter; /* one for all slots: no two mounts ever share a generation */
static uint32_t media_published[XZ_SHMEDIA_SLOTS];
static unsigned media_hub_ports; /* atomic: the ports with a USB hub, bit 0 USB 1, bit 1 USB 2 */
uint64_t xz_extra_source_generation(int source) {
 return source>=1&&source<=XZ_SHMEDIA_SLOTS?__atomic_load_n(&media_published[source-1],__ATOMIC_ACQUIRE):0;
}
/* USB STOP (usb_release.h): from the stock stop until the unmount, the stick's partitions count as gone, so the
   worker lets go of its export.pdb readers and nothing new opens a file there. */
extern int xz_usb_release_hidden(const char *point,unsigned long mount_id,unsigned long long dev) __attribute__((weak));
static int usb_stop_scan; /* atomic: a stop began; the worker scans at once */
void xz_shell_runtime_usb_stopping(int slot) {
 (void)slot;__atomic_store_n(&usb_stop_scan,1,__ATOMIC_RELEASE);xz_wake_set(&wake);
}
static int usb_as_folders_test(unsigned slot);
static int media_hidden_cb(const char *point,unsigned long mount_id,unsigned long long dev,void *unused) {
 (void)unused;
 return xz_usb_release_hidden&&xz_usb_release_hidden(point,mount_id,dev);
}
/* The drive in a slot now (shell_media.h), under media_lock; every slot's generation is published with it. */
static int media_at(int slot,int refresh,struct xz_shmedia *out) {
 memset(out,0,sizeof *out);
 if(slot<0||slot>=XZ_SHMEDIA_SLOTS)return 0;
 pthread_mutex_lock(&media_lock);
 if(refresh){
  xz_shmedia_table_refresh(&xz_shmedia_system,XZ_SHMEDIA_HUB_PARAMS_SYSTEM,&media_table,media_hidden_cb,NULL,
                           xz_shmedia_refresh,xz_shmedia_refresh_folders);
  __atomic_store_n(&media_hub_ports,media_table.hub_ports,__ATOMIC_RELEASE);
 }
 for(int s=0;refresh&&s<XZ_SHMEDIA_SLOTS;s++){
  struct xz_shmedia_slot_state *now=&media_table.slot[s];struct xz_shmedia *m=&now->media;
  /* The test switch: MODERN's view of this stick only, as one without a library; same mount, same generation. */
  if(now->active&&usb_as_folders_test((unsigned)s)&&m->database[0]){
   m->database[0]=0;m->plus[0]=0;memset(&m->file,0,sizeof m->file);
   memset(&m->plus_file,0,sizeof m->plus_file);memset(&m->plus_wal,0,sizeof m->plus_wal);
  }
  uint32_t generation=__atomic_load_n(&media_published[s],__ATOMIC_RELAXED);
  /* A new mount, or the same mount seen with its library and now without one (the test switch): a new generation. */
  if(now->active&&(!generation||!xz_shmedia_same_mount(&observed_media[s],m)||!observed_media[s].database[0]!=!m->database[0])){
   if(media_counter==UINT32_MAX)xz_shmedia_slot_off(now,2);
   else generation=++media_counter;
  }
  if(!now->active)generation=0;
  m->generation=generation;
  if(now->active)observed_media[s]=*m;
  __atomic_store_n(&media_published[s],generation,__ATOMIC_RELEASE);
 }
 *out=media_table.slot[slot].media;int found=media_table.slot[slot].active;
 pthread_mutex_unlock(&media_lock);return found;
}
/* The stick in the slot as mounted now: with its library (database = export.pdb, or Device Library Plus alone), or,
   when none of the port's partitions has one, listed by folder (database "", xz_shmedia_by_folder). One generation per
   mount either way: a LOAD, a DECK 3/4 resolve or a wave job of the stick that was there never applies to the next. */
static int current_media(int slot,struct xz_shmedia *out) { return media_at(slot,1,out); }
/* The top port of a drive slot: 0 USB 1, 1 USB 2. */
static int slot_physical(int slot) { return xz_shmedia_slot_port(slot); }
static int port_drives(int phys) {
 int count=0;
 for(int n=0;n<XZ_SHMEDIA_PORT_DRIVES;n++)count+=usb[xz_shmedia_port_slot(phys,n)].status!=USB_NONE;
 return count;
}
/* "USB1", or "USB1B" while the port holds several drives: the letter is the slot's, so it stays with the drive. */
static const char *slot_name_of(int slot,const char *const names[2][1+XZ_SHMEDIA_PORT_DRIVES]) {
 int phys=slot_physical(slot);
 if(phys<0)return names[0][0];
 int n=xz_shmedia_slot_drive(slot);
 return names[phys][n||port_drives(phys)>1?n+1:0];
}
static const char *slot_browse_name(int slot) {
 static const char *const names[2][1+XZ_SHMEDIA_PORT_DRIVES]={
  {"USB1","USB1A","USB1B","USB1C","USB1D","USB1E"},{"USB2","USB2A","USB2B","USB2C","USB2D","USB2E"}};
 return slot_name_of(slot,names);
}
static const char *slot_display_name(int slot) {
 static const char *const names[2][1+XZ_SHMEDIA_PORT_DRIVES]={
  {"USB 1","USB 1A","USB 1B","USB 1C","USB 1D","USB 1E"},{"USB 2","USB 2A","USB 2B","USB 2C","USB 2D","USB 2E"}};
 return slot_name_of(slot,names);
}

/* ---- the stick stock works from (usb_stock.h) ----
   Decks 1 and 2 load from one stick per port, the one stock chose. With one drive on the port it is that drive, and
   nothing below reads anything. Behind a hub it is read from stock: the mods' first slot can be another drive. */
static int stock_slot[2]={0,1}; /* atomic: the slot of each port's stock stick, -1 none known among several drives */
static struct { int known; char root[XZ_USB_STOCK_PATH]; } stock_stick[2]; /* worker: as last read, hub ports only */
static int stock_slot_now(int phys,struct xz_usb_stock_port *port) {
 int only=phys,count=0;
 for(int n=0;n<XZ_SHMEDIA_PORT_DRIVES;n++){int s=xz_shmedia_port_slot(phys,n);if(usb[s].status!=USB_NONE){count++;only=s;}}
 memset(port,0,sizeof *port);
 if(xz_usb_stock_port&&((__atomic_load_n(&media_hub_ports,__ATOMIC_ACQUIRE)>>phys)&1u))xz_usb_stock_port(plain_read,NULL,phys,port);
 if(count<2)return only;
 int was=__atomic_load_n(&stock_slot[phys],__ATOMIC_ACQUIRE);
 if(!port->known)return was>=0&&usb[was].status!=USB_NONE?was:-1; /* not read this time: what it was, while it is there */
 for(int n=0;n<XZ_SHMEDIA_PORT_DRIVES;n++){
  int s=xz_shmedia_port_slot(phys,n);
  if(usb[s].status!=USB_NONE&&port->selected[0]&&!strcmp(usb[s].media.root,port->selected))return s;
 }
 return -1;
}
/* Which slot each stock deck's track came from. A track that plays on from RAM after its stick was pulled keeps the
   port's device kind while stock moves to another stick there, so the port alone would name the wrong library. Set
   when a load is first seen settled; one word, so the clock publisher reads it without the mutex. */
static struct { uint32_t id, where, generation; } deck_origin[XZ_SHELL_NATIVE_DECKS]; /* where: kind << 8 | slot + 1 */
static int deck_slot(int d,const struct loaded *l) {
 if(l->device_kind!=2&&l->device_kind!=3)return -1;
 if((unsigned)d<XZ_SHELL_NATIVE_DECKS){
  uint32_t where=__atomic_load_n(&deck_origin[d].where,__ATOMIC_ACQUIRE);
  if(where&&__atomic_load_n(&deck_origin[d].id,__ATOMIC_ACQUIRE)==l->id&&where>>8==l->device_kind)return (int)(where&255u)-1;
 }
 return __atomic_load_n(&stock_slot[l->device_kind-2],__ATOMIC_ACQUIRE);
}
int xz_extra_stock_source(int port) { return port==1||port==2?__atomic_load_n(&stock_slot[port-1],__ATOMIC_ACQUIRE)+1:0; }
/* The other way: the port (1, 2) whose stock stick is this source, else 0. */
static int stock_port_of(int source) {
 int phys=slot_physical(source-1);
 return phys>=0&&xz_extra_stock_source(phys+1)==source?phys+1:0;
}
int xz_extra_native_source(int deck,int port,uint32_t id) {
 struct loaded l={1,0,id,(uint8_t)(port+1)};
 return deck_slot(deck,&l)+1;
}
/* mutex held */
static void deck_origin_forget(int d) { __atomic_store_n(&deck_origin[d].where,0,__ATOMIC_RELEASE); }
static void deck_origin_see(int d,const struct loaded *l) {
 if(!l->known)return;
 if(!settled(l)||(l->device_kind!=2&&l->device_kind!=3)){deck_origin_forget(d);return;}
 int slot=deck_slot(d,l);
 uint32_t where=slot<0?0:(uint32_t)l->device_kind<<8|(uint32_t)(slot+1);
 if(!where){deck_origin_forget(d);return;}
 if(deck_origin[d].where==where&&deck_origin[d].id==l->id){
  if(!deck_origin[d].generation)deck_origin[d].generation=usb[slot].generation; /* loaded before the mods saw the mount */
  return;
 }
 deck_origin_forget(d);
 deck_origin[d].generation=usb[slot].generation;
 __atomic_store_n(&deck_origin[d].id,l->id,__ATOMIC_RELEASE);
 __atomic_store_n(&deck_origin[d].where,where,__ATOMIC_RELEASE);
}
/* The slot whose library describes the deck's track, -1 when that stick is gone (another may be in its slot). */
static int deck_library_slot(int d,const struct loaded *l) {
 int slot=settled(l)?deck_slot(d,l):-1;
 if(slot<0||!usb[slot].lib)return -1;
 return deck_origin[d].where&&deck_origin[d].generation&&deck_origin[d].generation!=usb[slot].generation?-1:slot;
}
/* Under mutex. The browse column choice (0 = the default columns), the active track filter, each stick's
   playlist edits (authoritative; the worker builds from copies), queued edits, the merged playlists for
   ADD TO PLAYLIST, and stem mutes waiting for ui_runtime.c. */
static uint32_t column_mask;
static struct xz_shlib_filter active_filter;
static struct xz_shpl_set edits[XZ_SHMEDIA_SLOTS];
#define PL_QUEUE 16
/* TAG LIST and HISTORY edits, run on the worker into the stick's sidecar like playlist edits. ADD_LIST
   carries the request that lists the folder's tracks. */
enum list_edit_kind { LE_TAG, LE_HISTORY };
static struct list_edit { int slot; enum list_edit_kind kind; int op; uint32_t value; struct xz_shlib_request req; } le_queue[8];
static unsigned le_count;
static struct { int slot; struct xz_shell_playlist_edit e; } pl_queue[PL_QUEUE];
static unsigned pl_head, pl_count;
/* Every playlist of the stick, whatever their number: one block the worker builds (publish_refs), the shell's rows
   first and the names they point at behind them. Swapped under the mutex, freed after it. */
static struct { int n; struct xz_shell_playlist_ref *list; } refs[XZ_SHMEDIA_SLOTS];
static struct { int deck, stem, value; } stem_queue[8];
static unsigned stem_count;
/* The stems a deck's buttons act on: four of a four-stem set, else three. */
static int sh_stems_of(int deck) { return model.deck[deck].stem_count==4?4:3; }
static void publish_refs(int slot);
static void notice_locked(uint32_t now, const char *text);
static void tag_extra_locked(uint32_t now,int d);
static void matching_filter(struct xz_shlib_filter *f);
static int browse_source=-1;
/* A file of a stick listed by folder: its length, bitrate and size from its header (usb_file_info.h), read on the worker
   (never under the mutex: a cold USB read takes up to ~100 ms). A deck 1/2 LOAD of a file not read yet waits for that
   one read (a FLAC without a length in its row does not play on stock's decks: unit, r186); the highlighted row is
   read ahead so the LOAD usually finds it. Under mutex. */
#define FINFO_CACHE 16
static struct finfo { int slot, state; uint32_t id, used; uint64_t generation; struct xz_usbfi info; } finfo[FINFO_CACHE];
static struct { int pending, slot; uint32_t id; uint64_t generation; } finfo_want;
static struct { int pending; struct xz_shell_action a; int slot; uint64_t generation; uint32_t at; } fload[XZ_SHELL_NATIVE_DECKS];
static uint32_t finfo_clock;
/* A LOAD that waits for its file's header longer than this says so on screen and is dropped: a header read takes up to
   ~100 ms cold, so this means the stick or the worker is stuck (a DJ must never press LOAD and get nothing, unsaid). */
#define FLOAD_GIVE_UP_MS 5000u
static uint32_t fload_given_up;
static void execute_locked(const struct xz_shell_action *out, size_t n, uint32_t now);
static const struct finfo *finfo_find(int slot, uint32_t id) {
 for(int i=0;i<FINFO_CACHE;i++)
  if(finfo[i].state&&finfo[i].slot==slot&&finfo[i].id==id&&finfo[i].generation==usb[slot].generation){finfo[i].used=++finfo_clock;return &finfo[i];}
 return NULL;
}
static int folder_file(int slot, uint32_t id) {
 return slot>=0&&slot<XZ_SHMEDIA_SLOTS&&usb[slot].lib&&xz_shlib_by_folder(usb[slot].lib)&&xz_shlib_is_plus_id(id)&&xz_shlib_track(usb[slot].lib,id);
}
static void finfo_ask_locked(int slot, uint32_t id) {
 if(finfo_find(slot,id)||(finfo_want.pending&&finfo_want.slot==slot&&finfo_want.id==id))return;
 finfo_want.pending=1;finfo_want.slot=slot;finfo_want.id=id;finfo_want.generation=usb[slot].generation;xz_wake_set(&wake);
}
/* Mutex. A stick mounted on the slot without a rekordbox export (folders only): stock browses it, MODERN hands
   its USB key and tile to stock's browser (fb1125/controls issue 7). */
static int usb_plain[XZ_SHMEDIA_SLOTS];
/* Mutex. Why a USB key or tile for a stick MODERN does not list hands the screen to stock's browser, or NULL
   when there is nothing stock could browse there: a stick without an export (stock browses its folders), or
   one whose library MODERN cannot read (stock may read it). */
static const char *usb_stock_reason_locked(int slot) {
 if(usb[slot].lib)return NULL;
 if(usb_plain[slot])return "usb_folders";
 if(usb[slot].status==USB_ERROR)return "usb_unreadable";
 return NULL;
}
enum { L_BROWSE, L_PLAYLIST, L_SEARCH, L_TAG, L_COUNT };
static struct list_slot {
 struct xz_shlib_request req;
 uint32_t wanted, built;
 int source, requested;
 struct xz_shlib_list *result;
 struct xz_extra_order *order; /* worker-built; LOAD retains only this immutable snapshot */
 int32_t window_start;
 int keep_shown;  /* a stick listed by folder got a newer library: result stays shown (its ids are in the new one) until rebuilt */
} lists[L_COUNT];
static const enum xz_shell_screen list_screen[L_COUNT]={XZ_SHELL_BROWSE,XZ_SHELL_PLAYLIST,XZ_SHELL_SEARCH,XZ_SHELL_TAG_LIST};
static struct xz_shell_browse_row rows[XZ_SHELL_BROWSE_WINDOW];
static struct xz_shell_browse_model browse;
static struct xz_shell_source_model source_model;
static struct xz_shell_hub_drive hub_drives_pub[2][XZ_SHMEDIA_PORT_DRIVES];
static char hub_drive_names[2][XZ_SHMEDIA_PORT_DRIVES][64];
_Static_assert(XZ_SHMEDIA_PORT_DRIVES==XZ_SHELL_HUB_DRIVES,"the picker shows every drive of a port");
/* mutex. Whose stick it is: the active DJ profile on each drive of a hub, read when it is opened. dj_runtime.c knows
   one stick per port, not which one that is. */
static struct { char name[48]; int has_accent; uint32_t accent; } drive_dj[XZ_SHMEDIA_SLOTS];
/* mutex. One stick at a time is ejected, on a thread of its own (usb_eject). */
static struct { int busy, slot; char root[1024], label[16]; } eject;
static uint16_t source_logo[2][160*160];
static uint64_t source_logo_revision[2];
static int source_logo_ready[2];
static struct xz_shell_info_model info_model;
static struct xz_shart *art_ctx;
static uint64_t shown_art_revision;
struct art_buf_key { int valid, slot; uint64_t generation; uint32_t track_id, rev; int side; };
static struct art_buf_key row_art_key[XZ_SHELL_BROWSE_WINDOW];
static uint16_t row_art[XZ_SHELL_BROWSE_WINDOW][XZ_SHART_THUMB_SIDE * XZ_SHART_THUMB_SIDE];
static struct art_buf_key deck_art_key[XZ_SHELL_DECKS];
static uint16_t deck_art[XZ_SHELL_DECKS][XZ_SHART_COVER_SIDE * XZ_SHART_COVER_SIDE];
static struct art_buf_key highlight_art_key;
static uint16_t highlight_art[XZ_SHART_COVER_SIDE * XZ_SHART_COVER_SIDE];
_Static_assert(XZ_SHART_SLOTS==XZ_SHMEDIA_SLOTS,"the artwork cache keeps every drive slot apart");
/* A row's picture stays in one buffer while the list scrolls under it, so a busy cache does not blank rows on screen. */
static int row_art_at(int position) { return position%XZ_SHELL_BROWSE_WINDOW; }
static void artwork_ready_cb(void *unused) {
 (void)unused;
 __atomic_store_n(&dirty_flag,1,__ATOMIC_RELEASE);
}
static int artwork_enabled_locked(void) {
 return art_ctx&&xz_shart_query&&!shell.display.artwork_hidden&&!(xz_mods_is_off&&xz_mods_is_off());
}
static const uint16_t *lookup_art_buf(int slot, uint64_t gen, uint32_t track_id, const char *root, const char *rel,
                                      int kind, struct art_buf_key *key, uint16_t *buf, size_t cap, int *side_out) {
 if(side_out)*side_out=0;
 if(!artwork_enabled_locked()||slot<0||slot>=XZ_SHMEDIA_SLOTS||!gen||!track_id||!root||!root[0]||!rel||!rel[0]){key->valid=0;return NULL;}
 if(!key->valid||key->slot!=slot||key->generation!=gen||key->track_id!=track_id){
  key->valid=0;key->slot=slot;key->generation=gen;key->track_id=track_id;key->rev=0;key->side=0;
 }
 int side=0;
 enum xz_shart_status st=xz_shart_query(art_ctx,slot,gen,track_id,root,rel,kind,buf,cap,&key->rev,&side);
 if(st==XZ_SHART_HIT&&side>0){key->valid=1;key->side=side;if(side_out)*side_out=side;return buf;}
 if(st==XZ_SHART_BUSY&&key->valid&&key->side>0){if(side_out)*side_out=key->side;return buf;}
 return NULL;
}
/* The covers of DECK 3 and 4 on the jog displays. The owner tick asks once per load; the artwork worker reads and
   checks the file and hands it over. The load's identity travels with the request, so a late answer for an earlier
   track is never shown (jog_display_runtime.c compares it with the deck on every frame). Tick only. */
static struct { uint32_t content; int source; uint64_t media; unsigned missed, purge, library; int none; } jog_art[XZ_EXTRA_DECKS];
static unsigned jog_art_purge[XZ_SHMEDIA_SLOTS]; /* atomic: the worker let go of this slot's files, so a waiting request is gone */
static unsigned jog_art_library[XZ_SHMEDIA_SLOTS]; /* atomic: libraries installed; a newer one may name a cover the last did not */
static int jog_art_ready(void *unused,int deck,const uint64_t cookie[2],const uint8_t *bytes,size_t len) {
 (void)unused;
 struct xz_jog_art_key key={.content=(uint32_t)cookie[0],.source=(int)(cookie[0]>>32),.media_generation=cookie[1]};
 return xz_jog_display_runtime_set_artwork?xz_jog_display_runtime_set_artwork(deck,&key,bytes,(uint32_t)len):0;
}
static void refuse(void);
static void ts_remember_locked(int d, const struct xz_shell_action *a); /* TRACK SEARCH over MODERN's list */
static int stock_edit_ready(int what);
/* Mutex. LOAD pressed twice: the first press already asked MODERN's LOAD for the browsed row, and stock refuses the
   duplicate of a loading deck (unit, 2026-11-25: the deck kept the browsed row). The duplicate is armed at the second
   press and runs from the owner tick once 600 ms have passed and the deck is not loading (at most 4 s), replacing
   that load as stock's double press does. */
static struct { int armed; uint32_t at; } dup_wait[2];
/* Instant Doubles onto DECK 1/2 from a DECK 3/4 that is the sync master (doubles_step). Mutex; stage is also read without it. */
enum { DBL_OFF, DBL_ASKED, DBL_LOADING, DBL_AIMED };
static struct { int stage, soft, away, tries, playing, started; uint32_t id, generation, revision, until, start; int32_t target; uint8_t kind; } dbl[2];
static struct { int held, ending; uint32_t until; float speed; } dbl_sync[2]; /* owner tick only: SYNC lent to the copy */
static int software_master(void);
static void double_ask_locked(int d, int soft);
static uint32_t dup_count[2][3]; /* armed, posted to stock, stock accepted (bench op 31 deck page) */
static int run_stock_edit(const struct xz_shrt_command *c);
static struct { int pending; uint32_t track, ms, until; } cue_seek[2];
static void save_display(int id, int value);
/* The shell's own look items for MY SETTINGS > WAVEFORM. LOOK_TAB is their SET_MOD and help scope (not a
   rail tab: MODS shows the shell's look settings itself, xz_shell_runtime_look and xz_shell_runtime_look_set). */
enum { LOOK_TAB=100, LOOK_INTERFACE=1, LOOK_THEME, LOOK_WAVE, LOOK_KEY_FORMAT, LOOK_KEY_FEEDBACK, LOOK_TRAFFIC,
       LOOK_DRUMS, LOOK_HARMONICS, LOOK_VOCALS, LOOK_STEM_LAYOUT, LOOK_MODE_LAMPS, LOOK_QUANTIZE_LAMP, LOOK_BYPASS, LOOK_WAVE_TITLES };
static const char *const look_interface[2]={"FLAGSHIP","CLASSIC"};
_Static_assert(XZ_UI_MODERN_THEMES==1,"one modern theme name below");
static const char *const look_modern_theme[1]={"STANDARD"};
static const char *const look_wave[3]={"STOCK","3-BAND","STEMS"};
static const char *const look_key_format[3]={"USB PREFERENCE","CLASSIC","WHEEL"};
static const char *const look_off_on[2]={"OFF","ON"};
static const char *const look_stem_color[9]={"THEME DEFAULT","BLUE","RED","GREEN","AMBER","PURPLE","CYAN","PINK","WHITE"};
static const char *const look_show_hide[2]={"SHOW","HIDE"};
static struct xz_shell_setting_item look_items[13];
/* MY SETTINGS > WAVEFORM: the stem row layout, set through SET_MOD on the APPEARANCE tab (waveform_tab). */
/* In the STEMS button's order (xz_shell_stem_cycle): choice i is layout xz_shell_stem_cycle[i]. */
static const char *const look_stem_layout[XZ_SHELL_STEM_LAYOUTS]={"PAD ROW / SMALL","BELOW / FULL","BELOW / HALF","OUTER / FULL","OUTER / HALF","HIDDEN"};
_Static_assert(XZ_SHELL_STEMS_PADS==5&&XZ_SHELL_STEM_LAYOUTS==6,"modern_stems values (ui/wave_viewport.h XZ_MODERN_STEMS_PADS)");
static struct xz_shell_setting_item wave_items[2];
static struct xz_shell_settings_model wave_model;
/* Descriptions (shell_settings.h help): APPEARANCE is scope LOOK_TAB + 1; the WAVEFORM items share it. */
static const char *const help_interface[2]={"This full-screen interface.","The player's own layout, restyled by the classic themes."};
static const char *const help_wave[3]={"Original deck/USB waveform colours.","Lows, mids and highs layered consistently on all decks.",
 "Drums, harmonics and vocals in the stem colours; tracks without stems show 3-BAND."};
static const char *const help_key_format[3]={"As the stick's library sets it.","Note names, like Am.","Wheel numbers, like 8A."};
static const char *const help_mode_lamps[2]={"Each lamp lights while its mode is on.","The lamps leave the screen; the modes keep working."};
static const char *const help_quantize_lamp[2]={"Red while QUANTIZE is on, grey while it is off.","The QUANTIZE button's own light still shows it."};
static const char *const help_bypass[2]={"Touch it to hear the whole track; touch again for the stems as you left them.","The stem buttons take its room."};
static const char *const help_wave_titles[2]={"Track titles above the waveforms, with beat markers behind them.","The waveforms use the title space; bottom track titles stay visible."};
static const char *const help_stem_color[9]={"Follows the theme.",NULL,NULL,NULL,NULL,NULL,NULL,NULL,NULL};
static const char *const help_stem_layout[XZ_SHELL_STEM_LAYOUTS]={"Small stem buttons beside each deck's hot cues; the waveforms keep their height.",
 "Stem rows under the waveforms, full height.","Stem rows under the waveforms, half height.","Stem rows outside the waveforms, full height.",
 "Stem rows outside the waveforms, half height.","Normal waveforms, no stem buttons."};
static int stem_cycle_position(int layout) {
 for(int i=0;i<XZ_SHELL_STEM_LAYOUTS;i++)if((int)xz_shell_stem_cycle[i]==layout)return i;
 return -1;
}
#define HELP(id,text,count,choices) {LOOK_TAB+1,id,text,count,choices}
static const struct xz_shell_item_help help_items[]={
 HELP(LOOK_INTERFACE,"Who draws the player screen.",2,help_interface),
 HELP(LOOK_MODE_LAMPS,"The top bar's PLAY MODE, A. HOT CUE and A. CUE lamps: whether the next track plays on, and whether hot cues and the cue point load with a track.",2,help_mode_lamps),
 HELP(LOOK_QUANTIZE_LAMP,"Each deck's QUANTIZE lamp and beat value, above its time.",2,help_quantize_lamp),
 HELP(LOOK_THEME,"The look of the modern interface. More modern themes are coming.",0,NULL),
 HELP(LOOK_WAVE,"How the scrolling waveform is drawn.",3,help_wave),
 HELP(LOOK_WAVE_TITLES,"Track titles in the waveform lanes.",2,help_wave_titles),
 HELP(LOOK_KEY_FORMAT,"How keys are written.",3,help_key_format),
 HELP(LOOK_KEY_FEEDBACK,"Shows the key a track plays in after tempo and key shift.",0,NULL),
 HELP(LOOK_TRAFFIC,"Colours keys in the browser green or amber by how well they mix with the master deck.",0,NULL),
 HELP(LOOK_DRUMS,"The colour for this stem on the pads, the stem rows and the STEMS waveform.",9,help_stem_color),
 HELP(LOOK_HARMONICS,"The colour for this stem on the pads, the stem rows and the STEMS waveform.",9,help_stem_color),
 HELP(LOOK_VOCALS,"The colour for this stem on the pads, the stem rows and the STEMS waveform.",9,help_stem_color),
 HELP(LOOK_BYPASS,"The BYPASS button after each deck's stem buttons: lit, the original track plays over the stems.",2,help_bypass),
 HELP(LOOK_STEM_LAYOUT,"Where the stem buttons sit on the 2 DECKS play screen. The STEMS button steps through these in this order. In 4 DECKS it steps through one panel, a row on each waveform, and hidden.",XZ_SHELL_STEM_LAYOUTS,help_stem_layout),
};
#undef HELP
static const struct xz_shell_help_model help_model={sizeof help_items/sizeof *help_items,help_items};
static struct { int kind, deck, index; float value; } ui_actions[8]; static int ui_action_count; /* under mutex */
static void fill_look(void) {
 const struct xz_shell_runtime_frame_input *in=&last_input;int k=!!in->look_known;
#define LOOK(n,id,cat,label,choices,count,current) look_items[n]=(struct xz_shell_setting_item){id,(enum xz_shell_setting_category)(cat),label,choices,count,k?(current):0,k,k}
 LOOK(0,LOOK_INTERFACE,0,"INTERFACE",look_interface,2,in->ui_interface==XZ_UI_INTERFACE_MODERN?0:1);
 /* Stock-screen indicators the DJ may hide: shell-owned, always known. */
 look_items[1]=(struct xz_shell_setting_item){LOOK_MODE_LAMPS,(enum xz_shell_setting_category)0,"MODE LAMPS",look_show_hide,2,
  (int)((shell.display.hidden>>XZ_SHELL_IND_MODE_LAMPS)&1),1,1};
 look_items[2]=(struct xz_shell_setting_item){LOOK_QUANTIZE_LAMP,(enum xz_shell_setting_category)0,"QUANTIZE LAMP",look_show_hide,2,
  (int)((shell.display.hidden>>XZ_SHELL_IND_QUANTIZE)&1),1,1};
 LOOK(3,LOOK_THEME,1,"THEME",look_modern_theme,1,in->modern_theme>=0&&in->modern_theme<1?in->modern_theme:0);
 LOOK(4,LOOK_WAVE,2,"SCROLLING WAVEFORM",look_wave,3,in->wave_mode>=0&&in->wave_mode<3?in->wave_mode:0);
 LOOK(5,LOOK_KEY_FORMAT,3,"KEY NOTATION",look_key_format,3,in->key_format>=0&&in->key_format<3?in->key_format:0);
 LOOK(6,LOOK_KEY_FEEDBACK,3,"EFFECTIVE KEY DISPLAY",look_off_on,2,!!in->key_feedback);
 LOOK(7,LOOK_TRAFFIC,3,"COLOR COMPATIBLE KEYS",look_off_on,2,!!in->browse_traffic);
 LOOK(8,LOOK_DRUMS,3,"DRUMS COLOR",look_stem_color,9,in->stem_colors[0]>=0&&in->stem_colors[0]<9?in->stem_colors[0]:0);
 LOOK(9,LOOK_HARMONICS,3,"HARMONICS COLOR",look_stem_color,9,in->stem_colors[1]>=0&&in->stem_colors[1]<9?in->stem_colors[1]:0);
 LOOK(10,LOOK_VOCALS,3,"VOCALS COLOR",look_stem_color,9,in->stem_colors[2]>=0&&in->stem_colors[2]<9?in->stem_colors[2]:0);
#undef LOOK
 look_items[11]=(struct xz_shell_setting_item){LOOK_BYPASS,(enum xz_shell_setting_category)3,"BYPASS BUTTON",look_show_hide,2,
  (int)((shell.display.hidden>>XZ_SHELL_IND_BYPASS)&1),1,1};
 look_items[12]=(struct xz_shell_setting_item){LOOK_WAVE_TITLES,(enum xz_shell_setting_category)2,"WAVEFORM TITLES",look_show_hide,2,
  (int)((shell.display.hidden>>XZ_SHELL_IND_WAVE_TITLES)&1),1,1};
 int at=k?stem_cycle_position(in->stems_overlay):-1;
 wave_items[0]=(struct xz_shell_setting_item){LOOK_STEM_LAYOUT,(enum xz_shell_setting_category)2,"STEM BUTTONS",look_stem_layout,XZ_SHELL_STEM_LAYOUTS,
  at<0?0:at,k&&at>=0,k&&at>=0};
 wave_items[1]=look_items[12];
 wave_model=(struct xz_shell_settings_model){2,wave_items,NULL};
}
static void ui_action_locked(int kind, int deck, int index, float value, uint32_t now);
/* ui.h enum xz_ui_look_item to the shell's items. */
static int look_item(int item) {
 static const int items[XZ_UI_LOOK_ITEMS]={XZ_SHELL_SET_WAVE_COLOR,XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_ITEM_MODE_LAMPS,
  XZ_SHELL_ITEM_QUANTIZE_LAMP,XZ_SHELL_ITEM_BYPASS_BUTTON,XZ_SHELL_ITEM_WAVE_TITLES};
 return item>=0&&item<XZ_UI_LOOK_ITEMS?items[item]:-1;
}
_Static_assert((int)XZ_UI_WAVE_STOCK==(int)XZ_SHELL_WAVE_BLUE&&(int)XZ_UI_WAVE_RGB==(int)XZ_SHELL_WAVE_RGB&&
 (int)XZ_UI_WAVE_3BAND==(int)XZ_SHELL_WAVE_3BAND&&(int)XZ_UI_WAVE_STEMS==(int)XZ_SHELL_WAVE_STEMS,"one waveform colour numbering");
static uint32_t look_published;
/* MODS's MODERN look rows (ui.h XZ_UI_SHELL_LOOK) are settings the shell owns: their value comes from the shell
   itself, and a pick applies here as the UTILITY row of the same item does. Under mutex. */
static int look_current(int item) {
 switch(item){
 case XZ_SHELL_SET_WAVE_COLOR:{
  int o=(int)shell.display.wave_color_override;
  return o!=XZ_SHELL_WAVE_BLUE?o:(int)shell.display.wave_color;}
 case XZ_SHELL_ITEM_USB_COLORS:return (int)shell.display.usb_colors;
 case XZ_SHELL_ITEM_MODE_LAMPS:return (int)((shell.display.hidden>>XZ_SHELL_IND_MODE_LAMPS)&1);
 case XZ_SHELL_ITEM_QUANTIZE_LAMP:return (int)((shell.display.hidden>>XZ_SHELL_IND_QUANTIZE)&1);
 case XZ_SHELL_ITEM_BYPASS_BUTTON:return (int)((shell.display.hidden>>XZ_SHELL_IND_BYPASS)&1);
 case XZ_SHELL_ITEM_WAVE_TITLES:return (int)((shell.display.hidden>>XZ_SHELL_IND_WAVE_TITLES)&1);
 default:return -1;
 }
}
/* Lock-free publication of xz_shell_runtime_look(): UI refreshes on gui_task (RR 24) read this without
   blocking behind the display presenter's shell mutex (FIFO 26). Under mutex. */
static void look_publish_locked(void) {
 uint32_t packed=1u|(((uint32_t)look_current(XZ_SHELL_SET_WAVE_COLOR)&7u)<<1)|
  (((uint32_t)look_current(XZ_SHELL_ITEM_USB_COLORS)&3u)<<4);
 for(int i=XZ_UI_LOOK_MODE_LAMPS;i<XZ_UI_LOOK_ITEMS;i++)
  if(look_current(look_item(i))==1)packed|=1u<<(8+i);
 __atomic_store_n(&look_published,packed,__ATOMIC_RELEASE);
}
/* The panel sets its own twin of WAVEFORM COLOURS (wave_mode) in the same action, and the shell queues its exact colour choice for persistence. */
static int look_apply_locked(int item, int choice) {
 switch(item){
 case XZ_SHELL_SET_WAVE_COLOR:
  if(choice<XZ_SHELL_WAVE_BLUE||choice>XZ_SHELL_WAVE_STEMS){refuse();return 0;}
  xz_shell_restore_setting(&shell,XZ_SHELL_SET_WAVE_COLOR,choice);save_display(XZ_SHELL_SET_WAVE_COLOR,choice);
  xz_shell_restore_setting(&shell,XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_TILE);save_display(XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_TILE);
  break;
 case XZ_SHELL_ITEM_USB_COLORS:
  if(choice<XZ_SHELL_USB_COLORS_ALL||choice>XZ_SHELL_USB_COLORS_OFF){refuse();return 0;}
  xz_shell_restore_setting(&shell,item,choice);save_display(item,choice);break;
 case XZ_SHELL_ITEM_MODE_LAMPS:case XZ_SHELL_ITEM_QUANTIZE_LAMP:case XZ_SHELL_ITEM_BYPASS_BUTTON:case XZ_SHELL_ITEM_WAVE_TITLES:
  if(choice!=0&&choice!=1){refuse();return 0;}
  xz_shell_restore_setting(&shell,item,choice);save_display(item,choice);break;
 default:refuse();return 0;
 }
 look_publish_locked();dirty_flag=1;return 1;
}
static void ui_action_locked(int kind, int deck, int index, float value, uint32_t now) {
 /* A stem level slide replaces the same stem's unsent level instead of queueing every step. */
 if(kind==XZ_UI_LEVEL||kind==XZ_UI_SHELL_DISPLAY||kind==XZ_UI_SHELL_BROWSE_COLUMNS)for(int i=0;i<ui_action_count;i++)if(ui_actions[i].kind==kind&&ui_actions[i].deck==deck&&ui_actions[i].index==index){ui_actions[i].value=value;return;}
 if(ui_action_count>=8){refuse();return;}
 ui_actions[ui_action_count].kind=kind;ui_actions[ui_action_count].deck=deck;ui_actions[ui_action_count].index=index;ui_actions[ui_action_count].value=value;ui_action_count++;
 __atomic_or_fetch(&ui_requests,XZ_SHELL_UI_ACTION,__ATOMIC_ACQ_REL);ui_requests_at=now?now:1;
}
/* An ABLETON LINK touch is still waiting for ui_runtime.c (the stale-request notice names it). */
static int ableton_queued_locked(void) {
 for(int i=0;i<ui_action_count;i++)if(ui_actions[i].kind==XZ_UI_ABLETON_LINK)return 1;
 return 0;
}
/* PLAY's ABLETON LINK control (XZ_SHELL_ACT_ABLETON_LINK): the NETWORK row's own action, which ui_runtime.c's
   apply() runs on the input thread right after this call (the setting, xz_link_runtime_set_enabled, the settings
   save). The control shows the result once the Link runtime publishes it, never a guess. */
static void ableton_action_locked(int32_t value, uint32_t now) {
 if((uint32_t)value<=1u&&ui_action_count<8){ui_action_locked(XZ_UI_ABLETON_LINK,-1,0,(float)value,now);return;}
 refuse();notice_locked(now,"ABLETON LINK DID NOT CHANGE: TRY AGAIN");
}
/* SET_MOD from MY SETTINGS > WAVEFORM: the panel action that item stands for. */
static void look_set_locked(int id, int choice, uint32_t now) {
 switch(id){
 case LOOK_INTERFACE:
  if(choice==0||choice==1)
   ui_action_locked(XZ_UI_SET_INTERFACE,-1,choice==0?XZ_UI_INTERFACE_MODERN:XZ_UI_INTERFACE_CLASSIC,0,now);
  else refuse();
  return;
 case LOOK_MODE_LAMPS:case LOOK_QUANTIZE_LAMP:case LOOK_BYPASS:case LOOK_WAVE_TITLES:{
  int item=id==LOOK_MODE_LAMPS?XZ_SHELL_ITEM_MODE_LAMPS:id==LOOK_QUANTIZE_LAMP?XZ_SHELL_ITEM_QUANTIZE_LAMP:
   id==LOOK_BYPASS?XZ_SHELL_ITEM_BYPASS_BUTTON:XZ_SHELL_ITEM_WAVE_TITLES;
  if(choice==0||choice==1){xz_shell_restore_setting(&shell,item,choice);save_display(item,choice);look_publish_locked();}else refuse();
  return;}
 case LOOK_THEME:if(choice==0)ui_action_locked(XZ_UI_SET_MODERN_THEME,-1,choice,0,now);else refuse();return;
 case LOOK_WAVE:
  if(choice>=0&&choice<3){
   ui_action_locked(XZ_UI_WAVE_MODE,-1,choice,0,now);
   if(choice==2){xz_shell_restore_setting(&shell,XZ_SHELL_SET_WAVE_COLOR,XZ_SHELL_WAVE_STEMS);xz_shell_restore_setting(&shell,XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_TILE);save_display(XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_TILE);}
   else if(choice==1){xz_shell_restore_setting(&shell,XZ_SHELL_SET_WAVE_COLOR,XZ_SHELL_WAVE_3BAND);xz_shell_restore_setting(&shell,XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_TILE);save_display(XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_TILE);}
   else {xz_shell_restore_setting(&shell,XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_ALL);save_display(XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_ALL);}
   look_publish_locked();dirty_flag=1;
  }else refuse();
  return;
 case LOOK_KEY_FORMAT:if(choice>=0&&choice<3)ui_action_locked(XZ_UI_KEY_FORMAT,-1,choice,0,now);else refuse();return;
 case LOOK_KEY_FEEDBACK:ui_action_locked(XZ_UI_KEY_FEEDBACK,-1,0,choice?1.f:0.f,now);return;
 case LOOK_TRAFFIC:ui_action_locked(XZ_UI_BROWSE_TRAFFIC,-1,0,choice?1.f:0.f,now);return;
 case LOOK_STEM_LAYOUT:{
  /* The STEMS action steps to the next layout in the cycle: step from the current one to the choice. */
  int from=stem_cycle_position(last_input.stems_overlay);
  if(choice<0||choice>=XZ_SHELL_STEM_LAYOUTS||from<0){refuse();return;}
  for(int steps=(choice-from+XZ_SHELL_STEM_LAYOUTS)%XZ_SHELL_STEM_LAYOUTS;steps>0;steps--)ui_action_locked(XZ_UI_STEMS_OVERLAY,-1,0,0,now);
  return;
 }
 case LOOK_DRUMS:case LOOK_HARMONICS:case LOOK_VOCALS:
  if(choice>=0&&choice<9)ui_action_locked(XZ_UI_STEM_COLOR,-1,id-LOOK_DRUMS,(float)choice,now);else refuse();
  return;
 default:refuse();return;
 }
}
/* There is one MODS menu, ui_runtime.c's panel (ui/ui.h), in both interfaces. The shell's own MODS screen is
   UTILITY, the player's own settings; its rail lists the panel's sections after it, and picking one opens the
   panel on that section (XZ_SHELL_ACT_OPEN_MODS). */
#include "shell/utility_sections.h"
static int mods_page=-1; /* under mutex: the page OPEN_MODS asked for */
static int mods_open_flag;
/* TIME MODE, AUTO CUE, the stock UTILITY items and VERSION. */
#define SETTING_ROWS (2+XZ_SHUT_DEFS+1)
static struct xz_shell_setting_item setting_items[SETTING_ROWS];
static const char *setting_notes[SETTING_ROWS];
static struct xz_shell_settings_model settings_model;
static const char *const time_choices[2]={"REMAIN","TIME"};
static const char *const off_on[2]={"OFF","ON"};
/* Freed after the lock is released, once the model no longer points into them. */
#define RETIRED_LIBS (XZ_SHMEDIA_SLOTS*2)
static struct { struct xz_shlib *lib[RETIRED_LIBS]; struct xz_shlib_list *list[8]; unsigned libs, lists; } retired;
static void retire_list(struct xz_shlib_list *l) {
 if(!l)return;
 if(retired.lists<8)retired.list[retired.lists++]=l;
 else xz_shlib_list_free(l); /* unreachable in practice: callers drain after every swap */
}
static void drain_retired(void) {
 struct xz_shlib *lib[RETIRED_LIBS];struct xz_shlib_list *list[8];unsigned nl,nk;
 pthread_mutex_lock(&mutex);
 nl=retired.libs;nk=retired.lists;memcpy(lib,retired.lib,sizeof lib);memcpy(list,retired.list,sizeof list);
 retired.libs=retired.lists=0;
 pthread_mutex_unlock(&mutex);
 for(unsigned i=0;i<nk;i++)xz_shlib_list_free(list[i]);
 for(unsigned i=0;i<nl;i++)xz_shlib_free(lib[i]);
}
static int list_index(enum xz_shell_screen s) { return s==XZ_SHELL_BROWSE?L_BROWSE:s==XZ_SHELL_PLAYLIST?L_PLAYLIST:s==XZ_SHELL_SEARCH?L_SEARCH:s==XZ_SHELL_TAG_LIST?L_TAG:-1; }
/* The list the browse slot describes: the topmost list on the shell's stack, else BROWSE. */
static int shown_list(int *view) {
 for(int i=shell.depth-1;i>=0;i--){int k=list_index(shell.stack[i].screen);if(k>=0){if(view)*view=i;return k;}}
 if(view)*view=-1;
 if(shell.browse_return.depth>=2&&shell.browse_return.depth<=XZ_SHELL_STACK&&browse_source>=0&&
    shell.browse_return.media_generation==usb[browse_source].generation&&
    !strcmp(shell.browse_return.source,slot_browse_name(browse_source))){
  int k=list_index(shell.browse_return.stack[shell.browse_return.depth-1].screen);
  if(k>=0)return k;
 }
 return L_BROWSE;
}
static void list_reset(struct list_slot *ls, int k) {
 retire_list(ls->result);
 xz_extra_order_release(ls->order);
 memset(ls,0,sizeof *ls);
 ls->req.screen=list_screen[k];
 ls->req.category=k==L_PLAYLIST?XZ_SHELL_CAT_PLAYLIST:XZ_SHELL_CAT_TRACK;
 ls->source=-1;
}
/* The playlist folder the shown PLAYLIST list is in: the open level when it is a folder, else the level
   above it (an open playlist's folder); 0 = the top. */
static uint32_t open_folder(int slot) {
 int k=shown_list(NULL);const struct xz_shlib_request *r=&lists[k].req;
 if(slot<0||!usb[slot].lib||lists[k].source!=slot||r->category!=XZ_SHELL_CAT_PLAYLIST)return 0;
 for(int d=r->depth;d>0;d--){
  uint32_t id=r->path[d-1];
  if(xz_shlib_playlist_is_folder(usb[slot].lib,id)==1)return id;
  /* A shell-made playlist folder does not exist (NEW makes playlists): keep walking up. */
 }
 return 0;
}
/* The window starts over; fill_browse moves it to the rows on screen once the new list is there. */
static void list_rebuild(struct list_slot *ls) { ls->wanted++;ls->window_start=0;ls->keep_shown=0;xz_wake_set(&wake); }
static void choose_source(void) {
 if(browse_source>=0&&browse_source<XZ_SHMEDIA_SLOTS&&usb[browse_source].lib)return;
 browse_source=-1;
 for(int s=0;s<XZ_SHMEDIA_SLOTS;s++)if(usb[s].lib){browse_source=s;return;}
}

/* Tracks played a minute on DECK 1/2 since the stick was mounted (stock starts a new history at each
   connection), per stick: the browse rows' PLAYED marks with the sidecar's marked-as-played. */
#define PLAYED_CAP 1024
static struct { int slot; uint32_t id; } played[PLAYED_CAP];
static unsigned played_n;
static void played_add(int slot, uint32_t id) {
 for(unsigned i=0;i<played_n;i++)if(played[i].slot==slot&&played[i].id==id)return;
 if(played_n<PLAYED_CAP){played[played_n].slot=slot;played[played_n].id=id;played_n++;}
}
static struct xz_shrt_history played_history[XZ_SHELL_NATIVE_DECKS]; /* under mutex: each native deck's minute of play */
static int played_has(int slot, uint32_t id) {
 for(unsigned i=0;i<played_n;i++)if(played[i].slot==slot&&played[i].id==id)return 1;
 return 0;
}

/* ---- model slots ---- */
#define BF(f) (1u<<XZ_SHELL_BF_##f)
/* Row previews (BROWSE PREVIEW column): each track's PWV6 binned to PREVIEW_COLS, kept for the last
   PREVIEW_CACHE tracks shown. fill_browse lists the window's tracks that have none; the worker reads them one
   per pass. Entries are fixed storage under the mutex, so a row never points at freed memory. */
#define PREVIEW_COLS 96
#define PREVIEW_CACHE 96
static struct preview { int slot, state; uint32_t id, used, n; struct xz_shell_column col[PREVIEW_COLS]; } previews[PREVIEW_CACHE];
static struct { int slot; uint32_t id[XZ_SHELL_BROWSE_WINDOW]; int n; } preview_want; /* under mutex */
static uint32_t preview_clock;
static uint32_t preview_reads;
static int browse_stems_available(int slot,const char *track);
/* CUE/LOOP LIST of the highlighted track (BF_CUES): the analysis file's memory points with comments, kept
   for the last CUE_CACHE tracks; the worker reads a missing one. Fixed storage under the mutex. */
#define CUE_CACHE 4
#define CUE_POINTS 32
static struct cue_cache { int slot, state; uint32_t id, used; int n; struct xz_shana_cue c[CUE_POINTS]; } cue_cache[CUE_CACHE];
static struct xz_shell_cue_entry cue_entries[CUE_POINTS];
static struct { int pending, slot; uint32_t id; } cue_want;
static struct cue_cache *cue_find(int slot, uint32_t id) {
 for(int i=0;i<CUE_CACHE;i++)if(cue_cache[i].state&&cue_cache[i].slot==slot&&cue_cache[i].id==id)return &cue_cache[i];
 return NULL;
}
static struct preview *preview_find(int slot, uint32_t id) {
 for(int i=0;i<PREVIEW_CACHE;i++)if(previews[i].state&&previews[i].slot==slot&&previews[i].id==id)return &previews[i];
 return NULL;
}
/* Under mutex. "This track has none" was the older index's answer: with a new one the rows ask again. */
static void forget_none_locked(int slot) {
 for(int i=0;i<PREVIEW_CACHE;i++)if(previews[i].state<0&&previews[i].slot==slot)previews[i].state=0;
 for(int i=0;i<CUE_CACHE;i++)if(cue_cache[i].state<0&&cue_cache[i].slot==slot)cue_cache[i].state=0;
}
/* Under mutex. The browse stick's MY TAGs for the FILTER panel (exportExt.pdb, shell_library.h): the tags that
   carry tracks, in rekordbox's order, at most 32 (the shell's bit mask). Names are copied: the library may go. */
#define PUB_TAGS 32
static struct xz_shell_my_tag pub_tags[PUB_TAGS];
static char pub_tag_names[PUB_TAGS][64];
static int pub_tag_count;
static void publish_tags_locked(const struct xz_shlib *lib) {
 pub_tag_count=0;
 for(uint32_t i=0;lib&&i<xz_shlib_tag_count(lib)&&pub_tag_count<PUB_TAGS;i++){
  const struct xz_shlib_tag *t=xz_shlib_tag_at(lib,i);
  if(!t||!t->tracks)continue;
  snprintf(pub_tag_names[pub_tag_count],sizeof pub_tag_names[0],"%s",xz_shlib_text(lib,t->name));
  pub_tags[pub_tag_count]=(struct xz_shell_my_tag){t->id,pub_tag_names[pub_tag_count]};pub_tag_count++;
 }
}
/* Under mutex. TRACK FILTER's conditions belong to each USB device (XZ manual p.79): the shell's filter is put
   away when the browse source changes and the other stick's comes back (a new mount starts with none). */
static struct xz_shell_filter stick_filter[XZ_SHMEDIA_SLOTS];
static uint32_t stick_filter_generation[XZ_SHMEDIA_SLOTS];
static int filter_slot=-1;
static void apply_filter(int on);
static void filter_follow_source_locked(void) {
 if(browse_source==filter_slot)return;
 if(filter_slot>=0){stick_filter[filter_slot]=shell.filter;stick_filter_generation[filter_slot]=usb[filter_slot].generation;}
 memset(&shell.filter,0,sizeof shell.filter);
 if(browse_source>=0&&stick_filter_generation[browse_source]&&stick_filter_generation[browse_source]==usb[browse_source].generation)
  shell.filter=stick_filter[browse_source];
 filter_slot=browse_source;
 if(browse_source>=0)publish_tags_locked(usb[browse_source].lib);
 apply_filter(!shell.filter.off&&xz_shell_filter_conditions(&shell.filter));
}
static void fill_browse(struct xz_shlib *lib) {
 filter_follow_source_locked();
 int view,k=shown_list(&view);
 struct list_slot *ls=&lists[k];
 if(ls->source!=browse_source){
  /* Another USB: keep the category and query, start at its top level. */
  retire_list(ls->result);xz_extra_order_release(ls->order);ls->order=NULL;ls->result=NULL;ls->source=browse_source;ls->req.depth=0;ls->requested=0;
 }
 if(!ls->requested){ls->requested=1;list_rebuild(ls);}
 memset(&browse,0,sizeof browse);
 browse.media_generation=browse_source>=0?usb[browse_source].generation:0;
 browse.screen=list_screen[k];
 browse.source_name=slot_browse_name(browse_source);
 browse.known=BF(SOURCE)|BF(CATEGORY);
 browse.category_known=(1u<<XZ_SHELL_CAT_COUNT)-1u;
 browse.category_available=xz_shlib_categories();
 /* A stick listed by folder: FOLDER and TRACK only (the rest is left out, not drawn dead); it opens on its folders. */
 browse.by_folder=xz_shlib_by_folder(lib);
 if(browse.by_folder){
  browse.category_known=browse.category_available=xz_shlib_categories_of(lib);
  if(ls->req.screen==XZ_SHELL_BROWSE&&!((browse.category_available>>ls->req.category)&1u)){
   retire_list(ls->result);xz_extra_order_release(ls->order);ls->order=NULL;ls->result=NULL;ls->keep_shown=0;
   ls->req.category=XZ_SHELL_CAT_FOLDER;ls->req.depth=0;list_rebuild(ls);
  }
  browse.stick_reading=browse_source>=0&&(folder_reading(browse_source)||xz_shlib_folders_unread(lib)>0);
 }
 browse.category=ls->req.category;
 {static const struct xz_shlib *tags_of;static uint32_t tags_generation;
  if(tags_of!=lib||tags_generation!=browse.media_generation){tags_of=lib;tags_generation=(uint32_t)browse.media_generation;publish_tags_locked(lib);}
  browse.my_tags=pub_tags;browse.my_tag_count=pub_tag_count;browse.known|=BF(MY_TAGS);}
 const struct xz_shlib_list *l=ls->built==ls->wanted||ls->keep_shown?ls->result:NULL;
 if(!l)return; /* still building: rows draw blank under the right title */
 browse.folder_unread=browse.by_folder&&l->folder_unread;
 browse.known|=BF(LEVEL)|BF(LIST)|BF(TOTAL)|BF(COLUMNS)|BF(SORT);
 browse.category=l->category;
 browse.level_name=l->names+l->level_name;browse.depth=l->depth;
 if(l->has_parent){browse.parent_name=l->names+l->parent_name;browse.known|=BF(PARENT);}
 browse.list_id=l->list_id;browse.total=l->total;
 if(l->folders||browse.by_folder){browse.columns[0]=XZ_SHELL_COL_TITLE;browse.column_count=1;}
 else{
  static const enum xz_shell_browse_column track_columns[5]={XZ_SHELL_COL_NUMBER,XZ_SHELL_COL_TITLE,XZ_SHELL_COL_ARTIST,XZ_SHELL_COL_BPM,XZ_SHELL_COL_KEY};
  memcpy(browse.columns,track_columns,sizeof track_columns);browse.column_count=5;
 }
 browse.sort_column=(enum xz_shell_browse_column)l->sort_column;browse.sort_descending=l->sort_descending;
 if(l->letter_count){browse.letters=l->letters;browse.letter_count=l->letter_count;}
 int32_t start=ls->window_start;
 /* The rows on screen are always in the window. A rebuilt list (BACK, TAG TRACK, an edit, a filter) starts its window
    at 0 while the screen returns to its place deep in the list; the shell asks for a window on input only, so those
    rows stayed blank until the DJ touched something. */
 if(view>=0){
  int on_top=view==shell.depth-1,shown=xz_shell_browse_rows_visible(&shell);
  int32_t top=on_top?xz_shell_browse_first_row(&shell,&browse):shell.stack[view].scroll,end=top+shown;
  if(end>l->total)end=l->total;
  if(end>top&&(top<start||end>start+XZ_SHELL_BROWSE_WINDOW))start=top-(XZ_SHELL_BROWSE_WINDOW-shown)/2;
 }
 if(start>l->total-XZ_SHELL_BROWSE_WINDOW)start=l->total-XZ_SHELL_BROWSE_WINDOW;
 if(start<0)start=0;
 ls->window_start=start;
 uint32_t on_deck[2]={0,0};unsigned on_known=0;
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)if(loaded[d].known){
  on_known|=1u<<d;
  if(deck_library_slot(d,&loaded[d])==browse_source)on_deck[d]=loaded[d].id;
 }
 browse.window_start=start;
 browse.window_count=xz_shlib_window(lib,l,start,on_deck,on_known,rows);
 for(int i=0;i<browse.window_count;i++)if(rows[i].kind==XZ_SHELL_ROW_TRACK){
  /* PLAYED: loaded this session or marked PLAYED here, unless marked UNPLAYED here (sidecar). */
  const struct xz_shpl_set *e=&edits[browse_source];
  rows[i].played=(played_has(browse_source,rows[i].id)||xz_shpl_list_has(e,XZ_SHPL_PLAYED,rows[i].id))&&
   !xz_shpl_list_has(e,XZ_SHPL_UNPLAYED,rows[i].id);
  rows[i].known|=1u<<XZ_SHELL_RF_PLAYED;
  const struct xz_shlib_track *track=xz_shlib_track(lib,rows[i].id);
  int stems=track?browse_stems_available(browse_source,xz_shlib_text(lib,track->file_path)):-1;
  if(stems>=0){rows[i].stems_available=stems;rows[i].known|=1u<<XZ_SHELL_RF_STEMS;}
  rows[i].tagged=xz_shpl_list_has(e,XZ_SHPL_TAG_LIST,rows[i].id);rows[i].known|=1u<<XZ_SHELL_RF_TAGGED;
  if(browse.by_folder){const struct finfo *fi=finfo_find(browse_source,rows[i].id);
   if(fi&&fi->state>0&&fi->info.duration_ms){rows[i].duration_ms=(int32_t)fi->info.duration_ms;rows[i].known|=1u<<XZ_SHELL_RF_DURATION;}}
  if(track&&track->artwork_path&&browse_source>=0&&usb[browse_source].root[0]){
   int side=0;
   const uint16_t *px=lookup_art_buf(browse_source,usb[browse_source].generation,rows[i].id,usb[browse_source].root,
    xz_shlib_text(lib,track->artwork_path),XZ_SHART_KIND_THUMB,&row_art_key[row_art_at(start+i)],row_art[row_art_at(start+i)],
    XZ_SHART_THUMB_SIDE*XZ_SHART_THUMB_SIDE,&side);
   if(px&&side>0){rows[i].artwork=px;rows[i].artwork_side=side;rows[i].known|=1u<<XZ_SHELL_RF_ARTWORK;}
  }
 }
 preview_want.slot=browse_source;preview_want.n=0;
 for(int i=0;model.browse_preview&&i<browse.window_count;i++)if(rows[i].kind==XZ_SHELL_ROW_TRACK){
  struct preview *p=preview_find(browse_source,rows[i].id);
  if(!p){if(preview_want.n<XZ_SHELL_BROWSE_WINDOW)preview_want.id[preview_want.n++]=rows[i].id;continue;}
  p->used=++preview_clock;
  if(p->state>0){rows[i].preview=p->col;rows[i].preview_count=p->n;rows[i].known|=1u<<XZ_SHELL_RF_PREVIEW;}
 }
 if(preview_want.n)xz_wake_set(&wake);
 /* The highlighted track's memory points. */
 {int cursor=view>=0?shell.stack[view].cursor:-1;
  if(cursor>=0&&cursor<l->total&&l->kind[cursor]==XZ_SHELL_ROW_TRACK&&browse.by_folder)finfo_ask_locked(browse_source,l->id[cursor]);
  if(cursor>=0&&cursor<l->total&&l->kind[cursor]==XZ_SHELL_ROW_TRACK){
   uint32_t id=l->id[cursor];struct cue_cache *c=cue_find(browse_source,id);
   if(!c){if(!cue_want.pending||cue_want.id!=id||cue_want.slot!=browse_source){cue_want.pending=1;cue_want.slot=browse_source;cue_want.id=id;xz_wake_set(&wake);}}
   else{
    c->used=++preview_clock;
    if(c->state>0){
     for(int i=0;i<c->n;i++)cue_entries[i]=(struct xz_shell_cue_entry){c->c[i].loop,c->c[i].ms,c->c[i].end_ms,c->c[i].rgb,c->c[i].comment[0]?c->c[i].comment:NULL};
     browse.cue_track=id;browse.cues=cue_entries;browse.cue_count=c->n;browse.known|=BF(CUES);
    }
   }
  }}
 browse.rows=rows;
 /* Sort keys and column choices: every column the rows carry. Columns: the chosen mask in enum order. */
 browse.sort_keys=browse.column_choices=browse.by_folder?1u<<XZ_SHELL_COL_TITLE:xz_shlib_sort_keys();
 browse.known|=BF(SORT_KEYS)|BF(COLUMN_CHOICES);
 if(column_mask&&!l->folders&&!browse.by_folder){
  browse.column_count=0;
  for(int c=0;c<XZ_SHELL_COL_COUNT&&browse.column_count<XZ_SHELL_BROWSE_COLUMNS;c++)
   if(((column_mask|(1u<<XZ_SHELL_COL_TITLE))>>c)&1u)browse.columns[browse.column_count++]=(enum xz_shell_browse_column)c;
 }
 /* Playlist editing: what this list allows, the edited marks and the ADD TO PLAYLIST targets. */
 if(model.capabilities&XZ_SHELL_CAP_PLAYLIST_EDIT&&l->category==XZ_SHELL_CAT_PLAYLIST&&ls->req.screen!=XZ_SHELL_SEARCH){
  if(l->folders)browse.edit=XZ_SHELL_EDIT_PLAYLISTS;
  else if(ls->req.depth>0){browse.edit=XZ_SHELL_EDIT_TRACKS;browse.edit_playlist=ls->req.path[ls->req.depth-1];}
  if(browse.edit)browse.known|=BF(EDIT);
 }
 for(int i=0;i<browse.window_count;i++)if(rows[i].kind==XZ_SHELL_ROW_FOLDER&&l->category==XZ_SHELL_CAT_PLAYLIST){
  const struct xz_shpl *e=xz_shpl_find(&edits[browse_source],rows[i].id);
  if(e&&(e->created||e->renamed||e->has_tracks))rows[i].known|=1u<<XZ_SHELL_RF_EDITED;
 }
 if(model.capabilities&XZ_SHELL_CAP_PLAYLIST_EDIT){
  browse.playlists=refs[browse_source].list;browse.playlist_count=refs[browse_source].n;browse.known|=BF(PLAYLISTS);
 }
}
static void fill_extra_info(void); /* DECK 3 and 4, beside extra_refresh_locked */
static int extra_library_slot(int i);
static void fill_info(void) {
 memset(&info_model,0,sizeof info_model);
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  struct xz_shell_info_track *t=&info_model.deck[d];
  if(!loaded[d].known)continue;
  if(!settled(&loaded[d])){
   /* Empty (id 0) is known; a load in progress is not. */
   if(loaded[d].state!=7&&loaded[d].state!=9&&!loaded[d].id){t->known=XZ_SHELL_KNOWN(XZ_SHELL_I_LOADED);}
   continue;
  }
  int slot=deck_library_slot(d,&loaded[d]);uint32_t raw_id=loaded[d].id;
  if(slot>=0&&xz_shlib_info(usb[slot].lib,raw_id,slot_physical(slot)?XZ_SHELL_SRC_USB2:XZ_SHELL_SRC_USB1,t)){
   t->loaded=1;t->known|=XZ_SHELL_KNOWN(XZ_SHELL_I_LOADED);
   t->rating_writable=stock_edit_ready(XZ_SHRT_CMD_RATING); /* stock's INFO rating edit for this deck */
   if(!(model.capabilities&XZ_SHELL_CAP_BROWSE))t->links=0;
   const struct xz_shlib_track *trk=xz_shlib_track(usb[slot].lib,raw_id);
   if(trk&&trk->artwork_path&&usb[slot].root[0]){
    int side=0;
    const uint16_t *px=lookup_art_buf(slot,usb[slot].generation,raw_id,usb[slot].root,
     xz_shlib_text(usb[slot].lib,trk->artwork_path),XZ_SHART_KIND_COVER,&deck_art_key[d],deck_art[d],
     XZ_SHART_COVER_SIDE*XZ_SHART_COVER_SIDE,&side);
    if(px&&side>0){t->artwork=px;t->artwork_side=side;t->known|=XZ_SHELL_KNOWN(XZ_SHELL_I_ARTWORK);}
   }
  }
 }
 fill_extra_info();
 /* The highlighted row of the list under INFO. */
 int view,k=shown_list(&view);
 const struct list_slot *ls=&lists[k];
 const struct xz_shlib_list *l=ls->built==ls->wanted?ls->result:NULL;
 if(view>=0&&l&&browse_source>=0&&usb[browse_source].lib){
  int cursor=shell.stack[view].cursor;
  if(cursor>=0&&cursor<l->total&&l->kind[cursor]==XZ_SHELL_ROW_TRACK&&
     xz_shlib_info(usb[browse_source].lib,l->id[cursor],slot_physical(browse_source)?XZ_SHELL_SRC_USB2:XZ_SHELL_SRC_USB1,&info_model.highlight)){
   const struct xz_shlib_track *trk=xz_shlib_track(usb[browse_source].lib,l->id[cursor]);
   if(trk&&trk->artwork_path&&usb[browse_source].root[0]){
    int side=0;
    const uint16_t *px=lookup_art_buf(browse_source,usb[browse_source].generation,l->id[cursor],usb[browse_source].root,
     xz_shlib_text(usb[browse_source].lib,trk->artwork_path),XZ_SHART_KIND_COVER,&highlight_art_key,highlight_art,
     XZ_SHART_COVER_SIDE*XZ_SHART_COVER_SIDE,&side);
    if(px&&side>0){info_model.highlight.artwork=px;info_model.highlight.artwork_side=side;info_model.highlight.known|=XZ_SHELL_KNOWN(XZ_SHELL_I_ARTWORK);}
   }
   info_model.has_highlight=1;
  }
 }
}
static uint8_t extra_decks_from(int source); /* bits of decks 3 and 4 that hold a track of this source */
/* The drives of a port behind a hub, for the SOURCE picker; a port with one drive has no picker. */
static void fill_hub(int phys) {
 struct xz_shell_hub *hub=&source_model.hub[phys];
 static const uint32_t palette[XZ_SHMEDIA_PORT_DRIVES]={0x3b82f6u,0xf59e0bu,0x10b981u,0xa855f7u,0xec4899u};
 hub->current=-1;
 if(!((__atomic_load_n(&media_hub_ports,__ATOMIC_ACQUIRE)>>phys)&1u)||port_drives(phys)<2)return;
 hub->drives=hub_drives_pub[phys];
 for(int k=0;k<XZ_SHMEDIA_PORT_DRIVES;k++){
  int s=xz_shmedia_port_slot(phys,k);
  if(usb[s].status==USB_NONE)continue;
  struct xz_shell_hub_drive *hd=&hub_drives_pub[phys][hub->count];char *name=hub_drive_names[phys][hub->count];
  memset(hd,0,sizeof *hd);
  hd->slot=s;hd->ready=usb[s].lib!=NULL;hd->loading=usb[s].status==USB_LOADING;
  hd->stock=stock_slot[phys]==s;
  hd->ejecting=eject.busy&&eject.slot==s;
  hd->label=slot_display_name(s);
  hd->color=drive_dj[s].has_accent?drive_dj[s].accent:palette[k];
  if(drive_dj[s].name[0])snprintf(name,sizeof hub_drive_names[0][0],"%s",drive_dj[s].name);
  else if(!xz_shmedia_mount_name(usb[s].media.root,name,sizeof hub_drive_names[0][0]))name[0]=0;
  hd->name=name;
  hd->tracks=usb[s].lib?(int32_t)usb[s].tracks:-1;
  for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)if(settled(&loaded[d])&&deck_library_slot(d,&loaded[d])==s)hd->decks|=(uint8_t)(1u<<d);
  hd->decks|=extra_decks_from(s+1);
  if(browse_source==s)hub->current=hub->count;
  hub->count++;
 }
}
/* The drive a port's tile stands for: the one browsed, else stock's, else the first one there. */
static int tile_slot(int phys) {
 if(browse_source>=0&&slot_physical(browse_source)==phys&&usb[browse_source].status!=USB_NONE)return browse_source;
 if(stock_slot[phys]>=0&&usb[stock_slot[phys]].status!=USB_NONE)return stock_slot[phys];
 for(int n=0;n<XZ_SHMEDIA_PORT_DRIVES;n++)if(usb[xz_shmedia_port_slot(phys,n)].status!=USB_NONE)return xz_shmedia_port_slot(phys,n);
 return phys;
}
static void fill_source(void) {
 memset(&source_model,0,sizeof source_model);model.idle_logo=NULL;model.idle_dj_name=NULL;
 for(int i=0;i<2;i++){
  struct xz_shell_device *d=&source_model.device[i];
  d->known=1u<<XZ_SHELL_D_STATUS;
  int rep=tile_slot(i);
  if(usb[rep].status!=USB_NONE&&port_drives(i)>1){
   if(drive_dj[rep].name[0]){d->name=drive_dj[rep].name;d->known|=1u<<XZ_SHELL_D_NAME;}
  }else if(usb[rep].status!=USB_NONE){
   if(source_logo_ready[i])d->logo=source_logo[i];
   for(int n=0;n<last_input.dj_count;n++)if(last_input.dj[n].usb==i&&last_input.dj[n].stick_active&&!last_input.dj[n].damaged){
    d->profile_name=last_input.dj[n].name;d->name=d->profile_name;d->known|=1u<<XZ_SHELL_D_NAME;break;
   }
   if(d->logo&&(!model.idle_logo||slot_physical(browse_source)==i)){model.idle_logo=d->logo;model.idle_dj_name=d->profile_name;}
  }
  d->status=usb[rep].lib?XZ_SHELL_DEVICE_READY:usb[rep].status==USB_LOADING?XZ_SHELL_DEVICE_LOADING:
   usb[rep].status==USB_ERROR?XZ_SHELL_DEVICE_UNREADABLE:usb_plain[i]?XZ_SHELL_DEVICE_STOCK:XZ_SHELL_DEVICE_NOT_CONNECTED;
  if(usb[rep].lib){d->tracks=(int32_t)usb[rep].tracks;d->known|=1u<<XZ_SHELL_D_TRACKS;}
  if(usb[rep].lib&&xz_shlib_by_folder(usb[rep].lib)){
   d->by_folder=xz_shlib_by_folder(usb[rep].lib);
   d->reading=folder_reading(rep)||xz_shlib_folders_unread(usb[rep].lib)>0;
  }
  if(usb[rep].space_known){d->free_bytes=usb[rep].free_bytes;d->total_bytes=usb[rep].total_bytes;d->known|=(1u<<XZ_SHELL_D_FREE)|(1u<<XZ_SHELL_D_TOTAL);}
 }
 for(int p=0;p<2;p++)fill_hub(p);
 /* LINK and COMPUTER are not browsed here: they open in the CLASSIC browser through the stock key, when
    ui_runtime.c holds its handler (a push on the tile, or the LINK key pressed while SOURCE shows LINK). */
 for(int which=0;which<2;which++)if(xz_ui_runtime_stock_source_key&&xz_ui_runtime_stock_source_key(which,0)==1){
  struct xz_shell_device *d=&source_model.device[which?XZ_SHELL_SRC_COMPUTER-1:XZ_SHELL_SRC_LINK-1];
  d->known=1u<<XZ_SHELL_D_STATUS;d->status=XZ_SHELL_DEVICE_STOCK;
 }
 if(browse_source>=0){source_model.current_known=1;source_model.current=slot_physical(browse_source)?XZ_SHELL_SRC_USB2:XZ_SHELL_SRC_USB1;}
 /* The top port holding the DECK 3/4 cable, when the route is up and the other port holds the music. */
 xz_shell_source_mark_loopback(&source_model,model.route_state);
}
static int util_auto_play; /* UTILITY AUTO PLAY MODE as last read; atomic, published to decks 3/4 */
static int util_load_lock; /* UTILITY LOAD LOCK as last read; atomic, published to decks 3/4 */
static int util_on_air_display=-1; /* UTILITY ON AIR DISPLAY: -1 unread, 0 OFF, 1 ON; written under mutex, atomic */
static int util_jog_ring_indicator; /* UTILITY JOG RING INDICATOR is ON as last read; atomic */
static uint32_t on_air_word; /* last stable MixerCpuCom +0x194 word (bytes 3..0 = CH1..CH4); under mutex */
static int on_air_valid; /* 1 when on_air_word came from a stable guarded read; under mutex */
static int read_on_air_word(uint32_t *out) {
 uint32_t root=0,mixer=0,value=0,again=0,check=0;
 if(!has(G_ON_AIR)||!word(ON_AIR_ROOT,&root)||!pointer(root,0x54)||!word(root+0x50,&mixer)||!pointer(mixer,0x198)||
    !word(mixer+0x194,&value)||!word(mixer+0x194,&again)||value!=again||
    !word(ON_AIR_ROOT,&check)||check!=root||!word(root+0x50,&check)||check!=mixer)return 0;
 *out=value;
 return 1;
}
static int util_hot_cue_color=-1; /* UTILITY HOT CUE COLOR: -1 unread, 0 OFF, 1 ON; atomic, for the deck 3/4 pads */
static int util_hot_cue_auto_load=-1; /* UTILITY HOT CUE AUTO LOAD getter value, -1 unread; atomic, for decks 3/4 */
static int util_auto_cue_level=-1; /* UTILITY AUTO CUE LEVEL getter value (0..7 dB levels, 8 MEMORY), -1 unread */
static int util_jog_display=-1; /* UTILITY JOG DISPLAY MODE getter value (enum xz_jd_setting), -1 unread; atomic */
static int util_slip_flashing=-1; /* UTILITY SLIP FLASHING: -1 unread, 0 OFF, 1 ON; atomic, for the deck 3/4 lamps */
static int util_needle_lock=-1; /* UTILITY NEEDLE LOCK: -1 unread (defaults to LOCK), 0 UNLOCK, 1 LOCK; atomic */
int xz_shell_runtime_needle_locked(void) { return __atomic_load_n(&util_needle_lock,__ATOMIC_ACQUIRE)!=0; }
static int slots_ready,slots_dirty;
static void publish_util_flags_locked(void) {
 static int idx_init,idx_nl,idx_ll,idx_ap,idx_hc,idx_sf,idx_jm,idx_oa,idx_ri,idx_hl,idx_al;
 if(!idx_init){
  idx_nl=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_NEEDLE_LOCK);
  idx_ll=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_LOAD_LOCK);
  idx_ap=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHRT_UTIL_ID(3));
  idx_hc=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_HOT_CUE_COLOR);
  idx_sf=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_SLIP_FLASHING);
  idx_jm=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_RT_JOG_DISPLAY_MODE);
  idx_oa=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_ON_AIR_DISPLAY);
  idx_ri=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_RT_JOG_RING_INDICATOR);
  idx_hl=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_HOT_CUE_AUTO_LOAD);
  idx_al=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_AUTO_CUE_LEVEL);
  idx_init=1;
 }
 /* NEEDLE LOCK for the play screen (an overview touch does not seek while it is set and the deck plays). */
 model.settings.needle_lock_known=idx_nl>=0&&util.known[idx_nl];
 model.settings.needle_lock=idx_nl>=0&&util.known[idx_nl]&&util.raw[idx_nl]==1;
 __atomic_store_n(&util_needle_lock,idx_nl>=0&&util.known[idx_nl]?util.raw[idx_nl]==1:-1,__ATOMIC_RELEASE);
 /* LOAD LOCK for every LOAD the shell and decks 3/4 receive (stock's own receiver refuses decks 1/2 too). */
 int load_lock=idx_ll>=0&&util.known[idx_ll]&&util.raw[idx_ll]==1;
 model.settings.load_lock=load_lock;
 __atomic_store_n(&util_load_lock,load_lock,__ATOMIC_RELEASE);
 if(xz_extra_decks_set_load_lock)xz_extra_decks_set_load_lock(load_lock);
 /* AUTO PLAY MODE for decks 3/4 (manual p.120; choices OFF, ON). Sent with the quantize grid on every refresh. */
 __atomic_store_n(&util_auto_play,idx_ap>=0&&util.known[idx_ap]&&util.raw[idx_ap]==1,__ATOMIC_RELEASE);
 __atomic_store_n(&util_hot_cue_color,idx_hc>=0&&util.known[idx_hc]?util.raw[idx_hc]==1:-1,__ATOMIC_RELEASE);
 __atomic_store_n(&util_slip_flashing,idx_sf>=0&&util.known[idx_sf]?util.raw[idx_sf]==1:-1,__ATOMIC_RELEASE);
 __atomic_store_n(&util_jog_display,idx_jm>=0&&util.known[idx_jm]&&util.raw[idx_jm]>=0&&util.raw[idx_jm]<=3?(int)util.raw[idx_jm]:-1,__ATOMIC_RELEASE);
 __atomic_store_n(&util_on_air_display,idx_oa>=0&&util.known[idx_oa]?util.raw[idx_oa]==1:-1,__ATOMIC_RELEASE);
 __atomic_store_n(&util_jog_ring_indicator,idx_ri>=0&&util.known[idx_ri]&&util.raw[idx_ri]==1,__ATOMIC_RELEASE);
 __atomic_store_n(&util_hot_cue_auto_load,idx_hl>=0&&util.known[idx_hl]&&util.raw[idx_hl]>=0&&util.raw[idx_hl]<=2?(int)util.raw[idx_hl]:-1,__ATOMIC_RELEASE);
 __atomic_store_n(&util_auto_cue_level,idx_al>=0&&util.known[idx_al]&&util.raw[idx_al]>=0&&util.raw[idx_al]<=8?(int)util.raw[idx_al]:-1,__ATOMIC_RELEASE);
}
static void fill_settings(void) {
 const struct xz_shell_settings *s=&model.settings;
 setting_items[0]=(struct xz_shell_setting_item){XZ_SHELL_ITEM_TIME_MODE,XZ_SHELL_SETTING_CAT_DJ_SETTING,"TIME MODE",time_choices,2,
  s->time_mode==XZ_SHELL_TIME_ELAPSED,(s->known>>XZ_SHELL_SET_TIME_MODE)&1,xz_shrt_setting_writable(XZ_SHELL_SET_TIME_MODE,has(G_TIME_MODE),0)};
 setting_items[1]=(struct xz_shell_setting_item){XZ_SHELL_ITEM_AUTO_CUE,XZ_SHELL_SETTING_CAT_DJ_SETTING,"AUTO CUE",off_on,2,
  !!s->auto_cue,(s->known>>XZ_SHELL_SET_AUTO_CUE)&1,0};
 setting_notes[0]=NULL;setting_notes[1]=NULL;
 /* The stock UTILITY items in stock's order. QUANTIZE BEAT VALUE is one of them now (same id as before). */
 xz_shut_items(xz_shut_defs,XZ_SHUT_DEFS,util.raw,util.known,util.get_ok,util.set_ok,util.trial,setting_items+2,setting_notes+2);
 int n=2+XZ_SHUT_DEFS;
 if(util.version[0]){
  util.version_choice[0]=util.version;
  setting_items[n]=(struct xz_shell_setting_item){XZ_SHELL_ITEM_VERSION,XZ_SHELL_SETTING_CAT_INFO,"VERSION No.",util.version_choice,1,0,1,0};
  setting_notes[n++]=NULL;
 }
 settings_model=(struct xz_shell_settings_model){(uint32_t)n,setting_items,setting_notes};
 publish_util_flags_locked();
}
/* The capabilities before the per-deck ones, from the last fill_slots_locked; deck_caps_locked splits them over the
   decks the model has now. Mapping a DECK 3/4 snapshot clears both decks, caps_off included, so this runs after every
   map: a frame drawn before the next fill would otherwise offer DECK 3/4 stock's own edits (GRID beside ZOOM). */
static uint32_t shared_caps;
static uint32_t deck_caps_locked(void) {
 int lib=browse_source>=0&&usb[browse_source].lib;
 return xz_shrt_extra_caps(&model,shared_caps,lib&&load_enabled&&has(G_LOAD),lib,xz_runtime_deck_select_toggle!=NULL,xz_stock_needle_search!=NULL);
}
static int util_writable_any(void) {
 for(int i=0;i<XZ_SHUT_DEFS;i++)if(!xz_shut_reason(&xz_shut_defs[i],util.get_ok[i],util.set_ok[i],util.trial))return 1;
 return 0;
}
/* Rebuilds every slot the runtime owns. Called with full=1 after any swap/input, and full=0 from
   refresh_locked() so steady 30 Hz PLAY refreshes skip off-screen browse/info/settings rebuilds. */
static void fill_slots_impl_locked(int full) {
 int prev_source=browse_source;
 choose_source();
 struct xz_shlib *lib=browse_source>=0?usb[browse_source].lib:NULL;
 uint32_t caps=XZ_SHELL_CAP_SOURCE;
 if(has(G_TIME_MODE)||has(G_QUANTIZE)||util_writable_any())caps|=XZ_SHELL_CAP_SET_SETTING;
 if(lib)caps|=XZ_SHELL_CAP_BROWSE|XZ_SHELL_CAP_SEARCH;
 /* A stick listed by folder: no TRACK FILTER (its files carry no BPM, key, rating or tag), and no playlist, TAG LIST or
    HISTORY edits (MODERN writes nothing to a stick without a library). */
 int folders=lib&&xz_shlib_by_folder(lib);
 if(lib&&!folders)caps|=XZ_SHELL_CAP_FILTER;
 if(lib&&!folders&&!usb[browse_source].rdonly&&usb[browse_source].root[0])caps|=XZ_SHELL_CAP_PLAYLIST_EDIT|XZ_SHELL_CAP_TAG_EDIT|XZ_SHELL_CAP_HISTORY_EDIT;
 if(last_input.stem_muted_known[0]||last_input.stem_muted_known[1]||last_input.stem_muted_known[2]||last_input.stem_muted_known[3])caps|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN|XZ_SHELL_CAP_STEM_BYPASS;
 if(stock_edit_ready(XZ_SHRT_CMD_GRID))caps|=XZ_SHELL_CAP_GRID|XZ_SHELL_CAP_GRID_EDIT;
 if(lib&&load_enabled&&has(G_LOAD)&&stock_edit_ready(XZ_SHRT_CMD_CUE_SEEK))caps|=XZ_SHELL_CAP_CUE_LIST;
 shared_caps=caps;caps=deck_caps_locked();
 model.settings.writable=0;
 for(int id=0;id<XZ_SHELL_SETTING_COUNT;id++)
  if(xz_shrt_setting_writable(id,has(G_TIME_MODE),has(G_QUANTIZE)))model.settings.writable|=(uint64_t)1<<id;
 int need_full=full||!slots_ready||slots_dirty||prev_source!=browse_source||xz_shell_screen(&shell)!=XZ_SHELL_PLAY;
 if(!need_full){
  if(!lib)model.browse=NULL;
  fill_source();model.source=&source_model;
  publish_util_flags_locked();
  mod_tabs[FOUR_DECKS_TAB].attention=last_input.four_decks_attention;
  __atomic_store_n(&xz_mods_shell_proof_v1.capabilities,caps,__ATOMIC_RELAXED);
  return;
 }
 if(lib){fill_browse(lib);model.browse=&browse;}else model.browse=NULL;
 fill_source();model.source=&source_model;
 fill_settings();model.settings_screen=&settings_model;
 fill_look();model.mods=&mods_model;model.help=&help_model;
 mod_tabs[FOUR_DECKS_TAB].attention=last_input.four_decks_attention;
 model.my_settings=NULL;
 if(lib&&browse_source>=0){
  const struct xz_shms_files *f=&mys[browse_source];
  int bphys=slot_physical(browse_source);
  int writable=!mys_readonly&&!usb[browse_source].rdonly&&xz_shms_any(f);
  xz_shms_rows(f,writable,&mys_rows);
  mys_stored=(struct xz_shell_settings_model){(uint32_t)mys_rows.count,mys_rows.item,NULL};
  mys_model=(struct xz_shell_my_settings_model){.source=bphys?XZ_SHELL_SRC_USB2:XZ_SHELL_SRC_USB1,
   .source_name=slot_display_name(browse_source),.on_stick=xz_shms_any(f),.writable=writable,.stored=&mys_stored,
   .profile_active=-1,.waveform=&wave_model,.waveform_tab=LOOK_TAB,.state=mys_state[browse_source],.result=mys_result[browse_source][0]?mys_result[browse_source]:NULL};
  /* DJ profiles of this stick, from dj_runtime's view (last_input). */
  int pn=0;
  if(last_input.dj_known&&port_drives(bphys)<2)for(int i=0;i<last_input.dj_count&&i<XZ_SHELL_RUNTIME_DJ;i++){
   const struct xz_shell_runtime_dj *e=&last_input.dj[i];
   if(e->usb!=bphys)continue;
   mys_profiles[pn]=(struct xz_shell_dj_profile){e->name,e->has_accent,e->accent,e->damaged};
   if(e->stick_active)mys_model.profile_active=pn;
   if(e->locked)mys_model.profiles_switchable=0;else mys_model.profiles_switchable=1;
   mys_profile_entry[pn++]=i;
  }
  mys_model.profile_count=pn;mys_model.profiles=pn?mys_profiles:NULL;
  if(!pn)mys_model.profile_active=-1;
  model.my_settings=&mys_model;
 }
 fill_info();model.info=&info_model;
 slots_ready=1;slots_dirty=0;
 __atomic_store_n(&xz_mods_shell_proof_v1.capabilities,caps,__ATOMIC_RELAXED);
}
static void fill_slots_locked(void) { fill_slots_impl_locked(1); }

/* ---- waves (worker -> model thread) ---- */
/* A deck's wave job runs in two stages on the worker: the 3-band wave (published at once), then the
   beat grid (retried while the engine still loads it) and the stem layer. Each stage posts its parts to
   wave_ready; the model thread applies them on its next refresh. Times are monotonic. */
#define WAVE_RETRY_MS 50u      /* reader still on the previous file, or the analysis not readable yet */
#define WAVE_GIVE_UP_MS 8000u
#define GRID_RETRY_MS 250u
#define LIVE_STEM_WAVE_RETRY_MS 500u /* live stems on their way: poll for newly analysed blocks */
#define GRID_GIVE_UP_MS 6000u
enum { PART_WAVE=1u, PART_GRID=2u, PART_STEMS=4u, PART_CUES=8u, PART_PHRASES=16u, PART_HOT_NAMES=32u };
struct wave_request {
 uint32_t track_id;
 uint8_t device_kind;
 struct xz_shmedia media;
};
static struct {
 uint32_t wanted, done, retry_at;   /* wanted is bumped by the model thread on a new track */
 uint64_t requested_us;             /* when wanted was bumped (the model saw the new track) */
 struct wave_request request;       /* captured with wanted under mutex; worker takes a copy */
 /* worker only */
 uint32_t running_gen, stems_live_version; int stage, grid_done, stems_done, cues_done, prepared_checked; uint64_t ready_us;
} wave_job[XZ_SHELL_NATIVE_DECKS];
static struct {
 uint32_t gen; unsigned parts;
 struct xz_shell_column *scroll, *overview, *stems; uint8_t *stems_valid; uint32_t scroll_n, overview_n, span, stems_n, stems_span;
 struct xz_shell_beat *grid; uint32_t grid_n;
 struct xz_shell_cue cues[XZ_SHELL_MEMORY_CUES]; int cues_n;
 struct xz_phrase phrases[XZ_PHRASE_CAP]; uint32_t phrases_n;
 struct xz_shell_hot_name hot_names[XZ_SHELL_HOT_CUES];
} wave_ready[XZ_SHELL_NATIVE_DECKS];
/* The deck's memory cues as published to the model (model thread); -1 = not read. */
static struct xz_shell_cue memory_cache[XZ_SHELL_NATIVE_DECKS][XZ_SHELL_MEMORY_CUES];
static int memory_count_cache[XZ_SHELL_NATIVE_DECKS]={-1,-1};
/* The deck's phrases as published to the model, which borrows the array (model thread); 0 = none. */
static struct xz_phrase phrase_cache[XZ_SHELL_NATIVE_DECKS][XZ_PHRASE_CAP];
static uint32_t phrase_count_cache[XZ_SHELL_NATIVE_DECKS];
/* The loaded track's beat grid, the worker's own array moved in; the model borrows it (xz_shell_model_set_grid).
   A grid a deck lets go of goes on grid_retired (under mutex, linked through its own first bytes) and the worker
   frees it: a long set's grid is large enough that free() gives its pages back to the kernel, which the frame
   thread must not wait for. */
static struct xz_shell_beat *grid_cache[XZ_SHELL_NATIVE_DECKS];
static void *grid_retired;
_Static_assert(sizeof(struct xz_shell_beat)>=sizeof(void *),"a retired grid links through its first beat");
static void grid_retire_locked(struct xz_shell_beat *grid) {
 if(!grid)return;
 memcpy(grid,&grid_retired,sizeof grid_retired);grid_retired=grid;
}
/* Model thread: deck d's grid is now grid (owned from here, NULL for none) and the one before it is retired. */
static void grid_set_locked(int d, struct xz_shell_beat *grid, uint32_t count) {
 struct xz_shell_beat *old=grid_cache[d];
 grid_cache[d]=grid;xz_shell_model_set_grid(storage,d,grid,count);grid_retire_locked(old);
}
/* Worker, without the lock. */
static void grids_free(void *list) { while(list){void *next;memcpy(&next,list,sizeof next);free(list);list=next;} }
static char wave_path[XZ_SHELL_NATIVE_DECKS][XZ126_READER_PATH_MAX]; /* worker only: the file whose wave is published */
/* Worker only. The loaded track's analysis folder whose memory points are published: stock writes its DAT and EXT
   when a memory point is stored or deleted during play (MAnlz_SaveCue / MAnlz_DeleteCue), so the worker checks
   them once a second and reads the list again when they change (the marks and the countdown follow). */
#define CUE_WATCH_MS 1000u
static struct { uint32_t gen, checked; uint64_t signature; char dir[1024]; } cue_watch[XZ_SHELL_NATIVE_DECKS];
static void free_wave(int d) {
 free(wave_ready[d].scroll);free(wave_ready[d].overview);free(wave_ready[d].stems);free(wave_ready[d].stems_valid);free(wave_ready[d].grid);
 memset(&wave_ready[d],0,sizeof wave_ready[d]);
}
static void apply_waves_locked(void) {
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  if(!wave_ready[d].gen)continue;
  struct xz_shell_beat *grid=wave_ready[d].grid;wave_ready[d].grid=NULL;
  if(wave_ready[d].gen==wave_job[d].wanted){
   unsigned p=wave_ready[d].parts;
   if(p&PART_WAVE)xz_shell_model_set_wave(storage,d,wave_ready[d].scroll,wave_ready[d].scroll_n,wave_ready[d].span,
                                          wave_ready[d].overview,wave_ready[d].overview_n,wave_ready[d].span);
   if(p&PART_GRID){grid_set_locked(d,grid,wave_ready[d].grid_n);grid=NULL;}
   if(p&PART_STEMS)xz_shell_model_set_stems_partial(storage,d,wave_ready[d].stems,wave_ready[d].stems_valid,wave_ready[d].stems_n,wave_ready[d].stems_span);
   if(p&PART_CUES){memcpy(memory_cache[d],wave_ready[d].cues,sizeof memory_cache[d]);memory_count_cache[d]=wave_ready[d].cues_n;}
   if(p&PART_PHRASES){memcpy(phrase_cache[d],wave_ready[d].phrases,sizeof phrase_cache[d]);phrase_count_cache[d]=wave_ready[d].phrases_n;}
   if(p&PART_HOT_NAMES)xz_shell_model_set_hot_names(storage,d,wave_ready[d].hot_names);
  }
  grid_retire_locked(grid); /* of a track no longer wanted */
  free_wave(d);
 }
}
static int post_cues(int d, uint32_t gen, const struct xz_shell_cue *cues, int count) {
 pthread_mutex_lock(&mutex);
 int current=gen==wave_job[d].wanted;
 if(current){
  if(wave_ready[d].gen!=gen)free_wave(d);
  wave_ready[d].gen=gen;memcpy(wave_ready[d].cues,cues,sizeof wave_ready[d].cues);wave_ready[d].cues_n=count;
  wave_ready[d].parts|=PART_CUES;dirty_flag=1;
 }
 pthread_mutex_unlock(&mutex);
 return current;
}
static int post_phrases(int d, uint32_t gen, const struct xz_phrase *phrases, uint32_t count) {
 pthread_mutex_lock(&mutex);
 int current=gen==wave_job[d].wanted;
 if(current){
  if(wave_ready[d].gen!=gen)free_wave(d);
  wave_ready[d].gen=gen;memcpy(wave_ready[d].phrases,phrases,count*sizeof *phrases);wave_ready[d].phrases_n=count;
  wave_ready[d].parts|=PART_PHRASES;dirty_flag=1;
 }
 pthread_mutex_unlock(&mutex);
 return current;
}
/* Worker: the loaded track's hot cue names from its analysis folder, for decks 1 and 2 (stock's own cues carry none). */
static int post_hot_names(int d, uint32_t gen, const char *dir) {
 struct xz_shell_hot_name names[XZ_SHELL_HOT_CUES];
 (void)xz_shana_hot_names(dir,names);
 pthread_mutex_lock(&mutex);
 int current=gen==wave_job[d].wanted;
 if(current){
  if(wave_ready[d].gen!=gen)free_wave(d);
  wave_ready[d].gen=gen;memcpy(wave_ready[d].hot_names,names,sizeof names);
  wave_ready[d].parts|=PART_HOT_NAMES;dirty_flag=1;
 }
 pthread_mutex_unlock(&mutex);
 return current;
}
/* Worker: hands parts to the model thread, merging with parts it has not applied yet. Takes ownership
   of the arrays; returns 0 when the job is stale (a newer track) and the arrays were freed. */
static int post_parts(int d, uint32_t gen, unsigned parts, struct xz_shell_column *scroll, struct xz_shell_column *overview,
                      uint32_t scroll_n, uint32_t overview_n, uint32_t span, struct xz_shell_beat *grid, uint32_t grid_n,
                      struct xz_shell_column *stems, uint8_t *stems_valid, uint32_t stems_n, uint32_t stems_span) {
 pthread_mutex_lock(&mutex);
 int current=gen==wave_job[d].wanted;
 if(current){
  if(wave_ready[d].gen!=gen)free_wave(d);
  wave_ready[d].gen=gen;
  if(parts&PART_WAVE){
   free(wave_ready[d].scroll);free(wave_ready[d].overview);
   wave_ready[d].scroll=scroll;wave_ready[d].overview=overview;wave_ready[d].scroll_n=scroll_n;wave_ready[d].overview_n=overview_n;
   wave_ready[d].span=span;scroll=overview=NULL;
  }
  if(parts&PART_GRID){free(wave_ready[d].grid);wave_ready[d].grid=grid;wave_ready[d].grid_n=grid_n;grid=NULL;}
  if(parts&PART_STEMS){free(wave_ready[d].stems);free(wave_ready[d].stems_valid);wave_ready[d].stems=stems;wave_ready[d].stems_valid=stems_valid;wave_ready[d].stems_n=stems_n;wave_ready[d].stems_span=stems_span;stems=NULL;stems_valid=NULL;}
  wave_ready[d].parts|=parts;dirty_flag=1;
 }
 pthread_mutex_unlock(&mutex);
 free(scroll);free(overview);free(grid);free(stems);free(stems_valid);
 return current;
}
/* Peak of each band over each bin, after scaling the 99.5th percentile of the
   loudest band to full height (the same percentile layered_wave uses). */
static struct xz_shell_column *bin_columns(const uint8_t *bands, uint32_t count, uint32_t bins, uint32_t peak, uint32_t *out_n) {
 uint32_t n=count<bins?count:bins;
 struct xz_shell_column *out=malloc((size_t)(n?n:1)*sizeof *out);
 if(!out)return NULL;
 *out_n=xz_shrt_bin_columns(bands,count,peak,out,bins);return out;
}
static uint32_t band_peak(const uint8_t *bands, uint32_t count) { return xz_shrt_band_peak(bands,count); }
static int deck_source(unsigned deck, struct xz126_deck_source *s) {
 uint32_t engine;
 return word(XZ126_PLAY_ENGINE_CELL,&engine)&&!xz126_deck_source_read(plain_read,NULL,engine,deck,s);
}
/* The native beat grid of the loaded track, as native_clock.c reaches it: 8-byte
   records {u16 beat in bar, u16 bpm x100, u32 ms}, plus the grid offset at +0x28.
   Beat time = ms + offset (inferred from native_clock.c's phase formula). A grid past XZ_SHELL_GRID_CAP
   keeps its first beats. */
static int read_grid(unsigned deck, struct xz_shell_beat **out, uint32_t *count) {
 uint32_t engine,range[2],player,reader,impl,info,again;unsigned char grid[0x3c];
 *out=NULL;*count=0;
 if(!has(G_CLOCK)||!word(XZ126_PLAY_ENGINE_CELL,&engine)||!pointer(engine,20)||xz_read_memory(engine+12,range,8)||
    range[1]<range[0]||range[1]-range[0]>16||deck>=(range[1]-range[0])/4||!word(range[0]+deck*4,&player)||
    !pointer(player,0xcc)||!word(player+0xc8,&reader)||!pointer(reader,8)||!word(reader+4,&impl)||
    !pointer(impl,0x6a4)||!word(impl+0x6a0,&info)||!pointer(info,sizeof grid)||xz_read_memory(info,grid,sizeof grid))return 0;
 uint32_t present,begin,end,offset_raw;
 memcpy(&present,grid+0x24,4);memcpy(&offset_raw,grid+0x28,4);memcpy(&begin,grid+0x34,4);memcpy(&end,grid+0x38,4);
 int32_t offset=(int32_t)offset_raw;
 if(!present||end<=begin||(end-begin)%8||offset<-3600000||offset>3600000||!pointer(begin,end-begin))return 0;
 uint32_t n=(end-begin)/8;if(n>XZ_SHELL_GRID_CAP)n=XZ_SHELL_GRID_CAP;
 unsigned char *raw=malloc((size_t)n*8);struct xz_shell_beat *beats=malloc((size_t)n*sizeof *beats);
 if(!raw||!beats||xz_read_memory(begin,raw,(size_t)n*8)){free(raw);free(beats);return 0;}
 int ok=1;
 for(uint32_t i=0;ok&&i<n;i++){
  uint16_t bar;uint32_t ms;memcpy(&bar,raw+i*8,2);memcpy(&ms,raw+i*8+4,4);
  int64_t at=(int64_t)ms+offset;
  if(bar<1||bar>4||at<0||at>INT32_MAX||(i&&at<beats[i-1].ms))ok=0;
  else beats[i]=(struct xz_shell_beat){(int32_t)at,(uint8_t)bar};
 }
 free(raw);
 if(!ok||!word(impl+0x6a0,&again)||again!=info){free(beats);return 0;}
 *out=beats;*count=n;return 1;
}
/* ---- analysis lookup (worker only) ----
   Per mounted USB (shell_analysis.c): the track -> analysis folder index and the track -> stem bundle map,
   built when the stick appears. They are rebuilt only when the stick's analysis signature changes (its
   USBANLZ folders or stem index), or when the library of the same stick gains tracks (Device Library Plus merged
   after the export: the index is built from the library's analysis paths, so the Plus-only tracks were missing
   from it), never because export.pdb was rewritten (the deck writes its history there) and never on a plain miss:
   a miss checks the signature at most every SIGNATURE_CHECK_MS. */
#define SIGNATURE_CHECK_MS 5000u
static struct {
 struct xz_shana *index; struct xz_shana_stems *stems; char root[1024]; uint64_t signature;
 uint64_t built_us, build_us, stems_us, checked_us; uint32_t files, builds, tracks; int pending;
} analysis[XZ_SHMEDIA_SLOTS];
/* The worker is the only writer and reads without it; the DECK 3 / 4 resolver (another thread) reads index
   and root under it. Taken after mutex, never before. */
static pthread_mutex_t analysis_lock=XZ_MUTEX_INITIALIZER;
/* Called with the shell mutex, which also protects publication of the stem map. */
static int browse_stems_available(int slot,const char *track){
 if(slot<0||slot>=XZ_SHMEDIA_SLOTS||!analysis[slot].stems)return -1;
 char folder[1024];return !xz_shana_stems_find(analysis[slot].stems,track,folder,sizeof folder);
}
/* Read-only observation of the browser worker, independent of the UI lock. */
static uint32_t browser_worker_stage;
static uint32_t opening_ms(int slot), open_took_ms(int slot);
static int opener_alive(int slot);
static void plus_status(int slot, int *state, uint32_t *tracks, uint32_t *ms, uint32_t *kdf_ms);
static void walk_status(int slot, uint32_t v[8]);
__attribute__((visibility("default"))) size_t xz_shell_browser_status_json_v1(char *out,size_t capacity){
 if(!out||capacity<128||pthread_mutex_trylock(&mutex))return 0;
 unsigned stage=__atomic_load_n(&browser_worker_stage,__ATOMIC_RELAXED);
 int plus[2];uint32_t plus_n[2],plus_t[2],plus_k[2];
 for(int i=0;i<2;i++)plus_status(i,&plus[i],&plus_n[i],&plus_t[i],&plus_k[i]);
 const struct xz_plus_counters *pc=&xz_plus_counters;
 uint32_t wk[2][8];walk_status(0,wk[0]);walk_status(1,wk[1]);
 const struct xz_shlib_list *bl=lists[L_BROWSE].result;
 int n=snprintf(out,capacity,"{\"available\":true,\"worker_stage\":%u,\"source\":%d,\"usb_status\":[%d,%d],\"tracks\":[%u,%u],\"library_errors\":%u,\"list_builds\":%u,\"list_errors\":%u,\"list_build_ms\":%u,\"track_list\":{\"requested\":%d,\"wanted\":%u,\"built\":%u},\"opening_ms\":[%u,%u],\"open_ms\":[%u,%u],\"openers\":[%d,%d],\"plus\":[%d,%d],\"plus_tracks\":[%u,%u],\"plus_ms\":[%u,%u],\"plus_kdf_ms\":[%u,%u],\"plus_decks\":[%d,%u,%u,%u,%u,%u,%u],\"by_folder\":[%d,%d],\"walk\":[[%u,%u,%u,%u,%u,%u,%u,%u],[%u,%u,%u,%u,%u,%u,%u,%u]],\"browse_list\":[%d,%d,%d,%u,%d],\"file_loads\":[%d,%u]}",
  stage,browse_source,usb[0].status,usb[1].status,usb[0].tracks,usb[1].tracks,
  __atomic_load_n(&xz_mods_shell_proof_v1.library_errors,__ATOMIC_RELAXED),xz_mods_shell_proof_v1.list_builds,
  xz_mods_shell_proof_v1.list_errors,xz_mods_shell_proof_v1.list_build_ms,
  lists[L_BROWSE].requested,lists[L_BROWSE].wanted,lists[L_BROWSE].built,opening_ms(0),opening_ms(1),
  open_took_ms(0),open_took_ms(1),opener_alive(0),opener_alive(1),plus[0],plus[1],plus_n[0],plus_n[1],plus_t[0],plus_t[1],plus_k[0],plus_k[1],
  /* tracks only in Device Library Plus on decks 1/2: seam armed, rows put, answers, misses, HISTORY and TAG TRACK
     writes kept off the export, answers where the drive could not be told */
  xz_plus_seam_ready&&xz_plus_seam_ready(),pc?pc->put:0,pc?pc->answers:0,pc?pc->missed:0,pc?pc->history_skipped:0,
  pc?pc->tag_refused:0,pc?pc->slot_unknown:0,
  /* sticks listed by folder: 1 no library, 2 library not read; the walk per slot: state (1 walking, 2 done, 3 stopped),
     files, folders, folders unread, first list ms, whole walk ms, libraries handed over, folders in the root; the BROWSE
     list: category,
     depth, rows, folder id, folder still being read */
  xz_shlib_by_folder(usb[0].lib),xz_shlib_by_folder(usb[1].lib),
  wk[0][0],wk[0][1],wk[0][2],wk[0][3],wk[0][4],wk[0][5],wk[0][6],wk[0][7],wk[1][0],wk[1][1],wk[1][2],wk[1][3],wk[1][4],wk[1][5],wk[1][6],wk[1][7],
  bl?(int)bl->category:-1,bl?bl->depth:-1,bl?(int)bl->total:-1,bl?bl->folder_id:0u,bl?bl->folder_unread:0,
  /* deck 1/2 LOADs of folder files: waiting for their header (deck bits), dropped with words on screen */
  (fload[0].pending?1:0)|(fload[1].pending?2:0),fload_given_up);
 pthread_mutex_unlock(&mutex);return n>0&&(size_t)n<capacity?(size_t)n:0;
}

static void analysis_build(int slot, const char *why) {
 __atomic_store_n(&browser_worker_stage,3,__ATOMIC_RELAXED);
 analysis[slot].pending=0;
 uint64_t t=mono_us();struct xz_shana *next=NULL;struct xz_shana_stems *stems=NULL;uint32_t files=0;
 analysis[slot].signature=xz_shana_signature(analysis[slot].root);
 struct xz_shlib *lib=usb[slot].lib;uint32_t count=xz_shlib_track_count(lib);
 analysis[slot].tracks=count;
 struct xz_shana_path *paths=count?malloc((size_t)count*sizeof *paths):NULL;
 if(!count||paths){
  for(uint32_t i=0;i<count;i++){const struct xz_shlib_track *row=xz_shlib_track_at(lib,i);
   paths[i]=(struct xz_shana_path){xz_shlib_text(lib,row->file_path),xz_shlib_text(lib,row->analysis_path)};}
  if(!analysis[slot].root[0]||xz_shana_build_paths(analysis[slot].root,paths,count,&next))next=NULL;
 }
 free(paths);
 uint64_t t1=mono_us();
 if(analysis[slot].root[0]&&xz_shana_stems_build(analysis[slot].root,&stems))stems=NULL;
 pthread_mutex_lock(&mutex);pthread_mutex_lock(&analysis_lock);
 struct xz_shana *old=analysis[slot].index;analysis[slot].index=next;
 struct xz_shana_stems *old_stems=analysis[slot].stems;analysis[slot].stems=stems;
 pthread_mutex_unlock(&analysis_lock);
 forget_none_locked(slot);
 if(refreshed)fill_slots_locked();dirty_flag=1;
 pthread_mutex_unlock(&mutex);
 xz_shana_free(old);xz_shana_stems_free(old_stems);
 analysis[slot].built_us=analysis[slot].checked_us=mono_us();analysis[slot].build_us=t1-t;analysis[slot].stems_us=analysis[slot].built_us-t1;
 analysis[slot].files=files;analysis[slot].builds++;
 __atomic_store_n(&browser_worker_stage,0,__ATOMIC_RELAXED);
 if(debug){char line[1200];snprintf(line,sizeof line,"SHELL_ANALYSIS: usb%d reason=%s root=%s entries=%u files=%u build_ms=%u stem_bundles=%u stem_index_ms=%u builds=%u",
  slot+1,why,analysis[slot].root,xz_shana_count(next),files,(unsigned)(analysis[slot].build_us/1000u),xz_shana_stems_count(stems),
  (unsigned)(analysis[slot].stems_us/1000u),analysis[slot].builds);xz_log(line);}
}
/* Worker. A stick listed by folder got a newer library (its walk read more folders): the analysis paths (where stock
   looks for each file's rekordbox analysis) are indexed again at once, so a file found later shows its waveform and
   grid like the rest; the stem map stays. Before the first index (pending) the first list's build does it. */
static void folder_analysis(int slot) {
 if(!analysis[slot].root[0]||analysis[slot].pending||!analysis[slot].index)return;
 struct xz_shlib *lib=usb[slot].lib;uint32_t count=xz_shlib_track_count(lib);
 struct xz_shana_path *paths=count?malloc((size_t)count*sizeof *paths):NULL;
 struct xz_shana *next=NULL;uint64_t t=mono_us();
 if(count&&!paths)return;
 for(uint32_t i=0;i<count;i++){const struct xz_shlib_track *row=xz_shlib_track_at(lib,i);
  paths[i]=(struct xz_shana_path){xz_shlib_text(lib,row->file_path),xz_shlib_text(lib,row->analysis_path)};}
 if(xz_shana_build_paths(analysis[slot].root,paths,count,&next))next=NULL;
 free(paths);
 if(!next)return;
 pthread_mutex_lock(&mutex);pthread_mutex_lock(&analysis_lock);
 struct xz_shana *old=analysis[slot].index;analysis[slot].index=next;analysis[slot].tracks=count;
 pthread_mutex_unlock(&analysis_lock);
 forget_none_locked(slot);
 if(refreshed)fill_slots_locked();dirty_flag=1;
 pthread_mutex_unlock(&mutex);
 xz_shana_free(old);
 analysis[slot].build_us=mono_us()-t;analysis[slot].builds++;
 if(debug){char line[160];snprintf(line,sizeof line,"SHELL_ANALYSIS: usb%d reason=folder_walk entries=%u build_ms=%u builds=%u",
  slot+1,xz_shana_count(next),(unsigned)(analysis[slot].build_us/1000u),analysis[slot].builds);xz_log(line);}
}
/* Worker, mutex held (released around a build). A row's preview or cue list can be read: the slot's index is there. Without
   one every lookup misses, and that miss used to be kept as "this track has none" for as long as the stick stayed in. The
   index is built here when the first list's own build has not come round (a DJ on PLAYLIST or SEARCH, BROWSE never opened);
   one that could not be built is tried again after SIGNATURE_CHECK_MS, and the wish stays. */
static int analysis_ready_locked(int slot) {
 if(analysis[slot].index)return 1;
 if(!analysis[slot].root[0]||(!analysis[slot].pending&&mono_us()-analysis[slot].built_us<(uint64_t)SIGNATURE_CHECK_MS*1000u))return 0;
 pthread_mutex_unlock(&mutex);analysis_build(slot,"first_row");lock_as("worker");
 return analysis[slot].index!=NULL;
}
/* Caller holds the shell mutex; the worker has sole write access to analysis. */
static void analysis_drop(int slot) {
 pthread_mutex_lock(&analysis_lock);
 xz_shana_free(analysis[slot].index);xz_shana_stems_free(analysis[slot].stems);memset(&analysis[slot],0,sizeof analysis[slot]);
 pthread_mutex_unlock(&analysis_lock);
}
/* After a miss: rebuild only if the stick's analysis really changed. Returns 1 when it rebuilt. */
static int analysis_recheck(int slot) {
 uint64_t now=mono_us();
 if(now-analysis[slot].checked_us<(uint64_t)SIGNATURE_CHECK_MS*1000u)return 0;
 analysis[slot].checked_us=now;
 if(xz_shana_signature(analysis[slot].root)==analysis[slot].signature)return 0;
 analysis_build(slot,"analysis_changed");return 1;
}
static int analysis_slot(const char *root) {
 for(int i=0;i<XZ_SHMEDIA_SLOTS;i++)if(analysis[i].root[0]&&!strcmp(analysis[i].root,root))return i;
 return -1;
}
/* Worker. An absolute deck path as (the stick's root, the track's path below it): the root of a stick MODERN indexes when
   the path is on it (a file of a stick listed by folder may lie anywhere, not only under /Contents/), else split at
   /Contents/ as rekordbox lays a library out. */
static int split_source(const char *source, char *root, size_t cap, const char **track) {
 for(int i=0;source&&i<XZ_SHMEDIA_SLOTS;i++){
  size_t n=strlen(analysis[i].root);
  if(n&&n<cap&&!strncmp(source,analysis[i].root,n)&&source[n]=='/'){memcpy(root,source,n);root[n]=0;*track=source+n;return 0;}
 }
 return xz_shana_split(source,root,cap,track);
}
/* 0 and the 3-band data for an absolute track path. *built_ms: index build time spent in this call. */
static int resolve_three_band(const char *source, struct xz_wave_load *w, uint32_t *built_ms, int *slot_out) {
 char root[1024],dir[1024];const char *track;*built_ms=0;*slot_out=-1;
 if(split_source(source,root,sizeof root,&track))return -1;
 int slot=analysis_slot(root);
 *slot_out=slot;
 if(slot<0)return xz_wave_load_three_band(source,w); /* not a mounted rekordbox USB we index: the old path */
 if(!analysis[slot].index){analysis_build(slot,"first_use");*built_ms+=(uint32_t)(analysis[slot].build_us/1000u);}
 if(!xz_shana_find(analysis[slot].index,track,dir,sizeof dir))return xz_shana_three_band(dir,w);
 if(analysis_recheck(slot)){
  *built_ms+=(uint32_t)(analysis[slot].build_us/1000u);
  if(!xz_shana_find(analysis[slot].index,track,dir,sizeof dir))return xz_shana_three_band(dir,w);
 }
 return -1;
}
/* The stem layer for an absolute track path: the stick's stem map, then only the three PWV7 sections.
   Falls back to the stem loader in layered_wave_source.c for a root this module does not index; that one may hash the
   whole track, and asks cancelled meanwhile.
   split_ms: [0] bundle lookup, [1..3] drums, harmonics, vocal reads. */
static int resolve_stems(const char *source, struct xz_wave_load *w, uint32_t split_ms[4], int (*cancelled)(void *), void *context) {
 char root[1024],folder[1024];const char *track;memset(split_ms,0,4*sizeof *split_ms);
 uint64_t chosen_at=mono_us();
 int chosen=xz_shana_stems_source(source,w,split_ms+1,cancelled,context);
 split_ms[0]=(uint32_t)((mono_us()-chosen_at)/1000u);
 if(chosen!=-2)return chosen; /* real audio selection; never the presence map's unvalidated preference */
 if(split_source(source,root,sizeof root,&track))return -1;
 int slot=analysis_slot(root);
 if(slot<0){uint64_t t=mono_us();int rc=xz_wave_load_stems_with(source,w,cancelled,context);split_ms[0]=(uint32_t)((mono_us()-t)/1000u);return rc;}
 if(!analysis[slot].index)analysis_build(slot,"first_use");
 uint64_t t=mono_us();
 int found=!xz_shana_stems_find(analysis[slot].stems,track,folder,sizeof folder);
 if(!found&&analysis_recheck(slot))found=!xz_shana_stems_find(analysis[slot].stems,track,folder,sizeof folder);
 split_ms[0]=(uint32_t)((mono_us()-t)/1000u);
 if(!found)return -1;
 return xz_shana_stems_load(folder,w,split_ms+1);
}
/* 3-band columns from a load, binned for the lane and the overview. */
struct binned { struct xz_shell_column *scroll, *overview; uint32_t scroll_n, overview_n, span; };
static int bin_three_band(const struct xz_wave_load *w, struct binned *b) {
 uint32_t peak=band_peak(w->bands,w->count);
 b->scroll=bin_columns(w->bands,w->count,WAVE_SCROLL_CAP,peak,&b->scroll_n);
 b->overview=bin_columns(w->bands,w->count,WAVE_OVERVIEW,peak,&b->overview_n);
 b->span=(uint32_t)((uint64_t)w->count*1000u/PWV7_PER_SECOND);
 if(!b->scroll||!b->overview){free(b->scroll);free(b->overview);memset(b,0,sizeof *b);return -1;}
 return 0;
}
/* LOAD prefetch: the shell knows the track before stock loads it, so the worker reads its 3-band wave
   while the deck loads. It is used only once the deck's reader holds exactly that file. */
static struct { int pending, slot, deck; uint32_t id; uint64_t posted_us; struct xz_shmedia media; } hint[XZ_SHELL_NATIVE_DECKS]; /* under mutex */
static int scan_soon; /* under mutex: a LOAD did not land; check the sticks now, not in a second */
static struct {
 char path[XZ126_READER_PATH_MAX]; struct binned b; uint64_t posted_us; uint32_t read_ms;
 uint32_t track_id; int slot; uint64_t signature; struct xz_shmedia media;
} prefetch[XZ_SHELL_NATIVE_DECKS]; /* worker */
static void prefetch_drop(int d) { free(prefetch[d].b.scroll);free(prefetch[d].b.overview);memset(&prefetch[d],0,sizeof prefetch[d]); }
static int media_still_current(int slot,const struct xz_shmedia *expected);
static void run_prefetch(int d, int slot, uint32_t id, uint64_t posted_us, const struct xz_shmedia *media) {
 prefetch_drop(d);
 if(slot<0||slot>=XZ_SHMEDIA_SLOTS||!media->generation||usb[slot].generation!=media->generation||!xz_shmedia_same_mount(&usb[slot].media,media)||!media_still_current(slot,media))return;
 struct xz_shlib *lib=usb[slot].lib; /* only this thread frees libraries */
 const struct xz_shlib_track *t=lib?xz_shlib_track(lib,id):NULL;
 const char *rel=t?xz_shlib_text(lib,t->file_path):NULL;
 if(!rel||!rel[0]||!analysis[slot].root[0])return;
 char source[XZ126_READER_PATH_MAX];
 if(snprintf(source,sizeof source,"%s%s",analysis[slot].root,rel)>=(int)sizeof source)return;
 uint64_t t0=mono_us();struct xz_wave_load w;uint32_t built;int s;
 if(resolve_three_band(source,&w,&built,&s))return;
 int ok=!bin_three_band(&w,&prefetch[d].b);xz_wave_load_free(&w);
 if(!ok)return;
 if(!media_still_current(slot,media)){prefetch_drop(d);return;}
 snprintf(prefetch[d].path,sizeof prefetch[d].path,"%s",source);
 prefetch[d].posted_us=posted_us;prefetch[d].read_ms=(uint32_t)((mono_us()-t0)/1000u);
 prefetch[d].track_id=id;prefetch[d].slot=slot;prefetch[d].media=*media;prefetch[d].signature=analysis[slot].signature;
 /* Optional stems are stage 1, after the first wave is posted. */
}
static struct xz_shell_column *stem_columns(const char *source, uint32_t *n, uint32_t *span, uint32_t split_ms[4],
                                            int (*cancelled)(void *), void *context) {
 struct xz_wave_load w;*n=0;*span=0;
 if(resolve_stems(source,&w,split_ms,cancelled,context))return NULL;
 uint32_t peak=band_peak(w.bands,w.count);
 struct xz_shell_column *c=bin_columns(w.bands,w.count,WAVE_SCROLL_CAP,peak,n);
 *span=(uint32_t)((uint64_t)w.count*1000u/PWV7_PER_SECOND);
 xz_wave_load_free(&w);return c;
}
/* The stem layer of a deck whose stems come live (audio/stem_wave.h): drawn from the deck's own stem store as
   blocks finish from the playhead outward. 1 newer columns made (*valid_out NULL when complete, else a bitset
   of analysed bins); 2 unchanged version (no work); 0 on their way, 0 blocks yet; -1 none for this track. */
static int live_stem_columns(int d, const char *source, uint32_t *version, struct xz_shell_column **out, uint8_t **valid_out,
                             uint32_t *n, uint32_t *span, uint32_t *done_blocks, uint32_t *total_blocks, int *complete) {
 *out=NULL;*valid_out=NULL;*n=*span=*done_blocks=*total_blocks=0;*complete=0;
 if(xz_audio_live_stem_wave_snapshot){
  uint8_t *bands=NULL,*block_done=NULL;uint32_t count=0,blocks=0,done=0;int full=0;
  int r=xz_audio_live_stem_wave_snapshot(d,source,version,&bands,&count,&block_done,&blocks,&done,&full);
  *done_blocks=done;*total_blocks=blocks;*complete=full;
  if(r!=1)return r;
  uint32_t bins=count<WAVE_SCROLL_CAP?count:WAVE_SCROLL_CAP;
  if(full){
   uint32_t peak=band_peak(bands,count);
   *out=bin_columns(bands,count,WAVE_SCROLL_CAP,peak,n);
  }else{
   uint32_t peak=xz_shrt_band_peak_masked(bands,count,block_done,blocks,XZ_STEM_WAVE_BLOCK);
   struct xz_shell_column *cols=malloc((size_t)(bins?bins:1)*sizeof *cols);
   uint8_t *valid=malloc((size_t)((bins+7u)/8u? (bins+7u)/8u : 1u));
   if(cols&&valid){
    *n=xz_shrt_bin_columns_masked(bands,count,block_done,blocks,XZ_STEM_WAVE_BLOCK,peak,cols,valid,WAVE_SCROLL_CAP);
    *out=cols;*valid_out=valid;
   }else{free(cols);free(valid);}
  }
  *span=(uint32_t)((uint64_t)count*1000u/PWV7_PER_SECOND);
  free(bands);free(block_done);
  return *out?1:-1;
 }
 if(!xz_audio_live_stem_wave)return -1;
 uint8_t *bands=NULL;uint32_t count=0;
 int r=xz_audio_live_stem_wave(d,source,&bands,&count);
 if(r!=1)return r;
 uint32_t peak=band_peak(bands,count);
 *out=bin_columns(bands,count,WAVE_SCROLL_CAP,peak,n);
 *span=(uint32_t)((uint64_t)count*1000u/PWV7_PER_SECOND);
 *complete=1;
 free(bands);
 return *out?1:-1;
}
/* Worker only: USB libraries are replaced by this thread, never the renderer.
 * A reader path alone cannot identify the requested track or a replacement USB. */
static int wave_expected_path(const struct wave_request *request,char *path,size_t capacity) {
 uint32_t raw_id=request->track_id;int n=0,slot=-1;
 if((request->device_kind!=2&&request->device_kind!=3)||!raw_id||raw_id==UINT32_MAX||!request->media.generation)return -1;
 while(n<XZ_SHMEDIA_PORT_DRIVES&&usb[slot=xz_shmedia_port_slot(request->device_kind-2,n)].generation!=request->media.generation)n++;
 if(n==XZ_SHMEDIA_PORT_DRIVES||!usb[slot].lib||!xz_shmedia_same_mount(&usb[slot].media,&request->media))return -1;
 const struct xz_shlib_track *t=xz_shlib_track(usb[slot].lib,raw_id);
 const char *rel=t?xz_shlib_text(usb[slot].lib,t->file_path):NULL;
 if(!rel||strncmp(rel,"/Contents/",10)||snprintf(path,capacity,"%s%s",request->media.root,rel)>=(int)capacity)return -1;
 return slot;
}
static int wave_source_matches(int d,const struct wave_request *request,const char *path,struct xz126_deck_source *source) {
 struct loaded current=read_loaded(d);
 return settled(&current)&&current.id==request->track_id&&current.device_kind==request->device_kind&&
        deck_source((unsigned)d,source)&&!strcmp(source->path,path);
}
static int wave_generation_current(int d,uint32_t gen) {
 pthread_mutex_lock(&mutex);int current=wave_job[d].wanted==gen;pthread_mutex_unlock(&mutex);return current;
}
struct wave_ticket { int deck; uint32_t gen; };
static int wave_outdated(void *context) { const struct wave_ticket *t=context;return !wave_generation_current(t->deck,t->gen); }
/* DECK 3/4's STEMS waveform: the same files, columns and scale as decks 1 and 2 (stem_columns), read by the same worker.
   The model thread asks once per track (extra_stems_of) and draws nothing until the answer; the last frame's picture stays
   the ordinary wave. Under mutex but for the read itself. */
static struct {
 struct wave_request request;       /* of the track on the deck; track_id 0: none */
 uint32_t wanted, done;
 struct xz_shell_column *ready; uint32_t ready_n, ready_span;
} extra_stem_job[XZ_EXTRA_DECKS];
static int extra_stem_outdated(void *context) {
 const struct wave_ticket *t=context;
 pthread_mutex_lock(&mutex);int old=extra_stem_job[t->deck].wanted!=t->gen;pthread_mutex_unlock(&mutex);
 return old;
}
/* Worker, under mutex, which it lets go of while it reads. 1 when it had a job. */
static void lock_as(const char *who);
static int extra_stem_step(void) {
 for(int i=0;i<XZ_EXTRA_DECKS;i++){
  if(extra_stem_job[i].done==extra_stem_job[i].wanted)continue;
  struct wave_ticket ticket={i,extra_stem_job[i].wanted};struct wave_request request=extra_stem_job[i].request;
  struct xz_shell_column *columns=NULL;uint32_t n=0,span=0,split[4]={0,0,0,0};uint64_t t0=mono_us();
  if(request.track_id){
   pthread_mutex_unlock(&mutex);
   char path[XZ126_READER_PATH_MAX];int slot=wave_expected_path(&request,path,sizeof path);
   if(slot>=0&&media_still_current(slot,&request.media))columns=stem_columns(path,&n,&span,split,extra_stem_outdated,&ticket);
   if(columns&&!media_still_current(slot,&request.media)){free(columns);columns=NULL;}
   lock_as("worker");
  }
  if(extra_stem_job[i].wanted!=ticket.gen){free(columns);return 1;} /* another track by now */
  extra_stem_job[i].done=ticket.gen;
  if(columns){free(extra_stem_job[i].ready);extra_stem_job[i].ready=columns;extra_stem_job[i].ready_n=n;extra_stem_job[i].ready_span=span;dirty_flag=1;}
  if(debug&&request.track_id){char line[160];snprintf(line,sizeof line,"SHELL_STEM_WAVE: deck=%d present=%d columns=%u read_ms=%u",XZ_EXTRA_FIRST_DECK+i+1,columns!=NULL,n,
   (unsigned)((mono_us()-t0)/1000u));xz_log(line);}
  return 1;
 }
 return 0;
}
/* Worker. One step of deck d's job; returns 1 when the job is finished, 0 to come back at retry_at. */
static int wave_step(int d, uint32_t gen, uint64_t requested_us, const struct wave_request *request, uint32_t *retry_ms) {
 struct xz126_deck_source s,after;
 uint64_t now=mono_us();uint32_t age_ms=(uint32_t)((now-requested_us)/1000u);
 *retry_ms=WAVE_RETRY_MS;
 if(!wave_generation_current(d,gen))return 1;
 if(wave_job[d].running_gen!=gen){wave_job[d].running_gen=gen;wave_job[d].stems_live_version=0;wave_job[d].stage=0;wave_job[d].grid_done=wave_job[d].stems_done=wave_job[d].cues_done=wave_job[d].prepared_checked=0;}
 char expected[XZ126_READER_PATH_MAX];int expected_slot=wave_expected_path(request,expected,sizeof expected);
 if(expected_slot<0||!wave_source_matches(d,request,expected,&s)||!media_still_current(expected_slot,&request->media))return age_ms>WAVE_GIVE_UP_MS;
 if(wave_job[d].stage==0){
  /* Exact requested identity permits same-track reload immediately. A previous
   * reader for a different requested track is never admitted by a timeout. */
  struct binned b;memset(&b,0,sizeof b);uint32_t resolve_ms=0,read_ms=0,built=0;int used_prefetch=0,slot=expected_slot;
  uint64_t posted_us=0;
  if(prefetch[d].path[0]&&!strcmp(prefetch[d].path,s.path)&&prefetch[d].track_id==request->track_id&&
     prefetch[d].slot==expected_slot&&xz_shmedia_same_mount(&prefetch[d].media,&request->media)&&
     prefetch[d].media.generation==request->media.generation&&prefetch[d].signature==analysis[expected_slot].signature){
   b=prefetch[d].b;memset(&prefetch[d].b,0,sizeof prefetch[d].b);used_prefetch=1;read_ms=prefetch[d].read_ms;posted_us=prefetch[d].posted_us;
  }else{
   uint64_t t0=mono_us();struct xz_wave_load w;
   if(resolve_three_band(s.path,&w,&built,&slot)){
    __atomic_add_fetch(&xz_mods_shell_proof_v1.wave_failures,1,__ATOMIC_RELAXED);
    return age_ms>WAVE_GIVE_UP_MS;
   }
   uint64_t t1=mono_us();resolve_ms=(uint32_t)((t1-t0)/1000u);
   int ok=!bin_three_band(&w,&b);xz_wave_load_free(&w);read_ms=(uint32_t)((mono_us()-t1)/1000u);
   if(!ok)return 1;
  }
  free(prefetch[d].b.scroll);free(prefetch[d].b.overview);memset(&prefetch[d].b,0,sizeof prefetch[d].b);prefetch[d].path[0]=0;
  if(!wave_source_matches(d,request,expected,&after)||!media_still_current(expected_slot,&request->media)){free(b.scroll);free(b.overview);return 0;}
  uint32_t cols=b.scroll_n,span=b.span;
  if(!post_parts(d,gen,PART_WAVE,b.scroll,b.overview,b.scroll_n,b.overview_n,b.span,NULL,0,NULL,NULL,0,0))return 1;
  memcpy(wave_path[d],s.path,sizeof wave_path[d]);
  wave_job[d].stage=1;wave_job[d].ready_us=mono_us();
  __atomic_add_fetch(&xz_mods_shell_proof_v1.wave_loads,1,__ATOMIC_RELAXED);
  if(debug){
   char line[260];
   snprintf(line,sizeof line,"SHELL_WAVE: deck=%d columns=%u span_ms=%u request_to_ready_ms=%u resolve_ms=%u read_ms=%u index_build_ms=%u "
    "prefetched=%d load_to_ready_ms=%d usb=%d",d+1,cols,span,(unsigned)((wave_job[d].ready_us-requested_us)/1000u),resolve_ms,read_ms,built,
    used_prefetch,posted_us?(int)((wave_job[d].ready_us-posted_us)/1000u):-1,slot+1);
   xz_log(line);
  }
  *retry_ms=0;return 0; /* the grid and stems next, without waiting */
 }
 /* Stage 1: same file still loaded, else a new job follows. */
 if(strcmp(s.path,wave_path[d]))return 1;
 if(!wave_job[d].grid_done){
  struct xz_shell_beat *grid=NULL;uint32_t grid_n=0;
  if(read_grid((unsigned)d,&grid,&grid_n)){
   if(!wave_source_matches(d,request,expected,&after)||!media_still_current(expected_slot,&request->media)){free(grid);return 0;}
   __atomic_add_fetch(&xz_mods_shell_proof_v1.grid_loads,1,__ATOMIC_RELAXED);
   if(!post_parts(d,gen,PART_GRID,NULL,NULL,0,0,0,grid,grid_n,NULL,NULL,0,0))return 1;
   wave_job[d].grid_done=1;
   if(debug){char line[120];snprintf(line,sizeof line,"SHELL_GRID: deck=%d beats=%u request_to_ready_ms=%u",d+1,grid_n,(unsigned)((mono_us()-requested_us)/1000u));xz_log(line);}
  }else if(age_ms>GRID_GIVE_UP_MS){
   wave_job[d].grid_done=1;
   if(debug){char line[80];snprintf(line,sizeof line,"SHELL_GRID: deck=%d unavailable after_ms=%u",d+1,age_ms);xz_log(line);}
  }
 }
 if(!wave_job[d].cues_done){
  /* Memory cues and phrases from the same analysis folder the 3-band wave came from. */
  static struct xz_phrase phrases[XZ_PHRASE_CAP]; /* worker only */
  char root[1024],dir[1024];const char *track;int slot,count=-1,phrase_n=0;struct xz_shell_cue cues[XZ_SHELL_MEMORY_CUES];
  memset(cues,0,sizeof cues);
  if(!split_source(s.path,root,sizeof root,&track)&&(slot=analysis_slot(root))>=0&&analysis[slot].index&&
     !xz_shana_find(analysis[slot].index,track,dir,sizeof dir)){
   uint64_t signature=xz_shana_cue_signature(dir);
   count=xz_shana_memory_cues(dir,cues);
   phrase_n=xz_shana_phrases(dir,phrases,XZ_PHRASE_CAP);
   cue_watch[d].gen=gen;cue_watch[d].checked=now_ms();cue_watch[d].signature=signature;
   snprintf(cue_watch[d].dir,sizeof cue_watch[d].dir,"%s",dir);
  }
  wave_job[d].cues_done=1;
  if(count>=0||phrase_n>0){
   if(!wave_source_matches(d,request,expected,&after)||!media_still_current(expected_slot,&request->media))return 0;
   if(count>=0&&!post_cues(d,gen,cues,count))return 1;
   if(phrase_n>0&&!post_phrases(d,gen,phrases,(uint32_t)phrase_n))return 1;
  }
  if(cue_watch[d].gen==gen){ /* the folder was found */
   if(!wave_source_matches(d,request,expected,&after)||!media_still_current(expected_slot,&request->media))return 0;
   if(!post_hot_names(d,gen,dir))return 1;
  }
  if(debug){char line[120];snprintf(line,sizeof line,"SHELL_CUES: deck=%d memory_cues=%d phrases=%d",d+1,count,phrase_n);xz_log(line);}
 }
 if(!wave_job[d].stems_done){
  uint64_t t0=mono_us();uint32_t n=0,span=0,split[4]={0,0,0,0},done_blocks=0,total_blocks=0;int prefetched=0,complete=0;
  struct xz_shell_column *stems=NULL;uint8_t *stems_valid=NULL;
  uint32_t prev_version=wave_job[d].stems_live_version;
  struct wave_ticket ticket={d,gen};
  if(!wave_job[d].prepared_checked){stems=stem_columns(s.path,&n,&span,split,wave_outdated,&ticket);wave_job[d].prepared_checked=1;if(stems)complete=1;}
  int live=stems?-1:live_stem_columns(d,s.path,&wave_job[d].stems_live_version,&stems,&stems_valid,&n,&span,&done_blocks,&total_blocks,&complete);
  /* Live stems on their way: poll for progressive blocks as they finish until complete. While the live waveform is
     switched on and no prepared stems were found, a deck 1/2 track keeps polling (a cheap version check, no USB I/O). */
  int may_come=!stems&&live<0&&d<2&&wave_job[d].prepared_checked&&xz_audio_live_stem_wave_wanted&&xz_audio_live_stem_wave_wanted();
  wave_job[d].stems_done=(stems&&complete)||(live==2&&complete)||(live<0&&!may_come);
  if(stems){
   if(!wave_source_matches(d,request,expected,&after)||!media_still_current(expected_slot,&request->media)){free(stems);free(stems_valid);return 0;}
   if(!post_parts(d,gen,PART_STEMS,NULL,NULL,0,0,0,NULL,0,stems,stems_valid,n,span))return 1;
  }
  int log_live=live==1&&(prev_version==0||complete);
  if(debug&&(live<0||log_live)){char line[260];snprintf(line,sizeof line,"SHELL_STEM_WAVE: deck=%d present=%d columns=%u read_ms=%u lookup_ms=%u drums_ms=%u harmonics_ms=%u vocal_ms=%u "
   "prefetched=%d request_to_ready_ms=%u live=%d blocks=%u/%u complete=%d",d+1,stems!=NULL,n,(unsigned)((mono_us()-t0)/1000u),split[0],split[1],split[2],split[3],prefetched,
   (unsigned)((mono_us()-requested_us)/1000u),live,done_blocks,total_blocks,complete);xz_log(line);}
 }
 if(!wave_job[d].grid_done){*retry_ms=GRID_RETRY_MS;return 0;}
 if(!wave_job[d].stems_done){*retry_ms=LIVE_STEM_WAVE_RETRY_MS;return 0;}
 return 1;
}

/* ---- USB scan (worker) ---- */
static int safe_file(const char *path, struct stat *out) { return !lstat(path,out)&&S_ISREG(out->st_mode); }
static int same_file(const struct stat *a,const struct stat *b) { return xz_shmedia_same_file(a,b); }
static int media_still_current(int slot,const struct xz_shmedia *expected) {
 struct xz_shmedia now;return current_media(slot,&now)&&expected->generation==now.generation&&xz_shmedia_same_mount(expected,&now);
}
/* Everything the worker holds for a stick that went away: prefetched waves for decks that came from it. */
static void forget_root(const char *root) {
 size_t n=strlen(root);
 while(n>1&&root[n-1]=='/')n--;
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  if(!n)continue;
  if(prefetch[d].path[0]&&!strncmp(prefetch[d].path,root,n)&&(prefetch[d].path[n]=='/'||!prefetch[d].path[n]))prefetch_drop(d);
 }
}
static void own_forget(int slot);
/* ---- library openers (GitHub #8) ----
   One thread per USB slot opens that stick's export.pdb. The worker used to open both slots itself, one after the
   other: while a large library opened (0.6.0: minutes), the other stick read NOT CONNECTED, no list was built,
   nothing loaded and a removal went unnoticed. Now the worker only posts the job and keeps scanning (once a
   second), building lists and loading from a ready stick; it installs the library when the opener is done, and
   abandons the open (the reader stops at its next read) when the stick leaves, is replaced or its export changes.
   Normal priority (explicit: never inherited from the thread that starts the shell) on cores 0 and 2 like the worker
   (xz_thread.c), a 2 MiB stack, no real-time thread involved:
   only the worker and the openers take open_lock, never together with mutex. */
enum { OPEN_IDLE, OPEN_POSTED, OPEN_RUNNING, OPEN_DONE };
/* The runtime is LD_PRELOADed: its static TLS lives in every thread's stack mapping. While that was about 0.8 MiB a
   smaller stack made pthread_create fail in the player (r174 had no openers: 256 KiB); it is a few KiB since
   xz_draw_slots.h, and the size stays. 2 MiB, else the default size. */
#define OPENER_STACK ((size_t)2u<<20)
static pthread_mutex_t open_lock=XZ_MUTEX_INITIALIZER;
static int openers_running;
/* Device Library Plus (exportLibrary.db) after the export (libplus): the opener publishes the export's library first, so
   READY comes at the export's own time, then reads Plus. When Plus lists no file the export lacks, nothing changes (the
   same-tracks stick stays exactly the export). Otherwise it opens the export again, merges Plus and hands the merged
   library over like a rewritten export (one list refresh). A "same files" or "does not read" verdict is kept per slot
   for the Plus file as it is and the export's set of files, so the stick plugged again is not checked again (Plus's
   tracks themselves are not kept). A stick with Plus alone opens Plus as its library. Plus never delays or replaces a working export listing:
   any Plus failure leaves the export's library as it is. */
enum { PLUS_NONE, PLUS_CHECKING, PLUS_SAME, PLUS_MERGED, PLUS_ALONE, PLUS_FAILED };
struct plus_cache { char path[1024]; struct stat file, wal; uint64_t digest; int verdict; struct xz_shlib_plus *P; /* NULL: not kept */ };
static struct opener {
 pthread_t thread; int created;
 struct xz_wake wake;
 int cancel;                 /* atomic: the reader of the running open stops at its next read */
 int plus_cancel;            /* atomic: the Plus check after the open stops (another job, the stick changed or left) */
 int job;                    /* under open_lock: OPEN_* */
 struct xz_shmedia media;    /* the mount and export the job opens */
 struct xz_shlib *result; int ok;
 uint32_t began_ms, took_ms; /* atomic for the status document */
 int plus_state, plus_code; uint32_t plus_tracks, plus_ms, plus_kdf_ms; /* atomic for the status document */
 struct plus_cache cache;    /* opener thread only */
 /* A stick without a library, listed by folder (usb_folders.h): the job is the walk itself, which goes on after the first
    library is out. Every newer library made from it waits in snap (under open_lock) until the worker takes it. */
 int library_unread;         /* under open_lock with the job: the stick has a library MODERN could not read */
 struct xz_shlib *snap;      /* under open_lock */
 uint32_t want_folder;       /* atomic: the folder the shown list waits for (walk folder id), UINT32_MAX none */
 uint32_t walk_files, walk_folders, walk_unread, walk_first_ms, walk_ms, walk_snaps, walk_root; /* atomic, the status document */
 int walk_state;             /* atomic: 0 none, 1 walking, 2 every folder read, 3 stopped */
} opener[XZ_SHMEDIA_SLOTS];
static void plus_status(int slot, int *state, uint32_t *tracks, uint32_t *ms, uint32_t *kdf_ms) {
 struct opener *o=&opener[slot];
 int st=__atomic_load_n(&o->plus_state,__ATOMIC_RELAXED);
 *state=st==PLUS_FAILED?__atomic_load_n(&o->plus_code,__ATOMIC_RELAXED):st;
 *tracks=__atomic_load_n(&o->plus_tracks,__ATOMIC_RELAXED);*ms=__atomic_load_n(&o->plus_ms,__ATOMIC_RELAXED);
 *kdf_ms=__atomic_load_n(&o->plus_kdf_ms,__ATOMIC_RELAXED);
}
static void plus_set(struct opener *o, int state, int code, uint32_t tracks, uint32_t ms, uint32_t kdf_ms) {
 __atomic_store_n(&o->plus_code,code,__ATOMIC_RELAXED);__atomic_store_n(&o->plus_tracks,tracks,__ATOMIC_RELAXED);
 __atomic_store_n(&o->plus_ms,ms,__ATOMIC_RELAXED);__atomic_store_n(&o->plus_kdf_ms,kdf_ms,__ATOMIC_RELAXED);
 __atomic_store_n(&o->plus_state,state,__ATOMIC_RELAXED);
}
static void plus_cache_drop(struct plus_cache *c) { xz_shlib_plus_free(c->P);memset(c,0,sizeof *c); }
static int plus_cache_holds(const struct plus_cache *c, const struct xz_shmedia *m, uint64_t digest) {
 return c->verdict&&!strcmp(c->path,m->plus)&&same_file(&c->file,&m->plus_file)&&same_file(&c->wal,&m->plus_wal)&&c->digest==digest;
}
static void plus_cache_keep(struct plus_cache *c, const struct xz_shmedia *m, uint64_t digest, int verdict, struct xz_shlib_plus *P) {
 plus_cache_drop(c);
 snprintf(c->path,sizeof c->path,"%s",m->plus);c->file=m->plus_file;c->wal=m->plus_wal;c->digest=digest;c->verdict=verdict;c->P=P;
}
/* The Plus file and its WAL are still the ones the job saw (a WAL the job did not see, or one that went, is a change). */
static int plus_files_current(const struct xz_shmedia *m) {
 struct stat a,b,none;char wal[sizeof m->plus+4];
 if(!safe_file(m->plus,&a)||!same_file(&a,&m->plus_file))return 0;
 snprintf(wal,sizeof wal,"%s-wal",m->plus);
 if(safe_file(wal,&b))return same_file(&b,&m->plus_wal);
 memset(&none,0,sizeof none);
 return same_file(&none,&m->plus_wal);
}
static int plus_cancelled(struct opener *o) { return __atomic_load_n(&o->plus_cancel,__ATOMIC_ACQUIRE); }
/* Opener thread, open_lock not held: Plus against the export just published (its file hashes and digest). */
static void plus_check_body(struct opener *o, const struct xz_shmedia *media, const uint64_t *hashes, uint32_t count, uint64_t digest);
static void plus_check(struct opener *o, const struct xz_shmedia *media, const uint64_t *hashes, uint32_t count, uint64_t digest) {
 /* Below the worker that builds the lists (nice 10 on this thread only): the check (key derivation about 6 s on the
    XZ) never slows browsing the export already listed. */
 id_t self=(id_t)syscall(SYS_gettid);errno=0;int was=getpriority(PRIO_PROCESS,self);if(errno)was=0;
 setpriority(PRIO_PROCESS,self,10);
 plus_check_body(o,media,hashes,count,digest);
 setpriority(PRIO_PROCESS,self,was);
}
static void plus_check_body(struct opener *o, const struct xz_shmedia *media, const uint64_t *hashes, uint32_t count, uint64_t digest) {
 uint32_t began=now_ms();
 plus_set(o,PLUS_CHECKING,0,0,0,0);
 struct xz_shlib_plus *P=NULL;struct xz_shlib_plus_info info;
 int rc=xz_shlib_plus_read(media->plus,&o->plus_cancel,&P,&info);
 if(rc||plus_cancelled(o)){
  xz_shlib_plus_free(P);
  int stopped=plus_cancelled(o);
  /* A Plus file that does not read is not read again until it changes. */
  if(!stopped&&plus_files_current(media))plus_cache_keep(&o->cache,media,digest,PLUS_FAILED,NULL);
  plus_set(o,stopped?PLUS_NONE:PLUS_FAILED,rc?rc:XZ_OL_CANCELLED,0,now_ms()-began,info.kdf_ms);
  if(debug&&!stopped){char line[160];snprintf(line,sizeof line,"SHELL_PLUS: usb%d Device Library Plus not read (%s); the export's listing stays",
   (int)(o-opener)+1,xz_onelib_error_text(rc));xz_log(line);}
  return;
 }
 uint32_t missing=xz_shlib_plus_missing_hashes(P,hashes,count);
 if(!missing){
  xz_shlib_plus_free(P);
  if(plus_files_current(media))plus_cache_keep(&o->cache,media,digest,PLUS_SAME,NULL);
  plus_set(o,PLUS_SAME,0,0,now_ms()-began,info.kdf_ms);
  return;
 }
 /* Plus lists files the export lacks: the export again, Plus merged into it, handed over like a rewritten export. */
 struct xz_shlib *lib=NULL;struct stat after;
 /* The export as it is now (stock may have rewritten it since the open): its file identity goes with the merged library,
    so the worker takes it as the library of this mount. Plus must still be the file read above. */
 struct xz_shmedia now=*media;struct stat before;
 int ok=safe_file(media->database,&before)&&!xz_shlib_open_cancellable(media->database,LIBRARY_ARENA,&o->plus_cancel,&lib)&&
        xz_shlib_path_digest(lib)==digest&&!xz_shlib_merge_plus(lib,P)&&safe_file(media->database,&after)&&same_file(&before,&after)&&
        plus_files_current(media)&&!plus_cancelled(o);
 if(ok)now.file=after;
 if(!ok){
  xz_shlib_free(lib);xz_shlib_plus_free(P);
  plus_set(o,plus_cancelled(o)?PLUS_NONE:PLUS_FAILED,XZ_OL_DAMAGED,0,now_ms()-began,info.kdf_ms);
  return;
 }
 uint32_t added=xz_shlib_plus_count(lib);
 /* Plus's tracks are not kept (7 MiB at 20,000 tracks): the stick plugged again reads Plus again, with the key kept. */
 xz_shlib_plus_free(P);plus_cache_drop(&o->cache);
 pthread_mutex_lock(&open_lock);
 int handed=0;struct xz_shlib *old=NULL;
 if(openers_running&&!plus_cancelled(o)&&(o->job==OPEN_IDLE||o->job==OPEN_DONE)){
  if(o->job==OPEN_DONE)old=o->result; /* the worker has not taken the export's library yet */
  o->media=now;o->result=lib;o->ok=1;o->job=OPEN_DONE;handed=1;
 }
 pthread_mutex_unlock(&open_lock);
 xz_shlib_free(old);
 if(!handed)xz_shlib_free(lib);
 plus_set(o,handed?PLUS_MERGED:PLUS_NONE,0,added,now_ms()-began,info.kdf_ms);
 if(handed){__atomic_store_n(&usb_stop_scan,1,__ATOMIC_RELEASE);xz_wake_set(&wake);}
}
/* Opener thread, open_lock not held. A stick without a library, by folder (usb_folders.h): its root first (the first
   library goes out as soon as the root is read), then the folder the shown list waits for whenever there is one, and
   the rest of the stick breadth-first, so TRACK and SEARCH reach every file. Cold, the owner's stick (2,054 folders)
   took 88 s to read whole on the XZ, its root 2 ms, a folder 20-100 ms: the background part runs at nice 10 and rests
   as long as it read, so it never takes more than half of its core and gives way to the waveforms, lists and loads; a
   wanted folder is read at once at the thread's own priority. A newer library goes to the worker when the wanted folder
   is read, every 10 s while the walk finds files, and at the end; nothing is written. Abandoned at the next folder when
   the stick leaves or is replaced (cancel). */
#define WALK_PUBLISH_MS 10000u
static void folder_publish(struct opener *o, struct xz_usbf *w, int unread) {
 struct xz_shlib *lib=NULL;
 if(xz_shlib_open_folders(w,unread,&lib))return;
 struct xz_shlib *old=NULL;int handed=0;
 pthread_mutex_lock(&open_lock);
 if(openers_running&&o->job==OPEN_RUNNING&&!__atomic_load_n(&o->cancel,__ATOMIC_ACQUIRE)){old=o->snap;o->snap=lib;handed=1;}
 pthread_mutex_unlock(&open_lock);
 xz_shlib_free(old);
 if(!handed){xz_shlib_free(lib);return;}
 __atomic_add_fetch(&o->walk_snaps,1u,__ATOMIC_RELAXED);
 __atomic_store_n(&usb_stop_scan,1,__ATOMIC_RELEASE);xz_wake_set(&wake);
}
static void folder_walk(struct opener *o, const struct xz_shmedia *media, int unread) {
 struct xz_usbf *w=NULL;uint32_t began=now_ms();
 __atomic_store_n(&o->walk_state,1,__ATOMIC_RELAXED);__atomic_store_n(&o->walk_first_ms,0u,__ATOMIC_RELAXED);
 __atomic_store_n(&o->walk_snaps,0u,__ATOMIC_RELAXED);__atomic_store_n(&o->want_folder,UINT32_MAX,__ATOMIC_RELEASE);
 __atomic_store_n(&o->walk_files,0u,__ATOMIC_RELAXED);__atomic_store_n(&o->walk_folders,0u,__ATOMIC_RELAXED);
 if(xz_usbf_begin(media->root,&w)){__atomic_store_n(&o->walk_state,3,__ATOMIC_RELAXED);return;}
 id_t self=(id_t)syscall(SYS_gettid);errno=0;int was=getpriority(PRIO_PROCESS,self);if(errno)was=0;int niced=0;
 uint32_t published_at=0,published_files=UINT32_MAX;int rc;
 for(;;){
  uint32_t want=__atomic_exchange_n(&o->want_folder,UINT32_MAX,__ATOMIC_ACQ_REL);
  /* A folder the shown list waits for: read next; one the walk read since the last library went out: that library now. */
  if(want!=UINT32_MAX){
   const struct xz_usbf_folder *f=xz_usbf_folder(w,want);
   if(f&&f->state==XZ_USBF_UNREAD)xz_usbf_want(w,want);
   else if(f){folder_publish(o,w,unread);published_at=now_ms();published_files=xz_usbf_file_count(w);}
  }
  int wanted=xz_usbf_wanted(w)!=UINT32_MAX,first=published_files==UINT32_MAX;
  /* The root and a wanted folder at the thread's own priority; the rest of the walk below the worker. */
  if(wanted||first){if(niced){setpriority(PRIO_PROCESS,self,was);niced=0;}}
  else if(!niced){setpriority(PRIO_PROCESS,self,10);niced=1;}
  uint32_t t0=now_ms();
  rc=xz_usbf_step(w,&o->cancel);
  uint32_t t1=now_ms();
  if(rc<0)break;
  __atomic_store_n(&o->walk_files,xz_usbf_file_count(w),__ATOMIC_RELAXED);
  __atomic_store_n(&o->walk_folders,xz_usbf_folder_count(w),__ATOMIC_RELAXED);
  __atomic_store_n(&o->walk_unread,xz_usbf_unread(w),__ATOMIC_RELAXED);
  if(first||wanted||!rc||(t1-published_at>=WALK_PUBLISH_MS&&xz_usbf_file_count(w)!=published_files)){
   folder_publish(o,w,unread);
   published_at=now_ms();published_files=xz_usbf_file_count(w);
   if(first){__atomic_store_n(&o->walk_first_ms,published_at-began,__ATOMIC_RELAXED);
    __atomic_store_n(&o->walk_root,xz_usbf_folder_count(w)?xz_usbf_folder_count(w)-1u:0u,__ATOMIC_RELAXED);}
  }
  if(!rc)break;
  /* Rest as long as the folder took (half the core at most), unless a folder is wanted meanwhile. */
  if(!wanted&&t1!=t0){
   uint32_t ticket=xz_wake_ticket(&o->wake);
   if(__atomic_load_n(&o->want_folder,__ATOMIC_ACQUIRE)==UINT32_MAX&&!__atomic_load_n(&o->cancel,__ATOMIC_ACQUIRE))
    xz_wake_wait(&o->wake,ticket,t1-t0>500u?500u:t1-t0);
  }
 }
 if(niced)setpriority(PRIO_PROCESS,self,was);
 __atomic_store_n(&o->walk_ms,now_ms()-began,__ATOMIC_RELAXED);
 __atomic_store_n(&o->walk_state,rc<0?3:2,__ATOMIC_RELAXED);
 xz_usbf_free(w);
}
static void *opener_run(void *argument) {
 struct opener *o=argument;
 pthread_mutex_lock(&open_lock);
 while(openers_running){
  if(o->job!=OPEN_POSTED){xz_wake_wait_locked(&o->wake,&open_lock,1000);continue;}
  o->job=OPEN_RUNNING;__atomic_store_n(&o->plus_cancel,0,__ATOMIC_RELEASE);
  struct xz_shmedia media=o->media;
  pthread_mutex_unlock(&open_lock);
  uint32_t began=now_ms();__atomic_store_n(&o->began_ms,began|1u,__ATOMIC_RELAXED);
  struct xz_shlib *lib=NULL;struct stat after;int ok;
  if(xz_shmedia_by_folder(&media)){
   int unread=o->library_unread;
   folder_walk(o,&media,unread);
   pthread_mutex_lock(&open_lock);
   if(o->job==OPEN_RUNNING)o->job=OPEN_IDLE;
   __atomic_store_n(&o->took_ms,now_ms()-began,__ATOMIC_RELAXED);__atomic_store_n(&o->began_ms,0u,__ATOMIC_RELAXED);
   __atomic_store_n(&usb_stop_scan,1,__ATOMIC_RELEASE);xz_wake_set(&wake);
   continue;
  }
  int plus_alone=media.plus[0]&&!strcmp(media.plus,media.database);
  uint64_t *hashes=NULL,digest=0;uint32_t hash_count=0;int check=0;
  if(plus_alone){
   /* No export.pdb: Plus is the stick's library. */
   struct xz_shlib_plus_info info;uint32_t t0=now_ms();
   ok=!xz_shlib_open_plus(media.database,&o->cancel,&lib,&info)&&safe_file(media.database,&after)&&same_file(&media.file,&after);
   plus_set(o,ok?PLUS_ALONE:PLUS_FAILED,ok?0:(info.code?info.code:XZ_OL_DAMAGED),ok?xz_shlib_plus_count(lib):0,now_ms()-t0,info.kdf_ms);
  }else{
   ok=!xz_shlib_open_cancellable(media.database,LIBRARY_ARENA,&o->cancel,&lib)&&
      safe_file(media.database,&after)&&same_file(&media.file,&after);
   if(!media.plus[0]){if(o->cache.verdict)plus_cache_drop(&o->cache);plus_set(o,PLUS_NONE,0,0,0,0);}
   else if(ok){
    digest=xz_shlib_path_digest(lib);
    /* Known: the same files (nothing to do) or a Plus file that did not read (the export alone). */
    if(plus_cache_holds(&o->cache,&media,digest))__atomic_store_n(&o->plus_state,o->cache.verdict,__ATOMIC_RELAXED);
    else check=!xz_shlib_path_hashes(lib,&hashes,&hash_count);
   }
  }
  if(!ok){xz_shlib_free(lib);lib=NULL;check=0;}
  __atomic_store_n(&o->took_ms,now_ms()-began,__ATOMIC_RELAXED);__atomic_store_n(&o->began_ms,0u,__ATOMIC_RELAXED);
  pthread_mutex_lock(&open_lock);
  if(__atomic_load_n(&o->cancel,__ATOMIC_ACQUIRE)||o->job!=OPEN_RUNNING){
   o->job=OPEN_IDLE;pthread_mutex_unlock(&open_lock);xz_shlib_free(lib);pthread_mutex_lock(&open_lock);check=0;
  }else{o->result=lib;o->ok=ok;o->job=OPEN_DONE;}
  /* The worker scans at once: it installs the library, or posts the next job for a stick that waited. */
  __atomic_store_n(&usb_stop_scan,1,__ATOMIC_RELEASE);xz_wake_set(&wake);
  if(check){
   /* The export's library is out; Plus is read after it, on this thread. */
   pthread_mutex_unlock(&open_lock);
   plus_check(o,&media,hashes,hash_count,digest);
   pthread_mutex_lock(&open_lock);
  }
  free(hashes);
 }
 pthread_mutex_unlock(&open_lock);
 return NULL;
}
static int opener_alive(int slot) { return __atomic_load_n(&opener[slot].created,__ATOMIC_RELAXED); }
static int folder_reading(int slot) { return __atomic_load_n(&opener[slot].walk_state,__ATOMIC_RELAXED)==1; }
static void walk_status(int slot, uint32_t v[8]) {
 const struct opener *o=&opener[slot];
 v[0]=(uint32_t)__atomic_load_n(&o->walk_state,__ATOMIC_RELAXED);v[1]=__atomic_load_n(&o->walk_files,__ATOMIC_RELAXED);
 v[2]=__atomic_load_n(&o->walk_folders,__ATOMIC_RELAXED);v[3]=__atomic_load_n(&o->walk_unread,__ATOMIC_RELAXED);
 v[4]=__atomic_load_n(&o->walk_first_ms,__ATOMIC_RELAXED);v[5]=__atomic_load_n(&o->walk_ms,__ATOMIC_RELAXED);
 v[6]=__atomic_load_n(&o->walk_snaps,__ATOMIC_RELAXED);v[7]=__atomic_load_n(&o->walk_root,__ATOMIC_RELAXED);
}
static uint32_t open_took_ms(int slot) { return __atomic_load_n(&opener[slot].took_ms,__ATOMIC_RELAXED); }
static uint32_t opening_ms(int slot) {
 uint32_t began=__atomic_load_n(&opener[slot].began_ms,__ATOMIC_RELAXED);
 return began?now_ms()-began:0u;
}
static int opener_create(struct opener *o) {
 pthread_attr_t a;
 if(pthread_attr_init(&a))return -1;
 struct sched_param normal={0};
 pthread_attr_setinheritsched(&a,PTHREAD_EXPLICIT_SCHED);
 pthread_attr_setschedpolicy(&a,SCHED_OTHER);pthread_attr_setschedparam(&a,&normal);
#ifdef __linux__
 cpu_set_t cores;CPU_ZERO(&cores);CPU_SET(0,&cores);CPU_SET(2,&cores);
 pthread_attr_setaffinity_np(&a,sizeof cores,&cores);
#endif
 int rc=pthread_attr_setstacksize(&a,OPENER_STACK);
 rc=rc?rc:pthread_create(&o->thread,&a,opener_run,o);
 if(rc){pthread_attr_setstacksize(&a,(size_t)8u<<20);rc=pthread_create(&o->thread,&a,opener_run,o);}
 pthread_attr_destroy(&a);
 return rc;
}
static void openers_start(void) {
 pthread_mutex_lock(&open_lock);openers_running=1;pthread_mutex_unlock(&open_lock);
 for(int i=0;i<XZ_SHMEDIA_SLOTS;i++){
  memset(&opener[i].media,0,sizeof opener[i].media);opener[i].job=OPEN_IDLE;opener[i].result=NULL;opener[i].cancel=0;
  if(i>=XZ_SHMEDIA_PHYSICAL_SLOTS){__atomic_store_n(&opener[i].created,0,__ATOMIC_RELAXED);continue;}
  int rc=opener_create(&opener[i]);__atomic_store_n(&opener[i].created,!rc,__ATOMIC_RELAXED);
  if(rc){char line[96];snprintf(line,sizeof line,"SHELL_OPENER: usb%d thread not created (error %d): the worker opens it",i+1,rc);xz_log(line);}
 }
}
static void openers_stop(void) {
 pthread_mutex_lock(&open_lock);openers_running=0;
 for(int i=0;i<XZ_SHMEDIA_SLOTS;i++){__atomic_store_n(&opener[i].cancel,1,__ATOMIC_RELEASE);__atomic_store_n(&opener[i].plus_cancel,1,__ATOMIC_RELEASE);}
 pthread_mutex_unlock(&open_lock);
 for(int i=0;i<XZ_SHMEDIA_SLOTS;i++){xz_wake_set(&opener[i].wake);if(opener[i].created){pthread_join(opener[i].thread,NULL);opener[i].created=0;}}
 for(int i=0;i<XZ_SHMEDIA_SLOTS;i++){xz_shlib_free(opener[i].result);opener[i].result=NULL;xz_shlib_free(opener[i].snap);opener[i].snap=NULL;opener[i].job=OPEN_IDLE;plus_cache_drop(&opener[i].cache);}
}
/* Worker. The slot's opener against the stick mounted now (media NULL: none). 1: its open of this very mount and
   export is done, *out its library (NULL when it failed); 2: still opening it; 3: an abandoned open has not ended
   yet; 0: idle. An open of anything else is abandoned. Without a thread (it could not be made) the worker opens
   the stick itself, as before. */
static int opener_poll(int slot, const struct xz_shmedia *media, struct xz_shlib **out) {
 struct opener *o=&opener[slot];struct xz_shlib *stale=NULL;int state;
 *out=NULL;
 pthread_mutex_lock(&open_lock);
 int same=media&&o->job!=OPEN_IDLE&&xz_shmedia_same(&o->media,media)&&o->media.generation==media->generation;
 /* The Plus check after an open runs while the job reads idle: it stops when the mount is not the one it opened. Not for
    a rewritten export on that mount: stock rewrites export.pdb right after a stick mounts (unit, r177), which stopped
    every check. */
 if(!media||!xz_shmedia_same_mount(&o->media,media)||o->media.generation!=media->generation)__atomic_store_n(&o->plus_cancel,1,__ATOMIC_RELEASE);
 if(o->job!=OPEN_IDLE&&!same){
  __atomic_store_n(&o->cancel,1,__ATOMIC_RELEASE);
  if(o->job==OPEN_POSTED)o->job=OPEN_IDLE;
  else if(o->job==OPEN_DONE){stale=o->result;o->result=NULL;o->job=OPEN_IDLE;}
 }
 if(same&&o->job==OPEN_DONE){*out=o->result;o->result=NULL;o->job=OPEN_IDLE;state=1;}
 else if(same&&o->snap){*out=o->snap;o->snap=NULL;state=1;} /* a stick listed by folder: the walk's newest library */
 else if(same)state=2;
 else state=o->job==OPEN_IDLE?0:3;
 /* The walk's last library may wait after its job ended: it belongs to this very mount, or it goes. */
 if(state!=1&&o->snap&&media&&o->job==OPEN_IDLE&&xz_shmedia_same(&o->media,media)&&o->media.generation==media->generation){
  *out=o->snap;o->snap=NULL;state=1;
 }
 struct xz_shlib *stale_snap=NULL;
 if(o->snap&&(!media||!xz_shmedia_same_mount(&o->media,media)||o->media.generation!=media->generation)){stale_snap=o->snap;o->snap=NULL;}
 pthread_mutex_unlock(&open_lock);
 xz_shlib_free(stale);xz_shlib_free(stale_snap);
 return state;
}
/* Worker: open this stick's export on its slot's thread (or, for a stick listed by folder, walk it there; unread: its
   library could not be read). Hub slots lazily create their opener thread on first use. 0 when posted, -1 when there is no thread. */
static int opener_post(int slot, const struct xz_shmedia *media, int unread) {
 struct opener *o=&opener[slot];int rc=-1;
 pthread_mutex_lock(&open_lock);
 if(slot>=XZ_SHMEDIA_PHYSICAL_SLOTS&&!o->created&&openers_running){
  pthread_mutex_unlock(&open_lock);
  int crc=opener_create(o);
  pthread_mutex_lock(&open_lock);
  if(!crc)__atomic_store_n(&o->created,1,__ATOMIC_RELAXED);
 }
 if(o->created&&openers_running&&o->job==OPEN_IDLE){
  __atomic_store_n(&o->plus_cancel,1,__ATOMIC_RELEASE);
  xz_shlib_free(o->snap);o->snap=NULL;o->library_unread=unread;
  o->media=*media;o->result=NULL;o->ok=0;__atomic_store_n(&o->cancel,0,__ATOMIC_RELEASE);o->job=OPEN_POSTED;rc=0;
 }
 pthread_mutex_unlock(&open_lock);
 if(!rc)xz_wake_set(&o->wake);
 return rc;
}
/* Test switch, measured on a unit with no hands at it: with /dev/shm/xz-usb1-as-folders or /dev/shm/xz-usb2-as-folders
   present, MODERN treats that slot's stick as one without a rekordbox library and lists it by folder (the partition the
   library is on). MODERN's view only: the stock player still sees the stick and its library; nothing is mounted,
   unmounted or written. Absent by default; read under media_lock (current_media) at most once a second. */
static int usb_as_folders_test(unsigned slot) {
 static uint32_t looked[2];static int on[2];
 if(slot>1)return 0; /* a port's first drive only */
 uint32_t now=now_ms();
 if(!looked[slot]||now-looked[slot]>=1000u){
  looked[slot]=now?now:1;
  int was=on[slot];
  on[slot]=access(slot?"/dev/shm/xz-usb2-as-folders":"/dev/shm/xz-usb1-as-folders",F_OK)==0;
  if(on[slot]!=was){char line[96];snprintf(line,sizeof line,"SHELL_TEST: usb%u listed by folder, as a stick without a library: %s",slot+1,on[slot]?"on":"off");xz_log(line);}
 }
 return on[slot];
}
/* Worker. A stick whose library MODERN could not read is listed by folder while that library file stays
   as it was (the export or Plus, on the mount it failed on). The library is tried again after a back-off (5 s, doubling
   to 2 minutes), once the walk has read the whole stick, so a transient read error still recovers the library; a
   library that reads replaces the folder listing. Without an opener thread (it could not be made) the stick stays
   CAN'T READ and is retried as before. */
#define FOLD_RETRY_MS 5000u
#define FOLD_RETRY_MAX_MS 120000u
static struct { int on; struct xz_shmedia media; uint32_t retry_at, backoff; } fold[XZ_SHMEDIA_SLOTS];
static void folder_analysis(int slot);
/* Worker. The active DJ profile on a drive of a hub, for its row in the picker. */
static void read_drive_dj(int slot,const char *root) {
 struct xz_dj_stick *stick=xz_dj_stick_read?malloc(sizeof *stick):NULL;
 if(!stick)return;
 xz_dj_stick_read(root,stick);
 const struct xz_dj_profile *p=stick->active>=0&&stick->active<stick->count?&stick->profile[stick->active]:NULL;
 pthread_mutex_lock(&mutex);
 memset(&drive_dj[slot],0,sizeof drive_dj[slot]);
 if(p&&!p->damaged){
  snprintf(drive_dj[slot].name,sizeof drive_dj[0].name,"%.*s",(int)sizeof drive_dj[0].name-1,p->name);
  drive_dj[slot].has_accent=p->has_accent;drive_dj[slot].accent=p->accent;
 }
 pthread_mutex_unlock(&mutex);
 free(stick);
}
/* Stock lost the stick it worked from (atomic, set on its UI thread): once it has let go of it and another stick is
   mounted on that port, one mount notice makes it take that one over (usb_stock.h). USB STOP takes it back. */
static int handover_due[2];
/* Worker. A drive of a hub that was there and is not: decks 3/4 and the stems let go of its files (usb_release.h).
   Stock reports the stick it worked from itself, the moment it is told (ram/removal.c); of the others it says nothing. */
#define XZ_STICK_LINGERING 8
static char stick_was[XZ_SHMEDIA_SLOTS][XZ_UR_POINT];
static int stick_was_hub[XZ_SHMEDIA_SLOTS];
static char stick_lingering[2][XZ_STICK_LINGERING][XZ_UR_POINT];
static void stick_report_gone(int phys,int hub,const char *root) {
 if(!hub||!xz_usb_release_stick_gone)return;
 if(!stock_stick[phys].known||strcmp(stock_stick[phys].root,root)!=0)
  xz_usb_release_stick_gone(phys+1,root,0);
}
static int stick_in_other_slot(int skip_slot,const char *root) {
 for(int s=0;s<XZ_SHMEDIA_SLOTS;s++)
  if(s!=skip_slot&&stick_was[s][0]&&!strcmp(stick_was[s],root))return 1;
 return 0;
}
static void stick_lingering_sweep_port(int phys) {
 for(int k=0;k<XZ_STICK_LINGERING;k++){
  if(!stick_lingering[phys][k][0])continue;
  if(stick_in_other_slot(-1,stick_lingering[phys][k])){stick_lingering[phys][k][0]=0;continue;}
  if(!xz_usb_release_mounted||!xz_usb_release_mounted(stick_lingering[phys][k])){
   char root[XZ_UR_POINT];
   memcpy(root,stick_lingering[phys][k],sizeof root);
   root[sizeof root-1]=0;
   stick_lingering[phys][k][0]=0;
   stick_report_gone(phys,1,root);
  }
 }
}
static void stick_lingering_add(int phys,const char *root) {
 for(int k=0;k<XZ_STICK_LINGERING;k++)
  if(stick_lingering[phys][k][0]&&!strcmp(stick_lingering[phys][k],root))return;
 stick_lingering_sweep_port(phys);
 for(int k=0;k<XZ_STICK_LINGERING;k++)if(!stick_lingering[phys][k][0]){
  size_t n=strlen(root)+1;
  if(n<=sizeof stick_lingering[0][0])memcpy(stick_lingering[phys][k],root,n);
  return;
 }
}
static void stick_seen(int slot,int found,const struct xz_shmedia *media) {
 int phys=slot_physical(slot);
 int hub=((__atomic_load_n(&media_hub_ports,__ATOMIC_ACQUIRE)>>phys)&1u)||slot>=XZ_SHMEDIA_PHYSICAL_SLOTS;
 if(found){
  for(int k=0;k<XZ_STICK_LINGERING;k++)
   if(stick_lingering[phys][k][0]&&!strcmp(stick_lingering[phys][k],media->root))stick_lingering[phys][k][0]=0;
 }
 if(slot<XZ_SHMEDIA_PHYSICAL_SLOTS)stick_lingering_sweep_port(phys);
 if(found&&!strcmp(stick_was[slot],media->root)){if(hub)stick_was_hub[slot]=1;return;}
 if((found||!media->probe_error)&&stick_was[slot][0]){
  int had_hub=hub||stick_was_hub[slot];
  if(!stick_in_other_slot(slot,stick_was[slot])){
   if(had_hub&&xz_usb_release_mounted&&xz_usb_release_mounted(stick_was[slot]))
    stick_lingering_add(phys,stick_was[slot]);
   else
    stick_report_gone(phys,had_hub,stick_was[slot]);
  }
  stick_was[slot][0]=0;stick_was_hub[slot]=0;
 }
 if(found){
  size_t n=strlen(media->root)+1;
  if(n<=sizeof stick_was[0]){memcpy(stick_was[slot],media->root,n);stick_was_hub[slot]=hub;}
 }
}
void xz_shell_runtime_usb_pulled(int slot,int due) {
 if(slot!=1&&slot!=2)return;
 __atomic_store_n(&handover_due[slot-1],due,__ATOMIC_RELEASE);
 if(due){__atomic_store_n(&usb_stop_scan,1,__ATOMIC_RELEASE);xz_wake_set(&wake);}
}
static int handover_waits(void) { return __atomic_load_n(&handover_due[0],__ATOMIC_ACQUIRE)||__atomic_load_n(&handover_due[1],__ATOMIC_ACQUIRE); }
static int handover_mounted(void *unused,const char *path) { (void)unused;return xz_usb_release_mounted(path); }
static void handover(int phys,const struct xz_usb_stock_port *port) {
 static int said[2];
 if(!__atomic_load_n(&handover_due[phys],__ATOMIC_ACQUIRE)){said[phys]=0;return;}
 int hub=(__atomic_load_n(&media_hub_ports,__ATOMIC_ACQUIRE)>>phys)&1u;
 char path[XZ_USB_STOCK_PATH],line[200];
 enum xz_usb_handover next=XZ_USB_HANDOVER_DONE;
 if(hub&&xz_usb_stock_handover&&xz_usb_release_mounted&&xz_usb_release_mount_notice)next=xz_usb_stock_handover(port,handover_mounted,NULL,path);
 if(next==XZ_USB_HANDOVER_WAIT)return;
 if(next==XZ_USB_HANDOVER_FULL){
  if(!said[phys]){
   snprintf(line,sizeof line,"SHELL_USB_HANDOVER: usb%d: stock lists %d partitions and chooses from at most %d with one more; decks 3 and 4 only until one goes",
    phys+1,port->listed,XZ_USB_STOCK_LIST_MAX);xz_log(line);said[phys]=1;
  }
  return;
 }
 __atomic_store_n(&handover_due[phys],0,__ATOMIC_RELEASE); /* one notice, whatever the write says */
 if(next!=XZ_USB_HANDOVER_SEND)return;
 int rc=xz_usb_release_mount_notice(phys+1,path);
 snprintf(line,sizeof line,"SHELL_USB_HANDOVER: usb%d: stock's stick was pulled; told it to take %s (%d)",phys+1,path,rc);xz_log(line);
}
/* Worker, after each look at the mounts: which stick stock works from on each port. */
static void stock_look(void) {
 for(int phys=0;phys<2;phys++){
  struct xz_usb_stock_port port;int slot=stock_slot_now(phys,&port);
  stock_stick[phys].known=port.known;snprintf(stock_stick[phys].root,sizeof stock_stick[0].root,"%s",port.selected);
  if(slot!=stock_slot[phys]){
   pthread_mutex_lock(&mutex);
   __atomic_store_n(&stock_slot[phys],slot,__ATOMIC_RELEASE);
   if(xz_plus_rows_clear_slot)xz_plus_rows_clear_slot(phys); /* rows given to stock were the other stick's */
   if(refreshed)fill_slots_locked();
   dirty_flag=1;
   pthread_mutex_unlock(&mutex);
   char line[96];snprintf(line,sizeof line,"SHELL_USB_STOCK: usb%d: decks 1/2 play from %s",phys+1,slot<0?"no stick":slot_display_name(slot));xz_log(line);
  }
  handover(phys,&port);
 }
}

/* ---- eject one stick of a hub (usb_release.h) ----
   Never the one stock works from: its decks, recorder and database are let go of by USB STOP only. */
static int eject_result; /* atomic: 1 done, 2 not mounted any more, 3 still in use */
static void *eject_main(void *unused) {
 (void)unused;
 int rc=xz_usb_release_eject(eject.root); /* fixed while busy */
 __atomic_store_n(&eject_result,!rc?1:rc==-ENOENT?2:3,__ATOMIC_RELEASE);
 xz_wake_set(&wake);
 return NULL;
}
static void eject_locked(int slot,uint32_t now) {
 char text[64];int phys=slot_physical(slot);
 if(phys<0||usb[slot].status==USB_NONE||!usb[slot].media.root[0]){refuse();notice_locked(now,"THIS DRIVE IS NOT CONNECTED");return;}
 if(eject.busy){refuse();notice_locked(now,"WAIT: ANOTHER DRIVE IS BEING EJECTED");return;}
 struct xz_usb_stock_port port;int stock=stock_slot_now(phys,&port);
 if(stock<0||stock==slot||port_drives(phys)<2){
  refuse();snprintf(text,sizeof text,stock==slot?"%s PLAYS ON DECKS 1/2: USE USB STOP":"%s: USE USB STOP",slot_display_name(slot));
  notice_locked(now,text);return;
 }
 if(!xz_usb_release_eject){refuse();notice_locked(now,"EJECT IS NOT AVAILABLE: USE USB STOP");return;}
 eject.slot=slot;snprintf(eject.root,sizeof eject.root,"%s",usb[slot].media.root);
 snprintf(eject.label,sizeof eject.label,"%s",slot_display_name(slot));
 pthread_t thread;
 if(XZ_WORKER_CREATE(&thread,eject_main,NULL)){refuse();notice_locked(now,"EJECT IS NOT AVAILABLE: USE USB STOP");return;}
 pthread_detach(thread);
 eject.busy=1;if(refreshed)fill_slots_locked();
 dirty_flag=1;
 snprintf(text,sizeof text,"EJECTING %s: KEEP IT CONNECTED",eject.label);notice_locked(now,text);
}
/* mutex held */
static void eject_done_locked(uint32_t now) {
 int result=__atomic_exchange_n(&eject_result,0,__ATOMIC_ACQ_REL);
 if(!result)return;
 char text[64];
 snprintf(text,sizeof text,result==1?"%s: SAFE TO REMOVE":result==2?"%s IS NO LONGER CONNECTED":"%s IS IN USE: NOT EJECTED",eject.label);
 eject.busy=0;scan_soon=1;if(refreshed)fill_slots_locked();
 dirty_flag=1;notice_locked(now,text);
}
static void scan_usb(void) {
 static struct xz_shmedia seen[XZ_SHMEDIA_SLOTS];
 static uint32_t retry_at[XZ_SHMEDIA_SLOTS];
 for(unsigned slot=0;slot<XZ_SHMEDIA_SLOTS;slot++){
  struct xz_shmedia media;int found,unread=0;
  found=media_at((int)slot,!slot,&media); /* one look at the mounts for the whole pass */
  stick_seen((int)slot,found,&media);
  if(found&&!xz_shmedia_by_folder(&media)&&fold[slot].on){
   int same=xz_shmedia_same(&fold[slot].media,&media)&&fold[slot].media.generation==media.generation;
   int retry=same&&(int32_t)(now_ms()-fold[slot].retry_at)>=0&&__atomic_load_n(&opener[slot].walk_state,__ATOMIC_RELAXED)!=1;
   if(same&&!retry){
    media.database[0]=0;media.plus[0]=0;memset(&media.file,0,sizeof media.file);
    memset(&media.plus_file,0,sizeof media.plus_file);memset(&media.plus_wal,0,sizeof media.plus_wal);unread=1;
   }else{
    fold[slot].on=0; /* the stick or its library changed, or it is time to try the library again */
    if(!same)fold[slot].backoff=0;
   }
  }
  if(!found){fold[slot].on=0;fold[slot].backoff=0;}
  if(slot<XZ_SHMEDIA_PHYSICAL_SLOTS){
   int plain=!found&&xz_shmedia_mounted(&xz_shmedia_system,(int)slot);
   pthread_mutex_lock(&mutex);if(usb_plain[slot]!=plain){usb_plain[slot]=plain;dirty_flag=1;}pthread_mutex_unlock(&mutex);
  }
  const char *path=media.database;struct stat st=media.file;
  int same_mount=found&&xz_shmedia_same_mount(&seen[slot],&media);
  if(!same_mount)own_forget((int)slot); /* the resolver's export.pdb copy goes with the stick, not on its next use */
  struct xz_shlib *next=NULL;int loading=0,opened=0;
  int open_state=opener_poll((int)slot,found?&media:NULL,&next);
  if(open_state==2)continue; /* this stick is opening on its own thread: LOADING */
  if(open_state==1)opened=1;
  else{
   /* An unchanged export can recover from a transient USB read error. A stick listed by folder whose library is due to
      be tried again (the media says library, the shown listing is by folder) goes on to the open. */
   int retry_library=usb[slot].lib&&xz_shlib_by_folder(usb[slot].lib)&&!xz_shmedia_by_folder(&media);
   if(same_mount&&usb[slot].generation==xz_extra_source_generation((int)slot+1)&&
      ((usb[slot].lib&&!retry_library)||(usb[slot].status==USB_ERROR&&xz_shmedia_same(&seen[slot],&media)&&(int32_t)(now_ms()-retry_at[slot])<0)))continue;
   if(!found&&!seen[slot].mount_id)continue;
   if(found&&open_state==3)continue; /* an abandoned open of the stick before ends first (its next read) */
   if(found&&!opener_post((int)slot,&media,unread)){
    loading=1;
    /* A rewritten export on the same stick: the one read before serves until the new one is in. */
    if(same_mount&&usb[slot].lib&&usb[slot].generation==media.generation){
     /* A folder listing shown while its library is tried again stays READY: the try may well fail again. */
     if(!retry_library){pthread_mutex_lock(&mutex);usb[slot].status=USB_LOADING;dirty_flag=1;pthread_mutex_unlock(&mutex);}
     continue;
    }
   }else if(found&&xz_shmedia_by_folder(&media)){
    /* No opener thread: a stick listed by folder is walked only there (it reads and publishes as it goes). */
    opened=1;
   }else if(found){
    /* No opener thread: open here, as the worker always did. */
    pthread_mutex_lock(&mutex);usb[slot].status=USB_LOADING;dirty_flag=1;pthread_mutex_unlock(&mutex);
    __atomic_store_n(&browser_worker_stage,2,__ATOMIC_RELAXED);
    if(media.plus[0]&&!strcmp(media.plus,path)?xz_shlib_open_plus(path,NULL,&next,NULL):xz_shlib_open(path,LIBRARY_ARENA,&next)){xz_shlib_free(next);next=NULL;}
    opened=1;
   }
  }
  uint64_t free_bytes=0,total_bytes=0;int space=0,rdonly=0;char root[1024]="";
  if(opened){
   struct stat after;int by_folder=xz_shmedia_by_folder(&media);
   if(!next||(!by_folder&&(!safe_file(path,&after)||!same_file(&st,&after)))||!media_still_current((int)slot,&media)){
    xz_shlib_free(next);next=NULL;__atomic_add_fetch(&xz_mods_shell_proof_v1.library_errors,1,__ATOMIC_RELAXED);
    /* A library MODERN cannot read: the stick is listed by folder instead (its tile says so), from the next scan; the
       folder listing already shown (a retry that failed again) stays. */
    if(found&&!by_folder&&opener_alive((int)slot)&&media_still_current((int)slot,&media)){
     fold[slot].on=1;fold[slot].media=media;
     fold[slot].backoff=fold[slot].backoff?(fold[slot].backoff*2u>FOLD_RETRY_MAX_MS?FOLD_RETRY_MAX_MS:fold[slot].backoff*2u):FOLD_RETRY_MS;
     fold[slot].retry_at=now_ms()+fold[slot].backoff;
     pthread_mutex_lock(&mutex);
     if(!(usb[slot].lib&&xz_shlib_by_folder(usb[slot].lib)))usb[slot].status=USB_LOADING;else usb[slot].status=USB_READY;
     scan_soon=1;dirty_flag=1;pthread_mutex_unlock(&mutex);
     seen[slot]=media;
     if(debug){char line[96];snprintf(line,sizeof line,"SHELL_LIBRARY: usb%u library not read: listed by folder",slot+1);xz_log(line);}
     continue;
    }
   }
  }
  /* The walk of a stick listed by folder went on: its newer library takes the older one's place without starting over
     (same mount, same generation, ids kept): lists stay shown until rebuilt, queued loads and caches stay. */
  if(opened&&next&&same_mount&&xz_shlib_by_folder(next)&&usb[slot].lib&&xz_shlib_by_folder(usb[slot].lib)&&
     usb[slot].generation==media.generation&&xz_shmedia_same(&usb[slot].media,&media)){
   pthread_mutex_lock(&mutex);
   if(retired.libs<RETIRED_LIBS)retired.lib[retired.libs++]=usb[slot].lib;
   usb[slot].lib=next;usb[slot].status=USB_READY;usb[slot].tracks=xz_shlib_track_count(next);
   __atomic_add_fetch(&jog_art_library[slot],1u,__ATOMIC_ACQ_REL);
   if(slot<XZ_SHMEDIA_PHYSICAL_SLOTS)xz_mods_shell_proof_v1.library_tracks[slot]=usb[slot].tracks;
   for(int k=0;k<L_COUNT;k++)if(lists[k].source==(int)slot&&lists[k].requested){
    if(lists[k].result&&lists[k].built==lists[k].wanted)lists[k].keep_shown=1;
    lists[k].wanted++;xz_wake_set(&wake);
   }
   if(refreshed)fill_slots_locked();
   dirty_flag=1;
   pthread_mutex_unlock(&mutex);
   drain_retired();
   folder_analysis((int)slot);
   seen[slot]=media;
   continue;
  }
  if(found){
   snprintf(root,sizeof root,"%s",media.root); /* the mount point: the export may be in PIONEER or .PIONEER */
   struct statvfs vfs;
   if(!statvfs(root,&vfs)){free_bytes=(uint64_t)vfs.f_bavail*vfs.f_frsize;total_bytes=(uint64_t)vfs.f_blocks*vfs.f_frsize;space=1;rdonly=!!(vfs.f_flag&ST_RDONLY);}
  }
  pthread_mutex_lock(&mutex);
  /* A wave job may have timed out while this export was unreadable. */
  if(next&&!usb[slot].lib)for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
   if(wave_job[d].request.media.generation==media.generation){
    wave_job[d].wanted++;wave_job[d].retry_at=0;wave_job[d].requested_us=mono_us();
   }
  }
  if(usb[slot].lib&&retired.libs<RETIRED_LIBS)retired.lib[retired.libs++]=usb[slot].lib;
  usb[slot].lib=next;usb[slot].status=next?USB_READY:loading?USB_LOADING:found||media.probe_error?USB_ERROR:USB_NONE;
  usb[slot].media=media;
  __atomic_add_fetch(&jog_art_library[slot],1u,__ATOMIC_ACQ_REL);
  xz_shrt_queue_drop_generation(&queue,usb[slot].generation); /* LOADs of this slot, before its new library */
  for(int k=0;k<XZ_SHELL_NATIVE_DECKS;k++)
   if(load_again[k].pending&&load_again[k].command.media_generation==usb[slot].generation&&(!found||!same_mount))load_again[k].pending=0;
  usb[slot].generation=found?media.generation:0;
  /* Rows given to stock for this port belong to the stick that was mounted (plus_rows.h). */
  if(!same_mount&&xz_plus_rows_clear_slot&&stock_slot[slot_physical((int)slot)]==(int)slot)xz_plus_rows_clear_slot(slot_physical((int)slot));
  if((!same_mount||!next)&&art_ctx&&xz_shart_invalidate_slot){
   xz_shart_invalidate_slot(art_ctx,(int)slot);
   __atomic_add_fetch(&jog_art_purge[slot],1u,__ATOMIC_ACQ_REL);
   for(int i=0;i<XZ_SHELL_BROWSE_WINDOW;i++)if(row_art_key[i].slot==(int)slot)row_art_key[i].valid=0;
   for(int d=0;d<XZ_SHELL_DECKS;d++)if(deck_art_key[d].slot==(int)slot)deck_art_key[d].valid=0;
   if(highlight_art_key.slot==(int)slot)highlight_art_key.valid=0;
  }
  if(shell.load_choice.mode&&!strcmp(shell.load_choice.source,slot_browse_name((int)slot))&&shell.load_choice.media_generation!=usb[slot].generation)shell.load_choice.mode=0;
  for(int i=0;i<PREVIEW_CACHE;i++)if(previews[i].slot==(int)slot)previews[i].state=0; /* ids belong to the old export */
  for(int i=0;i<CUE_CACHE;i++)if(cue_cache[i].slot==(int)slot)cue_cache[i].state=0;
  if(cue_want.slot==(int)slot)cue_want.pending=0;
  if(preview_want.slot==(int)slot)preview_want.n=0;
  for(unsigned i=0;i<le_count;)if(le_queue[i].slot==(int)slot){memmove(le_queue+i,le_queue+i+1,(size_t)(--le_count-i)*sizeof *le_queue);}else i++;
  /* A queued playlist edit must never transfer to a replacement stick. */
  for(unsigned i=0;i<pl_count;){unsigned at=(pl_head+i)%PL_QUEUE;if(pl_queue[at].slot==(int)slot){for(unsigned j=i;j<pl_count-1;j++)pl_queue[(pl_head+j)%PL_QUEUE]=pl_queue[(pl_head+j+1)%PL_QUEUE];pl_count--;}else i++;}
  if(!same_mount)memset(&drive_dj[slot],0,sizeof drive_dj[slot]);
  memset(&mys[slot],0,sizeof mys[slot]);if(mys_job.slot==(int)slot)mys_job.pending=0;
  mys_state[slot]=XZ_SHELL_MY_READY;mys_result[slot][0]=0;
  usb[slot].tracks=xz_shlib_track_count(next);usb[slot].space_known=space;
  usb[slot].free_bytes=free_bytes;usb[slot].total_bytes=total_bytes;usb[slot].rdonly=rdonly;
  snprintf(usb[slot].root,sizeof usb[slot].root,"%s",next?root:"");
  /* This stick's playlist edits: read from its sidecar below, or gone with it. */
  xz_shpl_free(&edits[slot]);
  struct xz_shell_playlist_ref *old_refs=refs[slot].list;refs[slot].list=NULL;refs[slot].n=0;
  if(!same_mount){for(unsigned i=0;i<played_n;)if(played[i].slot==(int)slot)played[i]=played[--played_n];else i++;}
  if(!found)usb_mounted_ms[slot]=0;else if(!same_mount)usb_mounted_ms[slot]=now_ms()|1u;
  if(slot<XZ_SHMEDIA_PHYSICAL_SLOTS)xz_mods_shell_proof_v1.library_tracks[slot]=usb[slot].tracks;
  for(int k=0;k<L_COUNT;k++)if(lists[k].source==(int)slot){retire_list(lists[k].result);xz_extra_order_release(lists[k].order);lists[k].order=NULL;lists[k].result=NULL;lists[k].requested=0;}
  if(browse_source==(int)slot&&!next)browse_source=-1;
  for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)if(!next&&hint[d].pending&&hint[d].slot==(int)slot)hint[d].pending=0;
  if(refreshed)fill_slots_locked();
  dirty_flag=1;
  pthread_mutex_unlock(&mutex);
  free(old_refs);
  drain_retired();
  /* The analysis index and stem map belong to the stick, not to export.pdb (the deck writes its history
     there): keep them while the same stick stays mounted with the same analysis, rebuild on a new
     mount or changed analysis, drop them when it is gone. */
  const char *why="unmounted";
  if(next&&same_mount&&!strcmp(analysis[slot].root,root)&&analysis[slot].index&&xz_shana_signature(root)==analysis[slot].signature&&
     analysis[slot].tracks==xz_shlib_track_count(next))why="kept";
  else if(next){
   why=!analysis[slot].root[0]||strcmp(analysis[slot].root,root)?"mounted":analysis[slot].index&&
       analysis[slot].tracks!=xz_shlib_track_count(next)&&xz_shana_signature(root)==analysis[slot].signature?"library_grew":"analysis_changed";
   forget_root(analysis[slot].root);pthread_mutex_lock(&mutex);analysis_drop((int)slot);pthread_mutex_unlock(&mutex);
   pthread_mutex_lock(&analysis_lock);snprintf(analysis[slot].root,sizeof analysis[slot].root,"%s",root);pthread_mutex_unlock(&analysis_lock);
   analysis[slot].pending=1;
  }else{forget_root(analysis[slot].root);pthread_mutex_lock(&mutex);analysis_drop((int)slot);pthread_mutex_unlock(&mutex);}
  if(next){
   struct xz_shpl_set loaded_edits;
   int rc=xz_shpl_load(&loaded_edits,root);
   int live=media_still_current((int)slot,&media);
   pthread_mutex_lock(&mutex);
   if(!live)scan_soon=1;
   if(live&&!rc&&usb[slot].lib==next){xz_shpl_free(&edits[slot]);edits[slot]=loaded_edits;xz_shpl_init(&loaded_edits);}
   pthread_mutex_unlock(&mutex);
   if((__atomic_load_n(&media_hub_ports,__ATOMIC_ACQUIRE)>>slot_physical((int)slot))&1u)read_drive_dj((int)slot,root);
   static struct xz_shms_files read_back;int files=xz_shms_read(root,&read_back);
   live=media_still_current((int)slot,&media);
   pthread_mutex_lock(&mutex);
   if(!live)scan_soon=1;
   if(live&&usb[slot].lib==next){mys[slot]=read_back;if(refreshed)fill_slots_locked();dirty_flag=1;}
   if(debug){char line[200];snprintf(line,sizeof line,"SHELL_MYSETTINGS: usb%u files=%d states=%d/%d/%d/%d readonly=%d",slot+1,files,
    read_back.state[MS_PLAYER],read_back.state[MS_PLAYER2],read_back.state[MS_MIXER],read_back.state[MS_DEVICE],mys_readonly);xz_log(line);}
   pthread_mutex_unlock(&mutex);
   xz_shpl_free(&loaded_edits);
   if(debug){char line[200];snprintf(line,sizeof line,"SHELL_PLAYLISTS: usb%u sidecar=%s edited=%u readonly=%d",slot+1,rc?"unreadable":"ok",edits[slot].n,rdonly);xz_log(line);}
   if(live)publish_refs((int)slot);
  }
  /* Bound repeated failures without requiring a remount or an export rewrite. */
  retry_at[slot]=now_ms()+5000u;
  seen[slot]=media;
  if(debug){char line[1400];snprintf(line,sizeof line,"SHELL_LIBRARY: usb%u %s tracks=%u mount=%d source=%s analysis=%s mount_error=%d open_ms=%u",slot+1,
   next?path:loading?"loading":"none",usb[slot].tracks,found,media.source[0]?media.source:"-",why,media.probe_error,
   opened?__atomic_load_n(&opener[slot].took_ms,__ATOMIC_RELAXED):0u);xz_log(line);}
 }
 for(int phys=0;phys<2;phys++)stick_lingering_sweep_port(phys);
}

/* ---- DECK 3 / DECK 4: the players' resolver and master BPM (extra_decks.h; the players' worker) ----
   While the shell has the stick's library (FLAGSHIP), the row is copied from it under its lock. Otherwise
   (CLASSIC, where the shell does not run, or before its first scan) the resolver keeps its own copy per
   stick, opened on the first LOAD, reopened when export.pdb changes and dropped when the stick goes; once
   the shell serves a stick, that copy is dropped. The analysis folder is the row's own analysis path, checked
   by opening that one file (xz_shana_locate): never a search of the stick, which opened a file per track of
   the library before the first LOAD on DECK 3/4 went on. Lock order: mutex, then analysis_lock;
   resolver_lock is never held with either. */
#define RESOLVER_ARENA ((size_t)1u<<20)  /* the reader only: no list is built from this copy */
static pthread_mutex_t resolver_lock=XZ_MUTEX_INITIALIZER;
static struct { char db[1024], root[1024]; struct stat st; struct xz_shmedia media; struct xz_shlib *lib; } own[XZ_SHMEDIA_SLOTS];
static void own_drop(int slot) { xz_shlib_free(own[slot].lib);memset(&own[slot],0,sizeof own[slot]); }
static void own_forget(int slot) {
 pthread_mutex_lock(&resolver_lock);
 if(own[slot].lib)own_drop(slot);
 pthread_mutex_unlock(&resolver_lock);
}
/* The stick's export as mounted now, or NULL. resolver_lock held. */
static struct xz_shlib *own_library(int slot) {
 struct xz_shmedia media;int found=current_media(slot,&media);
 const char *path=media.database,*root=media.root;struct stat st=media.file;
 if(!found){if(own[slot].lib)own_drop(slot);return NULL;}
 if(own[slot].lib&&xz_shmedia_same(&own[slot].media,&media))return own[slot].lib;
 xz_shlib_free(own[slot].lib);own[slot].lib=NULL;
 struct xz_shlib *lib=NULL;struct stat after;
 if(xz_shlib_open(path,RESOLVER_ARENA,&lib)||!safe_file(path,&after)||!same_file(&st,&after)||!media_still_current(slot,&media)){xz_shlib_free(lib);return NULL;}
 own[slot].lib=lib;own[slot].st=st;own[slot].media=media;
 snprintf(own[slot].db,sizeof own[slot].db,"%s",path);snprintf(own[slot].root,sizeof own[slot].root,"%s",root);
 return lib;
}
/* A database analysis path is under 80 characters (shell_analysis.c); a longer one is not rekordbox's and finds nothing. */
#define ANALYSIS_FILE 96
/* The rows of lib that name the file at track (its path below the stick's root): how many, with the first max rows'
   analysis paths. A walk of the rows in memory, no reads. The lock that keeps lib is held. */
static int track_analysis_rows(const struct xz_shlib *lib, const char *track, char (*file)[ANALYSIS_FILE], int max) {
 int n=0;
 for(uint32_t i=0,count=xz_shlib_track_count(lib);i<count&&n<max;i++){
  const struct xz_shlib_track *t=xz_shlib_track_at(lib,i);
  if(!strcasecmp(xz_shlib_text(lib,t->file_path),track))snprintf(file[n++],ANALYSIS_FILE,"%s",xz_shlib_text(lib,t->analysis_path));
 }
 return n;
}
/* CLASSIC's own waveforms and the arcade's (ui/layered_wave_source.h; their worker threads). They know a deck by its
   file only, and searched every analysis file on the stick for it. */
int xz_track_analysis(const char *source, char *base, size_t cap) {
 if(!source||!base||!cap)return 1;
 for(int slot=0;slot<XZ_SHMEDIA_SLOTS;slot++){
  struct xz_shmedia media;if(!media_at(slot,!slot,&media))continue;
  size_t root=strlen(media.root);
  if(!root||strncmp(source,media.root,root)||source[root]!='/')continue;
  char file[2][ANALYSIS_FILE];int rows=0;
  pthread_mutex_lock(&mutex);
  const struct xz_shlib *lib=usb[slot].lib;
  if(lib&&xz_shmedia_same_mount(&usb[slot].media,&media)&&usb[slot].generation==media.generation)rows=track_analysis_rows(lib,source+root,file,2);
  else lib=NULL;
  pthread_mutex_unlock(&mutex);
  if(!lib){
   pthread_mutex_lock(&resolver_lock);
   rows=track_analysis_rows(own_library(slot),source+root,file,2);
   pthread_mutex_unlock(&resolver_lock);
  }
  for(int i=0;i<rows;i++)if(!xz_shana_locate(media.root,&(struct xz_shana_path){source+root,file[i]},base,cap))return 0;
  return rows?-1:1;
 }
 return 1;
}
static void set_anlz(struct xz_extra_track *out, const char *dir) {
 if(strlen(dir)<sizeof out->anlz_dir)snprintf(out->anlz_dir,sizeof out->anlz_dir,"%s",dir);
}
int xz_extra_resolve_track(int source, uint32_t track_id, struct xz_extra_track *out) {
 if(!out)return -1;
 memset(out,0,sizeof *out);
 if(source<1||source>XZ_SHMEDIA_SLOTS||!track_id)return -1;
 int slot=source-1,rc=-1,shell_lib=0;
 struct xz_shmedia current;if(!current_media(slot,&current)){
  pthread_mutex_lock(&mutex);scan_soon=1;xz_wake_set(&wake);pthread_mutex_unlock(&mutex);return -1;
 }
 int phys=slot_physical(slot);
 char track[1024]="",root[1024]="",file[ANALYSIS_FILE]="",dir[1024];
 pthread_mutex_lock(&mutex);
 struct xz_shlib *lib=usb[slot].lib;
 if(lib&&(!xz_shmedia_same_mount(&usb[slot].media,&current)||usb[slot].generation!=current.generation)){lib=NULL;scan_soon=1;xz_wake_set(&wake);}
 if(lib){
  shell_lib=1;
  const struct xz_shlib_track *t=xz_shlib_track(lib,track_id);
  if(t){
   snprintf(track,sizeof track,"%s",xz_shlib_text(lib,t->file_path));snprintf(root,sizeof root,"%s",usb[slot].root);
   snprintf(file,sizeof file,"%s",xz_shlib_text(lib,t->analysis_path));
   rc=xz_shrt_extra_track(out,source,track_id,root,track,xz_shlib_text(lib,t->title),xz_shlib_text(lib,t->artist),
    xz_shlib_text(lib,t->key),t->bpm_x100);
   if(!rc){out->autoload_hot_cues=t->autoload_hot_cues;out->physical_source=phys+1;}
  }
 }
 pthread_mutex_unlock(&mutex);
 if(shell_lib){
  if(rc)return -1;
  own_forget(slot);
  if(!xz_shana_locate(root,&(struct xz_shana_path){track,file},dir,sizeof dir))set_anlz(out,dir);
  return 0;
 }
 pthread_mutex_lock(&resolver_lock);
 lib=own_library(slot);
 const struct xz_shlib_track *t=lib?xz_shlib_track(lib,track_id):NULL;
 if(t){
  snprintf(track,sizeof track,"%s",xz_shlib_text(lib,t->file_path));snprintf(root,sizeof root,"%s",own[slot].root);
  rc=xz_shrt_extra_track(out,source,track_id,root,track,xz_shlib_text(lib,t->title),xz_shlib_text(lib,t->artist),
   xz_shlib_text(lib,t->key),t->bpm_x100);
  if(!rc){out->autoload_hot_cues=t->autoload_hot_cues;out->physical_source=phys+1;}
  snprintf(file,sizeof file,"%s",xz_shlib_text(lib,t->analysis_path));
 }
 pthread_mutex_unlock(&resolver_lock);
 if(t&&!rc&&!xz_shana_locate(root,&(struct xz_shana_path){track,file},dir,sizeof dir))set_anlz(out,dir);
 return rc;
}
/* Title and artist by rekordbox id, for the tracklist (tracklist_runtime.c, its writer thread). Copied from the
   shell's library when it holds the stick as mounted now, else from the resolver's own copy, which reads the
   stick's export.pdb once per mount when nothing has opened it yet (CLASSIC with only DECK 1/2 in use). Never
   touches the analysis index. 0 found, -1 not. */
int xz_track_text(int source, uint32_t track_id, char *title, size_t title_cap, char *artist, size_t artist_cap) {
 if(source<1||source>XZ_SHMEDIA_SLOTS||!track_id||!title||!artist||!title_cap||!artist_cap)return -1;
 title[0]=artist[0]=0;
 int slot=source-1,rc=-1;
 struct xz_shmedia current;if(!current_media(slot,&current))return -1;
 pthread_mutex_lock(&mutex);
 struct xz_shlib *lib=usb[slot].lib;
 if(lib&&xz_shmedia_same_mount(&usb[slot].media,&current)&&usb[slot].generation==current.generation){
  const struct xz_shlib_track *t=xz_shlib_track(lib,track_id);
  if(t){
   const char *a=xz_shlib_text(lib,t->title),*b=xz_shlib_text(lib,t->artist);
   snprintf(title,title_cap,"%s",a?a:"");snprintf(artist,artist_cap,"%s",b?b:"");rc=0;
  }
  pthread_mutex_unlock(&mutex);
  return rc;
 }
 pthread_mutex_unlock(&mutex);
 pthread_mutex_lock(&resolver_lock);
 lib=own_library(slot);
 const struct xz_shlib_track *t=lib?xz_shlib_track(lib,track_id):NULL;
 if(t){
  const char *a=xz_shlib_text(lib,t->title),*b=xz_shlib_text(lib,t->artist);
  snprintf(title,title_cap,"%s",a?a:"");snprintf(artist,artist_cap,"%s",b?b:"");rc=0;
 }
 pthread_mutex_unlock(&resolver_lock);
 return rc;
}
int32_t xz_extra_native_master_bpm(void) { return xz_shell_model_master_bpm(model_read); }
int xz_extra_resolve_track_checked(int source,uint32_t id,uint64_t generation,struct xz_extra_track *out) {
 if(!out)return -1;
 memset(out,0,sizeof *out);
 if(source<1||source>XZ_SHMEDIA_SLOTS||!generation)return -1;
 struct xz_shmedia before,after;
 if(!current_media(source-1,&before)||before.generation!=generation)return -1;
 int rc=xz_extra_resolve_track(source,id,out);
 if(rc||!current_media(source-1,&after)||!xz_shmedia_same_mount(&before,&after)||after.generation!=generation){
  memset(out,0,sizeof *out);return -1;
 }
 return 0;
}

/* Worker: one playlist edit. The stick's own track order is read here (the reader is worker-only), the
   edit applies to the authoritative set under the lock, the set is written to the stick atomically, and
   on a refused write the set goes back to what is on the stick and the shell says why. */
static void publish_refs(int slot) {
 struct xz_shpl_set copy;struct xz_shell_playlist_ref *list=NULL;int n=0;
 pthread_mutex_lock(&mutex);struct xz_shlib *lib=usb[slot].lib;int ok=!xz_shpl_copy(&copy,&edits[slot]);pthread_mutex_unlock(&mutex);
 if(!ok)return;
 int most=xz_shlib_playlist_refs_most(lib,&copy);
 if(most>0){
  if(!(list=malloc((size_t)most*(sizeof *list+sizeof(struct xz_shlib_playlist_ref))))){xz_shpl_free(&copy);return;} /* the list shown stays */
  struct xz_shlib_playlist_ref *names=(struct xz_shlib_playlist_ref *)(void *)(list+most);
  n=xz_shlib_playlist_refs(lib,&copy,names,most);
  for(int i=0;i<n;i++)list[i]=(struct xz_shell_playlist_ref){names[i].id,names[i].name,names[i].tracks};
 }
 xz_shpl_free(&copy);
 pthread_mutex_lock(&mutex);
 if(usb[slot].lib==lib){
  struct xz_shell_playlist_ref *old=refs[slot].list;refs[slot].list=list;refs[slot].n=n;list=old;
  if(refreshed)fill_slots_locked();
  dirty_flag=1;
 }
 pthread_mutex_unlock(&mutex);
 free(list);
}
/* TAG LIST and HISTORY edits: applied to a copy of the stick's sidecar set, saved, then swapped in (or
   dropped with a notice when the stick refused the write). Worker only. */
static void run_list_edit(const struct list_edit *j) {
 struct xz_shlib *lib=usb[j->slot].lib;
 if(!lib)return;
 uint32_t *ids=NULL;uint32_t n=0;
 if(j->kind==LE_TAG&&j->op==XZ_SHELL_TAG_ADD_LIST){
  /* Only this thread builds lists and frees libraries, so lib stays valid without the lock. */
  struct xz_shpl_set snapshot;struct xz_shlib_request req=j->req;struct xz_shlib_list *l=NULL;
  lock_as("worker");if(xz_shpl_copy(&snapshot,&edits[j->slot]))xz_shpl_init(&snapshot);pthread_mutex_unlock(&mutex);
  req.edits=&snapshot;
  if(!xz_shlib_build(lib,&req,&l)&&l){
   if((ids=malloc(((size_t)l->total+1)*sizeof *ids)))for(int32_t i=0;i<l->total;i++)if(l->kind[i]==XZ_SHELL_ROW_TRACK)ids[n++]=l->id[i];
   xz_shlib_list_free(l);
  }
  xz_shpl_free(&snapshot);
 }else if(j->kind==LE_HISTORY&&j->op==XZ_SHELL_HISTORY_DELETE_ALL){
  if((ids=malloc(4096*sizeof *ids)))n=(uint32_t)xz_shlib_history_ids(lib,ids,4096);
 }
 lock_as("worker");
 struct xz_shpl_set before,after;int rc=-1,added=0,already=0,full=0,saved=-1,err=0;
 xz_shpl_init(&before);xz_shpl_init(&after);
 char root[1024];snprintf(root,sizeof root,"%s",usb[j->slot].root);
 if(!xz_shpl_copy(&before,&edits[j->slot])){
  struct xz_shpl_set *s=&edits[j->slot];rc=0;
  if(j->kind==LE_TAG)switch(j->op){
  case XZ_SHELL_TAG_ADD:{int r=xz_shpl_list_add(s,XZ_SHPL_TAG_LIST,j->value,XZ_SHELL_TAG_LIST_MAX);added=r>0;already=!r;full=r<0;rc=r<0?-1:0;break;}
  case XZ_SHELL_TAG_REMOVE:xz_shpl_list_remove(s,XZ_SHPL_TAG_LIST,j->value);break;
  case XZ_SHELL_TAG_ADD_LIST:
   for(uint32_t i=0;i<n;i++){int r=xz_shpl_list_add(s,XZ_SHPL_TAG_LIST,ids[i],XZ_SHELL_TAG_LIST_MAX);if(r>0)added++;else if(!r)already++;else{full=1;break;}}
   if(!n)rc=-1;
   break;
  case XZ_SHELL_TAG_CLEAR:xz_shpl_list_clear(s,XZ_SHPL_TAG_LIST);break;
  default:rc=-1;break;
  }else switch(j->op){
  case XZ_SHELL_HISTORY_DELETE:rc=xz_shpl_list_add(s,XZ_SHPL_HISTORY_DELETED,j->value,0)<0?-1:0;break;
  case XZ_SHELL_HISTORY_DELETE_ALL:
   for(uint32_t i=0;i<n&&!rc;i++)rc=xz_shpl_list_add(s,XZ_SHPL_HISTORY_DELETED,ids[i],0)<0?-1:0;
   break;
  case XZ_SHELL_HISTORY_PLAYED:
   xz_shpl_list_remove(s,XZ_SHPL_UNPLAYED,j->value);rc=xz_shpl_list_add(s,XZ_SHPL_PLAYED,j->value,0)<0?-1:0;break;
  case XZ_SHELL_HISTORY_UNPLAYED:
   xz_shpl_list_remove(s,XZ_SHPL_PLAYED,j->value);rc=xz_shpl_list_add(s,XZ_SHPL_UNPLAYED,j->value,0)<0?-1:0;
   for(unsigned i=0;i<played_n;i++)if(played[i].slot==j->slot&&played[i].id==j->value){played[i]=played[--played_n];break;}
   break;
  default:rc=-1;break;
  }
  if(!rc&&xz_shpl_copy(&after,&edits[j->slot])){rc=-1;}
  if(rc){xz_shpl_free(&edits[j->slot]);edits[j->slot]=before;xz_shpl_init(&before);}
 }
 pthread_mutex_unlock(&mutex);
 free(ids);
 if(!rc){if(mys_readonly){saved=-1;err=EPERM;}else{saved=xz_shpl_save(&after,root);err=errno;}xz_shpl_free(&after);}
 lock_as("worker");
 char text[48];text[0]=0;
 if(!rc&&saved){
  xz_shpl_free(&edits[j->slot]);edits[j->slot]=before;xz_shpl_init(&before);
  snprintf(text,sizeof text,"%s",err==EPERM?"TRIAL RUN: NOTHING SAVED":err==EROFS?"THIS STICK IS READ-ONLY: NOTHING CHANGES":err==ENOSPC?"THE STICK IS FULL: NOT SAVED":"NOT SAVED ON THE STICK");
 }else if(rc)snprintf(text,sizeof text,"%s",full?"TAG LIST IS FULL: 100 TRACKS":"THAT CHANGE IS NOT APPLIED");
 else if(j->kind==LE_TAG&&j->op==XZ_SHELL_TAG_ADD_LIST)snprintf(text,sizeof text,full?"ADDED %d: TAG LIST IS FULL":"ADDED %d, %d ALREADY ON THE LIST",added,already);
 else if(j->kind==LE_TAG&&j->op==XZ_SHELL_TAG_ADD&&already)snprintf(text,sizeof text,"ALREADY ON THE TAG LIST");
 else if(j->kind==LE_TAG&&j->op==XZ_SHELL_TAG_CLEAR)snprintf(text,sizeof text,"TAG LIST CLEARED");
 else if(j->kind==LE_HISTORY&&j->op==XZ_SHELL_HISTORY_DELETE_ALL)snprintf(text,sizeof text,"ALL HISTORIES DELETED");
 else if(j->kind==LE_HISTORY&&j->op==XZ_SHELL_HISTORY_DELETE)snprintf(text,sizeof text,"HISTORY DELETED");
 if(text[0])notice_locked(now_ms(),text);
 xz_shpl_free(&before);
 for(int k=0;k<L_COUNT;k++)if(lists[k].requested&&lists[k].source==j->slot){
  /* A tag changes a mark on the rows, not the rows, everywhere but on the TAG LIST: they stay on screen meanwhile. */
  int keep=j->kind==LE_TAG&&k!=L_TAG&&lists[k].result&&(lists[k].built==lists[k].wanted||lists[k].keep_shown);
  list_rebuild(&lists[k]);lists[k].keep_shown=keep;
 }
 if(refreshed)fill_slots_locked();
 dirty_flag=1;
 pthread_mutex_unlock(&mutex);
 if(debug){char line[200];snprintf(line,sizeof line,"SHELL_LISTEDIT: usb%d kind=%s op=%d value=%u result=%d saved=%d added=%d already=%d full=%d",
  j->slot+1,j->kind==LE_TAG?"tag":"history",j->op,j->value,rc,rc?-1:saved,added,already,full);xz_log(line);}
 publish_refs(j->slot);
}
static void run_playlist_edit(int slot, const struct xz_shell_playlist_edit *e) {
 struct xz_shlib *lib=usb[slot].lib;
 if(!lib)return;
 uint32_t *base=NULL,base_n=0;const char *base_name="";
 int track_op=e->op==XZ_SHELL_PL_ADD_TRACK||e->op==XZ_SHELL_PL_REMOVE_TRACK||e->op==XZ_SHELL_PL_MOVE_TRACK;
 lock_as("worker");
 const struct xz_shpl *had=xz_shpl_find(&edits[slot],e->playlist);
 int need_base=track_op&&!(had&&had->has_tracks)&&e->playlist<XZ_SHPL_FIRST_CREATED;
 char root[1024];snprintf(root,sizeof root,"%s",usb[slot].root);
 pthread_mutex_unlock(&mutex);
 if(need_base){
  if(xz_shlib_playlist_tracks(lib,e->playlist,&base,&base_n)){base=NULL;base_n=0;}
  base_name=xz_shlib_playlist_name(lib,e->playlist);
 }else if(e->op==XZ_SHELL_PL_RENAME)base_name=xz_shlib_playlist_name(lib,e->playlist);
 struct xz_shpl_set before,after;int rc=-1,saved=-1,err=0;uint32_t created=0;
 lock_as("worker");
 if(!xz_shpl_copy(&before,&edits[slot])){
  if(e->op==XZ_SHELL_PL_FROM_TAG_LIST){
   /* A new playlist holding the TAG LIST in its order. */
   struct xz_shell_playlist_edit create=*e;create.op=XZ_SHELL_PL_CREATE;
   rc=xz_shpl_apply(&edits[slot],&create,NULL,0,NULL,&created);
   uint32_t tn=0;const uint32_t *tl=xz_shpl_list(&edits[slot],XZ_SHPL_TAG_LIST,&tn);
   if(!rc&&(!tn||xz_shpl_set_tracks(&edits[slot],created,tl,tn)))rc=-1;
  }else rc=xz_shpl_apply(&edits[slot],e,base,base_n,base_name,&created);
  if(!rc&&xz_shpl_copy(&after,&edits[slot])){rc=-1;xz_shpl_free(&edits[slot]);edits[slot]=before;xz_shpl_init(&before);}
 }
 pthread_mutex_unlock(&mutex);
 free(base);
 if(!rc){if(mys_readonly){saved=-1;err=EPERM;}else{saved=xz_shpl_save(&after,root);err=errno;}xz_shpl_free(&after);}
 lock_as("worker");
 if(!rc&&saved){
  /* Not on the stick: the edit is undone so the shell never shows what a reboot would lose. */
  xz_shpl_free(&edits[slot]);edits[slot]=before;xz_shpl_init(&before);
  notice_locked(now_ms(),err==EPERM?"TRIAL RUN: NOTHING SAVED":err==EROFS?"THIS STICK IS READ-ONLY: PLAYLISTS CANNOT CHANGE":err==ENOSPC?"THE STICK IS FULL: PLAYLIST NOT SAVED":"PLAYLIST NOT SAVED");
 }else if(rc)notice_locked(now_ms(),"PLAYLIST CHANGE NOT APPLIED");
 xz_shpl_free(&before);
 for(int k=0;k<L_COUNT;k++)if(lists[k].requested&&lists[k].source==slot)list_rebuild(&lists[k]);
 pthread_mutex_unlock(&mutex);
 if(debug){char line[200];snprintf(line,sizeof line,"SHELL_PLAYLIST: usb%d op=%d playlist=%u track=%u result=%d saved=%d errno=%d created=%u",
  slot+1,(int)e->op,e->playlist,e->track,rc,rc?-1:saved,saved?err:0,created);xz_log(line);}
 publish_refs(slot);
}

/* ---- worker ---- */
/* Mutex. A deck 1/2 LOAD that waits for its file's header and whose header is not read yet, or -1. These come before
   the highlighted row's read-ahead (finfo_want): that one slot is overwritten by every newly highlighted row, and a LOAD
   whose ask it lost used to wait for ever, silently (unit, r190: a deck 1 load never came). */
static int fload_unread_locked(void) {
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)
  if(fload[d].pending&&fload[d].slot>=0&&fload[d].slot<XZ_SHMEDIA_SLOTS&&fload[d].generation==usb[fload[d].slot].generation&&
     !finfo_find(fload[d].slot,(uint32_t)fload[d].a.id))return d;
 return -1;
}
/* Mutex (owner tick and worker). A waiting LOAD that can no longer happen, or waited too long, is dropped with words on
   screen: never a LOAD that silently does nothing. */
static void fload_drop_locked(int d, uint32_t now, const char *why) {
 char text[48];
 if(!why){snprintf(text,sizeof text,"DECK %d DID NOT LOAD THE TRACK",d+1);why=text;}
 if(debug){char line[128];snprintf(line,sizeof line,"SHELL_FILE_LOAD: deck=%d id=%u dropped after %u ms: %s",d+1,(uint32_t)fload[d].a.id,
  (uint32_t)(now-fload[d].at),why);xz_log(line);}
 fload[d].pending=0;fload_given_up++;refuse();notice_locked(now,why);
}
static void fload_sweep_locked(uint32_t now) {
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  if(!fload[d].pending)continue;
  int slot=fload[d].slot;
  if(slot<0||slot>=XZ_SHMEDIA_SLOTS||!usb[slot].lib||usb[slot].generation!=fload[d].generation)fload_drop_locked(d,now,"USB SOURCE CHANGED: SELECT TRACK AGAIN");
  else if(!folder_file(slot,(uint32_t)fload[d].a.id)||(uint32_t)(now-fload[d].at)>=FLOAD_GIVE_UP_MS)fload_drop_locked(d,now,NULL);
 }
}
/* Worker, mutex held (released around the read): one header, a waiting LOAD's first, else the highlighted row's; then
   the LOADs that waited for it. Returns 1 (it worked) or 0 (nothing to read). */
static int finfo_job(void) {
   int slot,waiting=fload_unread_locked();uint32_t id;uint64_t generation;
   if(waiting>=0){slot=fload[waiting].slot;id=(uint32_t)fload[waiting].a.id;generation=fload[waiting].generation;}
   else if(finfo_want.pending){slot=finfo_want.slot;id=finfo_want.id;generation=finfo_want.generation;finfo_want.pending=0;}
   else return 0;
   if(finfo_want.pending&&finfo_want.slot==slot&&finfo_want.id==id)finfo_want.pending=0;
   struct xz_shlib *lib=slot>=0&&slot<XZ_SHMEDIA_SLOTS?usb[slot].lib:NULL;
   const struct xz_shlib_track *t=lib&&usb[slot].generation==generation?xz_shlib_track(lib,id):NULL;
   char path[2048];unsigned type=t?t->file_type:0;
   if(t&&snprintf(path,sizeof path,"%s%s",usb[slot].root,xz_shlib_text(lib,t->file_path))>=(int)sizeof path)t=NULL;
   if(!t){if(waiting>=0)fload_drop_locked(waiting,now_ms(),NULL);return 1;}
   /* Only this thread frees libraries, so lib stays valid without the lock. */
   pthread_mutex_unlock(&mutex);
   struct xz_usbfi info;uint32_t began=now_ms();
   int rc=xz_usbfi_read(path,type,&info);
   uint32_t took=now_ms()-began;
   lock_as("worker");
   if(usb[slot].lib==lib&&usb[slot].generation==generation){
    struct finfo *e=&finfo[0];
    for(int i=0;i<FINFO_CACHE;i++){if(!finfo[i].state){e=&finfo[i];break;}if(finfo[i].used<e->used)e=&finfo[i];}
    e->slot=slot;e->id=id;e->generation=generation;e->state=rc?-1:1;e->info=info;e->used=++finfo_clock;
    if(debug){char line[160];snprintf(line,sizeof line,"SHELL_FILE: usb%d id=%u type=%u length_ms=%u kbps=%u read_ms=%u rc=%d for=%s",
     slot+1,id,type,info.duration_ms,info.bitrate_kbps,took,rc,waiting>=0?"load":"highlight");xz_log(line);}
    /* The LOADs that waited for it, as the LOAD action would have run them (a LOAD names the list being browsed). */
    uint32_t now2=now_ms();
    for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
     if(!fload[d].pending||fload[d].slot!=slot||fload[d].a.id!=(int)id||fload[d].generation!=generation)continue;
     if(browse_source!=slot){fload_drop_locked(d,now2,NULL);continue;}
     fload[d].pending=0;
     struct xz_shell_action a=fload[d].a;
     execute_locked(&a,1,now2);
    }
   }
   return 1;
}
static void *worker(void *unused) {
 (void)unused;
 uint32_t last_scan=0;int first=1;
 lock_as("worker");
 while(running){
  uint32_t now=now_ms();
  /* Removal detection cannot starve behind wave retries or repeated prefetch.
   * Only the worker probes mounts/sysfs, never render/audio callbacks. */
  if(first||scan_soon||__atomic_exchange_n(&usb_stop_scan,0,__ATOMIC_ACQ_REL)||now-last_scan>=(handover_waits()?250u:1000u)){
   scan_soon=0;
   __atomic_store_n(&browser_worker_stage,1,__ATOMIC_RELAXED);
   pthread_mutex_unlock(&mutex);scan_usb();stock_look();lock_as("worker");
   __atomic_store_n(&browser_worker_stage,0,__ATOMIC_RELAXED);
   last_scan=now;first=0;continue;
  }
  if(grid_retired){void *grids=grid_retired;grid_retired=NULL;pthread_mutex_unlock(&mutex);grids_free(grids);lock_as("worker");}
  int worked=0;uint32_t wait_ms=250u;
  eject_done_locked(now);
  /* A deck 1/2 LOAD waiting for its file's header comes first: the DJ waits for it, the read is one small header. */
  fload_sweep_locked(now_ms());
  if(fload_unread_locked()>=0)worked=finfo_job();
  /* First waves on either deck, then base-only LOAD prefetch, then optional
   * grid/cue/stem enrichment. An old deck's stem job cannot jump a new wave. */
  for(int base=1;base>=0&&!worked;base--){
   if(!base)for(int d=0;d<XZ_SHELL_NATIVE_DECKS&&!worked;d++){
    if(!hint[d].pending)continue;
    int slot=hint[d].slot;uint32_t id=hint[d].id;uint64_t posted=hint[d].posted_us;struct xz_shmedia media=hint[d].media;hint[d].pending=0;
    int already_ready=wave_job[d].running_gen==wave_job[d].wanted&&wave_job[d].stage>0&&
     wave_job[d].request.track_id==id&&
     wave_job[d].request.media.generation==media.generation;
    pthread_mutex_unlock(&mutex);
    if(slot>=0&&slot<XZ_SHMEDIA_SLOTS&&!already_ready)run_prefetch(d,slot,id,posted,&media);
    lock_as("worker");worked=1;
   }
   for(int d=0;d<XZ_SHELL_NATIVE_DECKS&&!worked;d++){
    if(wave_job[d].done==wave_job[d].wanted)continue;
    int first_wave=wave_job[d].running_gen!=wave_job[d].wanted||wave_job[d].stage==0;
    if(first_wave!=base)continue;
    if((int32_t)(now-wave_job[d].retry_at)<0){uint32_t left=wave_job[d].retry_at-now;if(left<wait_ms)wait_ms=left;continue;}
    uint32_t gen=wave_job[d].wanted;uint64_t requested_us=wave_job[d].requested_us;struct wave_request request=wave_job[d].request;
    pthread_mutex_unlock(&mutex);
    uint32_t retry=WAVE_RETRY_MS;
    int finished=wave_step(d,gen,requested_us,&request,&retry);
    lock_as("worker");
    if(finished){if(wave_job[d].wanted==gen)wave_job[d].done=gen;}
    else wave_job[d].retry_at=now_ms()+retry;
    worked=1;
   }
  }
  if(!worked)worked=extra_stem_step();
  for(int d=0;d<XZ_SHELL_NATIVE_DECKS&&!worked;d++){
   uint32_t gen=cue_watch[d].gen;
   if(!gen||gen!=wave_job[d].wanted||wave_job[d].done!=gen)continue;
   uint32_t since=now-cue_watch[d].checked;
   if(since<CUE_WATCH_MS){if(CUE_WATCH_MS-since<wait_ms)wait_ms=CUE_WATCH_MS-since;continue;}
   char dir[1024];snprintf(dir,sizeof dir,"%s",cue_watch[d].dir);uint64_t old=cue_watch[d].signature;
   pthread_mutex_unlock(&mutex);
   uint64_t signature=xz_shana_cue_signature(dir);int count=-2;struct xz_shell_cue cues[XZ_SHELL_MEMORY_CUES];
   if(signature&&signature!=old){memset(cues,0,sizeof cues);count=xz_shana_memory_cues(dir,cues);if(count>=0&&post_cues(d,gen,cues,count))(void)post_hot_names(d,gen,dir);}
   lock_as("worker");
   if(cue_watch[d].gen==gen){cue_watch[d].checked=now_ms();if(count>=0||!signature)cue_watch[d].signature=signature;}
   if(count>=0){
    worked=1;
    if(debug){char line[96];snprintf(line,sizeof line,"SHELL_CUES: deck=%d memory_cues=%d changed_on_stick",d+1,count);xz_log(line);}
   }
  }
  if(!worked&&mys_job.pending){
   int slot=mys_job.slot;unsigned kinds=mys_job.kinds;mys_job.pending=0;
   static struct xz_shms_files job;job=mys_job.f;char done[48];snprintf(done,sizeof done,"%s",mys_job.done);
   char root[1024];snprintf(root,sizeof root,"%s",usb[slot].root);struct xz_shlib *lib=usb[slot].lib;
   pthread_mutex_unlock(&mutex);
   int rc=MS_OK;
   for(int k=0;k<MS_KIND_COUNT&&rc==MS_OK;k++)if((kinds>>k)&1u)rc=xz_shms_write(root,&job,(enum ms_kind)k);
   lock_as("worker");
   if(usb[slot].lib==lib){
    /* DURABILITY: renamed, directory sync failed; the stick holds the new file. */
    if(rc==MS_OK||rc==MS_ERR_DURABILITY){mys[slot]=job;notice_locked(now_ms(),done);}
    else{
     char text[48];
     snprintf(text,sizeof text,rc==MS_ERR_READ_ONLY?"%s IS LOCKED: NOT SAVED":"%s: SETTINGS NOT SAVED",slot_display_name(slot));
     notice_locked(now_ms(),text);
    }
    if(refreshed)fill_slots_locked();
    dirty_flag=1;
   }
   if(debug){char line[200];snprintf(line,sizeof line,"SHELL_MYSETTINGS: usb%d save kinds=0x%x result=%d (%s)",slot+1,kinds,rc,ms_error_string(rc));xz_log(line);}
   worked=1;
  }
  if(!worked&&le_count){
   struct list_edit job=le_queue[0];memmove(le_queue,le_queue+1,(size_t)(--le_count)*sizeof *le_queue);
   pthread_mutex_unlock(&mutex);
   run_list_edit(&job);
   lock_as("worker");
   worked=1;
  }
  if(!worked&&pl_count){
   int slot=pl_queue[pl_head].slot;struct xz_shell_playlist_edit e=pl_queue[pl_head].e;
   pl_head=(pl_head+1)%PL_QUEUE;pl_count--;
   pthread_mutex_unlock(&mutex);
   run_playlist_edit(slot,&e);
   lock_as("worker");
   worked=1;
  }
  for(int k=0;k<L_COUNT&&!worked;k++){
   struct list_slot *ls=&lists[k];
   if(!ls->requested||ls->built==ls->wanted||ls->source<0||!usb[ls->source].lib)continue;
   int slot=ls->source;struct xz_shmedia media=usb[slot].media;
   uint64_t media_generation=usb[slot].generation;
   struct xz_shlib_request req=ls->req;uint32_t gen=ls->wanted;struct xz_shlib *lib=usb[slot].lib;
   /* The build reads the filter and its own copy of the stick's playlist edits. */
   struct xz_shpl_set snapshot;req.filter=active_filter;
   if(req.category==XZ_SHELL_CAT_MATCHING)matching_filter(&req.matching);
   if(xz_shpl_copy(&snapshot,&edits[ls->source]))xz_shpl_init(&snapshot);
   req.edits=&snapshot;
   pthread_mutex_unlock(&mutex);
   /* Only this thread frees libraries, so lib stays valid without the lock. */
   uint32_t began=now_ms();struct xz_shlib_list *result=NULL;
   __atomic_store_n(&browser_worker_stage,4,__ATOMIC_RELAXED);
   int rc=xz_shlib_build(lib,&req,&result);
   __atomic_store_n(&browser_worker_stage,0,__ATOMIC_RELAXED);
   struct xz_extra_order *order=!rc&&result&&result->total>0?xz_extra_order_create(slot+1,media_generation,
    result->id,result->kind,(uint32_t)result->total,XZ_SHELL_ROW_TRACK):NULL;
   xz_shpl_free(&snapshot);
   uint32_t took=now_ms()-began;
   int live=media_still_current(slot,&media);
   lock_as("worker");
   xz_mods_shell_proof_v1.list_build_ms=took;
   if(rc)xz_mods_shell_proof_v1.list_errors++;else xz_mods_shell_proof_v1.list_builds++;
   if(!live)scan_soon=1;
   if(live&&gen==ls->wanted&&ls->source==slot&&usb[slot].lib==lib){
    retire_list(ls->result);xz_extra_order_release(ls->order);ls->order=order;order=NULL;
    ls->result=result;ls->built=gen;result=NULL;ls->keep_shown=0;
    /* A folder of a stick listed by folder that the walk has not read yet: its opener reads it next. A list that could
       not be built (no result: LIST NOT READ YET) asks for nothing. */
    if(ls->result&&ls->result->folder_unread){
     uint32_t want=ls->result->folder_id;
     if(__atomic_exchange_n(&opener[slot].want_folder,want,__ATOMIC_ACQ_REL)!=want)xz_wake_set(&opener[slot].wake);
    }
    if(refreshed)fill_slots_locked();
    dirty_flag=1;
   }
   retire_list(result);
   pthread_mutex_unlock(&mutex);xz_extra_order_release(order);drain_retired();lock_as("worker");
   worked=1;
  }
  for(int slot=0;slot<XZ_SHMEDIA_SLOTS&&!worked;slot++)if(analysis[slot].pending&&lists[L_BROWSE].source==slot&&lists[L_BROWSE].result&&lists[L_BROWSE].built==lists[L_BROWSE].wanted){
   pthread_mutex_unlock(&mutex);analysis_build(slot,"after_first_list");lock_as("worker");worked=1;
  }
  if(!worked&&(finfo_want.pending||fload_unread_locked()>=0))worked=finfo_job();
  if(!worked&&cue_want.pending&&cue_want.slot>=0&&usb[cue_want.slot].lib){
   int want_slot=cue_want.slot;
   if(analysis_ready_locked(want_slot)&&cue_want.pending&&cue_want.slot==want_slot&&usb[want_slot].lib&&analysis[want_slot].index){
    int slot=want_slot;uint32_t id=cue_want.id;cue_want.pending=0;
    if(!cue_find(slot,id)){
     struct xz_shmedia media=usb[slot].media;
     struct xz_shlib *lib=usb[slot].lib;const struct xz_shlib_track *t=xz_shlib_track(lib,id);
     char track[1024];snprintf(track,sizeof track,"%s",t?xz_shlib_text(lib,t->file_path):"");
     pthread_mutex_unlock(&mutex);
     static struct xz_shana_cue got[CUE_POINTS];char dir[1024];int n=-1;
     if(track[0]&&!xz_shana_find(analysis[slot].index,track,dir,sizeof dir))n=xz_shana_cue_list(dir,got,CUE_POINTS);
     int live=media_still_current(slot,&media);
     lock_as("worker");
     if(!live)scan_soon=1;
     if(live&&usb[slot].lib==lib&&!cue_find(slot,id)){
      struct cue_cache *c=&cue_cache[0];
      for(int i=0;i<CUE_CACHE;i++){if(!cue_cache[i].state){c=&cue_cache[i];break;}if(cue_cache[i].used<c->used)c=&cue_cache[i];}
      c->slot=slot;c->id=id;c->state=n>=0?1:-1;c->n=n>0?n:0;c->used=++preview_clock;if(n>0)memcpy(c->c,got,(size_t)n*sizeof *got);
      if(refreshed)fill_slots_locked();
      dirty_flag=1;
     }
    }
    worked=1;
   }
  }
  if(!worked&&preview_want.n&&preview_want.slot>=0&&usb[preview_want.slot].lib){
   int want_slot=preview_want.slot;
   if(analysis_ready_locked(want_slot)&&preview_want.n&&preview_want.slot==want_slot&&usb[want_slot].lib&&analysis[want_slot].index){
    int slot=want_slot;uint32_t id=preview_want.id[--preview_want.n];
    if(!preview_find(slot,id)){
     struct xz_shmedia media=usb[slot].media;
     struct xz_shlib *lib=usb[slot].lib;
     const struct xz_shlib_track *t=xz_shlib_track(lib,id);
     char track[1024];snprintf(track,sizeof track,"%s",t?xz_shlib_text(lib,t->file_path):"");
     pthread_mutex_unlock(&mutex);
     /* Only this thread changes the analysis index and frees libraries. */
     struct xz_shell_column col[PREVIEW_COLS];uint32_t n=0;char dir[1024];uint8_t *bands=NULL;uint32_t count=0;
     if(track[0]&&!xz_shana_find(analysis[slot].index,track,dir,sizeof dir)&&!xz_shana_preview(dir,&bands,&count)){
      struct xz_shell_column *binned=bin_columns(bands,count,PREVIEW_COLS,band_peak(bands,count),&n);
      if(binned&&n<=PREVIEW_COLS)memcpy(col,binned,(size_t)n*sizeof *col);else n=0;
      free(binned);
     }
     free(bands);
     int live=media_still_current(slot,&media);
     lock_as("worker");
     if(!live)scan_soon=1;
     if(live&&usb[slot].lib==lib&&!preview_find(slot,id)){
      struct preview *p=&previews[0];
      for(int i=0;i<PREVIEW_CACHE;i++){if(!previews[i].state){p=&previews[i];break;}if(previews[i].used<p->used)p=&previews[i];}
      p->slot=slot;p->id=id;p->state=n?1:-1;p->n=n;p->used=++preview_clock;memcpy(p->col,col,(size_t)n*sizeof *col);
      preview_reads++;
      if(refreshed)fill_slots_locked();
      dirty_flag=1;
     }
    }
    worked=1;
   }
  }
  if(!worked){
   if(now-last_scan<1000u&&1000u-(now-last_scan)<wait_ms)wait_ms=1000u-(now-last_scan);
   if(!wait_ms)wait_ms=1;
   xz_wake_wait_locked(&wake,&mutex,wait_ms);
  }
 }
 pthread_mutex_unlock(&mutex);
 return NULL;
}

/* ---- ownership, proof ---- */
/* UTILITY is a temporary full-screen view in CLASSIC, like the key setup browser.
   Only the settings view may borrow the display. BACK or CLOSE returns it to the chosen player. */
static int candidate(int eligible, int theme) {
 return enabled&&eligible&&(key_setup_browser||__atomic_load_n(&mods_open_flag,__ATOMIC_ACQUIRE)||
   (__atomic_load_n(&interface_modern,__ATOMIC_ACQUIRE)&&theme==XZ_THEME_FLAGSHIP));
}
static int owns_now(int eligible, int theme) { return candidate(eligible,theme)&&refreshed&&!xz_shrt_handoff_yields(&handoff); }
static void set_owns(int owns) {
 int was=__atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE);
 if(was!=owns)xp_invalidate_locked();
 __atomic_store_n(&owns_flag,owns,__ATOMIC_RELEASE);
 /* Stock only redraws its dirty regions; make it repaint the whole screen it gets back. */
 if(was&&!owns)xz_native_skin_request_repaint();
 if(!was&&owns)dirty_flag=1;
 xz_mods_shell_proof_v1.owns=(uint32_t)owns;
}
/* The playhead's advance this frame against the ideal for a deck that plays smoothly (not following). */
static void step_jitter_locked(void) {
 uint32_t clock=model.clock_ms;int counted=0;
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  const struct xz_shell_deck *k=&model.deck[d];
  int32_t e=xz_shell_elapsed_now(&model,d);
  int live=e>=0&&(k->known&XZ_SHELL_KNOWN(XZ_SHELL_F_PLAYING))&&k->playing&&!((follow_bits>>d)&1u);
  if(live&&step.valid&&step.last[d]>=0&&clock!=step.last_clock){
   int64_t rate=pitch_rate[d]>0?pitch_rate[d]/100:10000+(k->known&K(TEMPO)?k->tempo_x100:0);
   int64_t ideal_us=(int64_t)(int32_t)(clock-step.last_clock)*rate/10;
   int64_t off=(int64_t)(e-step.last[d])*1000-ideal_us;if(off<0)off=-off;
   if(off<1000000){if((uint32_t)off>sec.jitter_us_max)sec.jitter_us_max=(uint32_t)off;counted=1;}
  }
  step.last[d]=live?e:-1;
 }
 if(counted)sec.jitter_frames++;
 step.last_clock=clock;step.valid=1;
}
/* The second's slowest frame call: its parts and what dominated (debug, SHELL_WORST once a second). */
struct worst_frame { uint32_t total_us, lock_wait_us, refresh_us, render_us; const char *holder, *cause; int busy; };
static struct worst_frame worst_pending;
static uint32_t worst_timeout_us;
static const char *worst_timeout_holder;
static void roll_second(uint32_t now) {
 if(!sec.start){sec.start=now;return;}
 if(now-sec.start<1000u)return;
 struct xz_shell_proof *p=&xz_mods_shell_proof_v1;
 p->second_frames=sec.frames;p->second_render_calls=sec.calls;p->second_stock_flips=sec.flips;p->second_skipped=sec.skipped;
 p->second_busy=sec.busy;p->second_pump=sec.pump;p->second_ticks=sec.ticks;
 p->second_render_avg_us=sec.frames?(uint32_t)(sec.render_us/sec.frames):0;p->second_render_max_us=sec.render_max;
 p->second_refresh_avg_us=sec.refreshes?(uint32_t)(sec.refresh_us/sec.refreshes):0;p->second_refresh_max_us=sec.refresh_max;
 p->second_refreshes=sec.refreshes;p->second_gap_max_us=sec.shown.gap_max_us;p->second_late=sec.shown.late;
 p->second_tick_busy=sec.tick_busy;p->second_clock_reads=sec.clock_reads;p->second_moving=sec.moving;
 if(storage){p->model_holds=xz_shell_model_holds(storage);p->fx_guard_failures=xz_shell_model_fx_failures(storage);}
 p->handed_off=(uint32_t)handoff.handed;p->caution_yield=(uint32_t)handoff.caution;p->screen=(uint32_t)xz_shell_screen(&shell);
 p->hand_offs=handoff.count;p->resumes=handoff.resumes;p->commands_dropped=queue.dropped;
 if(storage)xz_shell_model_diagnostics(storage,p->model_guard_failures);
 __atomic_add_fetch(&p->sequence,1,__ATOMIC_RELEASE);
 if(debug){
  char line[900];struct stock_parts stock;int stock_now=stock_play_parts(&stock);
  /* fps: frames the shell drew in the last second (each one is presented on the next vsync);
     gap_max_ms/late: the longest frame-to-frame gap and the gaps over 20 ms (missed 60 Hz slots);
     clock: native clock reads that succeeded (two decks per refresh); moving: deck bits playing or moving;
     tick_busy: owner ticks skipped because a frame held the lock; holds: torn reads covered by the
     last snapshot (cumulative). */
  uint32_t tout=__atomic_exchange_n(&worst_timeout_us,0,__ATOMIC_ACQ_REL);
  if(tout&&tout>=worst_pending.total_us){
   const char *th=__atomic_load_n(&worst_timeout_holder,__ATOMIC_RELAXED);
   worst_pending=(struct worst_frame){tout,tout,0,0,th?th:"none","lock timeout",1};
  }
  if(worst_pending.total_us){
   char worst[220];
   snprintf(worst,sizeof worst,"SHELL_WORST: total_us=%u cause=%s lock_wait_us=%u held_by=%s refresh_us=%u render_us=%u drawn=%d screen=%s",
    worst_pending.total_us,worst_pending.cause?worst_pending.cause:"render",worst_pending.lock_wait_us,worst_pending.holder?worst_pending.holder:"none",
    worst_pending.refresh_us,worst_pending.render_us,!worst_pending.busy,xz_shell_screen_name(xz_shell_screen(&shell)));
   xz_log(worst);
  }
  int pps=zoom_pps[shell.zoom<0?0:shell.zoom>XZ_SHELL_ZOOM_MAX?XZ_SHELL_ZOOM_MAX:shell.zoom];
  unsigned jitter_px100=(unsigned)((uint64_t)sec.jitter_us_max*(unsigned)pps/10000u);
  snprintf(line,sizeof line,"SHELL: fps=%u gap_max_ms=%u.%u late=%u hist=%u/%u/%u/%u/%u step_jitter_ms=%u.%u step_jitter_px=%u.%02u lock_waits=%u ui_cached=%u calls=%u stock_flips=%u skipped=%u busy=%u render_avg_us=%u render_max_us=%u "
   "refreshes=%u refresh_avg_us=%u refresh_max_us=%u clock=%u moving=0x%x following=0x%x period_ms=%u pump=%u ticks=%u tick_busy=%u owns=%u handed=%u caution=%u "
   "holds=%u wave_loads=%u fx_guard=%u stock_play=%d flag=%u mode=%u menu=%u caution_ack=0x%x keys_dropped=%u screen=%s caps=0x%x",
   sec.frames,sec.shown.gap_max_us/1000u,sec.shown.gap_max_us/100u%10u,sec.shown.late,
   sec.shown.hist[0],sec.shown.hist[1],sec.shown.hist[2],sec.shown.hist[3],sec.shown.hist[4],
   sec.jitter_us_max/1000u,sec.jitter_us_max/100u%10u,jitter_px100/100u,jitter_px100%100u,sec.lock_waits,sec.ui_cached,sec.calls,sec.flips,sec.skipped,sec.busy,
   p->second_render_avg_us,sec.render_max,sec.refreshes,p->second_refresh_avg_us,sec.refresh_max,sec.clock_reads,sec.moving,sec.following,
   (unsigned)period_ms,sec.pump,sec.ticks,sec.tick_busy,(unsigned)owns_flag,(unsigned)handoff.handed,p->caution,
   p->model_holds,p->wave_loads,p->fx_guard_failures,stock_now,stock.flag,stock.mode,stock.menu,caution_state.ack,key_log.dropped,
   xz_shell_screen_name(xz_shell_screen(&shell)),model.capabilities);
  xz_log(line);
 }
 uint64_t last_shown=sec.shown.last_us;
 memset(&sec,0,sizeof sec);sec.start=now;sec.shown.last_us=last_shown;memset(&worst_pending,0,sizeof worst_pending);
}

/* ---- USB-backed shell display settings ----
   Input changes apply at once and queue XZ_UI_SHELL_DISPLAY to ui_runtime's settings worker.
   Frame inputs are edge-triggered: an unchanged, possibly cached input cannot undo a local pick.
   The worker observes XZ_MODS_SETTINGS_READONLY; live choices still work in RAM trials. */
_Static_assert(XZ_SHELL_WAVE_3BAND==2,"stored MODERN 3-BAND value");
_Static_assert(XZ_SHELL_POSITION_LEFT==1,"stored waveform position");
_Static_assert(XZ_SHELL_KEY_ALPHANUMERIC==2,"stored key display");
_Static_assert(XZ_SHELL_ZOOM_MAX==6&&XZ_SHELL_ZOOM_DEFAULT==3,"stored zoom range and default");
_Static_assert(XZ_SHELL_USB_COLORS_OFF==2,"stored USB colours");
_Static_assert(XZ_SHELL_INDICATORS==4,"stored hidden-parts bits");
static const int display_ids[]={XZ_SHELL_SET_WAVE_COLOR,XZ_SHELL_SET_WAVE_POSITION,XZ_SHELL_ITEM_KEY_DISPLAY,
 XZ_SHELL_ITEM_WAVE_ZOOM,XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_ITEM_MODE_LAMPS,XZ_SHELL_ITEM_QUANTIZE_LAMP,
 XZ_SHELL_ITEM_BYPASS_BUTTON,XZ_SHELL_ITEM_WAVE_TITLES,XZ_SHELL_ITEM_ARTWORK};
static int display_input_known, display_input[10], wave_color_explicit, columns_input;
static void save_display(int id, int value) {
 if(id==XZ_SHELL_SET_WAVE_COLOR)wave_color_explicit=1;
 ui_action_locked(XZ_UI_SHELL_DISPLAY,-1,id,(float)value,now_ms());
}
static int apply_display_input(const struct xz_shell_runtime_frame_input *in) {
 if(!in->look_known)return 0;
 const int values[]={in->modern_wave_color,in->wave_position,in->key_display,in->wave_zoom,in->usb_colors,
  in->hidden_parts&1,(in->hidden_parts>>1)&1,(in->hidden_parts>>2)&1,(in->hidden_parts>>3)&1,(in->hidden_parts&XZ_HIDE_ARTWORK)!=0};
 int changed=0;
 for(unsigned i=0;i<sizeof display_ids/sizeof *display_ids;i++){
  if(!display_input_known||values[i]!=display_input[i]){
   changed|=xz_shell_restore_setting(&shell,display_ids[i],values[i]);
   if(i==0)wave_color_explicit=1;
  }
  display_input[i]=values[i];
 }
 if(!display_input_known||columns_input!=in->modern_browse_columns){
  columns_input=in->modern_browse_columns;column_mask=(uint32_t)columns_input;
  if(column_mask)column_mask|=1u<<XZ_SHELL_COL_TITLE;
  changed=1;
 }
 if(changed)look_publish_locked();
 display_input_known=1;return changed;
}

/* ---- feedback and logs ---- */
/* The text stays in notice_text until the next notice replaces it, so it outlives XZ_SHELL_NOTICE_MS.
   notice_at_ms is stamped with the clock of the first frame that shows it, never a later thread's clock
   (a stamp ahead of clock_ms would wrap the renderer's age test and hide the toast).
   A notice that repeats what the screen shows (ui/notice_policy.h, e.g. a new MASTER) is logged and not drawn:
   it neither shows nor replaces the sentence on screen. */
static void notice_locked(uint32_t now, const char *text) {
 (void)now;
 if(xz_notice_quiet(text)){
  if(text&&text[0]&&xz_diary_notice&&xz_diary_notice_code)xz_diary_notice(XZ_DIARY_UI,xz_diary_notice_code(text));
  if(debug&&text){char line[96];snprintf(line,sizeof line,"SHELL_NOTICE_QUIET: %s",text);xz_log(line);}
  return;
 }
 snprintf(notice_text,sizeof notice_text,"%s",text); notice_pending=1;dirty_flag=1;
 if(xz_diary_notice&&xz_diary_notice_code)xz_diary_notice(XZ_DIARY_UI,xz_diary_notice_code(notice_text));
 if(debug){char line[96];snprintf(line,sizeof line,"SHELL_NOTICE: %s",notice_text);xz_log(line);}
}
static void publish_notice_locked(void) {
 if(notice_pending){notice_at=model.clock_ms?model.clock_ms:1;notice_pending=0;}
#ifdef XZ_SHELL_NOTICE_MS
 model.notice=notice_text[0]?notice_text:NULL;model.notice_at_ms=notice_at;
#endif
}
/* At most 20 lines a second; the next line that gets through reports how many were dropped. */
static int key_log_allowed(uint32_t now) {
 if(!debug)return 0;
 if(now-key_log.second>=1000u){key_log.second=now;key_log.lines=0;}
 if(key_log.lines>=20){key_log.dropped++;return 0;}
 key_log.lines++;return 1;
}
static const char *const verdict_names[3]={"pass","pass_hand_off","swallow"};
static const char *const phase_names[3]={"press","hold","release"};

/* ---- actions ---- */
/* The drive slot a LOAD takes its track from, on the port it names, while that very mount is there; -1 when it is not. */
static int load_slot(const struct xz_shrt_command *c) {
 for(int n=0;(c->device_kind==2||c->device_kind==3)&&n<XZ_SHMEDIA_PORT_DRIVES;n++){
  int slot=xz_shmedia_port_slot(c->device_kind-2,n);
  if(xz_shrt_load_generation_current(c,(uint32_t)xz_extra_source_generation(slot+1)))return slot;
 }
 return -1;
}
static void queue_command(const struct xz_shrt_command *c) {
 if(c->kind==XZ_SHRT_CMD_LOAD&&load_slot(c)<0){
  xz_mods_shell_proof_v1.commands_dropped=++queue.dropped;
  notice_locked(c->at_ms,"USB SOURCE CHANGED: SELECT TRACK AGAIN");return;
 }
 if(!xz_shrt_queue_push(&queue,c))xz_mods_shell_proof_v1.commands_dropped=queue.dropped;
}
static void refuse(void) { xz_mods_shell_proof_v1.commands_refused++; }
static void hand_off_locked(uint32_t now, const char *why, unsigned what) {
 xz_shrt_handoff_begin(&handoff,now);set_owns(0);
 xz_mods_shell_proof_v1.handed_off=1;
 if(debug){
  struct stock_parts s;int play=stock_play_parts(&s);char line[160];
  snprintf(line,sizeof line,"SHELL_HANDOFF: begin %s=0x%x screen=%s stock_play=%d flag=%u mode=%u menu=%u",
   why,what,xz_shell_screen_name(xz_shell_screen(&shell)),play,s.flag,s.mode,s.menu);
  xz_log(line);
 }
}
/* The FILTER panel's filter as the library applies it, with the master deck's BPM and key taken now.
   Every list in use is rebuilt with it on the worker. */
/* The master deck, or NULL. */
static const struct xz_shell_deck *master_deck(int *index) {
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)if((model.deck[d].known&K(MASTER))&&model.deck[d].master){if(index)*index=d;return &model.deck[d];}
 if(index)*index=-1;
 return NULL;
}
/* MATCHING keeps the tracks within 6% of the master deck's BPM whose key the traffic light marks green or
   amber against the master key; either part alone when only one is known. Rebuilt when the master deck or
   its track changes, not on every tempo move. */
#define MATCHING_BPM_PERCENT 6
static uint32_t matching_signature;
static void matching_filter(struct xz_shlib_filter *f) {
 memset(f,0,sizeof *f);
 const struct xz_shell_deck *m=master_deck(NULL);
 if(!m)return;
 if((m->known&K(BPM))&&m->bpm_x100>0){
  int32_t spread=m->bpm_x100*MATCHING_BPM_PERCENT/100;
  f->bpm_min_x100=m->bpm_x100-spread;f->bpm_max_x100=m->bpm_x100+spread;f->on=1;
 }
 if((m->known&K(KEY))&&m->key&&m->key[0]){snprintf(f->master_key,sizeof f->master_key,"%s",m->key);f->on=1;}
}
static void matching_follow(void) {
 int d;const struct xz_shell_deck *m=master_deck(&d);
 uint32_t sig=m?(uint32_t)(d+1)<<28^(m->known&K(KEY)?1u<<27:0)^(loaded[d].known?loaded[d].id&0x7ffffffu:0):0;
 if(sig==matching_signature)return;
 matching_signature=sig;
 for(int k=0;k<L_COUNT;k++)if(lists[k].requested&&lists[k].req.category==XZ_SHELL_CAT_MATCHING)list_rebuild(&lists[k]);
}
static void apply_filter(int on) {
 memset(&active_filter,0,sizeof active_filter);
 if(on){
  /* MY TAG: the panel's bits name the published tags of the browse stick (publish_tags_locked). */
  unsigned missing=xz_shrt_filter_request(&shell.filter,&model,pub_tags,pub_tag_count,&active_filter);
  if(missing&XZ_SHRT_FILTER_NO_BPM)notice_locked(now_ms(),"NO MASTER DECK: BPM FILTER OFF");
  if(missing&XZ_SHRT_FILTER_NO_KEY)notice_locked(now_ms(),"NO MASTER KEY: KEY FILTER OFF");
 }
 for(int k=0;k<L_COUNT;k++)if(lists[k].requested)list_rebuild(&lists[k]);
}
static void browse_action(int32_t value, int op) {
 int k=list_index(xz_shell_screen(&shell));
 if(k<0)k=shown_list(NULL);
 struct list_slot *ls=&lists[k];
 struct xz_shlib_request *r=&ls->req;
 switch(op){
 case XZ_SHELL_BROWSE_SET_COLUMNS:
  column_mask=(uint32_t)value|(1u<<XZ_SHELL_COL_TITLE);
  ui_action_locked(XZ_UI_SHELL_BROWSE_COLUMNS,-1,0,(float)column_mask,now_ms());return;
 case XZ_SHELL_BROWSE_FILTER:apply_filter(value!=0);return;
 case XZ_SHELL_BROWSE_REQUEST_WINDOW:ls->window_start=value<0?0:value;return;
 case XZ_SHELL_BROWSE_OPEN:if(r->depth>=XZ_SHLIB_PATH_DEPTH)return;r->path[r->depth++]=(uint32_t)value;r->sort_set=0;break;
 case XZ_SHELL_BROWSE_UP:if(r->depth>0)r->depth--;r->sort_set=0;break;
 case XZ_SHELL_BROWSE_TOP:r->depth=0;r->sort_set=0;break;
 case XZ_SHELL_BROWSE_CATEGORY:
  /* Only what the stick offers (a stick listed by folder: FOLDER and TRACK). */
  if(value<0||value>=XZ_SHELL_CAT_COUNT||!((xz_shlib_categories_of(browse_source>=0?usb[browse_source].lib:NULL)>>value)&1u)){refuse();return;}
  r->category=(enum xz_shell_browse_category)value;r->depth=0;r->sort_set=0;
  if(value==XZ_SHELL_CAT_MATCHING&&!master_deck(NULL))notice_locked(now_ms(),"MATCHING NEEDS A MASTER DECK");
  break;
 case XZ_SHELL_BROWSE_SORT:r->sort_set=1;r->sort_column=value&255;r->sort_descending=(value>>8)&1;break;
 case XZ_SHELL_BROWSE_SEARCH_QUERY:snprintf(r->query,sizeof r->query,"%s",xz_shell_browse_query());break;
 default:refuse();return;
 }
 list_rebuild(ls);
}
/* The library an INFO link opens: the stick of the shown deck's track (its ids are that stick's), the browsed one for the
   list's track. -1: that stick is gone. */
static int info_library_slot(int deck) {
 if(deck<0)return browse_source;
 return deck<XZ_SHELL_NATIVE_DECKS?deck_library_slot(deck,&loaded[deck]):extra_library_slot(deck-XZ_SHELL_NATIVE_DECKS);
}
static void info_jump(const struct xz_shell_action *a) {
 static const struct { int field; enum xz_shell_browse_category category; } map[]={
  {XZ_SHELL_I_ARTIST,XZ_SHELL_CAT_ARTIST},{XZ_SHELL_I_ALBUM,XZ_SHELL_CAT_ALBUM},{XZ_SHELL_I_GENRE,XZ_SHELL_CAT_GENRE},
  {XZ_SHELL_I_KEY,XZ_SHELL_CAT_KEY},{XZ_SHELL_I_BPM,XZ_SHELL_CAT_BPM}};
 int slot=info_library_slot(a->deck);
 if(slot<0||!usb[slot].lib){refuse();return;}
 for(size_t i=0;i<sizeof map/sizeof *map;i++)if(map[i].field==a->id){
  browse_source=slot;
  struct list_slot *ls=&lists[L_BROWSE];
  if(ls->source!=slot){retire_list(ls->result);xz_extra_order_release(ls->order);ls->order=NULL;ls->result=NULL;ls->source=slot;}
  ls->req.category=map[i].category;ls->req.depth=1;ls->req.path[0]=(uint32_t)a->value;ls->req.sort_set=0;
  ls->requested=1;list_rebuild(ls);return;
 }
 refuse();
}
/* MY SETTINGS LOAD: the stick's files through the UTILITY setters (shell_mysettings.c), TIME MODE through its
   command, on the owner tick. In a --ram-settings trial stock would save every UTILITY set to flash, so
   LOAD is held back there like UTILITY writes (unless XZ_MODS_SHELL_UTILITY_WRITES=1). */
static int source_to_slot_locked(int source) {
 int phys=source==XZ_SHELL_SRC_USB1?0:source==XZ_SHELL_SRC_USB2?1:-1;
 if(phys<0)return -1;
 if(browse_source>=0&&browse_source<XZ_SHMEDIA_SLOTS&&slot_physical(browse_source)==phys&&usb[browse_source].lib)return browse_source;
 return phys;
}
static void my_settings_load(int source, int deck, uint32_t now) {
 int slot=source_to_slot_locked(source);char text[48];
 if(slot<0||!usb[slot].lib){refuse();return;}
 if(!xz_shms_any(&mys[slot])){snprintf(text,sizeof text,"NO MY SETTINGS ON %s",slot_display_name(slot));notice_locked(now,text);return;}
 if(util.trial){notice_locked(now,"TRIAL RUN: SETTINGS NOT LOADED");return;}
 if(deck<0||deck>=XZ_SHELL_NATIVE_DECKS)deck=shell.deck>=0&&shell.deck<XZ_SHELL_NATIVE_DECKS?shell.deck:0;
 struct xz_shms_step steps[MS_FIELD_COUNT];int not_applied=0,applied=0;
 int n=xz_shms_plan(&mys[slot],xz_shut_defs,XZ_SHUT_DEFS,steps,MS_FIELD_COUNT,&not_applied);
 for(int i=0;i<n;i++){
  struct xz_shrt_command c;
  if(steps[i].def==XZ_SHMS_STEP_TIME_MODE){
   if(!has(G_TIME_MODE)){not_applied++;continue;}
   c=(struct xz_shrt_command){XZ_SHRT_CMD_TIME_MODE,-1,steps[i].arg,0,0,now,0};
  }else{
   int u=steps[i].def;
   if(xz_shut_reason(&xz_shut_defs[u],util.get_ok[u],util.set_ok[u],util.trial)){not_applied++;continue;}
   c=(struct xz_shrt_command){XZ_SHRT_CMD_UTILITY,u,steps[i].arg,0,0,now,0};
   util.raw[u]=steps[i].arg;util.known[u]=1;
  }
  queue_command(&c);applied++;
 }
 snprintf(text,sizeof text,"LOADED %s: %d APPLIED, %d NOT",slot_display_name(slot),applied,not_applied);
 notice_locked(now,text);
 mys_state[slot]=applied?XZ_SHELL_MY_DONE:XZ_SHELL_MY_FAILED;snprintf(mys_result[slot],sizeof mys_result[slot],"%s",text);
 if(debug){char line[160];snprintf(line,sizeof line,"SHELL_MYSETTINGS: usb%d load deck=%d applied=%d not_applied=%d",slot+1,deck+1,applied,not_applied);xz_log(line);}
 dirty_flag=1;
}
/* MY SETTINGS SAVE (edited NULL: the deck's current values into the stick's files) and SET (edited: the
   changed files). The worker writes them with my_settings' atomic write. */
static void my_settings_save(int source, uint32_t now, const struct xz_shms_files *edited, unsigned kinds, const char *done) {
 int slot=source_to_slot_locked(source);char text[48];
 if(slot<0||!usb[slot].lib){refuse();return;}
 if(mys_readonly){notice_locked(now,"TRIAL RUN: NOTHING SAVED");return;}
 if(usb[slot].rdonly){snprintf(text,sizeof text,"%s IS LOCKED: NOT SAVED",slot_display_name(slot));notice_locked(now,text);return;}
 if(!xz_shms_any(&mys[slot])){snprintf(text,sizeof text,"NO MY SETTINGS ON %s",slot_display_name(slot));notice_locked(now,text);return;}
 if(edited)mys_job.f=*edited;
 else{
  mys_job.f=mys[slot];
  int d=shell.deck>=0&&shell.deck<XZ_SHELL_NATIVE_DECKS?shell.deck:0;
  int time_known=!!(model.deck[d].known&K(TIME_MODE));
  xz_shms_capture(&mys_job.f,xz_shut_defs,XZ_SHUT_DEFS,util.raw,util.known,time_known,model.deck[d].time_mode==XZ_SHELL_TIME_REMAIN);
  kinds=0;for(int k=0;k<MS_KIND_COUNT;k++)if(mys_job.f.state[k]==XZ_SHMS_OK)kinds|=1u<<k;
 }
 mys_job.slot=slot;mys_job.kinds=kinds;
 if(done)snprintf(mys_job.done,sizeof mys_job.done,"%s",done);
 else snprintf(mys_job.done,sizeof mys_job.done,"SAVED TO %s",slot_display_name(slot));
 mys_job.pending=1;
 xz_wake_set(&wake);
}
static void ts_remember_locked(int d, const struct xz_shell_action *a);
/* Only immutable pointer/ordinal selection under the UI mutex. The worker already copied IDs. */
static void extra_load_order_locked(const struct xz_shell_action *a,struct xz_extra_deck_event *player){
 player->load.media_generation=usb[browse_source].generation;
 player->load.route_epoch=xz_extra_decks_epoch();
 struct list_slot *ls=&lists[shown_list(NULL)];
 uint32_t row=a->value>0?(uint32_t)a->value-1:UINT32_MAX;
 if((ls->built==ls->wanted||ls->keep_shown)&&ls->source==browse_source&&
    xz_extra_order_matches(ls->order,player->load.source,player->load.media_generation,row,player->load.track_id)){
  player->load.order=ls->order;player->load.order_index=row;
 }
}
/* mutex held. A row only in Device Library Plus, about to be loaded on deck 1/2 from slot: its row goes to the
   database seam first (plus_rows.h), so stock finds it by the id it is given. The rows of tracks on deck 1/2 stay.
   0 given (load it), -1 not (the seam is not armed, or the row does not fit stock's limits). */
static int plus_offer_locked(int slot, uint32_t id) {
 if(!xz_plus_seam_ready||!xz_plus_rows_put||!xz_plus_row_build||!xz_plus_seam_ready())return -1;
 if(slot_physical(slot)<0||!usb[slot].lib)return -1;
 const struct xz_shlib *lib=usb[slot].lib;
 const struct xz_shlib_track *t=xz_shlib_track(lib,id);
 if(!t)return -1;
 static struct xz_plus_row row; /* about 4 KiB: kept off the stack; only this thread fills it, under the mutex */
 struct xz_plus_source s={.slot=slot_physical(slot),.id=id,.path=xz_shlib_text(lib,t->file_path),.title=xz_shlib_text(lib,t->title),
  .date_added=xz_shlib_text(lib,t->date_added),.file_name=xz_shlib_text(lib,t->file_name),
  .artist_id=t->artist_id,.album_id=t->album_id,.genre_id=t->genre_id,.key_id=t->key_id,
  .artist=xz_shlib_text(lib,t->artist),.album=xz_shlib_text(lib,t->album),.genre=xz_shlib_text(lib,t->genre),
  .key=xz_shlib_text(lib,t->key),.bpm_x100=t->bpm_x100,.duration_ms=t->duration_ms,.bitrate=t->bitrate,
  .file_size=t->file_size,.file_type=t->file_type,.rating=t->rating,.color_id=t->color_id,
  .autoload_hot_cues=t->autoload_hot_cues};
 /* A file of a stick listed by folder: what its header says (read before, on the worker). */
 const struct finfo *fi=xz_shlib_by_folder(lib)?finfo_find(slot,id):NULL;
 if(fi&&fi->state>0){s.duration_ms=fi->info.duration_ms;s.bitrate=fi->info.bitrate_kbps;
  s.file_size=fi->info.size>UINT32_MAX?UINT32_MAX:(uint32_t)fi->info.size;}
 if(xz_plus_row_build(&row,&s))return -1;
 uint32_t keep[XZ_SHELL_NATIVE_DECKS];int kept=0;
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)if(loaded[d].known&&xz_shlib_is_plus_id(loaded[d].id))keep[kept++]=loaded[d].id;
 return xz_plus_rows_put(&row,keep,kept);
}
/* mutex held. Why decks 1/2 refused a row with no export id. */
static const char *plus_refusal(int slot) {
 return slot>=0&&slot<XZ_SHMEDIA_SLOTS&&usb[slot].lib&&xz_shlib_by_folder(usb[slot].lib)?FOLDER_FILE_NOTICE:PLUS_ONLY_NOTICE;
}
/* mutex held. A LOAD on deck 1/2 of a row of the stick in slot, asked for now. 0 and the command, or -1 and *why: stock
   works from one stick per port (usb_stock.h), so a track on another stick of a hub never reaches it. */
static int native_load_locked(int deck, int slot, uint32_t id, uint32_t now, struct xz_shrt_command *out, const char **why) {
 int phys=slot_physical(slot);
 *why="NO USB TRACK LIST TO LOAD FROM";
 if(phys<0)return -1;
 struct xz_usb_stock_port port; /* read now, not from the last scan: stock may just have moved on */
 if(stock_slot_now(phys,&port)!=slot){*why=HUB_DECK12_NOTICE;return -1;}
 if(xz_shlib_is_plus_id(id)&&plus_offer_locked(slot,id)){*why=plus_refusal(slot);return -1;}
 *out=(struct xz_shrt_command){.kind=XZ_SHRT_CMD_LOAD,.deck=deck,.track_id=id,.device_kind=(uint8_t)(2+phys),.at_ms=now,
  .media_generation=usb[slot].generation};
 return 0;
}
static void execute_locked(const struct xz_shell_action *out, size_t n, uint32_t now) {
 for(size_t i=0;i<n;i++){
  const struct xz_shell_action *a=&out[i];struct xz_shrt_command c;
  xz_mods_shell_proof_v1.actions++;
  if(a->kind==XZ_SHELL_ACT_LOAD&&browse_source>=0&&(!usb[browse_source].generation||usb[browse_source].generation!=xz_extra_source_generation(browse_source+1))){
   load_actions++;refuse();notice_locked(now,"USB SOURCE CHANGED: SELECT TRACK AGAIN");continue;
  }
  struct xz_extra_deck_event player;
  enum xz_shrt_extra_route route=xz_shrt_extra_action(&model,a,browse_source,&player);
  if(route==XZ_SHRT_EXTRA_INPUT&&a->kind==XZ_SHELL_ACT_LOAD&&browse_source>=0){
   extra_load_order_locked(a,&player);
  }
  if(route!=XZ_SHRT_EXTRA_NONE){
   char text[48];
   if(a->kind==XZ_SHELL_ACT_LOAD)load_actions++;
   if(route==XZ_SHRT_EXTRA_INPUT&&xz_extra_deck_input(&player))continue;
   refuse();
   if(a->kind==XZ_SHELL_ACT_LOAD){
    if(xz_shell_deck_load_locked(&model,a->deck)||
       (xz_extra_decks_load_locked&&xz_extra_decks_load_locked(a->deck-XZ_EXTRA_FIRST_DECK)))
     snprintf(text,sizeof text,"%s",xz_shell_load_lock_notice(a->deck));
    else if(route==XZ_SHRT_EXTRA_REFUSE)snprintf(text,sizeof text,"%s",browse_source<0?"NO USB TRACK LIST TO LOAD FROM":"THIS ROW CANNOT BE LOADED");
    else snprintf(text,sizeof text,"DECK %d DID NOT TAKE THE TRACK",a->deck+1);
    notice_locked(now,text);
   }else if(a->kind==XZ_SHELL_ACT_SEEK&&route==XZ_SHRT_EXTRA_INPUT){
    snprintf(text,sizeof text,"DECK %d CANNOT SEARCH NOW",a->deck+1);notice_locked(now,text);
   }else if(a->kind==XZ_SHELL_ACT_UNLOAD){
    /* What the player says when it does it, or refuses it on its own turn, comes back as its notice. */
    if(model.deck[a->deck].unload)snprintf(text,sizeof text,"%s",xz_extra_unload_text(a->deck-XZ_EXTRA_FIRST_DECK,(enum xz_extra_unload)model.deck[a->deck].unload));
    else snprintf(text,sizeof text,"DECK %d CANNOT UNLOAD NOW",a->deck+1);
    notice_locked(now,text);
   }
   continue;
  }
  switch(a->kind){
  case XZ_SHELL_ACT_BROWSE_PREVIEW:
   if((unsigned)a->value<=1&&ui_action_count<8){
    ui_action_locked(XZ_UI_BROWSE_PREVIEW,-1,0,(float)a->value,now);
    model.browse_preview=a->value;dirty_flag=1;
   }
   else refuse();
   break;
  case XZ_SHELL_ACT_ABLETON_LINK:ableton_action_locked(a->value,now);break;
  case XZ_SHELL_ACT_ROUTE_RESCAN:
   if(xz_extra_decks_rescan)xz_extra_decks_rescan();
   dirty_flag=1;break;
  case XZ_SHELL_ACT_DECK_LAYOUT:
   /* DECK VIEW from the PLAY picker or the card's TWO DECKS, with or without decks 3 and 4: ui_runtime.c
      applies it (its one entry point); the next frame shows the shared value it confirms. */
   if((unsigned)a->value<XZ_LAYOUT_COUNT){
    deck_view_request=a->value;
    __atomic_or_fetch(&ui_requests,XZ_SHELL_UI_DECK_VIEW,__ATOMIC_ACQ_REL);ui_requests_at=now?now:1;dirty_flag=1;
   }else refuse();
   break;
  case XZ_SHELL_ACT_WAVE_ORDER:
   /* The session order row is a DECK VIEW change too: queued for the same one entry point. */
   if(model.deck_count==4&&(a->value==0||a->value==1)){
    deck_view_request=a->value?XZ_LAYOUT_MIXER:XZ_LAYOUT_FOUR;
    __atomic_or_fetch(&ui_requests,XZ_SHELL_UI_DECK_VIEW,__ATOMIC_ACQ_REL);ui_requests_at=now?now:1;dirty_flag=1;
   }
   break;
  case XZ_SHELL_ACT_DECK_SELECT:{
   int rc=xz_runtime_deck_select_toggle?xz_runtime_deck_select_toggle(a->deck):-1;
   if(rc>0)break;
   refuse();
   notice_locked(now,rc==0?XZ_DS_NO_ROUTE_TEXT:"DECK 3 AND 4 ARE NOT RUNNING");
   break;
  }
  case XZ_SHELL_ACT_SET_SETTING:
   if(a->id==XZ_SHELL_ITEM_KEY_DISPLAY){
    if(a->value>=0&&a->value<=2){save_display(a->id,a->value);ui_action_locked(XZ_UI_KEY_FORMAT,-1,a->value,0,now);}else refuse();
    break;
   }
   /* Shell-owned display settings are already applied live: queue the USB preference. */
   if(xz_shrt_shell_owned_setting(a->id)){
    save_display(a->id,a->value);
    if(a->id==XZ_SHELL_SET_WAVE_COLOR){
     xz_shell_restore_setting(&shell,XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_TILE);save_display(XZ_SHELL_ITEM_USB_COLORS,XZ_SHELL_USB_COLORS_TILE);
     ui_action_locked(XZ_UI_WAVE_MODE,-1,a->value==XZ_SHELL_WAVE_STEMS?2:a->value==XZ_SHELL_WAVE_3BAND?1:0,0,now);
    }
    break;
   }
   {
    int u=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,a->id);
    if(u>=0){
     /* A stock UTILITY item: the firmware's own setter on the owner tick. */
     const struct xz_shut_def *d=&xz_shut_defs[u];int32_t arg;
     const char *why=xz_shut_reason(d,util.get_ok[u],util.set_ok[u],util.trial);
     if(why||!xz_shut_arg(d,a->value,&arg)){refuse();notice_locked(now,why?why:"THAT CHOICE IS NOT ON THIS ITEM");break;}
     c=(struct xz_shrt_command){XZ_SHRT_CMD_UTILITY,u,arg,0,0,now,0};
     queue_command(&c);
     util.raw[u]=arg;util.known[u]=1; /* shown at once; the next reading confirms or corrects it */
     dirty_flag=1;break;
    }
   }
   if(!xz_shrt_setting_writable(a->id,has(G_TIME_MODE),has(G_QUANTIZE))||
      !xz_shrt_setting_command(a,now,&c)){refuse();break;}
   queue_command(&c);break;
  case XZ_SHELL_ACT_LOAD:
   load_actions++;
   if(a->deck<0||a->deck>=XZ_SHELL_NATIVE_DECKS||!((model.capabilities&~model.deck[a->deck].caps_off)&XZ_SHELL_CAP_LOAD)||a->id<=0||browse_source<0||!usb[browse_source].lib){
    refuse();
    notice_locked(now,!load_enabled?"LOAD FROM THIS LIST IS OFF":!has(G_LOAD)?"LOAD IS NOT AVAILABLE ON THIS FIRMWARE":
     browse_source<0?"NO USB TRACK LIST TO LOAD FROM":"THIS ROW CANNOT BE LOADED");
    break;
   }
   if(folder_file(browse_source,(uint32_t)a->id)&&!finfo_find(browse_source,(uint32_t)a->id)){
    /* its header first (the worker reads it), then this LOAD */
    fload[a->deck].pending=1;fload[a->deck].a=*a;fload[a->deck].slot=browse_source;
    fload[a->deck].generation=usb[browse_source].generation;fload[a->deck].at=now;
    finfo_ask_locked(browse_source,(uint32_t)a->id);break;
   }
   fload[a->deck].pending=0;
   {const char *why;if(native_load_locked(a->deck,browse_source,(uint32_t)a->id,now,&c,&why)){refuse();notice_locked(now,why);break;}}
   queue_command(&c);ts_remember_locked(a->deck,a);break;
  case XZ_SHELL_ACT_HAND_OFF:
   /* The stock menu is reached only by passing the physical MENU key to stock (xz_shrt_key_verdict).
      A MENU hand-off from any other input has no native call to make: stock's short MENU on PLAY
      opens nothing, and UiKey_Menu belongs to Ui_EventTask. Stay on screen instead of showing an
      unchanged stock screen for the grace period. */
   if(a->id==XZ_SHELL_HAND_OFF_MENU){refuse();menu_inert=1;break;}
   /* value = 1 + the stock item the shell's SHORTCUT/UTILITY row stands for. Opening stock at that item
      (Util_EnterMenu_*) is not proven safe from these threads, so the hand-off stays plain and the item is logged. */
   if(debug&&a->value>0){char line[120];snprintf(line,sizeof line,"SHELL_HANDOFF: stock_item=%d (opened at its top: Util_EnterMenu_* not called)",(int)a->value-1);xz_log(line);}
   hand_off_locked(now,"action_screen",(unsigned)a->id);break;
  case XZ_SHELL_ACT_OPEN_MODS:
   /* value: the page to open on (a rail tab's section), or -1 for the page MODS was last on */
   mods_page=a->value>=0&&a->value<XZ_UI_PAGE_COUNT?(int)a->value:-1;
   __atomic_or_fetch(&ui_requests,XZ_SHELL_UI_OPEN_MODS,__ATOMIC_ACQ_REL);ui_requests_at=now?now:1;xz_mods_shell_proof_v1.ui_requests++;break;
  case XZ_SHELL_ACT_TOGGLE_STEMS:
   __atomic_or_fetch(&ui_requests,XZ_SHELL_UI_TOGGLE_STEMS,__ATOMIC_ACQ_REL);ui_requests_at=now?now:1;xz_mods_shell_proof_v1.ui_requests++;break;
  case XZ_SHELL_ACT_BROWSE:browse_action(a->value,a->id);break;
  case XZ_SHELL_ACT_INFO_JUMP:info_jump(a);break;
  case XZ_SHELL_ACT_SET_SOURCE:
   if(a->id==XZ_SHELL_SRC_USB1||a->id==XZ_SHELL_SRC_USB2){
    int phys=a->id==XZ_SHELL_SRC_USB1?0:1;
    /* The hub picker names the drive (its slot + 1); else the one the port's tile stands for. */
    int slot=a->value>=1&&a->value<=XZ_SHMEDIA_SLOTS&&slot_physical((int)a->value-1)==phys?(int)a->value-1:tile_slot(phys);
    const char *stock_why=usb_stock_reason_locked(slot);
    if(a->value==XZ_SHELL_SOURCE_CLASSIC&&usb[slot].lib&&xz_shlib_by_folder(usb[slot].lib)){
     /* The list MENU's OPEN IN THE CLASSIC BROWSER: the stick's own USB key, as for a tile that says CLASSIC BROWSER. */
     if(debug){char line[96];snprintf(line,sizeof line,"SHELL_SOURCE: usb%d by folder: classic %s",phys+1,push_input?"push":"touch");xz_log(line);}
     if(push_input)stock_key_pending=2+phys;
     else{refuse();notice_locked(now,"TOUCH CANNOT OPEN THIS YET: PUSH THE ENCODER");}
    }
    else if(usb[slot].lib)browse_source=slot;
    else if(stock_why&&(port_drives(phys)<2||stock_slot[phys]==slot)){
     /* A stick MODERN does not list (no export, or CAN'T READ): its tile says it opens in the CLASSIC browser.
        As LINK: stock's own USB key for the slot, queued for the native key task after this encoder push (the
        same key the DJ would press again); a touch cannot run it there. Never a hand-off alone: that showed
        the play screen and MODERN came back after the grace. */
     if(debug){char line[96];snprintf(line,sizeof line,"SHELL_SOURCE: usb%d %s %s",phys+1,stock_why,push_input?"push":"touch");xz_log(line);}
     if(push_input)stock_key_pending=2+phys;
     else{refuse();notice_locked(now,"TOUCH CANNOT OPEN THIS YET: PUSH THE ENCODER");}
    }
    else{refuse();notice_locked(now,phys?"USB2 IS NOT CONNECTED":"USB1 IS NOT CONNECTED");}
   }else if((a->id==XZ_SHELL_SRC_LINK||a->id==XZ_SHELL_SRC_COMPUTER)&&source_model.device[a->id-1].status==XZ_SHELL_DEVICE_STOCK&&
            ((source_model.device[a->id-1].known>>XZ_SHELL_D_STATUS)&1)){
    /* Stock's own key for that slot, as one press would: queued for the native key task (ui_runtime.c runs
       it after this encoder push). A touch runs on another thread, where stock's key handlers never run. */
    if(push_input)stock_key_pending=a->id==XZ_SHELL_SRC_COMPUTER;
    else{refuse();notice_locked(now,"TOUCH CANNOT OPEN THIS YET: PUSH THE ENCODER");}
   }else{refuse();notice_locked(now,a->id==XZ_SHELL_SRC_LINK?"LINK BROWSING IS NOT AVAILABLE YET":"COMPUTER BROWSING IS NOT AVAILABLE YET");}
   break;
  case XZ_SHELL_ACT_EJECT:eject_locked(a->id-1,now);break;
  case XZ_SHELL_ACT_PLAYLIST:
   if(!(model.capabilities&XZ_SHELL_CAP_PLAYLIST_EDIT)||browse_source<0||pl_count>=PL_QUEUE){
    refuse();notice_locked(now,browse_source>=0&&usb[browse_source].rdonly?"THIS STICK IS READ-ONLY: PLAYLISTS CANNOT CHANGE":"PLAYLIST CHANGE NOT APPLIED");break;
   }
   pl_queue[(pl_head+pl_count)%PL_QUEUE].slot=browse_source;
   pl_queue[(pl_head+pl_count)%PL_QUEUE].e=shell.edit;
   pl_queue[(pl_head+pl_count)%PL_QUEUE].e.op=(enum xz_shell_playlist_op)a->id;
   /* NEW lands in the playlist folder that is open (the shell sends no parent). */
   if(a->id==XZ_SHELL_PL_CREATE)pl_queue[(pl_head+pl_count)%PL_QUEUE].e.playlist=open_folder(browse_source);
   pl_count++;xz_wake_set(&wake);
   break;
  case XZ_SHELL_ACT_STEM_GAIN:
   /* The pads' own stem level (XZ_UI_LEVEL, 0..1); a level above 0 unmutes, as on the pads. */
   if(!(model.capabilities&XZ_SHELL_CAP_STEM_GAIN)||a->deck<0||a->deck>=XZ_SHELL_DECKS||a->id<0||a->id>=sh_stems_of(a->deck)||a->value<0||a->value>XZ_SHELL_STEM_GAIN_MAX){refuse();break;}
   ui_action_locked(XZ_UI_LEVEL,a->deck,a->id,(float)a->value/(float)XZ_SHELL_STEM_GAIN_MAX,now);
   break;
  case XZ_SHELL_ACT_STEM_BYPASS:
   /* The panel's own BYPASS (XZ_UI_BYPASS): the stem levels and pad lamps follow as on a pad press. */
   if(!(model.capabilities&XZ_SHELL_CAP_STEM_BYPASS)||a->deck<0||a->deck>=XZ_SHELL_DECKS){refuse();break;}
   ui_action_locked(XZ_UI_BYPASS,a->deck,0,a->value?1.f:0.f,now);
   break;
  case XZ_SHELL_ACT_STEM_MUTE:
   if(!(model.capabilities&XZ_SHELL_CAP_STEM_MUTE)||a->deck<0||a->deck>=XZ_SHELL_DECKS||a->id<0||a->id>=sh_stems_of(a->deck)||stem_count>=8){refuse();break;}
   stem_queue[stem_count].deck=a->deck;stem_queue[stem_count].stem=a->id;stem_queue[stem_count].value=a->value!=0;stem_count++;
   __atomic_or_fetch(&ui_requests,XZ_SHELL_UI_STEM_MUTE,__ATOMIC_ACQ_REL);ui_requests_at=now?now:1;
   break;
  case XZ_SHELL_ACT_ZOOM:save_display(XZ_SHELL_ITEM_WAVE_ZOOM,a->value);break; /* live zoom, queued for USB */
  case XZ_SHELL_ACT_MY_SETTINGS:
   if(a->id==XZ_SHELL_MY_LOAD)my_settings_load(a->value,a->deck,now);
   else if(a->id==XZ_SHELL_MY_SAVE)my_settings_save(a->value,now,NULL,0,NULL);
   else refuse();
   break;
  case XZ_SHELL_ACT_TAG_LIST:case XZ_SHELL_ACT_HISTORY:{
   int cap=a->kind==XZ_SHELL_ACT_TAG_LIST?XZ_SHELL_CAP_TAG_EDIT:XZ_SHELL_CAP_HISTORY_EDIT;
   if(!(model.capabilities&cap)||browse_source<0||le_count>=8){
    refuse();notice_locked(now,browse_source>=0&&usb[browse_source].rdonly?"THIS STICK IS READ-ONLY: NOTHING CHANGES":"THAT CHANGE IS NOT APPLIED");break;
   }
   struct list_edit *q=&le_queue[le_count++];memset(q,0,sizeof *q);
   q->slot=browse_source;q->kind=a->kind==XZ_SHELL_ACT_TAG_LIST?LE_TAG:LE_HISTORY;q->op=a->id;q->value=(uint32_t)a->value;
   if(q->kind==LE_TAG&&a->id==XZ_SHELL_TAG_ADD_LIST){
    /* The folder or playlist row of the shown list: its tracks are the list one level down. */
    int k=shown_list(NULL);q->req=lists[k].req;
    if(q->req.depth>=XZ_SHLIB_PATH_DEPTH){le_count--;refuse();break;}
    q->req.path[q->req.depth++]=(uint32_t)a->value;q->req.sort_set=0;memset(&q->req.filter,0,sizeof q->req.filter);
    if(q->req.screen==XZ_SHELL_SEARCH||q->req.screen==XZ_SHELL_TAG_LIST)q->req.screen=XZ_SHELL_BROWSE;
   }
   xz_wake_set(&wake);
   break;
  }
  case XZ_SHELL_ACT_SET_MOD:
   if(a->deck==LOOK_TAB)look_set_locked(a->id,a->value,now);
   else refuse();
   break;
  case XZ_SHELL_ACT_DJ_PROFILE:{
   /* deck = the stick; value = the profile index in my_settings.profiles. */
   int slot=source_to_slot_locked(a->deck);
   if(slot!=browse_source||a->value<0||a->value>=mys_model.profile_count){refuse();break;}
   const struct xz_shell_dj_profile *p=&mys_profiles[a->value];
   char text[48];
   if(a->id==XZ_SHELL_PROFILE_LOAD){
    if(p->damaged){notice_locked(now,"THIS DJ PROFILE CANNOT BE READ");break;}
    /* Active on its stick through dj_runtime (the MODS panel's own pick), then the stick's MY SETTINGS:
       a profile carries no settings file of its own. */
    if(mys_model.profiles_switchable&&a->value!=mys_model.profile_active){
     dj_pick=mys_profile_entry[a->value];
     __atomic_or_fetch(&ui_requests,XZ_SHELL_UI_DJ_PICK,__ATOMIC_ACQ_REL);ui_requests_at=now?now:1;
    }
    snprintf(text,sizeof text,"DJ PROFILE: %.30s",p->name?p->name:"---");notice_locked(now,text);
    if(xz_shms_any(&mys[slot])&&!util.trial)my_settings_load(a->deck,shell.deck,now);
   }else if(a->id==XZ_SHELL_PROFILE_SAVE){
    snprintf(text,sizeof text,"SAVED TO %.30s",p->name?p->name:"USB");
    my_settings_save(a->deck,now,NULL,0,text);
   }else refuse();
   break;
  }
  case XZ_SHELL_ACT_MY_SETTING_SET:{
   int slot=source_to_slot_locked(a->deck);
   static struct xz_shms_files edited;enum ms_kind kind;
   if(slot<0||!usb[slot].lib){refuse();break;}
   edited=mys[slot];
   if(xz_shms_set(&edited,a->id,a->value,&kind)){refuse();notice_locked(now,"THAT SETTING CANNOT CHANGE HERE");break;}
   char text[48];snprintf(text,sizeof text,"%s: SETTING SAVED",slot_display_name(slot));
   my_settings_save(a->deck,now,&edited,1u<<kind,text);
   break;
  }
  case XZ_SHELL_ACT_SET_RATING:
   /* A row only in Device Library Plus has no export row whose rating stock could change. */
   if(a->deck>=0&&a->deck<XZ_SHELL_NATIVE_DECKS&&stock_edit_ready(XZ_SHRT_CMD_RATING)&&a->value>=0&&a->value<=5&&
      !xz_shlib_is_plus_id((uint32_t)a->id)&&
      settled(&loaded[a->deck])&&loaded[a->deck].id==(uint32_t)a->id){
    c=(struct xz_shrt_command){XZ_SHRT_CMD_RATING,a->deck,a->value,(uint32_t)a->id,0,now,0};queue_command(&c);
   }else refuse();
   break;
  case XZ_SHELL_ACT_GRID_ADJUST:case XZ_SHELL_ACT_GRID_EDIT:
   if(a->deck>=0&&a->deck<XZ_SHELL_NATIVE_DECKS&&stock_edit_ready(XZ_SHRT_CMD_GRID)){
    uint32_t op=a->kind==XZ_SHELL_ACT_GRID_ADJUST?XZ_SHRT_GRID_ADJUST:a->id==XZ_SHELL_GRID_RESET?XZ_SHRT_GRID_RESET:
     a->id==XZ_SHELL_GRID_SNAP_TO_CUE?XZ_SHRT_GRID_SNAP_CUE:XZ_SHRT_GRID_SHIFT;
    c=(struct xz_shrt_command){XZ_SHRT_CMD_GRID,a->deck,a->kind==XZ_SHELL_ACT_GRID_ADJUST?a->value:0,op,0,now,0};queue_command(&c);
   }else refuse();
   break;
  case XZ_SHELL_ACT_LOAD_CUE:
   /* CUE/LOOP LIST in the track menu: the track loads as LOAD does, then moves to the memory point. */
   if(a->deck>=0&&a->deck<XZ_SHELL_NATIVE_DECKS&&browse_source>=0&&usb[browse_source].lib&&stock_edit_ready(XZ_SHRT_CMD_CUE_SEEK)&&
      model.browse&&model.browse->cue_track==(uint32_t)a->id&&a->value>=0&&a->value<(int32_t)model.browse->cue_count){
    const char *why;
    if(native_load_locked(a->deck,browse_source,(uint32_t)a->id,now,&c,&why)){refuse();notice_locked(now,why);break;}
    int32_t ms=model.browse->cues[a->value].ms;
    queue_command(&c);
    {int view=-1;(void)shown_list(&view);
     struct xz_shell_action la={XZ_SHELL_ACT_LOAD,a->deck,view>=0?shell.stack[view].cursor+1:0,a->id};
     ts_remember_locked(a->deck,&la);}
    if(ms>=0){cue_seek[a->deck].track=(uint32_t)a->id;cue_seek[a->deck].ms=(uint32_t)ms;cue_seek[a->deck].until=now+15000u;
     __atomic_store_n(&cue_seek[a->deck].pending,1,__ATOMIC_RELEASE);}
   }else refuse();
   break;
  case XZ_SHELL_ACT_SEEK:
   /* DECK 1/2: an overview touch is stock's NEEDLE SEARCH (manual p.63). Stock's own key handler applies NEEDLE LOCK,
      the play state, VINYL and the jog; the shell has already shown the lock's notice when it can tell. */
   if(a->deck>=0&&a->deck<XZ_SHELL_NATIVE_DECKS&&((model.capabilities&~model.deck[a->deck].caps_off)&XZ_SHELL_CAP_SEEK)&&
      (model.deck[a->deck].known&K(TOTAL))&&model.deck[a->deck].total_ms>0&&a->value>=0){
    int64_t at=a->value>model.deck[a->deck].total_ms?model.deck[a->deck].total_ms:a->value;
    c=(struct xz_shrt_command){XZ_SHRT_CMD_NEEDLE,a->deck,(int32_t)(at*1000000/model.deck[a->deck].total_ms),0,0,now,0};
    queue_command(&c);
   }else refuse();
   break;
  case XZ_SHELL_ACT_ACTIVE_DECK:case XZ_SHELL_ACT_NONE:break; /* shell state */
  default:refuse();break; /* GRID_ADJUST, TAG_TRACK, SET_RATING, CLOSE_SHELL: capability off */
  }
 }
 if(n)fill_slots_locked();
 dirty_flag=1;
}
/* UTILITY on top: the shell draws it over the VJ takeover, as the panel does. */
static void note_menu_locked(void) {
 if(key_setup_browser&&xz_shell_screen(&shell)==XZ_SHELL_PLAY)key_setup_browser=0;
 __atomic_store_n(&mods_open_flag,xz_shell_screen(&shell)==XZ_SHELL_UTILITY,__ATOMIC_RELEASE);
}
static void deliver_locked(const struct xz_shell_event *e, uint32_t now) {
 xp_invalidate_locked();if(e->kind==XZ_SHELL_TOUCH_DOWN&&!xp_touch_allowed_locked())return;
 enum xz_shell_screen before=xz_shell_screen(&shell);
 struct xz_shell_action out[XZ_SHELL_ACTIONS];
 size_t n=xz_shell_input(&shell,&model,e,out);
 execute_locked(out,n,now);
 if(!n&&xz_shell_screen(&shell)!=before&&refreshed)fill_slots_locked();
 look_publish_locked();
 note_menu_locked();xp_update_allowed_locked();
}
/* Under mutex. TAG TRACK held removes only a track that was on the TAG LIST when the button went down: a press
   that just added the highlighted track must not take it off again when the 1 s hold arrives. */
static int tag_hold_armed;
static void deliver_key_locked(int key, int deck, uint32_t now) {
 if(key==XZ_SHELL_KEY_TAG_TRACK_HOLD&&!tag_hold_armed)return;
 if(key==XZ_SHELL_KEY_TAG_TRACK_HOLD)tag_hold_armed=0;
 struct xz_shell_event e={XZ_SHELL_KEY,0,0,0,(enum xz_shell_key)key,deck};
 deliver_locked(&e,now);
}

/* ---- DECK 3 / DECK 4 in the model (model thread) ----
   The snapshot stays here for the frame (the model points into its text). A player's wave and grid are
   converted once per load into these buffers: binned and scaled like the native waves, so both lanes read
   the same. */
static struct xz_extra_decks extra;
#include "shell_pipeline.h"
static struct {
 uint64_t media; uint32_t content,route,load,count,span,normalization,grid_count;
 int source,wave_valid,grid_valid;
 uint32_t phrase_count;
} extra_seen[XZ_EXTRA_DECKS];
static struct xz_shell_column extra_scroll[XZ_EXTRA_DECKS][WAVE_SCROLL_CAP], extra_overview[XZ_EXTRA_DECKS][WAVE_OVERVIEW];
static struct xz_shell_column extra_stem_wave[XZ_EXTRA_DECKS][WAVE_SCROLL_CAP];
static struct xz_shell_beat extra_grid[XZ_EXTRA_DECKS][XZ_SHELL_GRID_CAP];
static struct xz_phrase extra_phrases[XZ_EXTRA_DECKS][XZ_PHRASE_CAP];
static struct xz_shrt_extra_parts extra_parts[XZ_EXTRA_DECKS];
static uint32_t extra_notice_seen;
static struct xz_shrt_pair_seen pair_seen;
static struct xz_shrt_key_hold key_hold;
static void extra_reset(void) {
 memset(extra_seen,0,sizeof extra_seen);memset(extra_parts,0,sizeof extra_parts);memset(&extra,0,sizeof extra);
}
static void extra_parts_of(int i, const struct xz_extra_deck *d) {
 struct xz_shrt_extra_parts *p=&extra_parts[i];
 int changed=!d->jog_content_epoch||extra_seen[i].content!=d->jog_content_epoch||
  extra_seen[i].media!=d->timeline.media_generation||extra_seen[i].route!=d->timeline.route_epoch||
  extra_seen[i].load!=d->timeline.load_revision||extra_seen[i].source!=d->source;
 int wave=(d->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE))&&d->wave.columns&&d->wave.count&&d->wave.span_ms;
 if(!wave){p->scroll=p->overview=NULL;p->scroll_n=p->overview_n=p->span_ms=0;extra_seen[i].wave_valid=0;}
 else if(changed||!extra_seen[i].wave_valid||d->wave.count!=extra_seen[i].count||d->wave.span_ms!=extra_seen[i].span||d->wave.normalization!=extra_seen[i].normalization){
  const uint8_t *bands=(const uint8_t *)d->wave.columns;
  uint32_t peak=xz_shrt_band_peak(bands,d->wave.count);
  p->scroll_n=xz_shrt_bin_columns(bands,d->wave.count,peak,extra_scroll[i],WAVE_SCROLL_CAP);
  p->overview_n=xz_shrt_bin_columns(bands,d->wave.count,peak,extra_overview[i],WAVE_OVERVIEW);
  p->scroll=extra_scroll[i];p->overview=extra_overview[i];p->span_ms=d->wave.span_ms;
  extra_seen[i].wave_valid=1;extra_seen[i].count=d->wave.count;extra_seen[i].span=d->wave.span_ms;extra_seen[i].normalization=d->wave.normalization;
 }
 /* anlz_extra.c reads no grid longer than the buffer. */
 int grid=(d->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_GRID))&&d->grid&&d->grid_count&&d->grid_count<=XZ_SHELL_GRID_CAP;
 if(!grid){p->grid=NULL;p->grid_n=0;extra_seen[i].grid_valid=0;}
 else if(changed||!extra_seen[i].grid_valid||d->grid_count!=extra_seen[i].grid_count){
  for(uint32_t k=0;k<d->grid_count;k++)extra_grid[i][k]=(struct xz_shell_beat){d->grid[k].ms,d->grid[k].beat_in_bar};
  p->grid=extra_grid[i];p->grid_n=d->grid_count;
  extra_seen[i].grid_valid=1;extra_seen[i].grid_count=d->grid_count;
 }
 if(!d->phrases||!d->phrase_count||d->phrase_count>XZ_PHRASE_CAP){p->phrases=NULL;p->phrase_n=0;extra_seen[i].phrase_count=0;}
 else if(changed||d->phrase_count!=extra_seen[i].phrase_count){
  memcpy(extra_phrases[i],d->phrases,d->phrase_count*sizeof *d->phrases);
  p->phrases=extra_phrases[i];p->phrase_n=extra_seen[i].phrase_count=d->phrase_count;
 }
 extra_seen[i].content=d->jog_content_epoch;extra_seen[i].media=d->timeline.media_generation;
 extra_seen[i].route=d->timeline.route_epoch;extra_seen[i].load=d->timeline.load_revision;extra_seen[i].source=d->source;
}
/* The STEMS waveform of DECK 3/4: asks the worker for the track on the deck when it changes, and takes its answer. A
   stick that comes back, or a library that opens after the load, counts as a change: until then there is nothing to ask. */
static void extra_stems_of(int i, const struct xz_extra_deck *d) {
 struct xz_shrt_extra_parts *p=&extra_parts[i];
 struct wave_request want;memset(&want,0,sizeof want);
 int slot=d->source-1;
 if(d->loaded&&d->track_id&&slot>=0&&slot<XZ_SHMEDIA_SLOTS){
  if(usb[slot].lib&&usb[slot].generation==d->timeline.media_generation){
   want.track_id=d->track_id;want.device_kind=(uint8_t)(2+slot_physical(slot));want.media=usb[slot].media;
  }else if(extra_stem_job[i].request.track_id==d->track_id&&extra_stem_job[i].request.media.generation==d->timeline.media_generation)
   want=extra_stem_job[i].request; /* its stick is out: the deck plays on, and so does its picture */
 }
 if(want.track_id!=extra_stem_job[i].request.track_id||want.media.generation!=extra_stem_job[i].request.media.generation){
  extra_stem_job[i].request=want;extra_stem_job[i].wanted++;
  free(extra_stem_job[i].ready);extra_stem_job[i].ready=NULL;
  p->stems=NULL;p->stems_n=p->stems_span_ms=0;
  if(want.track_id)xz_wake_set(&wake);
 }
 if(extra_stem_job[i].ready){
  memcpy(extra_stem_wave[i],extra_stem_job[i].ready,(size_t)extra_stem_job[i].ready_n*sizeof *extra_stem_wave[i]);
  p->stems=extra_stem_wave[i];p->stems_n=extra_stem_job[i].ready_n;p->stems_span_ms=extra_stem_job[i].ready_span;
  free(extra_stem_job[i].ready);extra_stem_job[i].ready=NULL;
 }
}
/* DECK VIEW and the decks 3 and 4 card (shell.h route_card_*): when the card appeared or changed state, the
   route coming up under it (READY, then the wipe), and one notice per route-up while 2 DECKS shows. */
static struct { int card, state, up; } card_seen;
static void deck_view_route_locked(uint32_t now, const struct xz_extra_route_status *route) {
 int layout=xz_deck_view_valid(xz_deck_layout_get()),up=model.deck_count==4,card=layout!=XZ_LAYOUT_TWO&&!up;
 uint32_t at=now?now:1;
 if(up&&!card_seen.up&&card_seen.card){
  model.route_card_ready_at_ms=at;
  xz_deck_view_ready_notice_take(route->ready_revision);notice_locked(now,XZ_DECK_VIEW_SUCCESS_NOTICE);
 }
 if(!up)model.route_card_ready_at_ms=0;
 if(card&&(!card_seen.card||(int)route->state!=card_seen.state))model.route_card_since_ms=at;
 /* On MODERN the cable's own reaction (below) says it: 4 DECKS and the picker with its line. The latch is still
    taken, so CLASSIC never raises this route-up's notice later. */
 if(layout==XZ_LAYOUT_TWO&&up&&xz_deck_view_ready_notice_take(route->ready_revision)&&!__atomic_load_n(&interface_modern,__ATOMIC_ACQUIRE))
  notice_locked(now,XZ_DECK_VIEW_READY_NOTICE);
 card_seen.card=card;card_seen.state=(int)route->state;card_seen.up=up;
}
/* ---- DECK VIEW follows the loopback cable (MODERN; shell_runtime.h xz_shrt_cable_step) ----
   The owner tick (native event thread, never the display or an audio thread) steps it from published state:
   the route's control bit, DECK VIEW and its revision, the shell's own rest state. Cable in while 2 DECKS shows:
   4 DECKS in mixer order, set and saved like a picker choice (xz_deck_layout_set; ui_runtime.c's
   deck_view_follow_locked saves it on its next refresh), and the picker opens with that tile marked. Cable out for
   XZ_SHRT_CABLE_DROP_MS: 2 DECKS the same way, the cable's picker closes, and after the lock both sides of the
   controller go to DECK 1 / DECK 2 through the deck-select path (xz_runtime_deck_select_target): lamps, jog
   display and keys follow from what it publishes. A side already on its stock deck is left as it is. */
static struct xz_shrt_cable cable;
static int cable_stock_window; /* a stock player window was up at the last refresh (refresh_locked reads it) */
static void cable_view_locked(int view) {
 xz_deck_layout_set(view);
 model.layout_preference=view+1;model.wave_order=view==XZ_LAYOUT_MIXER;
}
/* 1 when the sides must go back after the lock (cable_sides). */
static int cable_tick_locked(uint32_t now) {
 if(!__atomic_load_n(&interface_modern,__ATOMIC_ACQUIRE)||!xz_extra_decks_route){cable.seen=0;return 0;}
 int view=xz_deck_view_valid(xz_deck_layout_get());
 int ready=owns_flag&&!last_input.key_controls_open&&!cable_stock_window&&xz_shell_deck_view_quiet(&shell,&model);
 struct xz_shrt_cable_in in={now,xz_extra_decks_route().route_up,view,ready,xz_deck_layout_revision()};
 unsigned act=xz_shrt_cable_step(&cable,&in);
 if(act&XZ_SHRT_CABLE_SHOW_FOUR){
  cable_view_locked(XZ_LAYOUT_MIXER);xz_shell_deck_view_cable_open(&shell,&model,XZ_LAYOUT_MIXER);
 }
 if(act&XZ_SHRT_CABLE_BACK_TO_TWO){
  if(view!=XZ_LAYOUT_TWO)cable_view_locked(XZ_LAYOUT_TWO);
  xz_shell_deck_view_cable_close(&shell);
 }
 if(act){
  dirty_flag=1;
  if(debug){char line[96];snprintf(line,sizeof line,"SHELL_CABLE: %s view_before=%d",act&XZ_SHRT_CABLE_SHOW_FOUR?"show_four":"back_to_two",view);xz_log(line);}
 }
 return !!(act&XZ_SHRT_CABLE_BACK_TO_TWO);
}
/* Without the lock: deck select takes its own. */
static void cable_sides(int back) {
 if(!back||!xz_runtime_deck_select_target)return;
 for(int side=0;side<2;side++)(void)xz_runtime_deck_select_target(side,0);
}
/* RAM ONLY (shell.h ram_only): each deck playing its whole track from RAM after the music USB went out. The lane
   shows its card only while the deck also has no waveform; shell_play.c decides that from what it draws. */
static void ram_only_locked(void) {
 for(int d=0;d<XZ_SHELL_DECKS;d++){
  struct xz_ram_status s;memset(&s,0,sizeof s);
  if(!xz_ram_deck_status){model.deck[d].known&=~K(RAM_ONLY);model.deck[d].ram_only=0;continue;}
  /* This runs for every frame: never wait for a RAM worker. A busy lock keeps the previous answer. */
  if(xz_ram_deck_status_try){if(!xz_ram_deck_status_try((unsigned)d,&s))continue;}
  else xz_ram_deck_status((unsigned)d,&s);
  model.deck[d].ram_only=s.state==XZ_RAM_DETACHED;model.deck[d].known|=K(RAM_ONLY);
 }
}
/* Test switch for ledger 1e (A/B on one player): with /dev/shm/xz-extra-draw-old present, DECK 3/4 are drawn from the
   refresh's projection as in 0.6.0. Looked at once a second (one access() on tmpfs). */
static int extra_draw_old(uint32_t now){
 static uint32_t looked;static int old;
 if(!looked||now-looked>=1000u){looked=now?now:1;old=access("/dev/shm/xz-extra-draw-old",F_OK)==0;}
 return old;
}
/* Live stems (shell.h live_note, live, live_server): each deck's way toward usable stems and the connected
   sign. Copies the live stems service's last results under its short state lock (the frame thread, not audio);
   the service steps them every 100 ms from what the helper already publishes. Decks 3/4 have no live stems. */
static void live_note_locked(void) {
 model.live_server=xz_live_stems_sign?xz_live_stems_sign():0; /* nothing until a stems server was heard */
 for(int d=0;d<XZ_SHELL_DECKS;d++){
  model.deck[d].known&=~K(LIVE_NOTE);model.deck[d].live_note[0]=0;model.deck[d].live_note_level=0;
  memset(&model.deck[d].live,0,sizeof model.deck[d].live);model.deck[d].live.eta_s=-1;
  if(d>=2||!xz_live_stems_note)continue;
  model.deck[d].live_note_level=xz_live_stems_note(d,model.deck[d].live_note,sizeof model.deck[d].live_note,NULL,0);
  struct xz_live_progress p;
  if(xz_live_stems_progress&&xz_live_stems_progress(d,&p))
   model.deck[d].live=(struct xz_shell_live){p.stage,p.indeterminate,p.fill,p.whole,p.eta_s,p.behind,p.behind?p.turn_deck:0};
  model.deck[d].known|=K(LIVE_NOTE);
 }
}
/* The library slot DECK 3 or 4's track came from, or -1. A deck plays on from RAM after its stick left: the stick in that
   slot now has other tracks under the same ids. */
static int extra_library_slot(int i) {
 int slot=extra.deck[i].source-1;
 return extra.route_up&&extra.deck[i].loaded&&slot>=0&&slot<XZ_SHMEDIA_SLOTS&&usb[slot].lib&&extra.deck[i].track_id&&
  extra.deck[i].timeline.media_generation==usb[slot].generation?slot:-1;
}
static void fill_extra_info(void) {
 for(int d=XZ_SHELL_NATIVE_DECKS;d<XZ_SHELL_INFO_DECKS;d++){
  struct xz_shell_info_track *t=&info_model.deck[d],row;
  if(model.deck_count!=XZ_SHELL_DECKS){memset(t,0,sizeof *t);continue;}
  xz_shell_info_player(t,&model.deck[d]);
  int slot=extra_library_slot(d-XZ_SHELL_NATIVE_DECKS);
  if(slot<0||!xz_shlib_info(usb[slot].lib,extra.deck[d-XZ_SHELL_NATIVE_DECKS].track_id,slot_physical(slot)?XZ_SHELL_SRC_USB2:XZ_SHELL_SRC_USB1,&row))continue;
  if(!(model.capabilities&XZ_SHELL_CAP_BROWSE))row.links=0;
  xz_shell_info_library(t,&row); /* stock's rating edit is for DECK 1 and 2: rating_writable stays 0 */
 }
}
static void extra_refresh_locked(uint32_t now) {
    struct xz_extra_route_status route_status={0};
    if(xz_extra_decks_route_status)route_status=xz_extra_decks_route_status();
    model.route_state=route_status.state;model.route_fail_part=route_status.fail_part;
    memcpy(model.route_reason,route_status.reason,sizeof model.route_reason);
    model.route_checked_at_ms=route_status.checked_at_ms;model.route_revision=route_status.revision;
    model.route_ready_revision=route_status.ready_revision;
 model.wave_order=xz_native_four_mixer_order();model.layout_preference=xz_deck_layout_get()+1;
 struct xz_extra_analysis_hold hold={0};
 if(xz_extra_decks_snapshot_held(&extra,&hold))for(int i=0;i<XZ_EXTRA_DECKS;i++){extra_parts_of(i,&extra.deck[i]);extra_stems_of(i,&extra.deck[i]);}
 else{
  memset(extra_seen,0,sizeof extra_seen);memset(extra_parts,0,sizeof extra_parts);
  for(int i=0;i<XZ_EXTRA_DECKS;i++)extra_stems_of(i,&extra.deck[i]); /* no snapshot: no track, nothing wanted */
 }
 xz_extra_decks_release_analysis(&extra,&hold);
 /* Pair the two clocks after the snapshot copy. `now` is the start of a refresh,
    possibly before native/model reads or a wait for the publisher. */
 uint32_t wall=now_ms(),mono=(uint32_t)(mono_us()/1000u);
 xz_shrt_extra_map(&model,&extra,extra_parts,wall,mono);
 {
  uint32_t track[XZ_SHELL_DECKS]={0};
  for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)if(loaded[d].known)track[d]=loaded[d].id;
  for(int i=0;i<XZ_EXTRA_DECKS;i++)if(extra.deck[i].loaded)track[XZ_EXTRA_FIRST_DECK+i]=extra.deck[i].track_id;
  xz_shrt_key_master(&key_hold,&model,track,mono);
 }
 deck_caps_locked();
 xz_shrt_extra_on_air(&model,extra.route_up,has(G_ON_AIR_4CH)&&on_air_valid,on_air_word,__atomic_load_n(&util_on_air_display,__ATOMIC_RELAXED));
 deck_view_route_locked(now,&route_status);
 /* 2 DECKS: a side switching deck says where it went, as the CLASSIC banner does. */
 const char *switched=xz_shrt_pair_notice(&pair_seen,&model,xz_deck_view_valid(xz_deck_layout_get()),mono);
 if(switched)notice_locked(now,switched);
 for(int i=0;i<XZ_EXTRA_DECKS;i++){
  struct xz_shell_deck *ed=&model.deck[XZ_SHELL_NATIVE_DECKS+i];
  ed->artwork=NULL;ed->artwork_side=0;ed->known&=~K(ARTWORK);
  int slot=extra_library_slot(i);
  if(slot>=0&&usb[slot].root[0]){
   const struct xz_shlib_track *trk=xz_shlib_track(usb[slot].lib,extra.deck[i].track_id);
   if(trk&&trk->artwork_path){
    int side=0;
    const uint16_t *px=lookup_art_buf(slot,usb[slot].generation,extra.deck[i].track_id,usb[slot].root,
     xz_shlib_text(usb[slot].lib,trk->artwork_path),XZ_SHART_KIND_COVER,&deck_art_key[XZ_SHELL_NATIVE_DECKS+i],
     deck_art[XZ_SHELL_NATIVE_DECKS+i],XZ_SHART_COVER_SIDE*XZ_SHART_COVER_SIDE,&side);
    if(px&&side>0){ed->artwork=px;ed->artwork_side=side;ed->known|=K(ARTWORK);}
   }
  }
 }
 fill_extra_info();
 if(xz_shrt_extra_notice(&extra_notice_seen,&extra,mono))notice_locked(now,extra.notice);
 /* Physical assignments have their own indicators; preserve independent browse/grid focus.
    Only losing a deck's availability returns that focus to its native partner. */
 if(model.deck_count!=XZ_SHELL_DECKS&&shell.deck>=XZ_SHELL_NATIVE_DECKS&&shell.deck<XZ_SHELL_DECKS){
  shell.deck&=1;dirty_flag=1;
 }
}
static uint8_t extra_decks_from(int source) {
 unsigned on=0;
 for(int i=0;i<XZ_EXTRA_DECKS;i++)if(extra.route_up&&extra.deck[i].loaded&&extra.deck[i].source==source)on|=1u<<(XZ_EXTRA_FIRST_DECK+i);
 return (uint8_t)on;
}
static void extra_source_look_locked(void) {
 for(int i=0;i<XZ_EXTRA_DECKS;i++)if(extra.route_up&&extra.deck[i].loaded&&extra.deck[i].source>=1&&extra.deck[i].source<=XZ_SHMEDIA_SLOTS&&xz_shms_any(&mys[extra.deck[i].source-1])){
  struct xz_shell_deck *ed=&model.deck[XZ_SHELL_NATIVE_DECKS+i];
  ed->look.has_background=0;ed->look.background_rgb=0;ed->look.wave_color=xz_shms_wave_color(&mys[extra.deck[i].source-1]);
  ed->known|=K(SOURCE_LOOK);
 }
}

/* Native SYNC consumers copy this cache. Only the existing UI publisher reads native memory. */
/* Clock publication belongs to the native owner tick, independently of screen ownership.
 * The existing control worker qualifies media; this thread performs bounded memory reads only.
 * A source revision identifies an observed coherent load/media/native-clock tuple, not a wave job. */
static pthread_mutex_t native_sync_mutex=XZ_MUTEX_INITIALIZER;
static struct xz_sync_native_snapshot native_sync_cache={.native_deck=-1,.master_id=-1,.reason=XZ_SYNC_NATIVE_MASTER_UNAVAILABLE};
static uint32_t native_sync_polled,native_sync_revision;
static int native_sync_requested;
/* Owner thread (native_sync_sample): the last full clock read, and the deck that is not master (at 0: unknown). */
static uint32_t native_sync_clocked;
static struct {uint32_t at;int master;unsigned mask;} native_sync_other;
/* native_sync_mutex: an observed boundary survives unavailable caches until
 * the model owner consumes it. Temporary uncertainty suppresses publication
 * without discarding the retained source qualification. */
static int native_sync_requalify;
static struct {
 int valid,native_deck,source;
 struct loaded load;
 uint32_t track,source_revision;
 uint64_t media_generation;
} native_sync_fast;
struct native_sync_load_boundary {
 struct loaded load;
 uint32_t track,observation;
 struct xz_shmedia media;
};
static struct {
 int valid,pending;
 unsigned admitted;
 uint32_t observation,observed_track;
 struct loaded observed_load;
 struct xz_shmedia observed_media;
 struct native_sync_load_boundary boundary;
 struct loaded load;
 uint32_t track,revision;
 struct xz_shmedia media;
} native_sync_source[2]; /* mutex; counters survive request clears and interface changes */
#if XZ_SYNC_OBSERVATION
static void syo_native(const struct xz_sync_native_snapshot *s,uint64_t observed,unsigned admitted,unsigned pending,unsigned qualification){
 SYO_INC(NATIVE_PUBLISH);SYO_REASON(NATIVE_REASON_0,s->reason,10);
 /* Optional RVW1 tail: the existing typed input, including invalid values.
    Source qualification stays in the original fields; no second native read. */
 _Static_assert(sizeof(float)==4,"native observation requires binary32 storage");
 uint32_t bpm,speed,phase;
 memcpy(&bpm,&s->bpm,4);memcpy(&speed,&s->speed,4);memcpy(&phase,&s->bar_phase,4);
 const uint32_t v[]={s->reason,s->available,s->phase_available,s->native_deck,s->master_id,s->source_revision,
  s->playing,s->manual,admitted,pending,qualification,s->captured_ms,SYO_LO(s->captured_us),SYO_HI(s->captured_us),
  s->uncertainty_us,SYO_LO(observed),SYO_HI(observed),0x52565731u,1u,bpm,speed,phase};
 const struct xz_syo_record *r=&xz_mods_sync_observation_v1.records[SYO_R_NATIVE];
 int changed=0;
 /* This sole writer is under the existing owner mutex. Key the tail without
    keying advancing clock or phase words; xz_syo_record still owns the CAS. */
 for(unsigned i=17;i<21;i++)changed|=atomic_load_explicit(&r->words[i+1],memory_order_relaxed)!=v[i];
 xz_syo_record(SYO_R_NATIVE,11,v,sizeof v/sizeof v[0],changed);
}
static void syo_cache(const struct xz_sync_native_snapshot *s,uint64_t observed,uint32_t age,int result){
 SYO_REASON(CACHE_REASON_0,s->reason,10);
 SYO_REC(CACHE,9,result,s->reason,s->available,s->phase_available,s->native_deck,s->master_id,s->source_revision,
  s->playing,s->manual,s->captured_ms,age,s->uncertainty_us,SYO_LO(observed),SYO_HI(observed));
}
#define SYO_NATIVE(...) syo_native(__VA_ARGS__)
#define SYO_CACHE(...) syo_cache(__VA_ARGS__)
#else
#define SYO_NATIVE(...) ((void)0)
#define SYO_CACHE(...) ((void)0)
#endif
int xz_extra_native_sync_clock(struct xz_sync_native_snapshot *out) {
 SYO_INC(CACHE_COPY);
 if(!out){SYO_INC(CACHE_NULL);return 0;}
 pthread_mutex_lock(&native_sync_mutex);*out=native_sync_cache;pthread_mutex_unlock(&native_sync_mutex);
 uint64_t now=mono_checked_us();
 uint32_t age=(uint32_t)(now/1000u)-out->captured_ms;
 if(!out->available){SYO_INC(CACHE_UNAVAILABLE);SYO_CACHE(out,now,age,0);return 0;}
 if(!out->source_revision){out->available=0;out->phase_available=0;out->reason=XZ_SYNC_NATIVE_SOURCE_CHANGED;SYO_INC(CACHE_NO_REVISION);SYO_CACHE(out,now,age,0);return 0;}
 if(!now||(int32_t)age<0){out->available=0;out->phase_available=0;out->playing_native_mask=0;out->reason=XZ_SYNC_NATIVE_TIME_INVALID;SYO_INC(CACHE_STALE);SYO_CACHE(out,now,age,0);return 0;}
 if(age>150u){out->phase_available=0;out->playing_native_mask=0;SYO_INC(CACHE_STALE);}
 SYO_INC(CACHE_OK);SYO_CACHE(out,now,age,1);
 return 1;
}
int xz_extra_native_sync_source(struct xz_sync_native_snapshot *clock,struct xz_sync_native_load *load) {
 if(!clock||!load)return 0;
 pthread_mutex_lock(&native_sync_mutex);
 *clock=native_sync_cache;
 int kind=native_sync_fast.load.device_kind,src=native_sync_fast.source;
 int resolved=src>0?src:(src==0&&(kind==2||kind==3))?kind-1:0;
 int ok=clock->available&&clock->source_revision&&native_sync_fast.valid&&(kind==2||kind==3)&&
  resolved>=1&&resolved<=XZ_SHMEDIA_SLOTS&&native_sync_fast.load.id&&
  native_sync_fast.native_deck==clock->native_deck&&native_sync_fast.source_revision==clock->source_revision;
 *load=(struct xz_sync_native_load){resolved,native_sync_fast.load.id,native_sync_fast.media_generation};
 pthread_mutex_unlock(&native_sync_mutex);
 return ok;
}
static uint64_t native_sync_now(void *unused) { (void)unused;return mono_checked_us(); }
static void native_sync_clear(void) {
 SYO_INC(NATIVE_CLEAR);
 struct xz_sync_native_snapshot empty={.native_deck=-1,.master_id=-1,.reason=XZ_SYNC_NATIVE_MASTER_UNAVAILABLE};
 pthread_mutex_lock(&native_sync_mutex);native_sync_cache=empty;memset(&native_sync_fast,0,sizeof native_sync_fast);pthread_mutex_unlock(&native_sync_mutex);
 __atomic_store_n(&native_sync_requested,0,__ATOMIC_RELEASE);
 __atomic_store_n(&native_sync_polled,0,__ATOMIC_RELEASE);
 for(int d=0;d<2;d++)native_sync_source[d].valid=0;
 native_sync_other.at=0;
}
/* Admission only suppresses publication. It is not an observed source change.
 * Each command releases its own admission; only acceptance replaces the pending
 * boundary. A later refusal cannot cancel an earlier asynchronous LOAD. */
static void native_sync_load_locked(int deck) {
 if((unsigned)deck>=2)return;
 if(native_sync_source[deck].admitted<UINT_MAX)native_sync_source[deck].admitted++;
 pthread_mutex_lock(&native_sync_mutex);
 if(native_sync_cache.native_deck==deck){
  native_sync_cache.available=0;native_sync_cache.phase_available=0;native_sync_cache.reason=XZ_SYNC_NATIVE_SOURCE_CHANGED;
 }
 if(native_sync_fast.native_deck==deck)native_sync_fast.valid=0;
 pthread_mutex_unlock(&native_sync_mutex);
}
static int native_sync_same_load(const struct loaded *a,const struct loaded *b) {
 return a->known&&b->known&&a->id==b->id&&a->device_kind==b->device_kind;
}
static void native_sync_observe_locked(int d,const struct loaded *l);
static void native_sync_track_locked(int d,uint32_t track) {
 if(native_sync_source[d].observed_track&&native_sync_source[d].observed_track!=track){
  native_sync_source[d].valid=0;
  if(native_sync_source[d].observation<UINT32_MAX)native_sync_source[d].observation++;
 }
 native_sync_source[d].observed_track=track;
}
/* Owner-thread, immediately before execution, under mutex. The existing guarded
 * reader supplies a token for this deck, including a non-master. This is a LOAD
 * boundary read, not a clock publication or a reset of the 33 ms poll gate. A
 * missing/torn token cannot be used as later completion evidence. */
static struct native_sync_load_boundary native_sync_load_before_locked(int deck) {
 struct native_sync_load_boundary b={0};
 uint64_t began=mono_checked_us();
 b.load=read_loaded(deck);
 native_sync_observe_locked(deck,&b.load);
 struct xz_arcade_track_clock a={0},z={0};
 if(xz_arcade_native_clock_valid(plain_read,NULL)&&
    xz_music_native_clock_read(plain_read,NULL,(unsigned)deck,&a)&&
    xz_music_native_clock_read(plain_read,NULL,(unsigned)deck,&z)&&a.track==z.track)b.track=z.track;
 struct loaded after=read_loaded(deck);
 if(!native_sync_same_load(&b.load,&after)||b.load.state!=after.state)b.track=0;
 uint64_t ended=mono_checked_us();
 if(!began||ended<began||ended-began>XZ_SYNC_NATIVE_MAX_READ_US)b.track=0;
 native_sync_observe_locked(deck,&after);
 b.load=after;
 int slot=deck_slot(deck,&after);
 if(slot>=0)b.media=usb[slot].media;
 if(!b.track||b.track!=native_sync_source[deck].track)native_sync_source[deck].valid=0;
 if(b.track)native_sync_track_locked(deck,b.track);
 if(settled(&after)&&b.track&&native_sync_source[deck].pending&&
    native_sync_source[deck].boundary.track&&native_sync_source[deck].boundary.track!=b.track)native_sync_source[deck].pending=0;
 b.observation=native_sync_source[deck].observation;
 return b;
}
static void native_sync_load_result_locked(int deck,const struct native_sync_load_boundary *b,int rc) {
 if((unsigned)deck>=2)return;
 if(native_sync_source[deck].admitted&&native_sync_source[deck].admitted!=UINT_MAX)native_sync_source[deck].admitted--;
 if(!rc){
  native_sync_source[deck].boundary=*b;
  native_sync_source[deck].pending=native_sync_source[deck].observation==b->observation||
   native_sync_source[deck].observation==UINT32_MAX;
  native_sync_source[deck].valid=0;
 }
 /* No cache/timestamp/identity rollback on refusal. Only a fresh owner poll may
  * publish again, and real intervening observations remain invalidations. */
}
/* Observe both decks even when only the other deck is native master. Invalidity
 * persists until a coherent qualification, so an observed non-master A-B-A
 * cannot inherit A's old revision. Unknown records never prove LOAD completion. */
static void native_sync_observe_locked(int d,const struct loaded *l) {
 deck_origin_see(d,l);
 int slot=deck_slot(d,l);
 if(l->known){
  int changed=native_sync_source[d].observed_load.known&&
   (!native_sync_same_load(&native_sync_source[d].observed_load,l)||settled(&native_sync_source[d].observed_load)!=settled(l));
  if(settled(l)&&slot>=0&&usb[slot].generation&&usb[slot].media.generation==usb[slot].generation&&
     xz_extra_source_generation(slot+1)==usb[slot].generation){
   if(native_sync_source[d].observed_media.generation&&
      (native_sync_source[d].observed_media.generation!=usb[slot].generation||
       !xz_shmedia_same_mount(&native_sync_source[d].observed_media,&usb[slot].media)))changed=1;
   native_sync_source[d].observed_media=usb[slot].media;
  }
  if(changed&&native_sync_source[d].observation<UINT32_MAX)native_sync_source[d].observation++;
  native_sync_source[d].observed_load=*l;
 }
 int same_media=slot<0||(native_sync_source[d].media.generation==usb[slot].generation&&
  xz_shmedia_same_mount(&native_sync_source[d].media,&usb[slot].media));
 if((l->known||native_sync_source[d].admitted)&&(!settled(l)||!native_sync_same_load(&native_sync_source[d].load,l)||!same_media))native_sync_source[d].valid=0;
 if(native_sync_source[d].pending&&l->known){
  const struct native_sync_load_boundary *b=&native_sync_source[d].boundary;
  int media_changed=slot>=0&&b->media.generation&&
   (b->media.generation!=usb[slot].generation||!xz_shmedia_same_mount(&b->media,&usb[slot].media));
  if(!settled(l)||(b->load.known&&!native_sync_same_load(&b->load,l))||media_changed)native_sync_source[d].pending=0;
 }
}
/* Cache mutex held. Identity evidence is usable to refuse a qualification,
 * never to publish a partial clock. Load/media evidence remains independent
 * of typed-read availability, including during LOAD admission. */
static int native_sync_boundary(const struct xz_sync_native_snapshot *s,const struct loaded before[2],const struct loaded *after,const uint64_t generation[XZ_SHMEDIA_SLOTS]) {
 if(s->evidence&XZ_SYNC_NATIVE_BOUNDARY_OBSERVED)return 1;
 if(!native_sync_fast.source_revision)return 0;
 int d=native_sync_fast.native_deck;
 if((s->evidence&XZ_SYNC_NATIVE_MASTER_OBSERVED)&&s->master_id!=d)return 1;
 if((s->evidence&XZ_SYNC_NATIVE_TRACK_OBSERVED)&&s->track_identity!=native_sync_fast.track)return 1;
 const struct loaded *l=&before[d];
 if(l->known&&(!settled(l)||!native_sync_same_load(l,&native_sync_fast.load)))return 1;
 if(after&&s->native_deck==d&&after->known&&(!settled(after)||!native_sync_same_load(after,&native_sync_fast.load)))return 1;
 int slot=deck_slot(d,&native_sync_fast.load);
 return slot>=0&&(generation[slot]!=native_sync_fast.media_generation||
  xz_extra_source_generation(slot+1)!=native_sync_fast.media_generation);
}
static void native_sync_unavailable_clock(void) {
 struct xz_sync_native_snapshot empty={.native_deck=-1,.master_id=-1,.reason=XZ_SYNC_NATIVE_TIME_INVALID};
 pthread_mutex_lock(&native_sync_mutex);native_sync_cache=empty;pthread_mutex_unlock(&native_sync_mutex);
}
static unsigned native_quantize_guard,native_quantize_seen,native_quantize_known,native_quantize_den;
static uint32_t native_quantize_polled;
static void native_quantize_refresh(int force){
 unsigned expected=0;
 if(!__atomic_compare_exchange_n(&native_quantize_guard,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return;
 uint32_t now=now_ms();
 if(force||!native_quantize_seen||(int32_t)(now-native_quantize_polled)<0||
    (uint32_t)(now-native_quantize_polled)>=XZ_SHRT_REFRESH_MS){
  native_quantize_den=0;
  native_quantize_known=xz_shell_model_quantize_grid(model_read,&native_quantize_den);
  native_quantize_polled=now;native_quantize_seen=1;
  if(xz_jog_display_runtime_set_lights){
   uint32_t state=0;int display=__atomic_load_n(&util_on_air_display,__ATOMIC_ACQUIRE),live=has(G_ON_AIR_4CH)&&read_on_air_word(&state);
   int on[2]={live&&xz_shrt_on_air(state,2,display)==1,live&&xz_shrt_on_air(state,3,display)==1};
   xz_jog_display_runtime_set_lights(on,__atomic_load_n(&util_jog_ring_indicator,__ATOMIC_ACQUIRE));
  }
 }
 if(xz_extra_decks_set_quantize_grid)xz_extra_decks_set_quantize_grid(native_quantize_den,native_quantize_known);
 if(xz_extra_decks_set_auto_play)xz_extra_decks_set_auto_play(__atomic_load_n(&util_auto_play,__ATOMIC_ACQUIRE));
 if(xz_extra_decks_set_load_lock)xz_extra_decks_set_load_lock(__atomic_load_n(&util_load_lock,__ATOMIC_ACQUIRE));
 if(xz_native_led_set_hot_cue_color)xz_native_led_set_hot_cue_color(__atomic_load_n(&util_hot_cue_color,__ATOMIC_ACQUIRE));
 {int sf=__atomic_load_n(&util_slip_flashing,__ATOMIC_ACQUIRE);
  if(sf>=0&&xz_native_led_set_slip_flashing)xz_native_led_set_slip_flashing(sf);}
 if(xz_jog_display_runtime_set_mode)xz_jog_display_runtime_set_mode(__atomic_load_n(&util_jog_display,__ATOMIC_ACQUIRE));
 {int hl=__atomic_load_n(&util_hot_cue_auto_load,__ATOMIC_ACQUIRE);
  if(hl>=0&&xz_extra_decks_set_hot_cue_auto_load)xz_extra_decks_set_hot_cue_auto_load(hl);}
 {int al=__atomic_load_n(&util_auto_cue_level,__ATOMIC_ACQUIRE);
  if(al>=0&&xz_extra_decks_set_auto_cue_level)xz_extra_decks_set_auto_cue_level(al);}
 __atomic_store_n(&native_quantize_guard,0,__ATOMIC_RELEASE);
}
/* ---- what the poll costs, and when it may be less ----
 * The poll runs on the stock interface thread (gui_task, RR 24, core 1) inside stock's event loop, in CLASSIC and
 * MODERN alike. Until 2026-12-26 every run was about 148 guarded reads (300 system calls) with both decks loaded,
 * thirty times a second, whoever used the result. Now:
 *  - the sync clock no longer reads transport evidence it does not use (arcade/native_clock.c);
 *  - whether the deck that is not master plays is read every OTHER ms, or at once when the master stands still, and
 *    carried in between. It only names a handoff candidate, and the load fence below still withdraws it at once;
 *  - with nobody following the stock clock (no DECK 3/4 has SYNC on, LINK is off) the clock itself is read every IDLE
 *    ms. That is inside the 150 ms a sample stays fresh, so the first SYNC press and a master handoff find a
 *    qualified tempo as before, and the next poll after a press runs at the full rate.
 * The load fence is NOT thinned out: both decks' load records and media are observed every XZ_SHRT_REFRESH_MS, and
 * anything but a settled, unchanged, qualified source with no load admitted or pending reads the clock at once. */
#define XZ_NATIVE_SYNC_IDLE_MS 80u
#define XZ_NATIVE_SYNC_OTHER_MS 100u
extern int xz_link_runtime_enabled(void) __attribute__((weak));
/* xz_mods_sync_poll_v1: [0] version, [1] full clock polls, [2] their guarded reads, [3] polls the idle gate reduced to
   the load fence. For a unit: read twice, a second apart. */
__attribute__((visibility("default"),used)) uint32_t xz_mods_sync_poll_v1[4]={1};
static int native_sync_demand(void) {
 return !xz_extra_decks_needs_native_sync||xz_extra_decks_needs_native_sync()||(xz_link_runtime_enabled&&xz_link_runtime_enabled());
}
/* One guarded sample, with the other deck's candidate bit read or carried. Owner thread only. */
static int native_sync_sample(uint32_t now,struct xz_sync_native_snapshot *next) {
 int want=!native_sync_other.at||(uint32_t)(now-native_sync_other.at)>=XZ_NATIVE_SYNC_OTHER_MS;
 int read=xz_sync_native_read_part(plain_read,NULL,native_sync_now,NULL,want,next);
 if(read&&!want&&!(next->evidence&XZ_SYNC_NATIVE_OTHER_READ)&&native_sync_other.master!=next->native_deck){
  /* The master moved to the deck the carried bit is about: it says nothing about the new other deck. */
  read=xz_sync_native_read_part(plain_read,NULL,native_sync_now,NULL,1,next);
 }
 if(!read)native_sync_other.at=0;
 else if(next->evidence&XZ_SYNC_NATIVE_OTHER_READ){
  native_sync_other.at=now?now:1u;native_sync_other.master=next->native_deck;
  native_sync_other.mask=next->playing_native_mask&(1u<<(1-next->native_deck));
 }else next->playing_native_mask|=native_sync_other.mask;
 native_sync_clocked=now;
 __atomic_fetch_add(&xz_mods_sync_poll_v1[1],1u,__ATOMIC_RELAXED);
 __atomic_fetch_add(&xz_mods_sync_poll_v1[2],next->read_count,__ATOMIC_RELAXED);
 return read;
}
/* Under mutex, after both decks were observed: the fence shows nothing, nobody follows the clock and the published
   sample is young, so this poll has nothing to add. */
static int native_sync_rests_locked(uint32_t now,const struct loaded before[2],const uint64_t generation[XZ_SHMEDIA_SLOTS],const uint32_t seen[2]) {
 if(native_sync_demand()||(uint32_t)(now-native_sync_clocked)>=XZ_NATIVE_SYNC_IDLE_MS)return 0;
 for(int d=0;d<2;d++)if(native_sync_source[d].admitted||native_sync_source[d].pending||native_sync_source[d].observation!=seen[d])return 0;
 struct xz_sync_native_snapshot none={0};
 pthread_mutex_lock(&native_sync_mutex);
 int rests=native_sync_fast.valid&&native_sync_cache.available&&native_sync_source[native_sync_fast.native_deck].valid&&
  !native_sync_boundary(&none,before,NULL,generation);
 pthread_mutex_unlock(&native_sync_mutex);
 if(rests)__atomic_fetch_add(&xz_mods_sync_poll_v1[3],1u,__ATOMIC_RELAXED);
 return rests;
}
static void native_sync_refresh_locked(void) {
 native_quantize_refresh(0);
 pthread_mutex_lock(&native_sync_mutex);
 int requalify=native_sync_requalify;native_sync_requalify=0;
 pthread_mutex_unlock(&native_sync_mutex);
 if(requalify)for(int d=0;d<2;d++)native_sync_source[d].valid=0;
 /* Keep a qualified tempo ready for the first press and software-master handoff. */
 SYO_INC(OWNER_DEMAND);
 uint64_t clock=mono_checked_us();
 if(!clock){SYO_INC(OWNER_NO_CLOCK);native_sync_unavailable_clock();return;}
 uint32_t now=(uint32_t)(clock/1000u);
 /* A contention-observed boundary needs owner qualification on the first free tick. */
 if(!requalify&&__atomic_load_n(&native_sync_requested,__ATOMIC_ACQUIRE)&&
    (uint32_t)(now-__atomic_load_n(&native_sync_polled,__ATOMIC_ACQUIRE))<XZ_SHRT_REFRESH_MS){SYO_INC(OWNER_THROTTLE);return;}
 SYO_INC(OWNER_POLL);
 __atomic_store_n(&native_sync_requested,1,__ATOMIC_RELEASE);
 __atomic_store_n(&native_sync_polled,now,__ATOMIC_RELEASE);
 struct loaded before[2]={read_loaded(0),read_loaded(1)};
 uint64_t generation[XZ_SHMEDIA_SLOTS];
 for(int s=0;s<XZ_SHMEDIA_SLOTS;s++)generation[s]=xz_extra_source_generation(s+1);
 uint32_t seen[2]={native_sync_source[0].observation,native_sync_source[1].observation};
 for(int d=0;d<2;d++)native_sync_observe_locked(d,&before[d]);
 if(!requalify&&native_sync_rests_locked(now,before,generation,seen))return;
 struct xz_sync_native_snapshot next;
 if(native_sync_sample(now,&next)){
  int d=next.native_deck;struct loaded after=read_loaded(d);
  int slot=deck_slot(d,&after);
  int coherent=settled(&before[d])&&settled(&after)&&before[d].state==after.state&&
   before[d].id==after.id&&before[d].device_kind==after.device_kind;
  if(slot>=0)coherent=coherent&&generation[slot]&&generation[slot]==xz_extra_source_generation(slot+1)&&
   generation[slot]==usb[slot].generation&&usb[slot].media.generation==usb[slot].generation;
  int same=native_sync_source[d].load.id==after.id&&native_sync_source[d].load.device_kind==after.device_kind&&
   native_sync_source[d].track==next.track_identity&&
   (slot<0||(native_sync_source[d].media.generation==usb[slot].generation&&xz_shmedia_same_mount(&native_sync_source[d].media,&usb[slot].media)));
  pthread_mutex_lock(&native_sync_mutex);
  int boundary=native_sync_boundary(&next,before,&after,generation);
  pthread_mutex_unlock(&native_sync_mutex);
  if(boundary)for(int deck=0;deck<2;deck++)native_sync_source[deck].valid=0;
  native_sync_observe_locked(d,&after);
  if(coherent)native_sync_track_locked(d,next.track_identity);
  if(!same&&before[d].known&&after.known)native_sync_source[d].valid=0;
  if(native_sync_source[d].pending&&coherent&&native_sync_source[d].boundary.track&&
     native_sync_source[d].boundary.track!=next.track_identity)native_sync_source[d].pending=0;
  /* A reused media generation with different identity is never a new qualified source. */
  if(slot>=0&&native_sync_source[d].media.generation==usb[slot].generation&&
     native_sync_source[d].media.generation&&!xz_shmedia_same_mount(&native_sync_source[d].media,&usb[slot].media))coherent=0;
  if(!coherent||native_sync_source[d].observation==UINT32_MAX||((!same||!native_sync_source[d].valid)&&native_sync_revision==UINT32_MAX)){
   SYO_INC(NATIVE_UNQUALIFIED);
   if(coherent||boundary)native_sync_source[d].valid=0;
   next.available=0;next.phase_available=0;next.reason=XZ_SYNC_NATIVE_SOURCE_CHANGED;
  }else if(native_sync_source[d].admitted||native_sync_source[d].pending){
   SYO_INC(NATIVE_LOAD_FENCE);
   next.available=0;next.phase_available=0;next.reason=XZ_SYNC_NATIVE_SOURCE_CHANGED;
  }else{
   if(!same||!native_sync_source[d].valid){
    native_sync_source[d].revision=++native_sync_revision;
    native_sync_source[d].load=after;native_sync_source[d].track=next.track_identity;
    memset(&native_sync_source[d].media,0,sizeof native_sync_source[d].media);
    if(slot>=0)native_sync_source[d].media=usb[slot].media;
   }
   SYO_INC(NATIVE_QUALIFIED);
   native_sync_source[d].valid=1;next.source_revision=native_sync_source[d].revision;
  }
 }else{
  pthread_mutex_lock(&native_sync_mutex);
  int boundary=native_sync_boundary(&next,before,NULL,generation);
  pthread_mutex_unlock(&native_sync_mutex);
  if(boundary)for(int d=0;d<2;d++)native_sync_source[d].valid=0;
 }
 /* A candidate is not a tempo grant and cannot cross an admitted/pending load. */
 for(int d=0;d<2;d++)if(next.playing_native_mask&(1u<<d)){
  struct loaded after=read_loaded(d);
  int slot=deck_slot(d,&after);
  if(!settled(&before[d])||!settled(&after)||before[d].state!=after.state||
     !native_sync_same_load(&before[d],&after)||native_sync_source[d].admitted||native_sync_source[d].pending||
     (slot>=0&&(!generation[slot]||generation[slot]!=xz_extra_source_generation(slot+1)||
      generation[slot]!=usb[slot].generation||usb[slot].media.generation!=usb[slot].generation)))next.playing_native_mask&=~(1u<<d);
 }
 pthread_mutex_lock(&native_sync_mutex);
 if(!next.available&&native_sync_fast.valid&&native_sync_cache.available&&
    native_sync_source[native_sync_fast.native_deck].valid&&
    !native_sync_source[native_sync_fast.native_deck].pending&&!native_sync_source[native_sync_fast.native_deck].admitted&&
    !native_sync_boundary(&next,before,NULL,generation)){
  /* Preserve the original capture time. Only phase proof expires on an uncertain read. */
  native_sync_cache.phase_available=0;native_sync_cache.playing_native_mask=0;
 }else native_sync_cache=next;
 if(native_sync_fast.source_revision&&!native_sync_source[native_sync_fast.native_deck].valid)native_sync_fast.valid=0;
 if(next.available&&next.source_revision&&(unsigned)next.native_deck<2){
  int d=next.native_deck;int slot=deck_slot(d,&native_sync_source[d].load);
  native_sync_fast.valid=native_sync_source[d].valid;
  native_sync_fast.native_deck=d;native_sync_fast.source=slot>=0?slot+1:-1;native_sync_fast.load=native_sync_source[d].load;
  native_sync_fast.track=next.track_identity;native_sync_fast.source_revision=next.source_revision;
  native_sync_fast.media_generation=slot>=0?native_sync_source[d].media.generation:0;
 }
 pthread_mutex_unlock(&native_sync_mutex);
 SYO_NATIVE(&next,clock,(unsigned)next.native_deck<2?native_sync_source[next.native_deck].admitted:0,
  (unsigned)next.native_deck<2?native_sync_source[next.native_deck].pending:0,
  (unsigned)next.native_deck<2?native_sync_source[next.native_deck].valid:0);
}

/* A screen frame may hold the model mutex long enough to starve beat SYNC. The
 * owner tick can refresh only the last fully qualified source without that
 * mutex. It cannot create a source revision, accept a changed load, or cross a
 * LOAD fence; all of those still require native_sync_refresh_locked(). */
static void native_sync_refresh_contended(void) {
 native_quantize_refresh(0);
 /* Contention may refresh an existing qualification, never create one. */
 SYO_INC(OWNER_DEMAND);
 if(!__atomic_load_n(&native_sync_requested,__ATOMIC_ACQUIRE))return;
 uint64_t clock=mono_checked_us();if(!clock){SYO_INC(OWNER_NO_CLOCK);native_sync_unavailable_clock();return;}
 uint32_t now=(uint32_t)(clock/1000u);
 if((uint32_t)(now-__atomic_load_n(&native_sync_polled,__ATOMIC_ACQUIRE))<XZ_SHRT_REFRESH_MS){SYO_INC(OWNER_THROTTLE);return;}
 SYO_INC(OWNER_POLL);
 __atomic_store_n(&native_sync_polled,now,__ATOMIC_RELEASE);
 struct loaded before[2]={read_loaded(0),read_loaded(1)};
 uint64_t generation[XZ_SHMEDIA_SLOTS];
 for(int s=0;s<XZ_SHMEDIA_SLOTS;s++)generation[s]=xz_extra_source_generation(s+1);
 struct xz_sync_native_snapshot next={0};int read=native_sync_sample(now,&next);
 struct loaded after={0};if(read&&(unsigned)next.native_deck<2)after=read_loaded(next.native_deck);
 if(!read)next.playing_native_mask=0;
 pthread_mutex_lock(&native_sync_mutex);
 int d=next.native_deck,slot=deck_slot(d,&after);
 int boundary=native_sync_boundary(&next,before,read?&after:NULL,generation);
 int same=!boundary&&read&&native_sync_fast.source_revision&&(unsigned)d<2&&d==native_sync_fast.native_deck&&
  next.track_identity==native_sync_fast.track&&settled(&before[d])&&settled(&after)&&
  before[d].state==after.state&&native_sync_same_load(&before[d],&after)&&
  native_sync_same_load(&after,&native_sync_fast.load)&&
  (slot<0||(generation[slot]&&generation[slot]==native_sync_fast.media_generation&&
   generation[slot]==xz_extra_source_generation(slot+1)));
 if(same&&native_sync_fast.valid){
  next.source_revision=native_sync_fast.source_revision;native_sync_cache=next;
 }else{
  next.available=0;next.phase_available=0;
  if(read)next.reason=XZ_SYNC_NATIVE_SOURCE_CHANGED;
  if(!boundary&&native_sync_fast.valid&&native_sync_cache.available){
   native_sync_cache.phase_available=0;native_sync_cache.playing_native_mask=0;
  }else native_sync_cache=next;
  /* An observed boundary persists even if admission already suppressed fast
   * publication. An uncertain read alone cannot manufacture a new revision. */
  if(boundary&&native_sync_fast.source_revision){native_sync_requalify=1;native_sync_fast.valid=0;}
 }
 pthread_mutex_unlock(&native_sync_mutex);
 SYO_NATIVE(&next,clock,0,0,same);
}

/* ---- model refresh (model thread) ---- */
static void refresh_locked(uint32_t now, const struct xz_shell_runtime_frame_input *in) {
 xp_invalidate_locked();
 uint64_t began=now_us();
 /* ON AIR (manual p.70) as stock shows it: read the mixer's 4-channel word once per refresh for all decks. */
 on_air_valid=read_on_air_word(&on_air_word);
 int loads_settled=has(G_LOAD);
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  loaded[d]=read_loaded(d);
  /* The stock player is still loading this deck's track: background copies keep off the USB (ram/budget.h). */
  if(has(G_LOAD)&&loaded[d].known&&(loaded[d].state==7||loaded[d].state==9)&&xz_ram_track_loading_seen)xz_ram_track_loading_seen();
  loads_settled&=loaded[d].known&&loaded[d].state!=7&&loaded[d].state!=9;
  if(d==XZ_SHELL_NATIVE_DECKS-1&&loads_settled&&xz_ram_native_loads_settled)xz_ram_native_loads_settled();
  struct xz_shell_deck input;memset(&input,0,sizeof input);
  if(in->key[d].valid){
   input.key=in->key[d].text;input.key_matches_master=in->key[d].matches_master;input.key_shift=in->key[d].shift;
   input.key_original=in->key[d].original;input.key_cents=in->key[d].cents;input.key_synced=in->key[d].synced;
   input.known|=K(KEY)|K(KEY_SHIFT)|K(KEY_ORIGINAL)|K(KEY_SYNC);
  }
  struct xz_arcade_track_clock clock={0};
  memset(&engine[d],0,sizeof engine[d]);
  int clock_ok=has(G_CLOCK)&&xz_native_position_clock_read_timed(plain_read,NULL,(unsigned)d,&clock,native_observation_us,NULL);
  if(!(clock.observed&XZ_ARCADE_CLOCK_BOUNDARY)){
   engine[d].manual=(clock_ok&&clock.manual)||
    ((clock.observed&XZ_ARCADE_CLOCK_TRANSPORT)&&(clock.jog_touching||clock.requested_playing!=clock.effective_playing))||
    ((clock.observed&XZ_ARCADE_CLOCK_RAMP)&&clock.ramp_active);
   input.platter_held=(clock.observed&XZ_ARCADE_CLOCK_PLATTER)&&clock.platter_held;
   /* Stock's own word that the deck runs, with no hand on it (xz_shrt_reverse_plays). */
   engine[d].transport=(clock.observed&XZ_ARCADE_CLOCK_TRANSPORT)&&(clock.observed&XZ_ARCADE_CLOCK_PLATTER)&&
    clock.requested_playing&&clock.effective_playing&&!clock.jog_touching&&!clock.platter_held;
  }else xp_reset_position((unsigned)d);
  if(clock_ok){
   engine[d].ok=1;engine[d].position_frames=clock.position_frames;engine[d].position_ms=clock.position_ms;engine[d].speed=clock.speed;
   /* Bracket the selected source-buffer read. Map its monotonic age locally
      into the wall-clock model ABI; later validation work is not source time. */
   uint64_t observed=clock.position_observed_begin_us,ended=clock.position_observed_end_us;
   uint64_t paired_mono=mono_checked_us(),paired_wall=now_us();
   if(observed&&ended>=observed&&paired_mono>=ended){
    engine[d].observation_span_us=ended-observed;observed+=(ended-observed)/2;
    uint64_t age=paired_mono-observed;
    if(paired_wall>=age){engine[d].at_ms=(uint32_t)((paired_wall-age)/1000u);engine[d].observed_mono_us=observed;engine[d].observed_mono_ms=(uint32_t)(observed/1000u);}
   }
   input.playing=!!clock.playing;
   int beat=(int)floorf(clock.bar_phase)+1;
   input.bar_phase=beat<1?1:beat>4?4:beat;
   input.known|=K(PLAYING);if(clock.phase_valid)input.known|=K(BAR_PHASE);
   sec.clock_reads++;
  }
  if(memory_count_cache[d]>=0){memcpy(input.memory_cue,memory_cache[d],sizeof input.memory_cue);input.memory_count=memory_count_cache[d];input.known|=K(MEMORY_CUES);}
  if(phrase_count_cache[d]){input.phrases=phrase_cache[d];input.phrase_count=phrase_count_cache[d];}
  /* The loaded track's artist and artwork from the export of the stick it came from (the stat frame has none). */
  {int slot=deck_library_slot(d,&loaded[d]);uint32_t raw_id=loaded[d].id;
   if(slot>=0){
    const struct xz_shlib *lib=usb[slot].lib;
    const struct xz_shlib_track *t=xz_shlib_track(lib,raw_id);
    const char *artist=t?xz_shlib_text(lib,t->artist):NULL;
    if(artist&&artist[0]){input.artist=artist;input.known|=K(ARTIST);}
    if(t&&t->artwork_path&&usb[slot].root[0]){
     int side=0;
     const uint16_t *px=lookup_art_buf(slot,usb[slot].generation,raw_id,usb[slot].root,
      xz_shlib_text(lib,t->artwork_path),XZ_SHART_KIND_COVER,&deck_art_key[d],deck_art[d],
      XZ_SHART_COVER_SIDE*XZ_SHART_COVER_SIDE,&side);
     if(px&&side>0){input.artwork=px;input.artwork_side=side;input.known|=K(ARTWORK);}
    }
   }}
  /* ON AIR (manual p.70) as stock shows it: its display setting and the mixer's on-air state for the channel. */
  if(on_air_valid){
   int on=xz_shrt_on_air(on_air_word,d,__atomic_load_n(&util_on_air_display,__ATOMIC_RELAXED));
   if(on>=0){input.on_air=on;input.known|=K(ON_AIR);}
  }
  /* Green (already played) after a minute of play, as stock registers its history: not on load. */
  {int slot=settled(&loaded[d])?deck_slot(d,&loaded[d]):-1,stick=slot>=0;
   int playing=(input.known&K(PLAYING))&&input.playing;
   if(xz_shrt_history_step(&played_history[d],playing,stick?slot+1:0,stick?loaded[d].id:0,now)){
    played_add(slot,loaded[d].id);slots_dirty=1;dirty_flag=1;
    if(debug){char line[96];snprintf(line,sizeof line,"SHELL_PLAYED: deck %d track %u after %u ms of play",d+1,(unsigned)loaded[d].id,XZ_SHRT_HISTORY_MS);xz_log(line);}
   }}
  unsigned kind=loaded[d].known?loaded[d].device_kind:0;
  if(kind==2||kind==3)input.known|=K(SOURCE);
  /* The stick's MY SETTINGS colours. The background colour waits for proof of where stock reads it. */
  {int lslot=settled(&loaded[d])?deck_slot(d,&loaded[d]):-1;
   if(lslot>=0&&xz_shms_any(&mys[lslot])){
    input.look.has_background=0;input.look.background_rgb=0;input.look.wave_color=xz_shms_wave_color(&mys[lslot]);
    input.known|=K(SOURCE_LOOK);
   }}
  xz_shell_model_set_input(storage,d,&input,kind);
 }
 apply_waves_locked();
 unsigned changed=xz_shell_model_refresh(&model,storage,model_read,now);
 extra_refresh_locked(now);extra_source_look_locked();ram_only_locked();live_note_locked();
 for(int d=0;d<XZ_SHELL_DECKS;d++)if((model.deck[d].known&K(LOADED))&&model.deck[d].loaded)startup_track_seen=1;
 model.startup_idle=!startup_track_seen;
 matching_follow();
 if(debug){
  /* BEAT FX channel selector and the rest of the record, raw, on change: the channel label mapping is not
     proven statically (E:/Claude/xz-fx-research-20261018/contracts.md); a selector sweep proves it. */
  static unsigned char last_fx[12];static int last_fx_ok;unsigned char fx[12];
  if(xz_shell_model_fx_raw(storage,fx)&&(!last_fx_ok||memcmp(fx,last_fx,12))){
   char line[120];int at=snprintf(line,sizeof line,"SHELL_FX_RAW: channel_raw=%u record=",fx[1]);
   for(int k=0;k<12&&at>0&&at<(int)sizeof line-3;k++)at+=snprintf(line+at,sizeof line-(size_t)at,"%02x",fx[k]);
   xz_log(line);memcpy(last_fx,fx,12);last_fx_ok=1;
  }
 }
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  /* A failed read is not an unload. Keep the cache through the model's bounded
     hold, but a USB replacement still invalidates it immediately. */
  if(!loaded[d].known&&!(changed>>d&1u)){
   struct loaded held={.id=wave_job[d].request.track_id,.device_kind=wave_job[d].request.device_kind};
   int previous_slot=deck_slot(d,&held);
   if(previous_slot<0||wave_job[d].request.media.generation==usb[previous_slot].generation)continue;
  }
  uint32_t id=loaded[d].known?loaded[d].id:0;uint8_t kind=loaded[d].known?loaded[d].device_kind:0;
  int slot=deck_slot(d,&loaded[d]);uint32_t generation=slot>=0?usb[slot].generation:0;
  if(!(changed>>d&1u)&&wave_job[d].request.track_id==id&&wave_job[d].request.device_kind==kind&&wave_job[d].request.media.generation==generation)continue;
  memory_count_cache[d]=-1;phrase_count_cache[d]=0;
  /* A changed source incarnation invalidates waves even if title, duration and
   * track number happen to match the removed USB. No file lookup on this thread. */
  memset(&wave_job[d].request,0,sizeof wave_job[d].request);wave_job[d].request.track_id=id;wave_job[d].request.device_kind=kind;
  if(slot>=0)wave_job[d].request.media=usb[slot].media;
  xz_shell_model_set_wave(storage,d,NULL,0,0,NULL,0,0);xz_shell_model_set_stems(storage,d,NULL,0,0);
  xz_shell_model_set_hot_names(storage,d,NULL);
  model.deck[d].known&=~(K(WAVE)|K(OVERVIEW)|K(STEM_WAVE)|K(GRID)|K(MEMORY_CUES));
  memset(&model.deck[d].wave,0,sizeof model.deck[d].wave);memset(&model.deck[d].overview,0,sizeof model.deck[d].overview);memset(&model.deck[d].stems,0,sizeof model.deck[d].stems);
  model.deck[d].grid=NULL;model.deck[d].grid_count=0;
  model.deck[d].phrases=NULL;model.deck[d].phrase_count=0;
  model.deck[d].memory_count=0;memset(model.deck[d].memory_cue,0,sizeof model.deck[d].memory_cue);
  wave_job[d].wanted++;wave_job[d].retry_at=0;wave_job[d].requested_us=mono_us();grid_set_locked(d,NULL,0);xz_wake_set(&wake);
  xp_reset_position((unsigned)d);memset(&motion[d],0,sizeof motion[d]);
 }
 /* Playhead. The position comes from the audio engine (native clock: the player's sample position and its
    real speed with pitch and sync), read this refresh. The UI stat frame's elapsed time is the fallback
    when the engine read fails, or disagrees by more than ENGINE_AGREE_MS (a reading this module does not
    understand, e.g. a sample rate other than the 44.1 kHz the clock assumes). PLAYING comes from the
    native clock; without it, a stat-frame elapsed time that keeps changing is the proof of motion. The
    published elapsed time is the smoothed line the renderer extrapolates per frame (elapsed_at_ms). */
 unsigned moving=0,following=0,input_follow=native_input_mask();
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  struct xz_shell_deck *k=&model.deck[d];
  if(!(k->known&K(ELAPSED))||!(k->known&K(LOADED))||!k->loaded){xp_reset_position((unsigned)d);memset(&motion[d],0,sizeof motion[d]);pitch_rate[d]=k->pitch_rate_ppm=0;continue;}
  int moved=xz_shrt_motion_step(&motion[d],k->elapsed_ms,k->elapsed_at_ms);
  if(!(k->known&K(PLAYING))){k->playing=moved;k->known|=K(PLAYING);}
  if(xz_shrt_reverse_plays(k,(int)engine[d].transport))k->playing=1;
  int32_t ui_ms=k->elapsed_ms;uint32_t ui_at=k->elapsed_at_ms;
  int32_t source_ms=ui_ms;uint32_t source_at=ui_at;
  /* The frame's tempo is the slider's: with SYNC on the deck can play far from it (a 123 BPM track under a 174 BPM
     master: +8.35 % shown, +41.5 % played), and the lane then had another scale than the others. The player's own
     number is kept over a missed reading, so the scale does not jump; it goes with the track. */
  int32_t rate=pitch_rate[d]>0?pitch_rate[d]:xz_shrt_rate_from_tempo(k->known&K(TEMPO)?k->tempo_x100:0),engine_rate=0;int from_engine=0;int32_t diff=0;
  if(engine[d].ok&&engine[d].observed_mono_us&&engine[d].position_ms<=(uint32_t)INT32_MAX&&isfinite(engine[d].speed)&&engine[d].speed>=0.f&&(double)engine[d].speed*1e6+.5<=INT32_MAX){
   engine_rate=(int32_t)((double)engine[d].speed*1e6+.5);
   pitch_rate[d]=engine_rate;if(engine_rate>0)rate=engine_rate;
   /* The stat frame may be an older (held) reading: compare at the same instant. */
   int64_t ui_now=(int64_t)ui_ms+(k->playing?(int64_t)(int32_t)(engine[d].at_ms-ui_at)*rate/1000000:0);
   diff=(int32_t)((int64_t)engine[d].position_ms-ui_now);
   if(diff<ENGINE_AGREE_MS&&diff> -ENGINE_AGREE_MS){source_ms=(int32_t)engine[d].position_ms;source_at=engine[d].at_ms?engine[d].at_ms:1;rate=engine_rate;from_engine=1;}
  }
  k->pitch_rate_ppm=pitch_rate[d];
  if(from_engine){
   xz_shrt_jog_carry(&jog_view[d],&position[d],engine[d].observed_mono_us);
   /* The player says when the platter stops the deck and when it lets go: the speed of that instant is known (none,
      or the pitch speed with no ramp), two readings before it could be measured. */
   double edge=k->playing?rate/1000000.:0;
   int known=jog_view[d].count&&jog_view[d].playing!=!!k->playing&&!(k->playing&&engine[d].manual);
   xz_shrt_jog_sample(&jog_view[d],(int64_t)engine[d].position_frames*1000000/44100,engine[d].observed_mono_us,known?&edge:NULL);
   jog_view[d].playing=!!k->playing;
  }else jog_view[d].count=0;
  /* A jog hold, scratch or brake moves the engine position at a speed other than the pitch speed: the
     playhead then follows each engine reading at the speed the readings show (jog_view, drawn below), the model
     refreshes every frame, and this lasts until the deck runs at its pitch speed again (in a loop, whose jumps are no
     speed, only as long as the hand does). */
  if((input_follow>>d&1u)||engine[d].manual||(from_engine&&k->playing&&!((k->known&K(LOOP))&&k->loop.active)&&xz_shrt_jog_irregular(&jog_view[d],rate))){native_observed_position(d,k,source_ms,source_at,ui_ms);following|=1u<<d;}
  else if(!k->playing&&!from_engine&&position[d].valid&&ui_ms==position[d].read_ms){
   int64_t ms=(position[d].base_us+(position[d].base_us<0?-500:500))/1000;
   k->elapsed_ms=ms<INT32_MIN?INT32_MIN:ms>INT32_MAX?INT32_MAX:(int32_t)ms;k->elapsed_at_ms=(input_follow>>d&1u)?0:(position[d].base_at?position[d].base_at:1);
   if(input_follow>>d&1u)following|=1u<<d;
  }else{
   int follows;
   if(from_engine){
    follows=xz_shrt_native_position_step_us(&position[d],k->playing,(int64_t)engine[d].position_frames*1000000/44100,engine[d].observed_mono_ms,rate,&k->elapsed_ms,&k->elapsed_at_ms);
    position[d].read_ms=ui_ms;
    k->known|=K(PLAYBACK_RATE);k->playback_rate_ppm=rate;
    k->elapsed_fraction_ms=position[d].base_us/1000.-k->elapsed_ms;
    if(k->playing&&k->elapsed_at_ms){
     /* Rebase the display estimate, not the producer observation. Its remaining
        forecast budget is still limited by the last observed source progress. */
     double projected=position[d].base_us/1000.+(double)(uint32_t)(engine[d].observed_mono_ms-position[d].base_at)*rate/1000000.;
     if(projected<INT32_MIN)projected=INT32_MIN;
     if(projected>INT32_MAX)projected=INT32_MAX;
     k->elapsed_ms=(int32_t)projected;k->elapsed_fraction_ms=projected-k->elapsed_ms;k->elapsed_at_ms=source_at;
     uint32_t age=engine[d].observed_mono_ms-position[d].native_progress_at;
     uint32_t remaining=age<XZ_SHRT_NATIVE_PROGRESS_MS?XZ_SHRT_NATIVE_PROGRESS_MS-age:0;
     k->playback_projection_age_ms=remaining>=XZ_SHELL_TIMELINE_EXTRAPOLATE_MS?0:XZ_SHELL_TIMELINE_EXTRAPOLATE_MS-remaining;
    }
   }else if(position[d].native_seen&&k->playing&&rate>0&&ui_ms>=0){
    /* A failed new read is not a new source anchor. The native display clock
       retains only the existing bounded forecast, then holds until fresh data. */
    follows=position[d].following;k->known|=K(PLAYBACK_RATE);k->playback_rate_ppm=position[d].native_rate;
    k->elapsed_ms=(int32_t)(position[d].base_us/1000);k->elapsed_fraction_ms=position[d].base_us/1000.-k->elapsed_ms;
    k->elapsed_at_ms=0;
   }else{
    position[d].native_seen=0;position[d].native_count=0;
    follows=xz_shrt_position_step(&position[d],k->playing,source_ms,source_at,rate,0,&k->elapsed_ms,&k->elapsed_at_ms);
   }
   if(follows)following|=1u<<d;
  }
  if(settled(&loaded[d])&&xz_audio_hint_position){
   int32_t hint_frame=engine[d].ok&&engine[d].position_frames<=(uint32_t)INT32_MAX?
    (int32_t)engine[d].position_frames:
    (k->elapsed_ms>=0?(int32_t)((int64_t)k->elapsed_ms*44100/1000):-1);
   if(hint_frame>=0)xz_audio_hint_position(d,hint_frame);
  }
  if(xz_audio_hint_paused&&(k->known&K(PLAYING)))xz_audio_hint_paused(d,!k->playing);
  if(k->playing)moving|=1u<<d;
  if(debug&&k->playing&&now-sync_logged[d]>=1000u){
   sync_logged[d]=now;char line[220];
   snprintf(line,sizeof line,"SHELL_SYNC: deck=%d source=%s engine_ms=%d ui_ms=%d diff_ms=%d published_ms=%d rate_ppm=%d engine_rate_ppm=%d tempo_x100=%d "
    "observed_ppm=%d following=%d",
    d+1,from_engine?"engine":"stat_frame",engine[d].ok?(int)engine[d].position_ms:-1,(int)ui_ms,engine[d].ok?(int)diff:0,(int)k->elapsed_ms,
    (int)rate,(int)engine_rate,k->known&K(TEMPO)?(int)k->tempo_x100:0,(int)position[d].observed_ppm,(int)((following>>d)&1u));
   xz_log(line);
  }
 }
 moving=xz_shrt_moving_decks(&model);
 sec.moving|=moving;follow_bits=following;sec.following|=following;
 /* A live player window never takes MODERN's screen or controls: the play screen says it in the player's own
    words, once each time it appears or changes, and the window waits behind the shell (stock_dialog.h). The
    loopback cable's E-8307 hub warning is no window here and is never said. */
 uint32_t raw_caution=xz_stock_dialog_active&&xz_stock_dialog_active()?1u:0u,caution=0;
 cable_stock_window=raw_caution!=0;
 {static char said[XZ_STOCK_WINDOW_TEXT];char text[XZ_STOCK_WINDOW_TEXT];
  size_t n=raw_caution&&xz_stock_window_text?xz_stock_window_text(text):0;
  if(!n)said[0]=0;
  else if(strcmp(text,said)){memcpy(said,text,sizeof said);notice_locked(now,text);}}
 if(caution!=raw_caution)xz_mods_shell_proof_v1.caution_filtered++;
 xz_shrt_handoff_caution(&handoff,caution);
 xz_mods_shell_proof_v1.caution=caution;
 if(handoff.handed){
  uint32_t since=handoff.since;int left=handoff.left_play;
  if(xz_shrt_handoff_step(&handoff,now,stock_play())){
   dirty_flag=1;
   if(debug){char line[120];snprintf(line,sizeof line,"SHELL_HANDOFF: resume after_ms=%u stock_left_play=%d",now-since,left);xz_log(line);}
  }
 }
 if(caution!=last_caution_logged){
  if(debug){char line[120];snprintf(line,sizeof line,"SHELL_CAUTION: read=0x%x yields=0x%x acknowledged=0x%x",raw_caution,caution,caution_state.ack);xz_log(line);}
  last_caution_logged=caution;
 }
 uint32_t period=xz_shrt_frame_period_ms(xz_shell_screen(&shell),(moving|input_follow)!=0);
 /* The decks 3 and 4 card and the MODS 4 DECKS picture move while both native decks may stand still. */
 uint32_t motion=xz_shell_motion_ms(&shell,&model);if(motion&&motion<period)period=motion;
 if(period<__atomic_load_n(&period_ms,__ATOMIC_RELAXED))dirty_flag=1; /* playback started: draw now */
 __atomic_store_n(&period_ms,period,__ATOMIC_RELAXED);
 refreshed=1;
 if(changed)slots_dirty=1;
 fill_slots_impl_locked(0);
 last_refresh_ms=now;
 uint32_t took=(uint32_t)(now_us()-began);
 sec.refresh_us+=took;sec.refreshes++;if(took>sec.refresh_max)sec.refresh_max=took;
}

/* ---- entry points ---- */
void xz_shell_runtime_dj_logo(int usb,uint64_t revision,const uint16_t *pixels){
 if(usb<0||usb>1||pthread_mutex_trylock(&mutex))return;
 if(source_logo_revision[usb]!=revision){
  if(pixels)memcpy(source_logo[usb],pixels,sizeof source_logo[usb]);
  source_logo_ready[usb]=pixels!=NULL;source_logo_revision[usb]=revision;
  if(refreshed)fill_slots_locked();dirty_flag=1;
 }
 pthread_mutex_unlock(&mutex);
}
int xz_shell_runtime_owns(void) { return __atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE); }
int xz_shell_runtime_key_hit(int x,int y,uint32_t *projection) {
 *projection=0;
 if(!__atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE))return -1;
 pthread_mutex_lock(&mutex);xp_apply_locked();
 if(!xp_touch_allowed_locked()){pthread_mutex_unlock(&mutex);return -2;}
 int found=owns_flag?xz_shell_play_key_deck(&shell,&model,x,y):-1;
 if(found>=0)*projection=xz_shell_play_key_frame(&shell,&model);
 pthread_mutex_unlock(&mutex);return found;
}
uint32_t xz_shell_runtime_key_frame(void){
 if(!__atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE))return 0;
 pthread_mutex_lock(&mutex);xp_apply_locked();uint32_t frame=owns_flag&&xp_touch_allowed_locked()?xz_shell_play_key_frame(&shell,&model):0;
 pthread_mutex_unlock(&mutex);return frame;
}
int xz_shell_runtime_will_refresh(void) {
 return __atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE)&&(native_input_mask()||now_ms()-__atomic_load_n(&last_refresh_ms,__ATOMIC_RELAXED)>=XZ_SHRT_REFRESH_MS-XZ_SHRT_PRESENT_LEAD_MS);
}
int xz_shell_runtime_idle(void) {
 if(!__atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE)||__atomic_load_n(&dirty_flag,__ATOMIC_ACQUIRE))return 0;
 if(__atomic_load_n(&native_input_revision,__ATOMIC_ACQUIRE)!=__atomic_load_n(&shown_native_input,__ATOMIC_ACQUIRE))return 0;
 if(xz_extra_decks_revision()!=__atomic_load_n(&shown_extra_revision,__ATOMIC_ACQUIRE)||
    xz_extra_decks_control_revision()!=__atomic_load_n(&shown_extra_control,__ATOMIC_ACQUIRE))return 0;
 if(art_ctx&&xz_shart_revision&&xz_shart_revision(art_ctx)!=__atomic_load_n(&shown_art_revision,__ATOMIC_ACQUIRE))return 0;
 return now_ms()-__atomic_load_n(&last_drawn_ms,__ATOMIC_ACQUIRE)<__atomic_load_n(&period_ms,__ATOMIC_RELAXED);
}
static int menu_render_frame_locked(uint16_t *pixels,size_t stride) {
 /* An explicit layered MODS style applies to all logical decks. USB colours
    still own stock-style choices and deck backgrounds. */
 shell.display.wave_color_override=last_input.look_known&&last_input.wave_mode==1&&(!wave_color_explicit||shell.display.wave_color==XZ_SHELL_WAVE_3BAND)?XZ_SHELL_WAVE_3BAND:
  last_input.look_known&&last_input.wave_mode==2?XZ_SHELL_WAVE_STEMS:XZ_SHELL_WAVE_BLUE;
 look_publish_locked();
 xz_l10n_frame(last_input.controller_locale);
 return xz_shell_render_frame(&shell,&model,pixels,stride)?1:-1;
}
/* A position already at the frame's instant: the renderer adds nothing. */
static void draw_at(struct xz_shell_deck *k,double ms){k->elapsed_ms=(int32_t)ms;k->elapsed_fraction_ms=ms-k->elapsed_ms;k->elapsed_at_ms=0;}
/* DECK 3/4 under the platter. Each touch and release starts a new generation whose speed is not known until its first
   block is heard: the ordinary projection fell back to the anchor at once, waited there, and jumped ahead when the
   speed came. The follower takes over at the touch and gives the lane back once it is
   where the ordinary projection (*at, when projected) puts it. 0: draw the projection. */
static int extra_jog_position(struct xz_shrt_jog *j,const struct xz_extra_deck *s,uint64_t target_us,int projected,double *at){
 const struct xz_extra_timeline *t=&s->timeline;
 int held=s->platter_contact||s->held_playing||(!s->playing&&!s->cue_play&&t->moving);
 double us;uint64_t stamp;
 double rate=t->moving&&(t->flags&XZ_EXTRA_TIMELINE_RATE)?t->rate_ppm/1000000.:0; /* measured on whole blocks: exact */
 uint32_t stamp_ms=t->at_ms?t->at_ms:s->elapsed_at_ms;
 stamp=(uint64_t)((int64_t)(target_us/1000u)+(int32_t)(stamp_ms-(uint32_t)(target_us/1000u)))*1000u+500u;
 if(!xz_extra_project_display_us(s,stamp,&us))us=s->elapsed_ms;
 if(stamp_ms)xz_shrt_jog_sample(j,(int64_t)(us*1000.),stamp,&rate);
 if(!j->count)return 0;
 if(!held&&!j->active){
  j->shown=projected;j->shown_at=target_us;if(projected)j->shown_us=(int64_t)(*at*1000.);
  return 0;
 }
 if(held)j->held_at=target_us;
 double shown=xz_shrt_jog_step(j,target_us)/1000.;
 if(!held&&projected&&target_us-j->held_at>XZ_SHRT_JOG_HOLD_US&&fabs(shown-*at)<1.){j->active=0;j->shown_us=(int64_t)(*at*1000.);return 0;}
 *at=shown;return 1;
}
int xz_shell_runtime_frame(uint16_t *pixels, size_t stride, const struct xz_shell_runtime_frame_input *in) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)||!in||!pixels||stride<XZ_SHELL_WIDTH)return 0;
 uint64_t began_us=now_us();
 uint32_t now=(uint32_t)(began_us/1000u);
 /* Input threads, the owner tick and the worker hold the lock only briefly. Waiting up to FRAME_LOCK_US
    still leaves the frame time to render; giving up at once skipped a whole vsync. */
 if(pthread_mutex_trylock(&mutex)){
  struct timespec until;uint64_t at=began_us+FRAME_LOCK_US;until.tv_sec=(time_t)(at/1000000u);until.tv_nsec=(long)(at%1000000u)*1000L;
  if(pthread_mutex_timedlock(&mutex,&until)){
   __atomic_add_fetch(&sec.busy,1,__ATOMIC_RELAXED);
   /* No frame: the worst kind. The holder is read without the lock (debug text only). */
   uint32_t waited=(uint32_t)(now_us()-began_us);
   const char *held=__atomic_load_n(&lock_holder,__ATOMIC_RELAXED);
   if(waited>=__atomic_load_n(&worst_timeout_us,__ATOMIC_RELAXED)){
    __atomic_store_n(&worst_timeout_holder,held,__ATOMIC_RELAXED);
    __atomic_store_n(&worst_timeout_us,waited,__ATOMIC_RELEASE);
   }
   return __atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE)?-1:0;
  }
  sec.lock_waits++;
 }
 struct worst_frame wf={0,(uint32_t)(now_us()-began_us),0,0,__atomic_load_n(&lock_holder,__ATOMIC_RELAXED),NULL,0};
 __atomic_store_n(&lock_holder,"frame",__ATOMIC_RELAXED);xp_apply_locked();
 __typeof__(position[0].display) xp_before[2];struct xp_publication xp_before_pub;int xp_saved=0;uint32_t xp_input_revision=__atomic_load_n(&native_input_revision,__ATOMIC_ACQUIRE);
 int result=0;
 if(!xp_request.token&&__atomic_load_n(&xp_active,__ATOMIC_ACQUIRE))goto done;
 if(xp_request.token&&(!__atomic_load_n(&xp_active,__ATOMIC_ACQUIRE)||xp_request.epoch!=__atomic_load_n(&xp_epoch,__ATOMIC_ACQUIRE)||!xp_steady_locked()||native_input_mask()))goto done;
 sec.calls++;xz_mods_shell_proof_v1.render_calls++;
 if(in->cached)sec.ui_cached++;
 if(xz_native_skin_on_owner_thread()){sec.flips++;xz_mods_shell_proof_v1.stock_flips++;}
 last_call_ms=now;int key_overlay_changed=last_input.key_controls_open!=in->key_controls_open;
 int waveform_changed=last_input.look_known!=in->look_known||last_input.wave_mode!=in->wave_mode;
 int display_changed=apply_display_input(in);
 /* 4 DECKS: the stem buttons' place, or hidden (the STEMS button there; ui_runtime.c saves it in hidden_parts). */
 if(in->look_known){
  int four_hidden=(in->hidden_parts&XZ_HIDE_FOUR_STEMS)!=0;
  int four_lanes=(in->hidden_parts&XZ_FOUR_STEMS_LANES)!=0;
  display_changed|=model.four_stems_hidden!=four_hidden||model.four_stems_lanes!=four_lanes;
  model.four_stems_hidden=four_hidden;model.four_stems_lanes=four_lanes;
 }
 if(in->look_known)for(int i=0;i<3;i++){
  uint32_t color=xz_band_palette_color(in->band_colors[i],0);
  display_changed|=model.wave_band_rgb[i]!=color;model.wave_band_rgb[i]=color;
 }
 if(in->dj_known!=last_input.dj_known||in->dj_count!=last_input.dj_count||
    (in->dj_known&&in->dj_count>0&&in->dj_count<=XZ_SHELL_RUNTIME_DJ&&
     memcmp(in->dj,last_input.dj,(size_t)in->dj_count*sizeof(in->dj[0]))!=0))slots_dirty=1;
 last_input=*in;

 if(!enabled||!candidate(in->eligible,in->theme)){set_owns(0);goto done;}
 int extra_changed=xz_extra_decks_revision()!=shown_extra_revision||xz_extra_decks_control_revision()!=shown_extra_control;
 uint64_t art_rev=art_ctx&&xz_shart_revision?xz_shart_revision(art_ctx):0;
 int art_changed=art_rev!=__atomic_load_n(&shown_art_revision,__ATOMIC_ACQUIRE);
 uint32_t input_revision=__atomic_load_n(&native_input_revision,__ATOMIC_ACQUIRE);
 int input_changed=input_revision!=shown_native_input;
 int owned=owns_flag,due=dirty_flag||slots_dirty||extra_changed||art_changed||input_changed||in->key_controls_open||key_overlay_changed||waveform_changed||display_changed||now-last_drawn_ms>=period_ms;
 if(owned&&!due){sec.skipped++;result=-1;goto done;}
 /* While handed off to stock, poll at 10 Hz to see the way back. When returning from MODS or a game
    (not handed off), reclaim immediately on the first frame so no stock CLASSIC frame flashes through. */
 if(!owned&&refreshed&&xz_shrt_handoff_yields(&handoff)&&!dirty_flag&&now-last_refresh_ms<100u)goto done;
 /* The model refreshes at most every XZ_SHRT_REFRESH_MS (the native reads cost more than a frame can
    spare); frames in between redraw the same model with a newer clock, and the renderer advances the
    playhead from elapsed_at_ms. */
 if(!owned||!refreshed||input_changed||follow_bits||now-last_refresh_ms>=XZ_SHRT_REFRESH_MS){
  uint64_t r0=now_us();refresh_locked(now,in);wf.refresh_us=(uint32_t)(now_us()-r0);
 }else if(extra_changed||art_changed||display_changed||slots_dirty){
  if(extra_changed||art_changed){extra_refresh_locked(now);extra_source_look_locked();ram_only_locked();live_note_locked();}
  if(art_changed||display_changed){
   for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
    struct xz_shell_deck *k=&model.deck[d];
    k->artwork=NULL;k->artwork_side=0;k->known&=~K(ARTWORK);
    {int slot=deck_library_slot(d,&loaded[d]);uint32_t raw_id=loaded[d].id;
     if(slot>=0){
      const struct xz_shlib_track *trk=xz_shlib_track(usb[slot].lib,raw_id);
      if(trk&&trk->artwork_path&&usb[slot].root[0]){
       int side=0;
       const uint16_t *px=lookup_art_buf(slot,usb[slot].generation,raw_id,usb[slot].root,
        xz_shlib_text(usb[slot].lib,trk->artwork_path),XZ_SHART_KIND_COVER,&deck_art_key[d],deck_art[d],
        XZ_SHART_COVER_SIDE*XZ_SHART_COVER_SIDE,&side);
       if(px&&side>0){k->artwork=px;k->artwork_side=side;k->known|=K(ARTWORK);}
      }
     }}
   }
  }
  if(art_changed||display_changed||slots_dirty)fill_slots_impl_locked(art_changed||slots_dirty||xz_shell_screen(&shell)!=XZ_SHELL_PLAY);
  uint32_t period=xz_shrt_frame_period_ms(xz_shell_screen(&shell),xz_shrt_moving_decks(&model)!=0),motion=xz_shell_motion_ms(&shell,&model);
  __atomic_store_n(&period_ms,motion&&motion<period?motion:period,__ATOMIC_RELAXED);
 }
 __atomic_store_n(&shown_art_revision,art_rev,__ATOMIC_RELEASE);
 if(!owns_now(in->eligible,in->theme)){set_owns(0);goto done;}
 set_owns(1);
 model.browse_preview=!!in->browse_preview;
 model.stems_known=in->stems_known;model.stems_on=in->stems_on;
 /* Stem mute state and pad colours from the UI model (the deck's own refresh does not read them). */
 int stem_decks=model.deck_count==XZ_SHELL_DECKS?XZ_SHELL_DECKS:XZ_SHELL_NATIVE_DECKS;
 for(int d=XZ_SHELL_NATIVE_DECKS;d<XZ_SHELL_DECKS;d++)model.deck[d].known&=~(K(STEM_MUTE)|K(STEM_BYPASS)|K(STEM_GAIN));
 for(int d=0;d<stem_decks;d++)if(in->stem_muted_known[d]){
  model.deck[d].stem_count=in->stem_count[d]==4?4:3;
  model.deck[d].stem_muted=(uint8_t)(in->stem_muted[d]&(in->stem_count[d]==4?15u:7u));model.deck[d].stem_bypass=in->stem_bypass[d]!=0;
  model.deck[d].known|=K(STEM_MUTE)|K(STEM_BYPASS);
 }
 for(int d=0;d<XZ_SHELL_DECKS;d++){model.deck[d].stem_state=in->stem_state[d];model.deck[d].known|=K(STEM_STATE);}
 model.stem_rgb_known=in->stem_rgb_known;memcpy(model.stem_rgb,in->stem_rgb,sizeof model.stem_rgb);
 /* The colours the DJ picked (not THEME DEFAULT); the rest draw the shell's own defaults. */
 model.stem_rgb_custom=0;
 if(in->look_known){
  for(int i=0;i<3;i++)if(in->stem_colors[i]>0)model.stem_rgb_custom|=(uint8_t)(1u<<i|8u); /* bass keeps clear of a picked colour */
  if(waveform_changed){
   if(in->wave_mode==2)xz_shell_restore_setting(&shell,XZ_SHELL_SET_WAVE_COLOR,XZ_SHELL_WAVE_STEMS);
   else if(in->wave_mode==1&&!wave_color_explicit)xz_shell_restore_setting(&shell,XZ_SHELL_SET_WAVE_COLOR,XZ_SHELL_WAVE_3BAND);
   look_publish_locked();
  }
 }
 /* GATE CUE, SMART CUE and the pad page that switches stems, for the deck strips' status chips. */
 model.cue_modes_known=in->cue_modes_known;model.gate_cue=in->gate_cue;model.smart_cue=in->smart_cue;model.pad_stems_mode=in->pad_stems_mode;
 /* The stem buttons' layout: MODERN's own modern_stems (ui_runtime.c sends it as stems_overlay). */
 model.mods_settings_known=in->look_known;model.stem_order=in->stem_order;
 model.key_format=(int)shell.display.key_display;model.key_feedback=in->key_feedback;model.browse_traffic=in->browse_traffic;
 model.stem_layout_known=in->look_known&&in->stems_overlay>=0&&in->stems_overlay<XZ_SHELL_STEM_LAYOUTS;
 model.stem_layout=model.stem_layout_known?(enum xz_shell_stem_layout)in->stems_overlay:XZ_SHELL_STEMS_HIDDEN;
 for(int d=0;d<stem_decks;d++)if(in->stem_level_known[d]){
  for(int i=0;i<4;i++){float v=in->stem_level[d][i];int g=(int)(v*(float)XZ_SHELL_STEM_GAIN_MAX+.5f);model.deck[d].stem_gain[i]=(uint8_t)(g<0?0:g>XZ_SHELL_STEM_GAIN_MAX?XZ_SHELL_STEM_GAIN_MAX:g);}
  model.deck[d].known|=K(STEM_GAIN);
 }
 /* Header requests ui_runtime.c never took (its weak hook missing, or no input thread ran) cannot run. */
 if(ui_requests_at&&now-ui_requests_at>=500u){
  unsigned stale=__atomic_exchange_n(&ui_requests,0u,__ATOMIC_ACQ_REL);ui_requests_at=0;
  if(stale)notice_locked(now,stale&XZ_SHELL_UI_OPEN_MODS?"MODS DID NOT OPEN: PUSH AGAIN":
   stale&XZ_SHELL_UI_DECK_VIEW?"DECK VIEW DID NOT CHANGE":
   (stale&XZ_SHELL_UI_ACTION)&&ableton_queued_locked()?"ABLETON LINK DID NOT CHANGE: TRY AGAIN":"THE STEMS ROW DID NOT CHANGE");
 }
 uint64_t frame_wall_us=0, present_wall_us=0;
 /* The frame's clock is the moment it is scanned out: the receiver's next vblank (it shows this frame
    then), plus the time the beam takes to reach the middle of the screen. Without the receiver's clock,
    one presenter period ahead. Audio output latency is not known and is not applied. */
 {
  uint64_t present=xp_request.token?xp_request.target_wall:(next_present?next_present():0),t=now_us();
  present_wall_us=present;
  frame_wall_us=t;
  if(xp_request.token){
   if(!xp_steady_locked()||present<=t||present-t>=100000u)goto done;
   for(int d=0;d<2;d++)xp_before[d]=position[d].display;
   xp_before_pub=xp_publication_get();xp_saved=1;__atomic_store_n(&xp_stage.token,0u,__ATOMIC_RELEASE);
  }
  frame_wall_us=present>t&&present-t<100000u?present+SCANOUT_MID_US:t+XZ_SHRT_PRESENT_LEAD_MS*1000u;
  model.clock_ms=(uint32_t)(frame_wall_us/1000u);
 }
 uint64_t target_mono=mono_checked_us(),target_wall=now_us();
 int32_t target_delta_ms=(int32_t)(model.clock_ms-(uint32_t)(target_wall/1000u));
 int native_target_valid=target_mono&&target_delta_ms>=0&&target_delta_ms<100;
 uint32_t native_target=native_target_valid?(uint32_t)((int64_t)(target_mono/1000u)+target_delta_ms):0;
 /* The same instant in monotonic microseconds, for DECK 3/4 below. */
 int64_t target_lead_us=(int64_t)frame_wall_us-(int64_t)target_wall;
 uint64_t native_target_us=native_target_valid&&target_lead_us>=0&&target_lead_us<100000?target_mono+(uint64_t)target_lead_us:0;
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  struct xz_shrt_position *p=&position[d];struct xz_shell_deck *k=&model.deck[d];
  if((follow_bits>>d&1u)&&native_target_us&&jog_view[d].count){
   draw_at(k,xz_shrt_jog_step(&jog_view[d],native_target_us)/1000.);p->display.valid=0;continue;
  }
  xz_shrt_jog_release(&jog_view[d],p,native_target_us);
  if((native_target_valid||p->display.valid)&&!engine[d].manual&&p->native_seen&&k->playing&&p->native_rate>0){
   int64_t us=native_target_valid?xz_shrt_native_display_step(p,native_target):p->display.shown_us;
   k->elapsed_ms=(int32_t)(us/1000);k->elapsed_fraction_ms=us/1000.-k->elapsed_ms;k->elapsed_at_ms=model.clock_ms;k->playback_projection_age_ms=XZ_SHELL_TIMELINE_EXTRAPOLATE_MS;
  }else p->display.valid=0;
 }
 /* DECK 3/4 the same way (ledger 1e): the players' stamped anchor (source position, its time, the observed rate)
    projected to this frame's scan-out instant, so every view of the model draws them where they sound at the
    moment the frame is seen. The refresh's own projection stopped 50 ms after the stamp, and a frame is shown up
    to a refresh plus a presenter period later: the playhead stood still for part of a frame's way and jumped. */
 if(native_target_us&&!extra_draw_old(model.clock_ms))for(int i=0;i<XZ_EXTRA_DECKS&&XZ_EXTRA_FIRST_DECK+i<model.deck_count;i++){
  struct xz_shell_deck *k=&model.deck[XZ_EXTRA_FIRST_DECK+i];const struct xz_extra_deck *s=&extra.deck[i];
  double at;
  if(!(k->known&K(LOADED))||!k->loaded||!(s->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE))){
   memset(&jog_view[XZ_EXTRA_FIRST_DECK+i],0,sizeof *jog_view);continue;
  }
  int projected=xz_extra_project_display_us(s,native_target_us,&at);
  if(extra_jog_position(&jog_view[XZ_EXTRA_FIRST_DECK+i],s,native_target_us,projected,&at)){draw_at(k,at);k->known|=K(ELAPSED);continue;}
  if(!projected)continue;
  k->elapsed_ms=(int32_t)at;k->elapsed_fraction_ms=at-k->elapsed_ms;k->known|=K(ELAPSED);
  k->elapsed_at_ms=model.clock_ms?model.clock_ms:1;k->playback_projection_age_ms=XZ_SHELL_TIMELINE_EXTRAPOLATE_MS;
 }
 /* DECK VIEW is the shared value ui_runtime.c confirmed (one atomic read): a choice shows on the next frame. */
 model.layout_preference=xz_deck_layout_get()+1;model.wave_order=model.layout_preference-1==XZ_LAYOUT_MIXER;
 publish_notice_locked();
 /* The REC mark's reading, in this frame's clock (recorder_poll.h): a struct copy, the seam itself read at
    most every XZ_REC_POLL_MS by whichever runtime asks first. The mark asks for no frame of its own: PLAY
    redraws at least every XZ_SHRT_FRAME_IDLE_MS, so its once-a-second clock rides the frames already due. */
 model.recorder=xz_recorder_reading(model.clock_ms);
 /* ABLETON LINK: the word the Link service stores after each pass, one atomic load (link_runtime.h). No lock the
    network side holds, no system call; a peer change shows on the next frame due (at most XZ_SHRT_FRAME_IDLE_MS). */
 model.ableton=ableton_glance();
 /* A frame that took more than half a vsync makes moving pictures step down (sh_picture_step_ms). */
 static uint32_t last_render_us;model.frame_late=last_render_us>XZ_SHRT_LATE_RENDER_US;
 uint64_t began=now_us();
 result=menu_render_frame_locked(pixels,stride);
 if(xp_saved){
  if(result>0){
   xp_stage.epoch=xp_request.epoch;xp_stage.input_revision=xp_input_revision;xp_stage.revision=__atomic_load_n(&xp_revision,__ATOMIC_ACQUIRE);xp_stage.geometry=xp_geometry_now();xp_stage.publication=xp_publication_get();
   for(int d=0;d<2;d++)xp_stage.phase[d]=position[d].display;
   uint32_t projection=xp_stage.publication.keys.projection;xp_stage.native_visible=projection&4u?3u:0u;
   if(!(projection&4u))for(int side=0;side<2;side++){int deck=xz_shell_key_frame_selected(projection,side);if(deck<2)xp_stage.native_visible|=1u<<deck;}
   __atomic_store_n(&xp_stage.token,xp_request.token,__ATOMIC_RELEASE);
   __atomic_store_n(&xp_gate,XP_PENDING,__ATOMIC_RELEASE);
  }
  for(int d=0;d<2;d++)position[d].display=xp_before[d];xp_publication_set(&xp_before_pub);
 }else if(result>0){xp_serial.token=1;xp_serial.revision=__atomic_load_n(&xp_revision,__ATOMIC_ACQUIRE);xp_serial.geometry=xp_geometry_now();xp_serial.publication=xp_publication_get();for(int d=0;d<2;d++)xp_serial.phase[d]=position[d].display;}
 uint32_t took=(uint32_t)(now_us()-began);last_render_us=took;
 sec.frames++;sec.render_us+=took;if(took>sec.render_max)sec.render_max=took;
 wf.render_us=took;wf.total_us=(uint32_t)(now_us()-began_us);
 if(wf.total_us>=worst_pending.total_us){
  wf.cause=wf.lock_wait_us>=wf.refresh_us&&wf.lock_wait_us>=wf.render_us?"lock wait":wf.refresh_us>=wf.render_us?"refresh":"render";
  worst_pending=wf;
 }
 /* The receiver presents what this call drew on its next vsync, so the start of the call is the frame's phase. */
 xz_shrt_frame_mark(&sec.shown,began_us);
 xz_mods_shell_proof_v1.frames++;
 step_jitter_locked();
 if(result>0){
  __atomic_store_n(&shown_extra_revision,extra.snapshot_revision,__ATOMIC_RELEASE);
  __atomic_store_n(&shown_extra_control,extra.control_revision,__ATOMIC_RELEASE);
  __atomic_store_n(&shown_native_input,input_revision,__ATOMIC_RELEASE);
 }
 __atomic_store_n(&last_drawn_ms,xz_shrt_drawn_anchor_ms(began_us,present_wall_us),__ATOMIC_RELEASE);__atomic_store_n(&dirty_flag,0,__ATOMIC_RELEASE);
done:
 xp_update_allowed_locked();
 roll_second(now);
 pthread_mutex_unlock(&mutex);
 return result;
}
/* Holds of swallowed keys, timed here (xz_shrt_contact_due): stock never sees their press, so it sends no
   hold. Runs from the owner tick and before every key, so a hold acts while the key is still down; a release
   that finds the time passed first delivers the hold, never the short press. */
static void hold_tick_locked(uint32_t now, int owns) {
 const struct xz_shrt_key_map *k;
 for(int i=0;i<XZ_SHRT_CONTACTS&&(k=xz_shrt_contact_due(&contacts,now))!=NULL;i++){
  if(owns)deliver_key_locked(k->hold,k->deck,now);
  xz_mods_shell_proof_v1.timed_holds++;
  if(key_log_allowed(now)){
   char line[120];
   snprintf(line,sizeof line,"SHELL_KEY: code=0x%x phase=hold source=timer after=%ums owns=%d screen=%s",
    k->code,(unsigned)xz_shrt_hold_ms(k->code),owns,xz_shell_screen_name(xz_shell_screen(&shell)));
   xz_log(line);
  }
 }
 if(xz_shrt_push_due(&push_state,now)){
  if(owns){
   struct xz_shell_event e={XZ_SHELL_ENCODER_HOLD,0,0,0,XZ_SHELL_KEY_COUNT,-1};
   push_input=1;deliver_locked(&e,now);push_input=0;xz_mods_shell_proof_v1.encoder_events++;
  }
  xz_mods_shell_proof_v1.timed_holds++;
  if(key_log_allowed(now)){
   char line[120];
   snprintf(line,sizeof line,"SHELL_KEY: code=0x4207 phase=hold source=timer after=%ums owns=%d screen=%s",
    (unsigned)XZ_SHRT_PUSH_HOLD_MS,owns,xz_shell_screen_name(xz_shell_screen(&shell)));
   xz_log(line);
  }
 }
}
int xz_shell_runtime_key(int eligible, int theme, uint16_t code, unsigned channel, unsigned op) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return 0;
 const struct xz_shrt_key_map *map=xz_shrt_key_lookup(code,channel);
 enum xz_shrt_phase phase=xz_shrt_phase_of(op);
 if(!map||map->rule==XZ_SHRT_STOCK)return 0;
 uint32_t now=now_ms();int swallow=0;
 lock_as("key");
 /* A source key over a stock screen the shell handed to (LINK's own screen, a stock browser, a menu): MODERN
    comes back and does the key's job, so no source key opens a stock source screen while MODERN is chosen.
    Without this every key passed while handed off, and the hand-off ends only after stock has been back on
    its play screen for a while, which its browser and LINK screens never are. */
 if(phase==XZ_SHRT_PRESS&&handoff.handed&&candidate(eligible,theme)&&refreshed&&xz_shrt_key_reclaims(map)){
  xz_shrt_handoff_end(&handoff);quick_return=0;menu_passed=0;dirty_flag=1;
  if(debug){char line[96];snprintf(line,sizeof line,"SHELL_HANDOFF: resume by source key 0x%x",code);xz_log(line);}
 }
 int owns=owns_now(eligible,theme);
 hold_tick_locked(now,owns);
 /* LOAD twice on DECK 1/2: stock's Instant Doubles, as stock does it when it sees the second press. Stock's key
    input turns LOAD's second press within 500 ms into operation 1 before this hook sees it (unit, r130: the second
    press arrived as op 1, the shell passed it on, and stock refused the duplicate of the deck the first press was
    loading); a second operation-0 press within the time is taken too. Not while MODERN's LOAD menu is open:
    there a LOAD key that only moves the highlight to its deck is followed by the press that confirms it, and
    that pair must load the chosen track (fix/060-merged 51344a3f; neither press arms). */
 int load_second=0;
 if(owns&&map->key==XZ_SHELL_KEY_LOAD&&map->deck>=0&&map->deck<XZ_SHELL_NATIVE_DECKS&&!shell.load_choice.mode){
  if(op==1){load_second=1;load_taps.armed[map->deck]=0;}
  else if(phase==XZ_SHRT_PRESS)load_second=xz_shrt_load_double_tap(&load_taps,map->deck,now);
 }
 if(load_second){
  dup_wait[map->deck].armed=1;dup_wait[map->deck].at=now;dup_count[map->deck][0]++;
  xz_shrt_contact_press(&contacts,code,channel,1,now);
  xz_mods_shell_proof_v1.keys_swallowed++;
  pthread_mutex_unlock(&mutex);
  return 1;
 }
 int duplicate=xz_shrt_load_duplicate(&contacts,map,phase);
 if(duplicate>=0)swallow=duplicate;
 else if(phase==XZ_SHRT_PRESS){
  enum xz_shrt_rb_effect effect=XZ_SHRT_RB_NONE;
  enum xz_shrt_verdict v=!owns?XZ_SHRT_PASS:map->rule==XZ_SHRT_ASSIGNED?
   xz_shrt_rekordbox_verdict(__atomic_load_n(&rekordbox_action,__ATOMIC_ACQUIRE),&effect):xz_shrt_key_verdict(&shell,&model,map);
  swallow=v==XZ_SHRT_SWALLOW;
  xz_shrt_contact_press(&contacts,code,channel,swallow,now);
  if(v==XZ_SHRT_PASS_HAND_OFF){
   /* MENU goes to stock whole, but stock's short MENU on PLAY opens nothing: the shell steps aside only
      when the hold arrives (stock opens UTILITY then). */
   if(map->key==XZ_SHELL_KEY_MENU){menu_passed=1;xz_mods_shell_proof_v1.menu_passes++;}
   else{
    hand_off_locked(now,"key",code);xz_mods_shell_proof_v1.key_hand_offs++;
    /* TAG TRACK leaves stock on its play screen: come back soon after the release. */
    if(map->key==XZ_SHELL_KEY_TAG_TRACK)quick_return=1;
   }
  }
  if(swallow&&map->key==XZ_SHELL_KEY_TAG_TRACK){
   const struct xz_shell_browse_row *r=xz_shell_browse_highlight(&shell,&model);
   tag_hold_armed=r&&r->kind==XZ_SHELL_ROW_TRACK&&((r->known>>XZ_SHELL_RF_TAGGED)&1)&&
    (r->tagged||xz_shell_screen(&shell)==XZ_SHELL_TAG_LIST);
  }
  if(swallow){
   uint32_t loads=load_actions;int choosing=shell.load_choice.mode;const char *said=shell.notice;uint32_t said_at=shell.notice_at_ms;
   int key=xz_shrt_key_for_phase(map,phase,0);if(key>=0)deliver_key_locked(key,map->deck,now);
   /* REKORDBOX assigned to a shell action: MODS as the MODS key, STEMS as the header STEMS button. */
   if(effect==XZ_SHRT_RB_SHELL_MODS)deliver_key_locked(XZ_SHELL_KEY_MODS,-1,now);
   else if(effect==XZ_SHRT_RB_STEMS){struct xz_shell_action stems={XZ_SHELL_ACT_TOGGLE_STEMS,-1,0,0};execute_locked(&stems,1,now);}
   const struct xz_shell_browse_row *tag_row=map->key==XZ_SHELL_KEY_TAG_TRACK?xz_shell_browse_highlight(&shell,&model):NULL;
   int tag_on_track=tag_row&&tag_row->kind==XZ_SHELL_ROW_TRACK&&((tag_row->known>>XZ_SHELL_RF_TAGGED)&1);
   /* A track row takes the key itself (a press on a listed track waits for the hold, as stock's does). */
   if(map->key==XZ_SHELL_KEY_TAG_TRACK&&!tag_on_track&&!(model.capabilities&XZ_SHELL_CAP_TAG_TRACK)){
    int play=shell.depth==1&&xz_shell_screen(&shell)==XZ_SHELL_PLAY,active=play?xz_shell_play_active_deck(&shell,&model):-1;
    if(active>=XZ_SHELL_NATIVE_DECKS&&active<XZ_SHELL_NATIVE_DECKS+XZ_EXTRA_DECKS)tag_extra_locked(now,active-XZ_SHELL_NATIVE_DECKS);
    else notice_locked(now,"TAG TRACK WORKS FROM THE PLAY SCREEN");
   }
   if(map->key==XZ_SHELL_KEY_LOAD&&loads==load_actions&&!choosing&&!shell.load_choice.mode&&shell.notice==said&&shell.notice_at_ms==said_at)
    notice_locked(now,list_index(xz_shell_screen(&shell))>=0?"SELECT A TRACK, THEN PRESS LOAD":"OPEN A TRACK LIST TO LOAD");
  }
  if(key_log_allowed(now)){
   char line[200];
   snprintf(line,sizeof line,"SHELL_KEY: code=0x%x channel=%u op=%u phase=press verdict=%s owns=%d shown=%d handed=%d caution=0x%x eligible=%d screen=%s dropped=%u",
    code,channel,op,verdict_names[v],owns,(int)__atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE),handoff.handed,(unsigned)caution_state.shown,
    candidate(eligible,theme),xz_shell_screen_name(xz_shell_screen(&shell)),key_log.dropped);
   key_log.dropped=0;xz_log(line);
  }
 }else{
  int held=0,decision=xz_shrt_contact_follow(&contacts,code,channel,phase,&held);
  if(decision>0){
   swallow=1;
   int key=xz_shrt_key_for_phase(map,phase,held);
   if(key>=0&&owns)deliver_key_locked(key,map->deck,now);
  }else if(decision==0&&map->key==XZ_SHELL_KEY_BACK&&phase==XZ_SHRT_HOLD&&!held&&xz_shrt_handoff_yields(&handoff)&&candidate(eligible,theme)){
   /* BACK held over stock brings the shell back; the key itself still belongs to stock. Over a
      caution it also acknowledges that caution, so a caution id that stays latched cannot keep the
      shell away (it yields again when the caution changes). */
   if(handoff.caution){xz_shrt_caution_ack(&caution_state);handoff.caution=0;}
   if(handoff.handed)xz_shrt_handoff_end(&handoff);
   xz_mods_shell_proof_v1.back_hold_resumes++;dirty_flag=1;
   if(debug)xz_log("SHELL_HANDOFF: resume by BACK hold");
  }else if(decision==0&&map->key==XZ_SHELL_KEY_MENU&&menu_passed){
   /* The MENU passed to stock: its hold opens UTILITY, so the shell steps aside now and comes back when
      stock returns to PLAY. A short release changed nothing in stock and the shell stays. */
   if(phase==XZ_SHRT_HOLD&&!held&&owns){hand_off_locked(now,"menu_hold",code);xz_mods_shell_proof_v1.key_hand_offs++;}
   if(phase==XZ_SHRT_RELEASE)menu_passed=0;
  }
  if(phase==XZ_SHRT_RELEASE&&key_log_allowed(now)){
   char line[200];
   snprintf(line,sizeof line,"SHELL_KEY: code=0x%x channel=%u op=%u phase=%s held=%d result=%s owns=%d%s",
    code,channel,op,phase_names[phase],held,decision<0?"unknown_pass":decision?"swallow":"pass",owns,
    menu_inert?" note=stock_menu_popup_inert(no proven path)":"");
   xz_log(line);
  }
  if(phase==XZ_SHRT_RELEASE)menu_inert=0;
  if(decision==0&&quick_return&&map->key==XZ_SHELL_KEY_TAG_TRACK&&phase==XZ_SHRT_RELEASE){xz_shrt_handoff_shorten(&handoff,now,300u);quick_return=0;}
 }
 if(swallow)xz_mods_shell_proof_v1.keys_swallowed++;else xz_mods_shell_proof_v1.keys_passed++;
 pthread_mutex_unlock(&mutex);
 return swallow;
}
/* LOAD of a side driving DECK 3 / 4 while the shell owns the screen (runtime.c decided it): the press loads
   the highlighted row to that player. 1 when the shell owned the screen and took it. */
int xz_shell_runtime_key_setup_load(int deck){
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)||(unsigned)deck>=4)return 0;
 lock_as("key_setup");
 int ok=storage&&deck<model.deck_count;
 if(ok){
  xz_shrt_handoff_end(&handoff);shell.deck=deck;
  deliver_key_locked(XZ_SHELL_KEY_BROWSE,deck,now_ms());
  key_setup_browser=xz_shell_screen(&shell)!=XZ_SHELL_PLAY;ok=key_setup_browser;
  dirty_flag=1;
 }
 pthread_mutex_unlock(&mutex);return ok;
}
int xz_shell_runtime_extra_load_key(int eligible, int theme, int side) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)||side<0||side>=XZ_EXTRA_DECKS)return 0;
 uint32_t now=now_ms();
 lock_as("key");
 int owns=owns_now(eligible,theme);
 if(owns){
  uint32_t loads=load_actions;int choosing=shell.load_choice.mode;const char *said=shell.notice;uint32_t said_at=shell.notice_at_ms;
  deliver_key_locked(XZ_SHELL_KEY_LOAD,XZ_EXTRA_FIRST_DECK+side,now);
  if(loads==load_actions&&!choosing&&!shell.load_choice.mode&&shell.notice==said&&shell.notice_at_ms==said_at)
   notice_locked(now,list_index(xz_shell_screen(&shell))>=0?"SELECT A TRACK, THEN PRESS LOAD":"OPEN A TRACK LIST TO LOAD");
  xz_mods_shell_proof_v1.keys_swallowed++;
 }
 pthread_mutex_unlock(&mutex);
 return owns;
}
int xz_shell_runtime_touch(int eligible, int theme, int x, int y, int down, int stock_down) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return XZ_SHELL_TOUCH_TO_STOCK;
 uint32_t now=now_ms();
 x=x<0?0:x>=XZ_SHELL_WIDTH?XZ_SHELL_WIDTH-1:x;y=y<0?0:y>=XZ_SHELL_HEIGHT?XZ_SHELL_HEIGHT-1:y;
 lock_as("touch");
 struct xz_shrt_touch_step s=xz_shrt_touch_route(&touch_state,owns_now(eligible,theme),x,y,down,stock_down);
 if(s.event>=0){
  struct xz_shell_event e={(enum xz_shell_event_kind)s.event,s.x,s.y,0,XZ_SHELL_KEY_COUNT,-1};
  deliver_locked(&e,now);xz_mods_shell_proof_v1.touches++;
 }
 pthread_mutex_unlock(&mutex);
 return s.to_stock?XZ_SHELL_TOUCH_TO_STOCK:s.release_stock?XZ_SHELL_TOUCH_TAKEN_RELEASE_STOCK:XZ_SHELL_TOUCH_TAKEN;
}
void xz_shell_runtime_touch_begin(void) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return;
 lock_as("touch");
 xz_shrt_touch_begin(&touch_state);
 pthread_mutex_unlock(&mutex);
}
int xz_shell_runtime_encoder_turn(int eligible, int theme, int delta) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)||!delta)return 0;
 pthread_mutex_lock(&mutex);
 int owns=owns_now(eligible,theme);
 if(owns){
  struct xz_shell_event e={XZ_SHELL_ENCODER_TURN,0,0,delta,XZ_SHELL_KEY_COUNT,-1};
  deliver_locked(&e,now_ms());xz_mods_shell_proof_v1.encoder_events++;
 }
 pthread_mutex_unlock(&mutex);
 return owns;
}
int xz_shell_runtime_selector_push(int eligible, int theme, int phase) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return 0;
 pthread_mutex_lock(&mutex);
 int owns=owns_now(eligible,theme);
 if(owns){
  uint32_t now=now_ms();
  hold_tick_locked(now,owns);
  int kind=xz_shrt_push_event(&push_state,phase);
  if(phase==XZ_PUSH_DOWN)xz_shrt_push_press(&push_state,now);
  if(kind>=0){
   struct xz_shell_event e={(enum xz_shell_event_kind)kind,0,0,0,XZ_SHELL_KEY_COUNT,-1};
   push_input=1;deliver_locked(&e,now);push_input=0;xz_mods_shell_proof_v1.encoder_events++;
  }
 }else if(phase==XZ_PUSH_UP||phase==XZ_PUSH_UP_HELD){
  memset(&push_state,0,sizeof push_state);
 }
 pthread_mutex_unlock(&mutex);
 return owns;
}
int xz_shell_runtime_encoder_push(int eligible, int theme, uint32_t flags, uint32_t state) {
 return xz_shell_runtime_selector_push(eligible,theme,(int)xz_push_read(flags,state).phase);
}

int xz_shell_runtime_take_stem_mute(int *deck, int *stem, int *value) {
 pthread_mutex_lock(&mutex);
 int got=stem_count>0;
 if(got){*deck=stem_queue[0].deck;*stem=stem_queue[0].stem;*value=stem_queue[0].value;memmove(stem_queue,stem_queue+1,(--stem_count)*sizeof *stem_queue);}
 pthread_mutex_unlock(&mutex);
 return got;
}
int xz_shell_runtime_take_ui_action(int *kind, int *deck, int *index, float *value) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return 0;
 pthread_mutex_lock(&mutex);
 int got=ui_action_count>0;
 if(got){*kind=ui_actions[0].kind;*deck=ui_actions[0].deck;*index=ui_actions[0].index;*value=ui_actions[0].value;
  memmove(ui_actions,ui_actions+1,(size_t)(--ui_action_count)*sizeof *ui_actions);}
 pthread_mutex_unlock(&mutex);
 return got;
}
int xz_shell_runtime_take_dj_pick(void) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return -1;
 pthread_mutex_lock(&mutex);int entry=dj_pick;dj_pick=-1;pthread_mutex_unlock(&mutex);
 return entry;
}
int xz_shell_runtime_mods_open(void) {
 return __atomic_load_n(&enabled,__ATOMIC_ACQUIRE)&&__atomic_load_n(&mods_open_flag,__ATOMIC_ACQUIRE);
}
int xz_shell_runtime_show_utility(void) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return 0;
 lock_as("show_utility");
 int ok=storage!=NULL;
 if(ok){
  if(refreshed)fill_slots_locked();
  else slots_dirty=1;
  xz_shell_mods_show(&shell,&model,0);
  ok=xz_shell_screen(&shell)==XZ_SHELL_UTILITY;
  if(ok){
   if(handoff.handed)xz_shrt_handoff_end(&handoff);
   note_menu_locked();dirty_flag=1;
  }
 }
 pthread_mutex_unlock(&mutex);
 return ok;
}
int xz_shell_runtime_look(struct xz_ui_modern_look *out) {
 if(!out)return 0;
 memset(out,0,sizeof *out);
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return 0;
 uint32_t packed=__atomic_load_n(&look_published,__ATOMIC_ACQUIRE);
 if(!(packed&1u))return 0;
 out->known=1;
 out->wave_color=(int)((packed>>1)&7u);
 out->usb_colors=(int)((packed>>4)&3u);
 out->hidden=(packed>>8)&0xffu;
 return 1;
}
int xz_shell_runtime_look_set(int item, int choice) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return 0;
 lock_as("look_set");
 int ok=look_item(item)>=0&&look_apply_locked(look_item(item),choice);
 pthread_mutex_unlock(&mutex);
 return ok;
}
void xz_shell_runtime_close_mods(void) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return;
 lock_as("close_mods");
 xz_shell_mods_close(&shell);note_menu_locked();dirty_flag=1;
 pthread_mutex_unlock(&mutex);
}
int xz_shell_runtime_take_mods_page(void) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return -1;
 pthread_mutex_lock(&mutex);int page=mods_page;mods_page=-1;pthread_mutex_unlock(&mutex);
 return page;
}
void xz_shell_runtime_rekordbox_action(int action) { __atomic_store_n(&rekordbox_action,action,__ATOMIC_RELEASE); }
int xz_shell_runtime_take_stock_key(void) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return -1;
 uint32_t now=now_ms();
 lock_as("stock_key");
 int which=stock_key_pending;stock_key_pending=-1;
 /* Step aside first, so the stock screen is what the DJ sees the moment stock opens it. */
 static const unsigned key_code[4]={0x205u,0x202u,0x203u,0x204u};
 if(which>=0&&which<4){hand_off_locked(now,"source_tile",key_code[which]);xz_mods_shell_proof_v1.key_hand_offs++;}
 pthread_mutex_unlock(&mutex);
 return which;
}
void xz_shell_runtime_stock_key_ran(int which, int ran) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return;
 uint32_t now=now_ms();
 lock_as("stock_key");
 if(ran){
  /* No handler to call: come back and say so. */
  xz_shrt_handoff_end(&handoff);dirty_flag=1;refuse();
  static const char *const failed[4]={"LINK DID NOT OPEN","REKORDBOX DID NOT OPEN","USB1 DID NOT OPEN","USB2 DID NOT OPEN"};
  notice_locked(now,which>=0&&which<4?failed[which]:"LINK DID NOT OPEN");
 }
 static const char *const names[4]={"link","above-link","usb1","usb2"};
 if(debug){char line[96];snprintf(line,sizeof line,"SHELL_STOCK_KEY: %s ran=%d",which>=0&&which<4?names[which]:"?",ran);xz_log(line);}
 pthread_mutex_unlock(&mutex);
}
unsigned xz_shell_runtime_take_ui_requests(void) { ui_requests_at=0;return __atomic_exchange_n(&ui_requests,0u,__ATOMIC_ACQ_REL); }
int xz_shell_runtime_take_deck_view(void) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return -1;
 pthread_mutex_lock(&mutex);int view=deck_view_request;deck_view_request=-1;pthread_mutex_unlock(&mutex);
 return view;
}
/* ui_runtime.c reports a header action it took but could not carry out (one short caps sentence). */
void xz_shell_runtime_notice(const char *text) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)||!text)return;
 pthread_mutex_lock(&mutex);notice_locked(0,text);pthread_mutex_unlock(&mutex);
}

/* ---- native UI thread ---- */
/* LOAD LOCK and every other stock refusal (Total_Main_CheckLoadExec, CheckLoadLock: a playing deck under
   LOAD LOCK, a track search, a jog touch) are decided by stock's own receiver, which shows its caution
   0x145. The shell only declines a deck whose load is already in progress or unreadable. */
enum { LOAD_OK=0, LOAD_GUARD=-1, LOAD_NOT_POSTED=-2, LOAD_STATE_UNREADABLE=-3, LOAD_DECK_LOADING=-4, LOAD_SOURCE_CHANGED=-5 };
static const char *load_reason(int rc) {
 return rc==LOAD_OK?"posted":rc==LOAD_GUARD?"code_guard":rc==LOAD_NOT_POSTED?"native_returned_0":
  rc==LOAD_STATE_UNREADABLE?"deck_state_unreadable":rc==LOAD_DECK_LOADING?"deck_loading":rc==LOAD_SOURCE_CHANGED?"source_changed":"unknown";
}
#define LOAD_FENCE_MS 250u
#define ENGINE_LOAD_WAIT_MS 4000u
static struct { int active; uint32_t at_ms, id, before_id; uint8_t kind; } load_fence[XZ_SHELL_NATIVE_DECKS];
static uint32_t engine_busy_since[XZ_SHELL_NATIVE_DECKS];
static void load_fence_arm_locked(int d, uint32_t id, uint32_t before_id, uint8_t kind, uint32_t now) {
 if((unsigned)d>=XZ_SHELL_NATIVE_DECKS)return;
 load_fence[d].active=1;load_fence[d].at_ms=now;load_fence[d].id=id;load_fence[d].before_id=before_id;load_fence[d].kind=kind;
}
/* Covers the mailbox transit between 0x135728 posting 0x40e and Total_MainTASK setting stTotalWk[d].state = 7. */
static int load_fence_busy_locked(int d, uint32_t now) {
 if((unsigned)d>=XZ_SHELL_NATIVE_DECKS||!load_fence[d].active)return 0;
 if((uint32_t)(now-load_fence[d].at_ms)>=LOAD_FENCE_MS){load_fence[d].active=0;return 0;}
 struct loaded l=read_loaded(d);
 if(!l.known)return 1;
 if(l.state==7||l.state==9||l.state==2){load_fence[d].active=0;return 1;}
 if(load_fence[d].id!=load_fence[d].before_id&&settled(&l)&&l.id==load_fence[d].id&&l.device_kind==load_fence[d].kind){
  load_fence[d].active=0;return 0;
 }
 return 1;
}
/* Stock's TotalMainIf_XdjLoadMusic (0x9d434) increments stTotalWk[deck]+0x1660 and writes the target music_id to
   +0x1664..+0x166b; db::DbIF::play_history (0xfcc10) zeroes +0x1660 when UiMain finishes PlayEngine's
   LoadResultHandler and posts 0x7d2 (compare Pub_Total_GetMusicMaxTime_mSec 0xa90a4). */
static int deck_engine_loading_locked(int d, uint32_t now) {
 uint32_t wk,ins,cnt,id_lo;
 if((unsigned)d>=XZ_SHELL_NATIVE_DECKS||!word(0x9d570u,&wk)||wk!=TOTAL_WK||!word(0x9d45cu,&ins)||ins!=0xe301c660u||
    !word(TOTAL_WK+0x1660u+(uint32_t)d*0x60u,&cnt)||!word(TOTAL_WK+0x1668u+(uint32_t)d*0x60u,&id_lo)||!cnt||!id_lo){
  if((unsigned)d<XZ_SHELL_NATIVE_DECKS)engine_busy_since[d]=0;
  return 0;
 }
 if(!engine_busy_since[d])engine_busy_since[d]=now?now:1u;
 return (uint32_t)(now-engine_busy_since[d])<ENGINE_LOAD_WAIT_MS;
}
static int load_refused(const struct xz_shrt_command *c) {
 uint32_t state;
 if(!word(TOTAL_WK+0x1610u+(uint32_t)c->deck*0x60u,&state))return LOAD_STATE_UNREADABLE;
 return state==7||state==9||state==2?LOAD_DECK_LOADING:LOAD_OK;
}
/* Debug only: the raw LOAD LOCK setting (id 0x60), read in bulk, for the SHELL_COMMAND line. The shell
   does not act on it any more; stock's receiver applies LOAD LOCK itself. UINT32_MAX = unreadable. */
static uint32_t debug_load_lock(void) {
 uint32_t settings,list,count,value=UINT32_MAX;
 if(!has(G_SETTINGS)||!word(0x1c8a404,&settings)||!pointer(settings,0x170)||!word(settings+0x164,&list)||
    !word(settings+0x16c,&count)||!count||count>512||!pointer(list,(size_t)count*0x8c))return value;
 unsigned char *raw=malloc((size_t)count*0x8c);
 if(raw&&!xz_read_memory(list,raw,(size_t)count*0x8c))
  for(uint32_t i=0;i<count;i++){uint32_t id;memcpy(&id,raw+i*0x8c,4);if(id==0x60){memcpy(&value,raw+i*0x8c+0x88,4);break;}}
 free(raw);return value;
}
static int run_command(const struct xz_shrt_command *c,struct native_sync_load_boundary *boundary) {
 switch(c->kind){
 case XZ_SHRT_CMD_TIME_MODE:{
  extern void xz_shell_runtime_native_time_override(uint32_t monotonic_ms);
  if(!code_is(0xca308,set_time_mode_code,16))return -1;
  if(c->deck>=0)xz_shell_runtime_native_time_override(now_ms());
  for(int ch=1;ch<=2;ch++)if(c->deck<0||c->deck==ch-1)((void(*)(int,int))(uintptr_t)0xca308)(ch-1,c->value?1:0); /* UiSetKeyTimeMode: 0 = channel 1, else channel 2 */
  if(c->deck<0){
   for(int ed=0;ed<XZ_EXTRA_DECKS;ed++){
    struct xz_extra_deck_event ev={.deck=ed,.kind=XZ_EXTRA_IN_MODE_SET,.pressed=1,.hot_cue=XZ_EXTRA_MODE_REMAIN*2+!!c->value};
    (void)xz_extra_deck_input(&ev);
   }
  }
  return 0;
 }
 case XZ_SHRT_CMD_QUANTIZE_BEAT:
  if(c->value<0||c->value>3||!code_is(0xc9304,set_quantize_code,16))return -1;
  ((void(*)(int))(uintptr_t)0xc9304)(c->value);
  native_quantize_refresh(1);
  return 0;
 case XZ_SHRT_CMD_RATING:case XZ_SHRT_CMD_GRID:return run_stock_edit(c);
 case XZ_SHRT_CMD_DUPLICATE:
  /* db::DbIF::request_DuplicateLoad(int channel), firmware 1.26 0xfcf84's sibling 0xfcfe4: refuses a deck that is
     loading (state 7), else CmnFunc_CmnInfo_TrackDuplicateReq(channel), the flag Sentinel turns into the load of
     the master's track at its position. It reads only its channel argument (r1). */
  if(c->deck<0||c->deck>=XZ_SHELL_NATIVE_DECKS||!code_is(0xfcfe4u,duplicate_code,sizeof duplicate_code))return -1;
  dup_count[c->deck][1]++;
  {int rc=((int(*)(void *,int))(uintptr_t)0xfcfe4u)(NULL,c->deck);if(!rc)dup_count[c->deck][2]++;return rc==0?0:-1;}
 case XZ_SHRT_CMD_NEEDLE:
  if(c->deck<0||c->deck>=XZ_SHELL_NATIVE_DECKS||c->value<0||c->value>1000000||!xz_stock_needle_search)return -1;
  return xz_stock_needle_search(c->deck,(float)c->value/1000000.f)?-1:0;
 /* XZ_SHRT_CMD_STOCK_MENU is never queued: the physical MENU key goes to stock instead. */
 case XZ_SHRT_CMD_UTILITY:{
  if(c->deck<0||c->deck>=XZ_SHUT_DEFS)return -1;
  const struct xz_shut_def *d=&xz_shut_defs[c->deck];
  if(!d->set||!code_is(d->set,d->set_code,32)||(d->apply&&!code_is(d->apply,d->apply_code,32)))return -1;
  /* Stock's menu applies the highlighted choice live (Pub_GuiCom_Change<item>) and then stores it
     (UiSetUtil<item>, which starts stock's own save). Same order, same argument. */
  if(d->apply)((void(*)(int))(uintptr_t)d->apply)((int)c->value);
  ((void(*)(int))(uintptr_t)d->set)((int)c->value);
  return 0;
 }
 case XZ_SHRT_CMD_LOAD:{
  if(load_slot(c)<0)return LOAD_SOURCE_CHANGED;
  if(c->deck<0||c->deck>=XZ_SHELL_NATIVE_DECKS||!code_is(0x135728,load_code,16)||!code_is(0x13ba38,music_id_code,8))return LOAD_GUARD;
  int refused=load_refused(c);
  if(refused)return refused;
  /* music_id {node 0 = this player, device kind 2 USB1 / 3 USB2, browse kind 1 (DB namespace, inferred), 0,
     export.pdb track id}. 1 means the request was posted (message 0x40e), not that the deck loaded:
     the owner tick reads the deck's loaded id a second later (SHELL_LOAD_CHECK).
     Kind 2 is the load stock makes for a track dropped on a deck from rekordbox (drop_from_sp, 0x14be1c): a plain
     LOAD, paused at the cue as AUTO CUE says. Until 0.6.0 this posted kind 3, the Instant Doubles kind
     (db::DbIF::request_DuplicateLoad, 0xfcf84; Sentinel's doubles from the master use kind 4): the receiver marks
     a kind 3/4 load as a duplicate (stTotalWk deck +0x166c, Total_MainLoadMessageProc 0xbf260), and the deck then
     starts at the master's position, playing, with SYNC on (fb1125/controls issue 1). */
  unsigned char id[8]={0,c->device_kind,1,0};memcpy(id+4,&c->track_id,4);
  lock_as("tick");
  uint32_t t=now_ms();
  if(load_fence_busy_locked(c->deck,t)||deck_engine_loading_locked(c->deck,t)){pthread_mutex_unlock(&mutex);return LOAD_DECK_LOADING;}
  struct loaded was=read_loaded(c->deck);
  *boundary=native_sync_load_before_locked(c->deck);
  pthread_mutex_unlock(&mutex);
  if(xz_classic_load_track_search)xz_classic_load_track_search(c->deck,c->device_kind,c->track_id,(c->value&XZ_SHRT_LOAD_TS)!=0,t);
  int posted=((int(*)(int,void *,int))(uintptr_t)0x135728)(c->deck,id,2);
  if(posted){
   lock_as("tick");load_fence_arm_locked(c->deck,c->track_id,was.known?was.id:0,c->device_kind,now_ms());pthread_mutex_unlock(&mutex);
   return LOAD_OK;
  }
  if(xz_classic_load_track_search&&(c->value&XZ_SHRT_LOAD_TS))xz_classic_load_track_search(c->deck,0,0,0,now_ms());
  return LOAD_NOT_POSTED;
 }
 default:return -1;
 }
}
/* Reads every stock UTILITY item through its getter, on the owner tick (the getters read stock's settings
   set; the same thread runs the setters). Every 250 ms while the shell is up, every 2 s otherwise, and at
   once after a set. */
static void poll_utility(uint32_t now) {
 int shown=__atomic_load_n(&owns_flag,__ATOMIC_ACQUIRE);
 if(!util.poll_now&&now-util.polled_ms<(shown?250u:2000u))return;
 int32_t raw[XZ_SHUT_DEFS];uint8_t known[XZ_SHUT_DEFS];char version[24]={0};
 for(int i=0;i<XZ_SHUT_DEFS;i++){
  const struct xz_shut_def *d=&xz_shut_defs[i];known[i]=0;raw[i]=0;
  if(util.get_ok[i]){raw[i]=((int(*)(void))(uintptr_t)d->get)();known[i]=1;}
 }
 if(util.version_ok&&!util.version[0]){
  /* UiGetUtilVersion returns the version text stock prints after "Ver ". */
  uint32_t text=(uint32_t)(uintptr_t)((const char *(*)(void))(uintptr_t)XZ_SHUT_VERSION_GET)();
  char b[16];
  if(pointer(text,sizeof b)&&!xz_read_memory(text,b,sizeof b)){
   b[sizeof b-1]=0;int ok=b[0]!=0;
   for(int k=0;b[k];k++)if(b[k]<32||b[k]>126)ok=0;
   if(ok)snprintf(version,sizeof version,"VER %s",b);
  }
 }
 lock_as("tick");
 int changed=0;
 for(int i=0;i<XZ_SHUT_DEFS;i++)if(known[i]!=util.known[i]||(known[i]&&raw[i]!=util.raw[i])){changed=1;util.changes++;}
 memcpy(util.raw,raw,sizeof raw);memcpy(util.known,known,sizeof known);
 if(version[0]){memcpy(util.version,version,sizeof version);changed=1;}
 util.polled_ms=now;util.poll_now=0;util.polls++;
 if(changed){fill_settings();dirty_flag=1;}
 pthread_mutex_unlock(&mutex);
}
/* ---- Stock edits on DECK 1/2 (fb1125/controls issue 5): rating, GRID ADJUST, CUE/LOOP LIST, through stock's own UI
   functions (firmware 1.26), each guarded by its code bytes. Off unless XZ_MODS_STOCK_EDITS=1 until a unit session has
   compared each one with stock's own edit on the stick's files. ---- */
/* Set at start from XZ_MODS_STOCK_EDITS: absent = rating and GRID ADJUST (verified on the unit 2026-11-25, r108: the
   rating changed only the track's row, rating byte 0x59, through stock's own database writer; GRID ADJUST moved stock's
   offset +5 and RESET put it back to 0, no file written); "1" = also CUE/LOOP LIST (not yet verified); "0" = none. */
static int stock_edits;
/* Ui_BrowseComm_ReqChangeRateValue(unused, stars, INFO deck): mailbox 0x71a to the browse task, as stock's INFO rating
   edit sends it (UiBrowseComm_RateEdit_FinishEdit 0xd4190, deck from getInfoSelDeck). */
static const unsigned char rate_code[32]={0xf0,0x45,0x2d,0xe9,0x0c,0xd0,0x4d,0xe2,0xd4,0x50,0x9f,0xe5,0x08,0x40,0x8d,0xe2,
 0x00,0x30,0xa0,0xe3,0x01,0x70,0xa0,0xe1,0x04,0x30,0x24,0xe5,0x02,0x60,0xa0,0xe1};
/* GridAdjust(delta) 0xf3494, GridAdjustReset 0xf35c0, GridAdjustNearCue 0xf36b0, GridAdjustOffsetSet 0xf37fc: stock's
   GRID ADJUST turn and its MENU's RESET / SNAP GRID (CUE) / SHIFT GRID. They act on stock's active deck (Ui_setActiveDeck
   0xf3cf4, 1 = DECK 1) and the last three only in stock's grid-adjust mode (CmnFunc_CmnInfo_SetGridAdjustModeFlg 0x13366c);
   both are set for the call and put back after it. */
static const unsigned char grid_adjust_code[32]={0x70,0x40,0x2d,0xe9,0x00,0x50,0xa0,0xe1,0x08,0x02,0x00,0xeb,0x01,0x00,0x50,0xe3,
 0x04,0x00,0x00,0x0a,0x02,0x00,0x50,0xe3,0x01,0x40,0xa0,0x03,0x02,0x00,0x00,0x0a};
static const unsigned char grid_reset_code[32]={0xf8,0x40,0x2d,0xe9,0x2d,0x00,0x01,0xeb,0x01,0x00,0x50,0xe3,0x00,0x40,0xa0,0xe1,
 0xf8,0x80,0xbd,0x18,0xba,0x01,0x00,0xeb,0x01,0x00,0x50,0xe3,0x29,0x00,0x00,0x0a};
static const unsigned char grid_near_code[32]={0xf8,0x40,0x2d,0xe9,0xf1,0xff,0x00,0xeb,0x01,0x00,0x50,0xe3,0x00,0x40,0xa0,0xe1,
 0xf8,0x80,0xbd,0x18,0x7e,0x01,0x00,0xeb,0x01,0x00,0x50,0xe3,0x3c,0x00,0x00,0x0a};
static const unsigned char grid_set_code[32]={0xf0,0x41,0x2d,0xe9,0x9e,0xff,0x00,0xeb,0x01,0x00,0x50,0xe3,0x00,0x40,0xa0,0xe1,
 0xf0,0x81,0xbd,0x18,0x2b,0x01,0x00,0xeb,0x01,0x00,0x50,0xe3,0x38,0x00,0x00,0x0a};
static const unsigned char active_set_code[16]={0x10,0x3d,0x05,0xe3,0x20,0x32,0x40,0xe3,0x00,0x00,0x83,0xe5,0x1e,0xff,0x2f,0xe1};
static const unsigned char grid_mode_set_code[20]={0x1c,0x31,0x0b,0xe3,0x22,0x32,0x40,0xe3,0x38,0x25,0x01,0xe3,0x02,0x00,0x83,0xe7,0x1e,0xff,0x2f,0xe1};
#define STOCK_ACTIVE_DECK 0x2205d10u              /* Ui_getActiveDeck 0xf3cc4 */
#define STOCK_GRID_MODE (0x222b11cu+0x1538u)       /* CmnFunc_CmnInfo_GetGridAdjustModeFlg 0x133680 */
static int stock_edit_ready(int what) {
 if(!stock_edits||(what==XZ_SHRT_CMD_CUE_SEEK&&stock_edits<2))return 0;
 if(what==XZ_SHRT_CMD_RATING)return code_is(0xd8660u,rate_code,sizeof rate_code);
 if(what==XZ_SHRT_CMD_GRID)return code_is(0xf3494u,grid_adjust_code,32)&&code_is(0xf35c0u,grid_reset_code,32)&&
  code_is(0xf36b0u,grid_near_code,32)&&code_is(0xf37fcu,grid_set_code,32)&&code_is(0xf3cf4u,active_set_code,16)&&
  code_is(0x13366cu,grid_mode_set_code,20);
 if(what==XZ_SHRT_CMD_CUE_SEEK)return xz_runtime_bench_transport!=NULL;
 return 0;
}
static int run_stock_edit(const struct xz_shrt_command *c) {
 if(c->deck<0||c->deck>=XZ_SHELL_NATIVE_DECKS||!stock_edit_ready(c->kind))return -1;
 if(c->kind==XZ_SHRT_CMD_RATING){
  if(c->value<0||c->value>5)return -1;
  return ((int(*)(int,int,int))(uintptr_t)0xd8660u)(0,(int)c->value,c->deck)==0?0:-1;
 }
 if(c->kind==XZ_SHRT_CMD_GRID){
  uint32_t active,mode;
  if(!word(STOCK_ACTIVE_DECK,&active)||!word(STOCK_GRID_MODE,&mode))return -1;
  ((void(*)(int))(uintptr_t)0xf3cf4u)(c->deck+1);
  if(c->track_id!=XZ_SHRT_GRID_ADJUST)((void(*)(int))(uintptr_t)0x13366cu)(1);
  int rc=-1;
  switch(c->track_id){
  case XZ_SHRT_GRID_ADJUST:rc=((int(*)(int))(uintptr_t)0xf3494u)((int)c->value)?0:-1;break;
  case XZ_SHRT_GRID_RESET:((void(*)(void))(uintptr_t)0xf35c0u)();rc=0;break;
  case XZ_SHRT_GRID_SNAP_CUE:((void(*)(void))(uintptr_t)0xf36b0u)();rc=0;break;
  case XZ_SHRT_GRID_SHIFT:((void(*)(void))(uintptr_t)0xf37fcu)();rc=0;break;
  default:break;
  }
  if(c->track_id!=XZ_SHRT_GRID_ADJUST)((void(*)(int))(uintptr_t)0x13366cu)((int)mode);
  ((void(*)(int))(uintptr_t)0xf3cf4u)((int)active);
  return rc;
 }
 return -1;
}
/* CUE/LOOP LIST: once the loaded track is in, stock's own seek facade moves the deck to the memory point. */
static void cue_seek_step(uint32_t now) {
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  if(!__atomic_load_n(&cue_seek[d].pending,__ATOMIC_ACQUIRE))continue;
  lock_as("cue_seek");
  int go=0;uint32_t ms=cue_seek[d].ms;struct loaded l=read_loaded(d);
  if((int32_t)(now-cue_seek[d].until)>=0)cue_seek[d].pending=0;
  else if(settled(&l)&&l.id==cue_seek[d].track){cue_seek[d].pending=0;go=1;}
  pthread_mutex_unlock(&mutex);
  if(go&&xz_runtime_bench_transport)xz_runtime_bench_transport(d,3,(int32_t)ms);
 }
}
/* ---- TRACK SEARCH on DECK 1/2 over MODERN's list (shell_runtime.h xz_shrt_ts_*). Mutex. ---- */
#ifdef XZ_XP_JOG_TICKS_PER_REV
#define TS_STEP_TICKS ((int32_t)(XZ_XP_JOG_TICKS_PER_REV/8))
#else
#define TS_STEP_TICKS ((int32_t)(6480/8)) /* stock playengine::JogPulse JOG_MAX_COUNT; build.py passes the same */
#endif
/* valid: the deck holds (or is loading) the track this list gave it; only a settled different track clears it.
   from: the track the deck still shows until stock starts the load, from_row its row (TS_NO_ROW: not from this list). */
#define TS_NO_ROW UINT32_MAX
static struct { struct xz_extra_order *order; uint32_t index, track, from, from_row, asked_ms; int slot, valid; } ts_list[XZ_SHELL_NATIVE_DECKS];
static struct xz_shrt_ts_deck ts_deck[XZ_SHELL_NATIVE_DECKS];
/* Counters for the bench (op 31 deck page): keys seen, jog turns seen, jog turns used, loads asked. */
static uint32_t ts_count[XZ_SHELL_NATIVE_DECKS][4];
static int ts_playing[XZ_SHELL_NATIVE_DECKS]; /* the deck played when TRACK SEARCH was pressed */
static uint32_t ts_held_mask; /* atomic: a side with TRACK SEARCH held over MODERN's list takes its jog */
static uint32_t ts_touch_mask; /* atomic: platter top (0x4306) pressed while TRACK SEARCH was held over MODERN's list */
static struct { int pending; uint32_t track, until; } ts_play[XZ_SHELL_NATIVE_DECKS];
static struct { int pending, playing, slot, posted; uint32_t id, posted_ms, posted_id, posted_row; } ts_post[XZ_SHELL_NATIVE_DECKS];
static void ts_forget_locked(int d) { xz_extra_order_release(ts_list[d].order);memset(&ts_list[d],0,sizeof ts_list[d]); }
/* A MODERN LOAD to DECK 1/2 from a list: keep that list (the order the worker built for it) for TRACK SEARCH. */
static void ts_remember_locked(int d, const struct xz_shell_action *a) {
 if(d<0||d>=XZ_SHELL_NATIVE_DECKS)return;
 dbl[d].stage=DBL_OFF; /* the DJ chose another track */
 memset(&ts_post[d],0,sizeof ts_post[d]);ts_post[d].posted_row=TS_NO_ROW;
 __atomic_store_n(&ts_play[d].pending,0,__ATOMIC_RELEASE);
 ts_forget_locked(d);
 if(browse_source<0)return;
 struct list_slot *ls=&lists[shown_list(NULL)];
 uint32_t row=a->value>0?(uint32_t)a->value-1:UINT32_MAX;
 if(!(ls->built==ls->wanted||ls->keep_shown)||ls->source!=browse_source||
    !xz_extra_order_matches(ls->order,browse_source+1,usb[browse_source].generation,row,(uint32_t)a->id))return;
 xz_extra_order_retain(ls->order);
 {struct loaded was=read_loaded(d);ts_list[d].from=settled(&was)?was.id:0;ts_list[d].asked_ms=now_ms();}
 ts_list[d].from_row=ts_post[d].posted_row=TS_NO_ROW;
 ts_list[d].order=ls->order;ts_list[d].index=row;ts_list[d].track=(uint32_t)a->id;ts_list[d].slot=browse_source;ts_list[d].valid=1;
}
static uint32_t ts_row_id(const void *ctx, uint32_t row) { return xz_extra_order_id(ctx,row); }
/* The list is the deck's only while the deck holds the track MODERN (or TRACK SEARCH) loaded from it, from the same
   stick: a track loaded any other way (CLASSIC's browser, a linked player) keeps stock's own TRACK SEARCH. */
static void ts_view_locked(int d, struct xz_shrt_ts_list *l) {
 memset(l,0,sizeof *l);
 const struct xz_extra_order *o=ts_list[d].order;int slot=ts_list[d].slot;
 if(!o||slot<0||slot>=XZ_SHMEDIA_SLOTS||!usb[slot].generation||xz_extra_order_generation(o)!=usb[slot].generation)return;
 struct loaded now=read_loaded(d);
 /* A deck still loading keeps the last answer: right after a step (or stock's own back-to-start reload) the next
    press or jog turn must still move through the list (unit, 2026-11-25: back twice and held + jog failed). */
 /* Until stock starts a load asked for (3 s), the deck still shows the track it is leaving. */
 int leaving=ts_post[d].pending||(ts_list[d].from&&now.id==ts_list[d].from&&(uint32_t)(now_ms()-ts_list[d].asked_ms)<3000u);
 uint32_t row=ts_list[d].index;
 if(settled(&now)&&!leaving){
  /* Stock refused the load (LOAD LOCK on a playing deck), or has not come to it: the deck still holds the row it had, so
     the list goes on from there. The row asked for is kept, in case it still comes. */
  int stays=now.id!=ts_list[d].track&&now.id==ts_list[d].from&&ts_list[d].from_row!=TS_NO_ROW;
  if(stays)row=ts_list[d].from_row;
  ts_list[d].valid=(stays||now.id==ts_list[d].track)&&deck_slot(d,&now)==slot;
 }
 if(!ts_list[d].valid)return;
 l->known=1;l->index=row;l->count=xz_extra_order_count(o);l->id=ts_row_id;l->ctx=o;
}
/* mutex held. The deck plays, or will once the track TRACK SEARCH loaded is in. */
static int ts_deck_playing(int d) {
 return ((model.deck[d].known&K(PLAYING))&&model.deck[d].playing)||__atomic_load_n(&ts_play[d].pending,__ATOMIC_ACQUIRE);
}
/* Stock's own TRACK SEARCH is at work on the deck: its key is down or not yet read as up (PnlCom_RcvTrackSearch's record,
   0x2249590 + deck*84: +8 the back key, +32 the state), or its task still loads the current track again (0x2229ac8 +
   deck*32). It refuses a load by id until then (shell_runtime.h xz_shrt_ts_*). The two addresses are read from the literals
   of the functions that decide it; on other code this says no, and the load goes out as before. */
#define TS_STOCK_WAIT_MS 2000u /* a load is posted anyway after this, for stock to answer */
static int ts_stock_busy(int d) {
 uint32_t panel,task,back,state,queued=0,sent=0,run;
 if(!word(0xc7e44u,&panel)||panel!=0x2249590u||!word(0xa9518u,&task)||task!=0x2229ac8u)return 0;
 (void)word(panel+(uint32_t)d*84u+36u,&queued);
 (void)word(panel+(uint32_t)d*84u+40u,&sent);
 return word(panel+(uint32_t)d*84u+8u,&back)&&word(panel+(uint32_t)d*84u+32u,&state)&&word(task+(uint32_t)d*32u,&run)&&
  (back||state||queued||sent||run);
}
static int ts_deck_loading_locked(int d, uint32_t now) {
 struct loaded on=read_loaded(d);
 return ts_post[d].pending||(on.known&&(on.state==7||on.state==9||on.state==2))||
  load_fence_busy_locked(d,now)||deck_engine_loading_locked(d,now);
}
static void ts_act_locked(int d, const struct xz_shrt_ts_out *o, uint32_t now) {
 char text[40];
 if(o->act==XZ_SHRT_TS_END)notice_locked(now,"END OF TRACK LIST");
 else if(o->act==XZ_SHRT_TS_START)notice_locked(now,"START OF TRACK LIST");
 else if(o->act==XZ_SHRT_TS_STEP){
  snprintf(text,sizeof text,"TRACK %u OF %u",(unsigned)o->row+1u,(unsigned)xz_extra_order_count(ts_list[d].order));notice_locked(now,text);
 }else if(o->act==XZ_SHRT_TS_LOAD&&ts_list[d].order){
  uint32_t id=xz_extra_order_id(ts_list[d].order,o->row);int slot=ts_list[d].slot;
  if(!id||slot<0||slot>=XZ_SHMEDIA_SLOTS||!usb[slot].generation)return;
  /* As stock's TRACK SEARCH: a playing deck plays the new track, a paused one waits at its cue (AUTO CUE). */
  struct loaded on=read_loaded(d);
  int playing=ts_deck_playing(d)||(!settled(&on)&&ts_playing[d]); /* a loading deck shows no play state */
  /* The load itself goes out from the owner tick once the deck is not loading (ts_post_locked): MODERN's LOAD
     refuses a loading deck, so a second step right after the first was lost (unit, r108: TRACK SEARCH held + jog
     stopped one row short). Only the latest target is kept; the steps in between never load. */
  int passed=ts_post[d].pending;
  if(!passed)ts_post[d].playing=playing;
  ts_post[d].pending=1;ts_post[d].id=id;ts_post[d].slot=slot;
  __atomic_store_n(&ts_play[d].pending,0,__ATOMIC_RELEASE); /* the track passed on the way does not start first */
  /* What the deck shows until stock starts this load: the track it holds, or the one it is still loading. */
  if(!settled(&on)||(on.id==ts_list[d].track&&!passed)){ts_list[d].from=ts_list[d].track;ts_list[d].from_row=ts_list[d].index;}
  else if(on.id!=ts_list[d].from){ts_list[d].from=on.id;ts_list[d].from_row=TS_NO_ROW;}
  ts_list[d].asked_ms=now;
  ts_list[d].index=o->row;ts_list[d].track=id;ts_list[d].valid=1;
 }
}
int xz_shell_runtime_track_search(uint16_t code, unsigned channel, unsigned op, int32_t delta) {
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)||channel<1||channel>2)return 0;
 int d=(int)channel-1;
 if(code==0x4306){
  /* Stock's Player::touchJog (0x6bef0) ignores platter-top scratch while m_isTrackSearching is set. Here stock does
     not know TRACK SEARCH is held (forward was swallowed, back was released at the first turn), so a platter touch
     begun during the hold is swallowed with its release and never brakes the playing deck. */
  if(op>3)return 0;
  uint32_t bit=1u<<d;
  if(op==0){
   if(!(__atomic_load_n(&ts_held_mask,__ATOMIC_ACQUIRE)&bit))return 0;
   lock_as("track_search");
   struct xz_shrt_ts_list l;ts_view_locked(d,&l);
   int swallow=ts_deck[d].held&&l.known;
   if(swallow)__atomic_or_fetch(&ts_touch_mask,bit,__ATOMIC_ACQ_REL);
   pthread_mutex_unlock(&mutex);
   return swallow;
  }
  if(!(__atomic_load_n(&ts_touch_mask,__ATOMIC_ACQUIRE)&bit))return 0;
  if(op>=2)__atomic_and_fetch(&ts_touch_mask,~bit,__ATOMIC_ACQ_REL);
  return 1;
 }
 if(code==0x4305){if(op!=4||!delta||!(__atomic_load_n(&ts_held_mask,__ATOMIC_ACQUIRE)&(1u<<d)))return 0;}
 else if(code!=0x4212&&code!=0x4213)return 0;
 uint32_t now=now_ms();
 lock_as("track_search");
 struct xz_shrt_ts_list l;ts_view_locked(d,&l);
 struct xz_shrt_ts_out o={0,XZ_SHRT_TS_NONE,0,0};
 ts_count[d][code==0x4305?1:0]++;
 if(code==0x4305){                                      /* never a key: a turn over no list must not end the hold */
  o=xz_shrt_ts_jog(&ts_deck[d],&l,delta,TS_STEP_TICKS,now);ts_count[d][2]+=(uint32_t)o.swallow;
 }else if(op==1)o.swallow=ts_deck[d].swallowed;          /* a hold follows its press */
 else{
  if(op==0){
   ts_playing[d]=ts_deck_playing(d);
   /* A press starts from the row the deck holds; the one stock did not load is given up. */
   if(l.known&&l.index!=ts_list[d].index){ts_list[d].index=l.index;ts_list[d].track=ts_list[d].from;}
  }
  o=xz_shrt_ts_key(&ts_deck[d],&l,code==0x4212,op==0,now);
  if(op==0&&ts_deck[d].held&&!o.swallow&&ts_deck_loading_locked(d,now))ts_deck[d].swallowed=o.swallow=1;
 }
 /* Held over the list until the key is up: a moment without a list (a load on its way) must not end it. */
 if(ts_deck[d].held)__atomic_or_fetch(&ts_held_mask,1u<<d,__ATOMIC_ACQ_REL);
 else __atomic_and_fetch(&ts_held_mask,~(1u<<d),__ATOMIC_ACQ_REL);
 ts_act_locked(d,&o,now);
 if(o.act!=XZ_SHRT_TS_NONE)dirty_flag=1;
 pthread_mutex_unlock(&mutex);
 return o.release?XZ_SHELL_TS_TAKEN_RELEASE:o.swallow;
}
/* Owner tick, mutex held: the row the jog rested on loads. */
static void ts_tick_locked(uint32_t now) {
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  struct xz_shrt_ts_out o=xz_shrt_ts_tick(&ts_deck[d],now);if(o.act)ts_act_locked(d,&o,now);
  /* Post the latest step when the deck is not loading and the last post had 400 ms to start its load. */
  uint32_t state=0;
  if(!ts_post[d].pending)continue;
  /* The previous post must have landed first: the deck settled on it, or 4 s gone. "Not loading" alone read true
     before stock had begun that load, and the next step reached it mid-load and was refused (unit, r117). */
  if(ts_post[d].posted&&(uint32_t)(now-ts_post[d].posted_ms)<4000u){
   struct loaded l=read_loaded(d);
   if(!settled(&l)||l.id!=ts_post[d].posted_id)continue;
  }
  if(!word(TOTAL_WK+0x1610u+(uint32_t)d*0x60u,&state)||state==7||state==9||state==2)continue;
  if(load_fence_busy_locked(d,now)||deck_engine_loading_locked(d,now))continue;
  if((uint32_t)(now-ts_list[d].asked_ms)<TS_STOCK_WAIT_MS&&ts_stock_busy(d))continue;
  int slot=ts_post[d].slot;
  if(slot<0||slot>=XZ_SHMEDIA_SLOTS||!usb[slot].generation){ts_post[d].pending=0;continue;}
  /* A file of a stick listed by folder: its header first (the worker reads it), then the post. */
  if(folder_file(slot,ts_post[d].id)&&!finfo_find(slot,ts_post[d].id)){finfo_ask_locked(slot,ts_post[d].id);continue;}
  /* A row only in Device Library Plus goes to stock's database seam first, as MODERN's LOAD does. */
  struct xz_shrt_command c;const char *why;
  if(native_load_locked(d,slot,ts_post[d].id,now,&c,&why)){ts_post[d].pending=0;notice_locked(now,why);continue;}
  c.value|=XZ_SHRT_LOAD_TS;
  queue_command(&c);ts_count[d][3]++;
  ts_list[d].asked_ms=now;
  ts_play[d].pending=ts_post[d].playing;ts_play[d].track=ts_post[d].id;ts_play[d].until=now+15000u;
  /* The deck shows the track passed on the way until stock starts this load. */
  {struct loaded on=read_loaded(d);if(settled(&on)&&ts_post[d].posted&&on.id==ts_post[d].posted_id){ts_list[d].from=on.id;ts_list[d].from_row=ts_post[d].posted_row;}}
  ts_post[d].pending=0;ts_post[d].posted=1;ts_post[d].posted_ms=now;ts_post[d].posted_id=ts_post[d].id;ts_post[d].posted_row=ts_list[d].index;
 }
}
/* Owner tick, without the mutex: a deck that was playing plays the track TRACK SEARCH loaded, once it is in. */
static void ts_play_step(uint32_t now) {
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  if(!__atomic_load_n(&ts_play[d].pending,__ATOMIC_ACQUIRE))continue;
  lock_as("track_search_play");
  int go=0;struct loaded l=read_loaded(d);
  if((int32_t)(now-ts_play[d].until)>=0)ts_play[d].pending=0;
  else if(settled(&l)&&l.id==ts_play[d].track){ts_play[d].pending=0;go=1;}
  pthread_mutex_unlock(&mutex);
  if(go&&xz_runtime_bench_transport)xz_runtime_bench_transport(d,1,1);
 }
}
/* ---- Instant Doubles onto DECK 1/2 from DECK 3/4 (manual p.65) ----
   Stock copies the sync master's track (Sentinel, firmware 1.26 0xae324). When DECK 3/4 holds master, stock finds that
   master in its LINK player table without a track and does nothing, so the copy is made here with the calls MODERN already
   makes on these decks: LOAD by id, then stock's seek and play. The deck is set up paused a little ahead of the source,
   so the stick has been read there, and starts about when the source gets there. This tick is not a clock (it follows the
   stock interface's events, tens of ms apart), so the start itself sets the place: PLAY, then a seek to where the source
   is at that moment, both within the audio block they are called in. In that order because a paused stock deck cannot be
   aimed twice: a seek while its pause sounds is rounded down to 294 samples, and PLAY starts at the first seek's place
   anyway (AudiblePause::setPosition 0x7faec, Player::stopAudiblePause 0x60b1c).
   As stock's duplicate does (SyncInfoMgr::prepareDuplicate 0x54b2c, setDuplicateComplete 0x54c48), SYNC is on while the
   copy is made, so it takes the master's tempo, and then goes back to what it was; stock keeps the tempo without it.
   Reverse and loops are not copied, as on the player. */
#define DBL_LEAD_MS 300u     /* the seek's read from the stick has this long before the deck starts */
#define DBL_OFF_MS 60        /* a source (or this deck) farther than this from the plan is aimed at again */
#define DBL_TRIES 4
#define DBL_SAME_SPEED .0002f /* 0.02 % */
static struct xz_extra_decks dbl_view; /* owner tick only */
static uint32_t dbl_now(void) { return (uint32_t)(mono_us()/1000u); } /* the clock DECK 3/4 positions are stamped in */
static int software_master(void) {
 for(int i=0;i<XZ_EXTRA_DECKS;i++)if(xz_sync_link_runtime_master_committed&&xz_sync_link_runtime_master_committed(i))return i;
 return -1;
}
static void double_ask_locked(int d, int soft) {
 memset(&dbl[d],0,sizeof dbl[d]);dbl[d].soft=soft;dbl[d].until=dbl_now()+5000u;
 __atomic_store_n(&dbl[d].stage,DBL_ASKED,__ATOMIC_RELEASE);
}
int xz_shell_runtime_double(int deck) {
 if((unsigned)deck>=XZ_SHELL_NATIVE_DECKS||!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)||!load_enabled||!has(G_LOAD)||
    !xz_runtime_bench_transport||!xz_extra_decks_snapshot)return 0;
 int soft=software_master();
 if(soft<0)return 0;
 lock_as("double");double_ask_locked(deck,soft);pthread_mutex_unlock(&mutex);
 return 1;
}
static void double_end_locked(int d, const char *why) { dbl[d].stage=DBL_OFF;if(why)notice_locked(now_ms(),why); }
/* Where the source plays at now, ahead ms later; the running loop is folded in. 0 while a playing source has no fresh
   position. */
static int double_source_ms(const struct xz_extra_deck *x, uint32_t now, uint32_t ahead, double *out) {
 double at=x->elapsed_ms;
 if(!xz_extra_project_ms_limit(x,now,150u,&at)&&x->playing)return 0;
 if(x->playing)at+=(double)ahead*(x->timeline.moving?x->timeline.rate_ppm/1e6:1.+x->tempo_x100/1e4);
 if(x->loop.active&&x->loop.out_ms>x->loop.in_ms&&at>=x->loop.out_ms)at=x->loop.in_ms+fmod(at-x->loop.in_ms,(double)x->loop.out_ms-x->loop.in_ms);
 *out=at<0?0:at>INT32_MAX?INT32_MAX:at;
 return 1;
}
static int double_near(double a, double b) { return fabs(a-b)<=DBL_OFF_MS; }
/* One step for deck d; x is the source, NULL when it cannot be read. Returns the stock transport operation to run with
   *value (3 seek, 1 play from there), or 0. double_did_locked hears how it went. */
static int double_step_locked(int d, const struct xz_extra_deck *x, uint32_t now, int32_t *value) {
 struct loaded l=read_loaded(d);
 if((int32_t)(now-dbl[d].until)>=0){
  char text[48];snprintf(text,sizeof text,"DECK %d DID NOT LOAD THE TRACK",d+1);
  double_end_locked(d,dbl[d].stage==DBL_ASKED?text:NULL);return 0; /* a posted LOAD that failed is reported by its own check */
 }
 if(!x||!x->loaded||!x->track_id||x->source<1||x->source>XZ_SHMEDIA_SLOTS||
    (dbl[d].stage!=DBL_ASKED&&x->timeline.load_revision!=dbl[d].revision)){
  double_end_locked(d,dbl[d].stage==DBL_ASKED?"DOUBLES: MASTER TRACK NOT READY":"DOUBLES SOURCE CHANGED");return 0;
 }
 if(dbl[d].stage==DBL_ASKED){
  int slot=x->source-1;
  if(!l.known||l.state==7||l.state==9)return 0;
  if(!usb[slot].generation||usb[slot].generation!=(uint32_t)x->timeline.media_generation){double_end_locked(d,"USB SOURCE CHANGED: SELECT TRACK AGAIN");return 0;}
  if(folder_file(slot,x->track_id)&&!finfo_find(slot,x->track_id)){finfo_ask_locked(slot,x->track_id);return 0;}
  struct xz_shrt_command c;const char *why;
  if(native_load_locked(d,slot,x->track_id,now_ms(),&c,&why)){double_end_locked(d,why);return 0;}
  ts_post[d].pending=ts_play[d].pending=cue_seek[d].pending=fload[d].pending=0;
  queue_command(&c);
  dbl[d].id=x->track_id;dbl[d].kind=c.device_kind;dbl[d].revision=x->timeline.load_revision;
  dbl[d].until=now+10000u;dbl[d].stage=DBL_LOADING;return 0;
 }
 int here=settled(&l)&&l.id==dbl[d].id&&l.device_kind==dbl[d].kind;
 double at;
 if(dbl[d].stage==DBL_LOADING){
  /* The same track may be on the deck already: it has to be seen leaving first. */
  if(l.known&&!here)dbl[d].away=1;
  if(!here||!dbl[d].away)return 0;
  dbl[d].until=now+DBL_TRIES*DBL_LEAD_MS+1500u;
 }else{
  if(!here){double_end_locked(d,NULL);return 0;}   /* another LOAD took the deck */
  if((int32_t)(now-dbl[d].start)<0||!double_source_ms(x,now,0,&at))return 0;
  struct xz_arcade_track_clock clock={0};
  int read=xz_native_position_clock_read_timed(plain_read,NULL,(unsigned)d,&clock,NULL,NULL);
  int off=(read&&!double_near(clock.position_ms,dbl[d].target))||x->playing!=dbl[d].playing||
   !double_near(at,dbl[d].playing?dbl[d].target+(double)(uint32_t)(now-dbl[d].start)*(1.+x->tempo_x100/1e4):dbl[d].target);
  if(!off||dbl[d].started||dbl[d].tries>=DBL_TRIES){
   if(!x->playing){double_end_locked(d,NULL);return 0;}
   *value=(int32_t)lround(at);return 1;
  }
 }
 if(!double_source_ms(x,now,DBL_LEAD_MS,&at))return 0;
 dbl[d].playing=x->playing;dbl[d].start=now+DBL_LEAD_MS;
 *value=dbl[d].target=(int32_t)lround(at);
 return 3;
}
static void double_did_locked(int d, int operation, int rc) {
 if(rc)return;                       /* refused (a key held on the deck): the next tick tries again until dbl.until */
 if(operation==1)dbl[d].stage=DBL_OFF;
 else{dbl[d].stage=DBL_AIMED;dbl[d].tries++;}
}
/* Lend SYNC to the copy: only where the deck does not have it and does not run at the master's speed already. */
static void double_sync_take(int d, const struct xz_extra_deck *x) {
 struct xz_arcade_track_clock clock={0};
 dbl_sync[d].speed=(float)(1.+x->tempo_x100/1e4);
 if(dbl_sync[d].held||!xz_runtime_deck_sync||!xz_native_position_clock_read_timed(plain_read,NULL,(unsigned)d,&clock,NULL,NULL)||
    fabsf(clock.speed-dbl_sync[d].speed)<DBL_SAME_SPEED||xz_runtime_deck_sync(d,-1)!=0||xz_runtime_deck_sync(d,1)!=0)return;
 dbl_sync[d].held=1;dbl_sync[d].ending=0;
}
/* The copy is over, one way or another: SYNC goes back off once the deck has the tempo, or after a second. */
static void double_sync_return(int d, uint32_t now) {
 struct xz_arcade_track_clock clock={0};
 if(!dbl_sync[d].ending){dbl_sync[d].ending=1;dbl_sync[d].until=now+1000u;}
 int same=xz_native_position_clock_read_timed(plain_read,NULL,(unsigned)d,&clock,NULL,NULL)&&fabsf(clock.speed-dbl_sync[d].speed)<DBL_SAME_SPEED;
 if(!same&&(int32_t)(now-dbl_sync[d].until)<0)return;
 dbl_sync[d].held=0;(void)xz_runtime_deck_sync(d,0);
}
/* Owner tick, without the mutex. */
static void doubles_step(void) {
 int seen=0;
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  if(dbl_sync[d].held&&!__atomic_load_n(&dbl[d].stage,__ATOMIC_ACQUIRE))double_sync_return(d,dbl_now());
  if(!__atomic_load_n(&dbl[d].stage,__ATOMIC_ACQUIRE))continue;
  if(!seen)seen=xz_extra_decks_snapshot(&dbl_view)?1:-1;
  lock_as("double");
  int32_t value=0;int landed=dbl[d].stage==DBL_LOADING;const struct xz_extra_deck *x=&dbl_view.deck[dbl[d].soft];
  int operation=dbl[d].stage?double_step_locked(d,seen>0?x:NULL,dbl_now(),&value):0;
  int started=dbl[d].started;uint32_t id=dbl[d].id;
  pthread_mutex_unlock(&mutex);
  if(!operation)continue;
  if(landed)double_sync_take(d,x);
  /* A start is PLAY and the seek behind it; a seek refused after PLAY is made again next tick, to the place of then. */
  int rc=0;
  if(operation==1&&!started){rc=xz_runtime_bench_transport(d,1,2);started=!rc;}
  if(!rc)rc=xz_runtime_bench_transport(d,3,value);
  lock_as("double");if(dbl[d].stage&&dbl[d].id==id){dbl[d].started=started;double_did_locked(d,operation,rc);}pthread_mutex_unlock(&mutex);
  if(debug){char line[120];snprintf(line,sizeof line,"SHELL_DOUBLES: deck=%d from=%d track_id=%u operation=%d value=%d result=%d",
   d+1,(int)(x-dbl_view.deck)+3,id,operation,(int)value,rc);xz_log(line);}
 }
}
/* Owner tick, mutex held: LOAD's second press in MODERN, once the load of the first one is over (dup_wait). */
static void dup_wait_locked(uint32_t now) {
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  uint32_t state=0;
  if(!dup_wait[d].armed||(uint32_t)(now-dup_wait[d].at)<600u)continue;
  if((uint32_t)(now-dup_wait[d].at)>4000u){dup_wait[d].armed=0;continue;}
  if(word(TOTAL_WK+0x1610u+(uint32_t)d*0x60u,&state)&&state!=7&&state!=9){
   dup_wait[d].armed=0;
   int soft=xz_runtime_bench_transport&&xz_extra_decks_snapshot&&load_enabled&&has(G_LOAD)?software_master():-1;
   if(soft>=0){double_ask_locked(d,soft);continue;}
   struct xz_shrt_command c={XZ_SHRT_CMD_DUPLICATE,d,0,0,0,now,0};queue_command(&c);
  }
 }
}
#include "bench_keys.h"
#pragma weak xz_bench_keys_quiesce
#pragma weak xz_bench_keys_tick
static uint32_t bench_gate,bench_active;
int xz_shell_runtime_bench_gate(int on){
 __atomic_store_n(&bench_gate,on!=0,__ATOMIC_SEQ_CST);
 if(on)return 1;
 for(unsigned i=0;i<1000;i++){
  /* Quiet also means no bench beat-jump job is still queued for UiMain (it calls back into this library). */
  if(!__atomic_load_n(&bench_active,__ATOMIC_SEQ_CST))return xz_bench_keys_quiesce?xz_bench_keys_quiesce(1000):1;
  usleep(1000);
 }
 return 0;
}
/* HISTORY for decks 3/4 (owner rule: the stick's own HISTORY, never a list of ours). Stock's registerer calls
   ui::DbProxy::reqRegHistory(channel 1/2, music_id by value) from its UI timer after a minute of play; this is
   the same call from the same thread, for the side's software deck. DbProxy posts it through
   db::DbIF::play_history (message 0x426 to the database task), which skips it when the stock deck on that side
   reports play status 5 or the jailbreak flag. Prologue read on the verified 1.26 rbp. */
static const unsigned char history_code[16]={0x01,0x30,0x40,0xe2,0xf0,0x41,0x2d,0xe9,0x01,0x00,0x53,0xe3,0x08,0xd0,0x4d,0xe2};
static struct xz_shrt_history history[XZ_EXTRA_DECKS];
static struct xz_extra_decks history_snapshot; /* owner tick only */
#pragma weak xz_shell_model_time_modes
static uint32_t history_polled_ms;
static uint32_t side_seeded[XZ_EXTRA_DECKS]; /* route epoch whose AUTO CUE / MASTER TEMPO came from the stock side */
static uint32_t time_seeded_epoch;
static int prev_native_remain[XZ_SHELL_NATIVE_DECKS];
static uint32_t native_time_override_ms;
void xz_shell_runtime_native_time_override(uint32_t monotonic_ms) {
 __atomic_store_n(&native_time_override_ms,monotonic_ms?monotonic_ms:1u,__ATOMIC_RELEASE);
}
struct xz_history_proof { uint32_t posted, refused, guard_failed, last_track, last_deck, gated, last_status, last_jailbreak; };
__attribute__((visibility("default"),used)) struct xz_history_proof xz_mods_history_proof_v1;
/* TAG TRACK for DECK 3/4 (owner rule: the stick's own TAG LIST). Stock's own database service tags by track id
   (command 0x3002, the request stock's TAG TRACK sends for decks 1/2, captured on the unit); stockdb.c is a client
   of it the way stock's own tasks are. The request blocks for up to a few seconds, so it runs on a short-lived
   normal-priority thread; the owner tick shows the result. One job at a time. */
#include "stockdb.h"
#pragma weak xz_stockdb_tagged
#pragma weak xz_stockdb_tag
static int tag_job_busy,tag_job_result; /* atomics: result 1 tagged, 2 tag removed, -1 failed */
struct tag_job { int slot; uint32_t track; };
static void *tag_job_run(void *arg) {
 struct tag_job j=*(struct tag_job *)arg;free(arg);
 int tagged=xz_stockdb_tagged?xz_stockdb_tagged(XZ_STOCKDB_DIR,j.slot,j.track):-9,result=-1;
 if(tagged>=0&&!xz_stockdb_tag(XZ_STOCKDB_DIR,j.slot,j.track,!tagged))result=tagged?2:1;
 char line[120];
 snprintf(line,sizeof line,"SHELL_TAG_TRACK: slot=%d track_id=%u was_tagged=%d result=%d",j.slot,j.track,tagged,result);
 xz_log(line);
 __atomic_store_n(&tag_job_result,result,__ATOMIC_RELEASE);__atomic_store_n(&tag_job_busy,0,__ATOMIC_RELEASE);
 return NULL;
}
static void tag_extra_locked(uint32_t now,int d) {
 /* Off unless XZ_MODS_STOCKDB=1 until the unit shows the client cannot disturb stock's own deck loads (native
    stream report, round 7: one player kept stock LOADs in LOADING after a tag job; one refused the connection). */
 {const char *on=getenv("XZ_MODS_STOCKDB");if(!on||strcmp(on,"1")){notice_locked(now,"TAG TRACK: NOT YET FOR DECKS 3 AND 4");return;}}
 const struct xz_extra_deck *x=&extra.deck[d];
 int slot=x->loaded?xz_stockdb_slot(stock_port_of(x->source)+1):-1;
 if(slot<0||!x->track_id){notice_locked(now,"LOAD A TRACK TO TAG IT");return;}
 if(__atomic_exchange_n(&tag_job_busy,1,__ATOMIC_ACQ_REL))return;
 struct tag_job *j=malloc(sizeof *j);pthread_t t;pthread_attr_t a;
 if(j){j->slot=slot;j->track=x->track_id;}
 if(!j||pthread_attr_init(&a)){free(j);__atomic_store_n(&tag_job_busy,0,__ATOMIC_RELEASE);return;}
 pthread_attr_setdetachstate(&a,PTHREAD_CREATE_DETACHED);
 (void)pthread_attr_setstacksize(&a,256u*1024u);
 if(pthread_create(&t,&a,tag_job_run,j)){free(j);__atomic_store_n(&tag_job_busy,0,__ATOMIC_RELEASE);}
 pthread_attr_destroy(&a);
}
/* Runs in both interfaces, every 250 ms, from the snapshot history_tick just took. */
static void jog_art_tick(int snapshot_ok) {
 if(!xz_jog_display_runtime_set_artwork||!xz_shart_file)return;
 for(int d=0;d<XZ_EXTRA_DECKS;d++){
  const struct xz_extra_deck *x=&history_snapshot.deck[d];
  if(!snapshot_ok&&++jog_art[d].missed<4)continue; /* one contended read is not an unload */
  if(snapshot_ok)jog_art[d].missed=0;
  int slot=x->source-1;
  uint64_t media=x->timeline.media_generation;
  /* Unloaded, or its stick is gone: free the picture. */
  if(!x->loaded||!x->track_id||!x->jog_content_epoch||slot<0||slot>=XZ_SHMEDIA_SLOTS||!media||media!=xz_extra_source_generation(slot+1)){
   (void)xz_jog_display_runtime_set_artwork(d,NULL,NULL,0);   /* returns at once when already empty */
   jog_art[d].content=0;continue;
  }
  int same=jog_art[d].content==x->jog_content_epoch&&jog_art[d].source==x->source&&jog_art[d].media==media;
  unsigned purge=__atomic_load_n(&jog_art_purge[slot],__ATOMIC_ACQUIRE);
  unsigned library=__atomic_load_n(&jog_art_library[slot],__ATOMIC_ACQUIRE);
  if(same&&jog_art[d].purge==purge&&(!jog_art[d].none||jog_art[d].library==library))continue;
  if(!same){(void)xz_jog_display_runtime_set_artwork(d,NULL,NULL,0);jog_art[d].content=0;}
  if(pthread_mutex_trylock(&mutex))continue;                  /* a frame is being drawn: next tick */
  /* The library may still be loading: keep asking until this stick's export is there. */
  int asked=0,none=0;
  if(usb[slot].lib&&usb[slot].generation&&usb[slot].generation==media&&usb[slot].root[0]&&art_ctx){
   const struct xz_shlib_track *t=xz_shlib_track(usb[slot].lib,x->track_id);
   uint64_t cookie[2]={(uint64_t)(uint32_t)x->source<<32|x->jog_content_epoch,media};
   none=!t||!t->artwork_path;
   asked=none||xz_shart_file(art_ctx,d,slot,usb[slot].root,xz_shlib_text(usb[slot].lib,t->artwork_path),cookie)!=-2;
  }
  pthread_mutex_unlock(&mutex);
  if(asked){jog_art[d].content=x->jog_content_epoch;jog_art[d].source=x->source;jog_art[d].media=media;jog_art[d].purge=purge;jog_art[d].library=library;jog_art[d].none=none;}
 }
}
static void history_tick(uint32_t now) {
 {int r=__atomic_exchange_n(&tag_job_result,0,__ATOMIC_ACQ_REL);
  if(r){lock_as("tick");notice_locked(now_ms(),r==1?"TAGGED":r==2?"TAG REMOVED":"TAG LIST NOT REACHABLE");pthread_mutex_unlock(&mutex);}}
 if(now-history_polled_ms<250u)return;
 history_polled_ms=now;
 int snapshot_ok=xz_extra_decks_snapshot&&xz_extra_decks_snapshot(&history_snapshot);
 if(!snapshot_ok)memset(&history_snapshot,0,sizeof history_snapshot);
 jog_art_tick(snapshot_ok);
 for(int d=0;d<XZ_EXTRA_DECKS;d++){
  const struct xz_extra_deck *x=&history_snapshot.deck[d];
  int source=x->loaded?x->source:0;
  if(!xz_shrt_history_step(&history[d],x->loaded&&x->playing,source,x->track_id,now))continue;
  if(source>=1&&source<=XZ_SHMEDIA_SLOTS&&!pthread_mutex_trylock(&mutex)){
   played_add(source-1,x->track_id);slots_dirty=1;dirty_flag=1;pthread_mutex_unlock(&mutex);
  }
  /* Stock writes the history of the sticks it works from, by port. */
  source=stock_port_of(source);if(!source)continue;
  int guard=code_is(0x2af84c,history_code,16),rc=-1;
  /* play_history's own gate, read the way its getters read it (g_CmnSystemInfo + side*0x50: +0x3134 play
     status, +0x314c jailbreak flag). Stock skips status 5 or flag 1 and still answers "posted". */
  uint32_t status=UINT32_MAX,jail=UINT32_MAX;
  (void)word(0x222b11cu+(uint32_t)d*0x50u+0x3134u,&status);(void)word(0x222b11cu+(uint32_t)d*0x50u+0x314cu,&jail);
  if(guard){
   /* music_id {node 0 = this player, device kind 2 USB1 / 3 USB2, 1, 0, export.pdb track id}, as for LOAD. */
   unsigned char id[8]={0,(unsigned char)(source+1),1,0};uint32_t lo,hi;
   memcpy(id+4,&x->track_id,4);memcpy(&lo,id,4);memcpy(&hi,id+4,4);
   rc=((int(*)(int,uint32_t,uint32_t))(uintptr_t)0x2af84c)(d+1,lo,hi);
  }
  struct xz_history_proof *p=&xz_mods_history_proof_v1;
  if(!guard)p->guard_failed++;else if(rc)p->posted++;else p->refused++;
  if(guard&&(status==5||jail==1))p->gated++;
  p->last_track=x->track_id;p->last_deck=(uint32_t)d+3u;p->last_status=status;p->last_jailbreak=jail;
  char line[200];
  snprintf(line,sizeof line,"SHELL_HISTORY: deck=%d channel=%d track_id=%u device_kind=%d guard=%d result=%d stock_status=%u jailbreak=%u%s",
   d+3,d+1,x->track_id,source+1,guard,rc,status,jail,status==5||jail==1?" skipped_by_stock_gate":"");
  xz_log(line);
 }
 /* AUTO CUE and MASTER TEMPO (owner decision 2026-11-25): stock keeps both per deck across power-off (manual
    pp.42, 117); decks 3/4 have no slot of their own, so each takes the stock deck of its side once per route
    start (a new DECK 3/4 instance), after which the DJ's presses rule. */
 uint32_t epoch=xz_extra_decks_epoch?xz_extra_decks_epoch():0;
 if(!epoch||!history_snapshot.route_up)return;
 /* TIME MODE (manual p.42; MYSETTING2.DAT player.time_mode): stock persists TIME MODE across power-off and applies
    MYSETTING2.DAT to channels 1 and 2, whereas decks 3/4 have no stock setting slot. Seed decks 3/4 from stock on
    every route start (in CLASSIC and MODERN alike via xz_shell_model_time_modes), and follow later device-wide
    stock TIME MODE changes (MYSETTING2.DAT load or unshifted TIME MODE press) while preserving per-deck
    SHIFT+TIME MODE overrides. */
 {
  int native_remain[XZ_SHELL_NATIVE_DECKS]={0,0};
  int have_time=xz_shell_model_time_modes&&xz_shell_model_time_modes(model_read,native_remain);
  if(!have_time){
   lock_as("tick");
   if((model.deck[0].known&K(TIME_MODE))&&(model.deck[1].known&K(TIME_MODE))){
    native_remain[0]=model.deck[0].time_mode==XZ_SHELL_TIME_REMAIN;
    native_remain[1]=model.deck[1].time_mode==XZ_SHELL_TIME_REMAIN;
    have_time=1;
   }
   pthread_mutex_unlock(&mutex);
  }
  if(have_time){
   if(time_seeded_epoch!=epoch){
    int all_ok=1;
    for(int d=0;d<XZ_EXTRA_DECKS;d++){
     const struct xz_extra_deck *x=&history_snapshot.deck[d];
     struct xz_extra_deck_event tm={.deck=d,.kind=XZ_EXTRA_IN_MODE_SET,.pressed=1,.hot_cue=XZ_EXTRA_MODE_REMAIN*2+!!native_remain[d]};
     if(x->remain!=!!native_remain[d]&&!xz_extra_deck_input(&tm))all_ok=0;
    }
    if(all_ok){
     time_seeded_epoch=epoch;
     prev_native_remain[0]=native_remain[0];prev_native_remain[1]=native_remain[1];
    }
   }else if(native_remain[0]!=prev_native_remain[0]||native_remain[1]!=prev_native_remain[1]){
    uint32_t ov=__atomic_load_n(&native_time_override_ms,__ATOMIC_ACQUIRE);
    int per_deck=ov&&(uint32_t)(now-ov)<1500u;
    if(!per_deck&&native_remain[0]==native_remain[1]){
     int all_ok=1;
     for(int d=0;d<XZ_EXTRA_DECKS;d++){
      const struct xz_extra_deck *x=&history_snapshot.deck[d];
      struct xz_extra_deck_event tm={.deck=d,.kind=XZ_EXTRA_IN_MODE_SET,.pressed=1,.hot_cue=XZ_EXTRA_MODE_REMAIN*2+!!native_remain[0]};
      if(x->remain!=!!native_remain[0]&&!xz_extra_deck_input(&tm))all_ok=0;
     }
     if(all_ok){prev_native_remain[0]=native_remain[0];prev_native_remain[1]=native_remain[1];}
    }else{
     prev_native_remain[0]=native_remain[0];prev_native_remain[1]=native_remain[1];
    }
   }
  }
 }
 for(int d=0;d<XZ_EXTRA_DECKS;d++){
  if(side_seeded[d]==epoch)continue;
  int known,auto_cue,mt;
  lock_as("tick");
  known=(model.deck[d].known&K(AUTO_CUE))&&(model.deck[d].known&K(MASTER_TEMPO));
  auto_cue=model.deck[d].auto_cue;mt=model.deck[d].master_tempo;
  pthread_mutex_unlock(&mutex);
  if(!known)continue;
  const struct xz_extra_deck *x=&history_snapshot.deck[d];
  struct xz_extra_deck_event a={.deck=d,.kind=XZ_EXTRA_IN_MODE_SET,.pressed=1,.hot_cue=XZ_EXTRA_MODE_AUTO_CUE*2+!!auto_cue};
  int ok=x->auto_cue==!!auto_cue||xz_extra_deck_input(&a);
  if(ok&&x->master_tempo!=!!mt){
   struct xz_extra_deck_event m={.deck=d,.kind=XZ_EXTRA_IN_MASTER_TEMPO,.pressed=1};
   ok=xz_extra_deck_input(&m);m.pressed=0;if(ok)(void)xz_extra_deck_input(&m);
  }
  if(!ok)continue;
  side_seeded[d]=epoch;
  char line[120];
  snprintf(line,sizeof line,"SHELL_SIDE_FOLLOW: deck=%d from_deck=%d auto_cue=%d master_tempo=%d epoch=%u",d+3,d+1,!!auto_cue,!!mt,epoch);
  xz_log(line);
 }
}
#include "bench_adapter.h"
static void cancel_deferred_native_locked(void) {
 struct xz_shrt_command drop;
 while(xz_shrt_queue_pop(&queue,&drop)){}
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){
  __atomic_store_n(&dbl[d].stage,DBL_OFF,__ATOMIC_RELEASE);
  dup_wait[d].armed=0;
  memset(&ts_deck[d],0,sizeof ts_deck[d]);
  ts_post[d].pending=ts_post[d].posted=0;
  __atomic_store_n(&ts_play[d].pending,0,__ATOMIC_RELEASE);
  __atomic_store_n(&cue_seek[d].pending,0,__ATOMIC_RELEASE);
  fload[d].pending=load_check[d].pending=load_again[d].pending=0;
  load_fence[d].active=0;engine_busy_since[d]=0;
 }
 __atomic_store_n(&ts_held_mask,0u,__ATOMIC_RELEASE);
 __atomic_store_n(&ts_touch_mask,0u,__ATOMIC_RELEASE);
}
void xz_shell_runtime_owner_tick(void) {
 SYO_INC(OWNER_TICK);
 int off=xz_mods_is_off&&xz_mods_is_off();
 if(!__atomic_load_n(&enabled,__ATOMIC_ACQUIRE)||off){
  for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++)if(dbl_sync[d].held){dbl_sync[d].held=0;(void)xz_runtime_deck_sync(d,0);} /* CLASSIC or MODS OFF took over mid-copy */
  if(off&&!pthread_mutex_trylock(&mutex)){cancel_deferred_native_locked();pthread_mutex_unlock(&mutex);}
  SYO_INC(OWNER_DISABLED);SYO_REC(OWNER,2,0,0,0);return;
 }
 SYO_INC(OWNER_ENABLED);
 if(xz_bench_control_tick&&__atomic_load_n(&bench_gate,__ATOMIC_SEQ_CST)){
  __atomic_add_fetch(&bench_active,1u,__ATOMIC_SEQ_CST);
  if(__atomic_load_n(&bench_gate,__ATOMIC_SEQ_CST))xz_bench_control_tick(bench_apply,NULL);
  if(__atomic_load_n(&bench_gate,__ATOMIC_SEQ_CST)&&xz_bench_keys_tick)xz_bench_keys_tick();   /* op 21's release when due */
  __atomic_sub_fetch(&bench_active,1u,__ATOMIC_SEQ_CST);
 }
 uint32_t now=now_ms();
 ts_play_step(now);cue_seek_step(now);doubles_step();
 SYO_REC(OWNER,2,1,1,now);
 struct xz_shrt_command commands[XZ_SHRT_QUEUE];unsigned n=0;int pump=0;
 /* A frame holds the lock for its render; the tick tries again on the next native event. */
 if(pthread_mutex_trylock(&mutex)){
  SYO_INC(OWNER_BUSY);__atomic_add_fetch(&sec.tick_busy,1,__ATOMIC_RELAXED);
  native_sync_refresh_contended();return;
 }
 SYO_INC(OWNER_LOCKED);
 __atomic_store_n(&lock_holder,"tick",__ATOMIC_RELAXED);
 sec.ticks++;
 hold_tick_locked(now,owns_now(last_input.eligible,last_input.theme));
 int cable_back=cable_tick_locked(now);
 ts_tick_locked(now);
 fload_sweep_locked(now);
 dup_wait_locked(now);
 struct { int due,tries,attempt,ts;uint32_t id,before,generation;uint8_t kind; } due_checks[XZ_SHELL_NATIVE_DECKS];
 memset(due_checks,0,sizeof due_checks);
 for(int k=0;k<XZ_SHELL_NATIVE_DECKS;k++){
  if(load_check[k].pending&&(int32_t)(now-load_check[k].at)>=0){
   due_checks[k].due=1;due_checks[k].id=load_check[k].id;due_checks[k].before=load_check[k].before;due_checks[k].kind=load_check[k].device_kind;
   due_checks[k].tries=load_check[k].tries;due_checks[k].attempt=load_check[k].attempt;due_checks[k].ts=load_check[k].ts;due_checks[k].generation=load_check[k].generation;
   load_check[k].pending=0;
  }
  if(load_again[k].pending&&(int32_t)(now-load_again[k].at)>=0){
   load_again[k].pending=0;load_again[k].command.at_ms=now;(void)xz_shrt_queue_push(&queue,&load_again[k].command);
  }
 }
 while(n<XZ_SHRT_QUEUE&&xz_shrt_queue_pop(&queue,&commands[n]))n++;
 for(unsigned i=0;i<n;i++)if(commands[i].kind==XZ_SHRT_CMD_LOAD)native_sync_load_locked(commands[i].deck);
 native_sync_refresh_locked();
 /* Off screen, stock may not flip at all; keep checking the way back from here. */
 if(refreshed&&xz_shrt_handoff_yields(&handoff)&&candidate(last_input.eligible,last_input.theme)&&now-last_refresh_ms>=100u){
  refresh_locked(now,&last_input);
  if(owns_now(last_input.eligible,last_input.theme))dirty_flag=1;
 }
 /* The receiver pumps the shell while it owns the screen. If no frame was asked
    for in 500 ms, ask stock for one repaint, at most once a second. */
 if(owns_flag&&now-last_call_ms>500u&&now-last_pump_ms>=1000u){pump=1;last_pump_ms=now;sec.pump++;}
 /* The first frame. MODERN takes the screen inside a frame (set_owns in xz_shell_runtime_frame), and until it has it,
    only a paint inside a stock Flip asks for one. Stock flips only what it draws, and since the partial flips
    (xz_classic_flip.h) a flip that reaches no control paints at most every 100 ms. When stock's last flips at boot
    came before the shell was eligible, or within 100 ms of such a paint, and stock then had nothing more to draw (no
    track, nobody touching), nothing asked again: the unit stood in CLASSIC with the mods' top bar until a control
    was touched. So while MODERN is chosen and has never had the screen, and no frame was asked for in 500 ms, ask
    stock for the same repaint, at most once a second. It ends for good with the first frame MODERN draws. */
 {
  static int owned_once;static uint32_t waiting_from;
  if(owns_flag)owned_once=1;
  if(!waiting_from)waiting_from=now?now:1u;
  if(!owned_once&&__atomic_load_n(&interface_modern,__ATOMIC_ACQUIRE)&&now-waiting_from>500u&&now-last_call_ms>500u&&
     now-last_pump_ms>=1000u){pump=1;last_pump_ms=now;sec.pump++;}
 }
 roll_second(now);
 pthread_mutex_unlock(&mutex);
 cable_sides(cable_back);
 for(unsigned i=0;i<n;i++){
  const struct xz_shrt_command *c=&commands[i];
  struct loaded before={0,0,0,0};
  struct native_sync_load_boundary boundary={0};
  if(c->kind==XZ_SHRT_CMD_LOAD&&(unsigned)c->deck<2){
   lock_as("tick");before=read_loaded(c->deck);native_sync_observe_locked(c->deck,&before);pthread_mutex_unlock(&mutex);
  }
  int lslot=c->kind==XZ_SHRT_CMD_LOAD?load_slot(c):-1;
  int rc=c->kind==XZ_SHRT_CMD_LOAD&&lslot<0?
   LOAD_SOURCE_CHANGED:run_command(c,&boundary);
  uint32_t latency=now-c->at_ms;
  lock_as("tick");
  struct xz_shell_proof *p=&xz_mods_shell_proof_v1;
  p->last_command=(uint32_t)c->kind;p->last_command_result=(uint32_t)rc;
  if(rc)p->commands_refused++;else p->commands_run++;
  if(latency>p->command_latency_max_ms&&latency<60000u)p->command_latency_max_ms=latency;
  if(c->kind==XZ_SHRT_CMD_LOAD)native_sync_load_result_locked(c->deck,&boundary,rc);
  if(c->kind==XZ_SHRT_CMD_LOAD&&!rc){
   load_check[c->deck].pending=1;load_check[c->deck].id=c->track_id;load_check[c->deck].device_kind=c->device_kind;
   load_check[c->deck].before=before.known?before.id:UINT32_MAX;load_check[c->deck].at=now_ms()+1000u;load_check[c->deck].tries=0;
   load_check[c->deck].attempt=(int)(c->value&~XZ_SHRT_LOAD_TS);load_check[c->deck].ts=(int)(c->value&XZ_SHRT_LOAD_TS);load_check[c->deck].generation=c->media_generation;
   if(!(c->value&~XZ_SHRT_LOAD_TS))load_again[c->deck].pending=0;   /* the DJ chose again */
   deck_origin_forget(c->deck); /* the same id can come from another stick now */
   /* The worker reads the new track's wave while the deck loads it. */
   if(lslot>=0){
    hint[c->deck].pending=1;hint[c->deck].slot=lslot;hint[c->deck].id=c->track_id;hint[c->deck].posted_us=mono_us();
    hint[c->deck].media=usb[lslot].media;
    xz_wake_set(&wake);
   }
  }else if(c->kind==XZ_SHRT_CMD_UTILITY){
   if(rc){util.set_fails++;notice_locked(now_ms(),XZ_SHUT_NOTE_FIRMWARE);}else util.sets++;
   util.poll_now=1;
  }else if(c->kind==XZ_SHRT_CMD_LOAD&&rc==LOAD_DECK_LOADING&&(c->value&XZ_SHRT_LOAD_TS)){
   if(ts_post[c->deck].posted&&ts_post[c->deck].posted_id==c->track_id){
    ts_post[c->deck].posted=0;
    if(!ts_post[c->deck].pending){
     ts_post[c->deck].pending=1;
     __atomic_store_n(&ts_play[c->deck].pending,0,__ATOMIC_RELEASE);
    }
   }
  }else if(c->kind==XZ_SHRT_CMD_LOAD){
   char text[48];
   snprintf(text,sizeof text,rc==LOAD_DECK_LOADING?"DECK %d IS STILL LOADING":"DECK %d DID NOT ACCEPT THE LOAD",c->deck+1);
   notice_locked(now_ms(),text);
  }
  dirty_flag=1;
  pthread_mutex_unlock(&mutex);
  if(debug){
   char line[260];
   if(c->kind==XZ_SHRT_CMD_LOAD)
    snprintf(line,sizeof line,"SHELL_COMMAND: kind=%d deck=%d track_id=%u device_kind=%u result=%d reason=%s state_word=%u loaded_before=%u "
     "load_lock_raw=0x%x latency_ms=%u",(int)c->kind,c->deck,c->track_id,(unsigned)c->device_kind,rc,load_reason(rc),
     before.known?before.state:UINT32_MAX,before.known?before.id:UINT32_MAX,debug_load_lock(),latency);
   else if(c->kind==XZ_SHRT_CMD_UTILITY&&c->deck>=0&&c->deck<XZ_SHUT_DEFS){
    const struct xz_shut_def *d=&xz_shut_defs[c->deck];
    int32_t back=d->get&&code_is(d->get,d->get_code,32)?((int(*)(void))(uintptr_t)d->get)():INT32_MIN;
    snprintf(line,sizeof line,"SHELL_UTILITY: item=%s arg=%d index=%d result=%d readback=%d applied_live=%d trial=%d latency_ms=%u",
     d->key,(int)c->value,xz_shut_index(d,c->value),rc,(int)back,d->apply!=0,util.trial,latency);
   }
   else snprintf(line,sizeof line,"SHELL_COMMAND: kind=%d deck=%d value=%d result=%d latency_ms=%u",(int)c->kind,c->deck,(int)c->value,rc,latency);
   xz_log(line);
  }
 }
 for(int check_deck=0;check_deck<XZ_SHELL_NATIVE_DECKS;check_deck++)if(due_checks[check_deck].due){
  int check_tries=due_checks[check_deck].tries,check_attempt=due_checks[check_deck].attempt,check_ts=due_checks[check_deck].ts;
  uint32_t check_id=due_checks[check_deck].id,check_before=due_checks[check_deck].before,check_generation=due_checks[check_deck].generation;
  uint8_t check_kind=due_checks[check_deck].kind;
  /* The LOAD request is asynchronous: report what the deck holds a second later. */
  struct loaded l=read_loaded(check_deck);
  int match=l.known&&l.id==check_id&&l.device_kind==check_kind;
  if(debug){
   char line[200];
   snprintf(line,sizeof line,"SHELL_LOAD_CHECK: deck=%d requested_id=%u device_kind=%u loaded_before=%u loaded_id=%u loaded_kind=%u state=%u match=%d",
    check_deck,check_id,(unsigned)check_kind,check_before,l.known?l.id:UINT32_MAX,(unsigned)l.device_kind,l.known?l.state:UINT32_MAX,match);
   xz_log(line);
  }
  int loading=l.known&&(l.state==7||l.state==9);
  lock_as("tick");
  if(!match&&loading&&check_tries<4&&!load_check[check_deck].pending){
   /* Still loading: look again in a second. */
   load_check[check_deck].pending=1;load_check[check_deck].id=check_id;load_check[check_deck].device_kind=check_kind;
   load_check[check_deck].before=check_before;load_check[check_deck].at=now_ms()+1000u;load_check[check_deck].tries=check_tries+1;
   load_check[check_deck].attempt=check_attempt;load_check[check_deck].ts=check_ts;load_check[check_deck].generation=check_generation;
  }else if(!match&&check_kind>=2&&check_kind<=3){
   int cslot=XZ_SHMEDIA_SLOTS-1;
   while(cslot>=0&&usb[cslot].generation!=check_generation)cslot--;
   if(cslot>=0&&usb[cslot].lib&&
      usb_mounted_ms[cslot]&&(uint32_t)(now_ms()-usb_mounted_ms[cslot])<LOAD_STARTING_MS&&
      (!l.known||!l.id||l.state==6||l.state==1)&&check_attempt<LOAD_STARTING_TRIES&&!load_check[check_deck].pending){
    /* The stock player is still starting this USB and dropped the request: ask again shortly. */
    load_again[check_deck].pending=1;load_again[check_deck].at=now_ms()+LOAD_AGAIN_MS;
    load_again[check_deck].command=(struct xz_shrt_command){XZ_SHRT_CMD_LOAD,check_deck,(check_attempt+1)|check_ts,check_id,check_kind,0,check_generation};
    if(!check_attempt){char text[48];snprintf(text,sizeof text,"USB STARTING / DECK %d LOADS WHEN READY",check_deck+1);notice_locked(now_ms(),text);}
   }else{
    char text[48];snprintf(text,sizeof text,"DECK %d DID NOT LOAD THE TRACK",check_deck+1);notice_locked(now_ms(),text);
    /* The stick may be gone or not ready on the deck: look at the mounts now. */
    scan_soon=1;xz_wake_set(&wake);
   }
  }else if(!match){
   char text[48];snprintf(text,sizeof text,"DECK %d DID NOT LOAD THE TRACK",check_deck+1);notice_locked(now_ms(),text);
   /* The stick may be gone or not ready on the deck: look at the mounts now. */
   scan_soon=1;xz_wake_set(&wake);
  }
  pthread_mutex_unlock(&mutex);
 }
 poll_utility(now_ms());
 history_tick(now_ms());
 if(pump)xz_native_skin_request_repaint();
}

static int flag(const char *name) { const char *v=getenv(name);return v&&!strcmp(v,"1"); }
/* Start and stop serialise on lifecycle. Interface changes share this runtime; final shutdown joins
   the control worker, which may be inside a USB read. */
static pthread_mutex_t lifecycle=XZ_MUTEX_INITIALIZER;
static int start_locked(void);
static void stop_locked(void);
int xz_shell_runtime_start(void) { pthread_mutex_lock(&lifecycle);int rc=start_locked();pthread_mutex_unlock(&lifecycle);return rc; }
void xz_shell_runtime_stop(void) { pthread_mutex_lock(&lifecycle);stop_locked();pthread_mutex_unlock(&lifecycle); }
int xz_shell_runtime_follow_interface(int modern) {
 __atomic_store_n(&interface_modern,!!modern,__ATOMIC_RELEASE);
 if(!modern){
  pthread_mutex_lock(&mutex);
  memset(&push_state,0,sizeof push_state);
  if(xz_mods_is_off&&xz_mods_is_off())cancel_deferred_native_locked();
  set_owns(0);
  pthread_mutex_unlock(&mutex);
 }
 /* The shared control worker must keep media incarnations current in CLASSIC too. Drawing still
  * depends on candidate(eligible,theme). No wave request is needed by the native clock publisher. */
 return __atomic_load_n(&enabled,__ATOMIC_ACQUIRE)?0:xz_shell_runtime_start();
}
extern void sh_play_prepare(void) __attribute__((weak));
extern void sh_wave_prepare(void) __attribute__((weak));
static int start_locked(void) {
 if(__atomic_load_n(&enabled,__ATOMIC_ACQUIRE))return 0;
 if(sh_play_prepare)sh_play_prepare();
 if(sh_wave_prepare)sh_wave_prepare();
 /* Load by id is on unless XZ_MODS_SHELL_LOAD_BY_ID=0 (proven on the deck for USB2; see SHELL_LOAD_CHECK). */
 {const char *v=getenv("XZ_MODS_SHELL_LOAD_BY_ID");load_enabled=!(v&&!strcmp(v,"0"));}debug=flag("XZ_MODS_SHELL_DEBUG");{const char *v=getenv("XZ_MODS_STOCK_EDITS");stock_edits=!v?1:!strcmp(v,"0")?0:!strcmp(v,"1")?2:1;}
 next_present=(uint64_t(*)(void))dlsym(RTLD_DEFAULT,"xz_receiver_next_present_us_v1");
 /* calloc: shell_model.c requires zeroed storage. */
 storage=calloc(1,xz_shell_model_storage_size());
 if(!storage){xz_log("FLAGSHIP shell unavailable: no memory for the model");return -1;}
 xz_shell_init(&shell);key_setup_browser=0;note_menu_locked();look_publish_locked();
 display_input_known=0;wave_color_explicit=0;
 memset(&model,0,sizeof model);startup_track_seen=0;model.startup_idle=1;slots_ready=0;slots_dirty=0;memset(&handoff,0,sizeof handoff);memset(&queue,0,sizeof queue);
 model.deck_count=XZ_SHELL_NATIVE_DECKS;extra_reset();memset(&cable,0,sizeof cable);
 memset(position,0,sizeof position);memset(motion,0,sizeof motion);memset(&caution_state,0,sizeof caution_state);
 memset(&load_check,0,sizeof load_check);memset(&contacts,0,sizeof contacts);memset(&push_state,0,sizeof push_state);ui_requests=0;ui_requests_at=0;menu_passed=0;menu_inert=0;notice_pending=0;notice_text[0]=0;
 memset(ts_deck,0,sizeof ts_deck);memset(ts_post,0,sizeof ts_post);memset(ts_play,0,sizeof ts_play);__atomic_store_n(&ts_held_mask,0u,__ATOMIC_RELEASE);__atomic_store_n(&ts_touch_mask,0u,__ATOMIC_RELEASE);
 memset(load_fence,0,sizeof load_fence);memset(engine_busy_since,0,sizeof engine_busy_since);

 for(int k=0;k<L_COUNT;k++)list_reset(&lists[k],k);
 ui_action_count=0;stock_key_pending=-1;push_input=0;
 le_count=0;
 memset(mys,0,sizeof mys);memset(&mys_job,0,sizeof mys_job);memset(mys_state,0,sizeof mys_state);memset(mys_result,0,sizeof mys_result);dj_pick=-1;mys_readonly=!xz_mods_may_write();
 memset(&util,0,sizeof util);memset(cue_cache,0,sizeof cue_cache);memset(&cue_want,0,sizeof cue_want);memset(previews,0,sizeof previews);preview_want.n=0;preview_clock=0;
 memset(stick_was,0,sizeof stick_was);memset(stick_was_hub,0,sizeof stick_was_hub);memset(stick_lingering,0,sizeof stick_lingering);
 util.trial=xz_shut_trial(!xz_mods_may_write(),flag("XZ_MODS_SHELL_UTILITY_WRITES"));util.poll_now=1;
 on_air_word=0;on_air_valid=0;__atomic_store_n(&util_on_air_display,-1,__ATOMIC_RELEASE);__atomic_store_n(&util_jog_ring_indicator,0,__ATOMIC_RELEASE);
 check_guards();
 running=1;
 art_ctx=xz_shart_create?xz_shart_create(artwork_ready_cb,NULL):NULL;
 if(art_ctx&&xz_shart_on_file)xz_shart_on_file(art_ctx,jog_art_ready,NULL);
 memset(jog_art,0,sizeof jog_art);
 shown_art_revision=0;
 memset(row_art_key,0,sizeof row_art_key);memset(deck_art_key,0,sizeof deck_art_key);memset(&highlight_art_key,0,sizeof highlight_art_key);
 openers_start(); /* before the worker's first scan; a slot without a thread is opened by the worker */
 if(XZ_WORKER_CREATE(&worker_thread,worker,NULL)){running=0;openers_stop();free(storage);storage=NULL;xz_log("FLAGSHIP shell unavailable: worker thread");return -1;}
 worker_created=1;
 xz_mods_shell_proof_v1.enabled=1;xz_mods_shell_proof_v1.load_enabled=(uint32_t)load_enabled;
 __atomic_store_n(&enabled,1,__ATOMIC_RELEASE);
 char line[200];
 int util_get=0,util_set=0;
 for(int i=0;i<XZ_SHUT_DEFS;i++){util_get+=util.get_ok[i];util_set+=!xz_shut_reason(&xz_shut_defs[i],util.get_ok[i],util.set_ok[i],0);}
 snprintf(line,sizeof line,"FLAGSHIP shell runtime armed: guards=0x%x load_by_id=%d debug=%d utility=%d/%d read %d writable trial=%d (theme 24 shows it)",
  guards,load_enabled,debug,util_get,XZ_SHUT_DEFS,util_set,util.trial);
 xz_log(line);
 return 0;
}
static void stop_locked(void) {
 if(!__atomic_exchange_n(&enabled,0,__ATOMIC_ACQ_REL))return;
 __atomic_store_n(&look_published,0u,__ATOMIC_RELEASE);
 pthread_mutex_lock(&mutex);running=0;xz_wake_set(&wake);pthread_mutex_unlock(&mutex);
 if(worker_created){pthread_join(worker_thread,NULL);worker_created=0;}
 openers_stop();
 if(art_ctx&&xz_shart_destroy){xz_shart_destroy(art_ctx);art_ctx=NULL;}
 pthread_mutex_lock(&mutex);
 memset(&contacts,0,sizeof contacts);memset(&push_state,0,sizeof push_state);
 set_owns(0);native_sync_clear();
 model.browse=NULL;model.source=NULL;model.info=NULL;model.settings_screen=NULL;model.mods=NULL;model.my_settings=NULL;model.help=NULL;
 for(int k=0;k<L_COUNT;k++){retire_list(lists[k].result);xz_extra_order_release(lists[k].order);lists[k].order=NULL;lists[k].result=NULL;}
 for(int i=0;i<XZ_SHMEDIA_SLOTS;i++){if(usb[i].lib&&retired.libs<RETIRED_LIBS)retired.lib[retired.libs++]=usb[i].lib;usb[i].lib=NULL;}
 for(int i=0;i<XZ_SHMEDIA_SLOTS;i++){free(refs[i].list);refs[i].list=NULL;refs[i].n=0;} /* model.browse is gone: nothing points at them */
 for(int d=0;d<XZ_SHELL_NATIVE_DECKS;d++){ts_forget_locked(d);free_wave(d);prefetch_drop(d);grid_set_locked(d,NULL,0);}
 __atomic_store_n(&ts_held_mask,0u,__ATOMIC_RELEASE);__atomic_store_n(&ts_touch_mask,0u,__ATOMIC_RELEASE);
 for(int i=0;i<XZ_EXTRA_DECKS;i++){free(extra_stem_job[i].ready);memset(&extra_stem_job[i],0,sizeof extra_stem_job[i]);}
 void *grids=grid_retired;grid_retired=NULL;
 for(int i=0;i<XZ_SHMEDIA_SLOTS;i++)analysis_drop(i); /* the worker has stopped: nothing else uses them */
 free(storage);storage=NULL;refreshed=0;slots_ready=0;slots_dirty=0;
 xz_mods_shell_proof_v1.enabled=0;
 pthread_mutex_unlock(&mutex);
 grids_free(grids);drain_retired();
}

int xz_shell_runtime_screen(void) {
 if(!running)return -1;
 if(pthread_mutex_trylock(&mutex))return (int)__atomic_load_n(&xz_mods_shell_proof_v1.screen,__ATOMIC_RELAXED);
 int screen=(int)xz_shell_screen(&shell);
 pthread_mutex_unlock(&mutex);
 return screen;
}

int xz_shell_diary_snapshot(struct xz_diary_view *out) {
 if(!running||pthread_mutex_trylock(&mutex))return 0;
 out->have_decks=1;
 if(xz_diary_error_code)for(unsigned i=0;i<4;i++){
  unsigned code=xz_diary_error_code(model.deck[i].alert.code);if(code)out->error[i]=code;
 }
 for(unsigned i=0;i<2;i++) {
  const struct xz_shell_deck *d=&model.deck[i];
  out->deck_state[i]=!d->loaded?XZ_DIARY_EMPTY:d->playing?XZ_DIARY_PLAYING:XZ_DIARY_PAUSED;
  out->sync_state[i]=!d->sync?XZ_DIARY_OFF:d->sync_status==XZ_SHELL_SYNC_LOCKED?XZ_DIARY_LOCKED:XZ_DIARY_FOLLOWING;
 }
 pthread_mutex_unlock(&mutex);return 1;
}
