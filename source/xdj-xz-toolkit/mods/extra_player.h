// SPDX-License-Identifier: GPL-2.0-only
#ifndef XZ_EXTRA_PLAYER_H
#define XZ_EXTRA_PLAYER_H
/* The DECK 3 / DECK 4 players behind extra_decks.h. Each deck is one state machine run by its own
   worker; input only enqueues. Adapted from VJToolsLibrary tools/xz-four-deck-poc/player.c at commit
   dae68bec (reader cache, linear resampler to 44.1 kHz, submit loop with AGAIN/BUSY/STALE handling).

   EMPTY -> LOADING -> CUED <-> PLAYING -> ENDED, ERROR from LOADING. CUED is paused: at the cue after a
   load or CUE, wherever PLAY paused it otherwise. SAMPLING is CUE held from CUED at the cue: it plays
   until CUE is released, then returns to the cue (the manual's Cue Sampler). */
#include <stdint.h>
#include "ui/beat_jump.h"
#include "extra_decks.h"
#include "extra_cue_store.h"
#include "ram/extra.h"
#include "audio/usb_transport/usb_transport.h"

enum xz_xp_state { XZ_XP_EMPTY, XZ_XP_LOADING, XZ_XP_CUED, XZ_XP_PLAYING, XZ_XP_SAMPLING, XZ_XP_ENDED, XZ_XP_ERROR, XZ_XP_SCRATCHING };

#define XZ_XP_TEMPO_RANGE_X100 1000    /* initial +-10 % */
#define XZ_XP_GAIN 1.0f                /* level against the native decks: one line to match on the deck */
#define XZ_XP_AHEAD_FRAMES 2048u       /* output frames queued in the transport before USB staging takes them */
#ifndef XZ_XP_JOG_TICKS_PER_REV
#define XZ_XP_JOG_TICKS_PER_REV 360    /* reference scale for standalone host fixtures; build.py sets the hardware's 6480 */
#endif
/* Side nudge (outer jog while playing, or any turn in CDJ mode): the stock deck's law, firmware 1.26.
   The platter speed v is in "normal speeds" (1.0 = one turn per XZ_XP_SEARCH_MS_PER_REV, the record's
   33 1/3 rpm; ui::JogSpeedGuesser scales by 1.8 s per rotation). playengine::Player::controlPitchbend
   (0x5f818) bends only above half a normal speed: bend = 0.12 * (|v| - 0.5), signed with the turn and
   negated while playing in reverse; playengine::Tempo::setPitchbend (0x75198) holds it within +-0.42.
   So a gentle nudge (under 0.28 turns a second) bends nothing, one normal speed bends 6 %. The speed is
   estimated from the counts (set per revolution, never per encoder count). */
#define XZ_XP_BEND_DEAD_SPEED 0.5f     /* |v| at or below this: no bend */
#define XZ_XP_BEND_GAIN 0.12f          /* bend per normal speed above the dead zone */
#define XZ_XP_BEND_MAX 0.42f
#define XZ_XP_BEND_SPEED_MAX 8.0f      /* playengine::Player::setJogSpeed holds |v| within 8 */
#define XZ_XP_BEND_DECAY_MS 150u       /* the speed estimate fades out linearly over this after the last tick */
/* Platter speed (normal speeds) each count adds before it decays. At a steady turn the decay balances
   the counts, which leaves the turn rate in normal speeds. */
#define XZ_XP_BEND_SPEED_PER_TICK ((float)XZ_XP_SEARCH_MS_PER_REV/((float)XZ_XP_BEND_DECAY_MS*(float)XZ_XP_JOG_TICKS_PER_REV))
/* A platter released while turning (a backspin) plays on until it rests: no counts for this long. */
#define XZ_XP_COAST_QUIET_MS 40u
/* Fastest platter-top playback, against one revolution per 1.8 s: 8x is about 4.4 turns a second. A
   faster platter is followed late, never short: its motion queues and catches up. */
#ifndef XZ_XP_SCRATCH_RATE_MAX
#define XZ_XP_SCRATCH_RATE_MAX 8.0
#endif
#define XZ_XP_SEARCH_MS_PER_REV 1800   /* paused jog: audio one platter turn moves through */
/* VINYL SPEED ADJUST brake/start time from full speed with the knob fully counterclockwise and fully
   clockwise; the centre is ~300 ms. Provisional until timed against a stock deck. */
#define XZ_XP_SCAN_RATE 4.0            /* SEARCH held during playback: scan speed (provisional; not in the manual) */
#define XZ_XP_TRACK_PREV_MS 500u      /* TRACK SEARCH back twice within this: previous track (provisional) */
/* Super Fast Search (manual p.41, SEARCH held + jog): the play rate per platter revolution a second, kept between
   the SEARCH scan rate and the platter-top maximum (the most a deck worker already renders). A jog still for
   the quiet time returns to normal playback. Provisional: the manual gives no speed. */
#define XZ_XP_FAST_SEARCH_RATE_PER_REV_S 8.0
#define XZ_XP_FAST_SEARCH_WINDOW_MS 100u
#define XZ_XP_FAST_SEARCH_QUIET_MS 150u
/* Stock decks 1/2 with SEARCH held and the jog turning, measured on the unit (2026-11-25, jog packets injected through
   stock's sendKey): speed value 1.0 -> 29-31x, 4.0 -> 85x, the same at 10, 50 and 200 ticks a packet. Linear through
   both: rate = BASE + PER_SPEED * |speed|. Above the renderer's cap the rest of the distance is leapt every LEAP_MS. */
#define XZ_XP_FAST_SEARCH_STOCK_BASE 19.0 /* 11.7 fitted to stock, + 7.3x the leaps lose on the unit (r102: 21.6x vs 29x, 77x vs 84x) */
#define XZ_XP_FAST_SEARCH_STOCK_PER_SPEED 18.3
#define XZ_XP_FAST_SEARCH_STOCK_MAX 120.0
#define XZ_XP_FAST_SEARCH_LEAP_MS 50u
/* Super Fast Track Search (manual p.41, TRACK SEARCH held + jog): platter counts per track step, and how long
   the jog stays still before the deck loads the track it stopped on. Provisional: no stock timing observed. */
#define XZ_XP_TRACK_SEARCH_STEP_TICKS (XZ_XP_JOG_TICKS_PER_REV/8)
#define XZ_XP_TRACK_SEARCH_SETTLE_MS 400u
#define XZ_XP_SYNC_RESNAP_MS 1000u    /* Automatic QUANTIZE re-snaps; explicit SYNC engages bypass this cooldown */
#define XZ_XP_SYNC_OFFSET_MS 2.0      /* a nudge leaving more than this off the beat is kept as an offset (stock S4) */
#define XZ_XP_SYNC_TRIM_RELEASE_MS 250u /* SYNC off: the phase trim fades out over this, no speed step (S2) */
#define XZ_XP_MASTER_HANDOFF_MS 300u  /* a platter-top hold on the master (VINYL), or a paused native master while the
                                         other native deck plays, lasts this long before master passes on */
#define XZ_XP_RAMP_FAST_MS 0
#define XZ_XP_RAMP_SLOW_MS 5540
#define XZ_XP_RETIRE_MS 2000u          /* wave and grid arrays outlive the load that replaced them */
#define XZ_XP_RETIRE_SLOTS 8
#define XZ_XP_QUEUE 64                 /* ordinary FIFO slots; private slots reserve one release per distinct hold */

/* Where the audio goes: the USB transport in the runtime, a fake in host tests. deck 0 = DECK 3. */
struct xz_xp_sink {
 void *ctx;
 /* A running route's instance number, 0 while it is down. Lock-free: input calls it on every key. */
 uint32_t (*link)(void *ctx);
 xz_usb_result (*submit)(void *ctx, uint32_t epoch, int deck, uint32_t generation, const float *stereo, uint32_t frames,
                         uint64_t source_after);
 xz_usb_result (*flush)(void *ctx, uint32_t epoch, int deck, uint32_t *generation);
 xz_usb_result (*position)(void *ctx, uint32_t epoch, xz_usb_position *out);
 /* All operations require the captured route epoch; reject mismatches without mutation. */
 /* First block and generation are published as one transition. Required. */
 xz_usb_result (*transition)(void *ctx, uint32_t epoch, int deck, uint32_t expected_generation,
                            const float *stereo, uint32_t frames, uint64_t source_after,
                            uint32_t *generation);
};
struct xz_xp_env {
 struct xz_xp_sink sink;
 uint32_t (*now_ms)(void);                                         /* monotonic */
 int (*resolve)(int source, uint32_t track_id, struct xz_extra_track *out);  /* NULL: LOAD refused */
 int32_t (*master_bpm)(void);                                      /* NULL: SYNC has no master */
 void (*worker_enter)(int deck); /* Optional; called once inside each owned worker, never by step/input. */
 int (*resolve_checked)(int source, uint32_t track_id, uint64_t media_generation, struct xz_extra_track *out);
 /* Start-up modes. The runtime starts in VINYL mode with QUANTIZE on, as the stock decks do; zero keeps the older
    CDJ-mode, unquantized start for embedders that do not set them. */
 int start_in_vinyl;
 int start_with_quantize;
};

struct xz_xp_players;
#define XZ_XP_HAS_QUANTIZE_GRID 1
/* Unknown or invalid settings inhibit phase alignment while retaining BPM follow. */
/* Publication and admission use the player queue locks, never the UI mutex on a worker. */
void xz_xp_set_performance_settings(struct xz_xp_players *,const struct xz_performance_settings *);
int xz_xp_jump_snapshot(struct xz_xp_players *,int deck,struct xz_jump_snapshot *);
void xz_xp_set_quantize_grid(struct xz_xp_players *,unsigned denominator,int known);
/* Pre-start TIME MODE default (1 = REMAIN, matching Pioneer stock decks; 0 = ELAPSED). Call before xz_xp_start. */
void xz_xp_set_start_remain(struct xz_xp_players *,int on);
/* UTILITY AUTO PLAY MODE (manual pp.40, 120): on, a track played to its end loads and plays the next track of
   the order it was browsed in, from its start, until the last one. Any thread; one atomic store. */
void xz_xp_set_auto_play(struct xz_xp_players *,int on);
/* UTILITY LOAD LOCK (manual p.120; stock default UNLOCK): on, a playing deck refuses a new track across
   LOAD, Instant Doubles, TRACK SEARCH and Pro DJ Link. Any thread; one atomic store. */
void xz_xp_set_load_lock(struct xz_xp_players *,int on);
int xz_xp_deck_load_locked(const struct xz_xp_players *,int deck);
/* UTILITY HOT CUE AUTO LOAD (manual p.55), as the stock getter returns it. Until set: rekordbox SETTING, the stock
   default. OFF: a load leaves the pads empty (HOT CUE CALL still calls the stored cues). ON: every load and track
   search calls the track's hot cues up. rekordbox SETTING: only tracks rekordbox flagged, and not on a track search
   (TRACK SEARCH, Super Fast Track Search, AUTO PLAY MODE). Any thread; one atomic store. */
#define XZ_XP_HOT_CUE_AUTO_LOAD_OFF 0
#define XZ_XP_HOT_CUE_AUTO_LOAD_ON 1
#define XZ_XP_HOT_CUE_AUTO_LOAD_LIBRARY 2
void xz_xp_set_hot_cue_auto_load(struct xz_xp_players *,int mode);
/* UTILITY AUTO CUE LEVEL getter value: 0..7 = -78..-36 dB in 6 dB steps, 8 MEMORY. Lock-free. */
void xz_xp_set_auto_cue_level(struct xz_xp_players *,int raw);
/* UTILITY VINYL SPEED ADJUST mode (manual p.120; stock UiGetUtilVinylAdjust / PlayEngine):
   0 = TOUCH & RELEASE (default: decelerates on touch/pause, accelerates on release/play),
   1 = TOUCH (decelerates on touch/pause; release/play is instant),
   2 = RELEASE (touch/pause is instant; accelerates on release/play). Any thread; one atomic store. */
#define XZ_XP_VINYL_SPEED_TOUCH_RELEASE 0
#define XZ_XP_VINYL_SPEED_TOUCH 1
#define XZ_XP_VINYL_SPEED_RELEASE 2
void xz_xp_set_vinyl_speed_mode(struct xz_xp_players *,int mode);
/* Seed a deck's VINYL SPEED ADJUST knob position (-SPAN..+SPAN) from stock at boot until a physical 0x4123 report arrives. */
void xz_xp_seed_vinyl_level(struct xz_xp_players *,int deck,int32_t level);
/* Stock cues this long after the first sample at the AUTO CUE level (measured on the unit, 2026-11-25). */
#define XZ_XP_AUTO_CUE_LAG_MS 22u /* on the untrimmed MP3 timeline (32e13a7f); 47 with the 25 ms trim */
struct xz_stem_media;
/* First frame at or above db dBFS in the first minute of m, decoded from the start; -1 none. Not for real-time threads. */
int64_t xz_xp_first_sound(struct xz_stem_media *m,uint64_t frames,uint32_t rate,int db);
void xz_xp_set_master_observer(struct xz_xp_players *,xz_master_observer);
void xz_xp_set_key_owner_reader(struct xz_xp_players *,int (*)(int,struct xz_key_owner *));
void xz_xp_native_master_selected(struct xz_xp_players *,unsigned native_deck);
struct xz_xp_players *xz_xp_create(const struct xz_xp_env *env);
/* Prepared stems (extra_stems.h). Install before the workers start; without it the decks play their tracks as they are. */
struct xz_xp_stem_service;
void xz_xp_set_stem_service(struct xz_xp_players *, const struct xz_xp_stem_service *);
void xz_xp_destroy(struct xz_xp_players *);
/* The two workers, each calling xz_xp_step for its deck. Without them a test steps by hand. */
int xz_xp_start(struct xz_xp_players *);
void xz_xp_stop(struct xz_xp_players *);
/* One worker pass for one deck: commands, flush, render and submit, publish. */
void xz_xp_step(struct xz_xp_players *, int deck);

/* 1 accepted,0 refused. Every accepted TOUCH/CUE/LOOP_IN/REV or valid pad hold reserves its ordered release
   while the route survives, including under a full ordinary queue. Queued work captures the
   route epoch and arrival time privately; a new route discards stale work and resets holds. */
int xz_xp_input(struct xz_xp_players *, const struct xz_extra_deck_event *);
/* Fills scalar deck state/descriptors and notice; no wave/grid pointers.
   The player object must outlive the call. Route and sides are the caller's. */
void xz_xp_read(struct xz_xp_players *, struct xz_extra_decks *out);
int xz_xp_worker_load(struct xz_xp_players *,struct xz_worker_load out[2]);
#define XZ_XP_HAS_ANALYSIS_HOLD 1
int xz_xp_read_held(struct xz_xp_players *,struct xz_extra_decks *,struct xz_extra_analysis_hold *);
void xz_xp_release_analysis(struct xz_extra_decks *,struct xz_extra_analysis_hold *);
/* One publication trylock; copy at most 512 current-view columns (1536 bytes).
   deck is 0/1. NULL expected begins a read; further chunks require the exact key.
   first==column_count checks the final identity and returns count=0.
   Only OK writes out. No callback or borrowed pointer leaves the owner lock. */
enum xz_extra_wave_copy_result xz_xp_copy_wave(struct xz_xp_players *, int deck,
 const struct xz_extra_wave_key *expected, uint32_t first, struct xz_extra_wave_chunk *out);
uint32_t xz_xp_jog_content_epoch(int deck); /* process-lifetime atomic acquire; 0 invalid/exhausted */
uint32_t xz_xp_revision(const struct xz_xp_players *); /* atomic, no locks/IO */
/* Install only before starting workers. The callback copies a publisher-owned cache; no native I/O. */
void xz_xp_set_native_sync_clock(struct xz_xp_players *,int (*)(struct xz_sync_native_snapshot *));
/* The native master's clock together with the track it plays (the same cache), for Instant Doubles from DECK 1/2.
   Without it Instant Doubles copies the other software deck only. Install only before starting workers. */
struct xz_sync_native_load;
void xz_xp_set_native_source(struct xz_xp_players *,int (*)(struct xz_sync_native_snapshot *,struct xz_sync_native_load *));
/* Install before workers start. Read runs only during load; write must enqueue. */
void xz_xp_set_ram_service(struct xz_xp_players *, const struct xz_ram_player_service *);
void xz_xp_set_source_generation(struct xz_xp_players *, uint64_t (*)(unsigned));
void xz_xp_set_cue_store(struct xz_xp_players *,xz_cue_read_fn,xz_cue_write_fn);
/* USB STOP, or a pull, of the stick in USB slot 1 or 2 (usb_release.h). Each deck gets the request through its
   control queue, after the controls queued before it, whatever the route; its worker then lets go of that stick:
   a deck playing its track from a complete, attached RAM copy plays on and the RAM service closes whatever of the
   stick it still holds (KEPT); any other deck with a track from that stick is unloaded as the stock decks are, and
   its files are closed (UNLOADED). A deck already in its Emergency Loop needs the stick for nothing: its files are
   closed and it loops on (LOOPED). Each deck answers once per request, from its worker, through the callback set
   before the workers start. Returns the number of answers that will follow. Never waits for a worker. */
enum xz_xp_release { XZ_XP_RELEASE_NOTHING, XZ_XP_RELEASE_KEPT, XZ_XP_RELEASE_UNLOADED, XZ_XP_RELEASE_LOOPED };
typedef void (*xz_xp_release_answer)(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what);
void xz_xp_set_release_answer(struct xz_xp_players *, xz_xp_release_answer, void *ctx);
unsigned xz_xp_release_source(struct xz_xp_players *, int slot, uint32_t stop);
/* The same for one stick (usb_stick.h) of the slot, when several share it: a deck whose track or running load is on
   another stick answers NOTHING and is not touched. slot is only what the answer names. Up to XZ_XP_GONE_STICKS
   requests wait per deck; one more is not taken (no answer follows). */
#define XZ_XP_GONE_STICKS 4
unsigned xz_xp_release_stick(struct xz_xp_players *, int slot, const char *stick, uint32_t stop);
/* The same for a stick that was pulled, not stopped or ejected (NULL: every stick of the port): nobody chose to end
   its tracks, so a deck playing one from the stick goes on with its last four beats from memory (LOOPED), as after a
   read failure. Without four beats of history, or not playing, it is unloaded as above. */
unsigned xz_xp_stick_pulled(struct xz_xp_players *, int slot, const char *stick, uint32_t stop);
int xz_xp_needs_native_sync(const struct xz_xp_players *);
int xz_xp_use_native_master(struct xz_xp_players *); /* 1 changed, 0 already native-reference mode */
void xz_xp_notice(struct xz_xp_players *, const char *text);

/* Worker-private state for tests; only while no worker runs. */
struct xz_xp_debug {
 enum xz_xp_state state;
 uint64_t position, cue;               /* source frames */
 uint32_t generation, source_rate;
 unsigned retired;
 double speed;
 uint64_t loop_in, loop_out;
 int loop_active, loop_edit, tempo_range, tempo_reset;
 uint64_t scratch_target;
};
void xz_xp_debug(struct xz_xp_players *, int deck, struct xz_xp_debug *out);
#endif
