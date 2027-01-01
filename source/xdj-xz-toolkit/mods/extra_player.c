// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "diary/diary.h"
/* begin 1: remember this thread's scheduling in saved and drop to normal priority; 0: put it back. Absent in
   host tests. */
extern void xz_extra_thread_load_priority(int begin,int saved[2]) __attribute__((weak));
extern void xz_ram_track_load_begin(void) __attribute__((weak));
extern void xz_ram_track_load_end(void) __attribute__((weak));
/* A load has the stick to itself (ram/budget.h): RAM copies and stem work stand back until it lets go. */
static void stick_claim(int *held){if(!*held&&xz_ram_track_load_begin&&xz_ram_track_load_end){*held=1;xz_ram_track_load_begin();}}
static void stick_let_go(int *held){if(*held){*held=0;xz_ram_track_load_end();}}
#pragma weak xz_diary_busy_begin
#pragma weak xz_diary_busy_end
#pragma weak xz_diary_audio
#pragma weak xz_diary_notice
#pragma weak xz_diary_notice_code
#include "extra_player.h"
#include "extra_stems.h"
#include "extra_timeline_projection.h"
#include "anlz_extra.h"
#include "usb_stick.h"
#include "shell_analysis.h"
#include "audio/stem_media.h"
#include "audio/stretch.h"
#include "key/keyshift.h"
#include "audio/render_load.h"
#ifdef _WIN32
#include <windows.h>
#else
#include "clock_compat.h"
#endif
/* Outside the platform branch: late_trail.h has empty stand-ins off Linux, and the Windows-host test builds
   (tests/verify_sync_engine.py, tests/verify_user_bugs36.py) compile the step that uses them. */
#include "late_trail.h"
#include "xz_thread.h"
extern struct xz_late_trail xz_extra_late_trail[];
/* One timed part of the worker's step, for the stall line (late_trail.h). */
#define XP_PART(n) do{uint64_t part_now=xz_late_us();xz_extra_late_trail[index].part_us[n]=(uint32_t)(part_now-part_at);part_at=part_now;}while(0)
#include "sync_native.h"
#include <pthread.h>
#include "xz_mutex.h"
#include "xz_wake.h"
#include "cue_preread.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#ifdef XZ_XP_SERVICE_PROOF
#include "xp_service_proof.h"
#endif

#define CACHE 4096u
#define PWV7_PER_SECOND 150u
#define EMERGENCY_FRAMES (8u * XZ_USB_RATE)
#define ONE ((uint64_t)1 << 32)
/* A released TOP may finish accepted motion, never indefinitely chase a blocked sink. */
#define SCRATCH_RELEASE_FRAMES 2048u
#define SCRATCH_RELEASE_MS 64u
/* Two full ordinary FIFO drains can wait behind a blocked sink. Beyond this,
   cancel at completed position and require a new contact, never rewrite a turn. */
#define SCRATCH_SEGMENTS (2u * XZ_XP_QUEUE)
/* Process lifetime, independent of any player allocation. One active instance
   owns each deck; constructing another invalidates its predecessor's display. */
_Static_assert(ATOMIC_INT_LOCK_FREE==2&&sizeof(uint32_t)==sizeof(unsigned),"Jog epoch getter must be lock-free");
static _Atomic uint32_t jog_content_epoch[XZ_EXTRA_DECKS]={1,1};
uint32_t xz_xp_jog_content_epoch(int deck){
 return (unsigned)deck<XZ_EXTRA_DECKS?atomic_load_explicit(&jog_content_epoch[deck],memory_order_acquire):0;
}
static uint32_t advance_jog_content_epoch(int deck){
 uint32_t before=xz_xp_jog_content_epoch(deck);
 while(before){
  uint32_t after=before==UINT32_MAX?0:before+1u;
  if(atomic_compare_exchange_weak_explicit(&jog_content_epoch[deck],&before,after,memory_order_acq_rel,memory_order_acquire))return after;
 }
 return 0; /* Exhaustion is permanent, including across player restarts. */
}
struct scratch_segment { uint64_t begin,end; double rate,frames; int direction; };

struct xz_extra_order { atomic_uint refs; int source; uint64_t media_generation; uint32_t count; uint32_t id[]; };
static atomic_uint order_live;
unsigned xz_extra_order_live(void){return atomic_load(&order_live);}
struct xz_extra_order *xz_extra_order_create(int source,uint64_t media_generation,
 const uint32_t *ids,const uint8_t *kinds,uint32_t count,uint8_t track_kind){
 if(source<1||source>XZ_EXTRA_MAX_SOURCES||!media_generation||!ids||!kinds||!count||count>XZ_EXTRA_ORDER_ROWS)return NULL;
 unsigned live=atomic_load(&order_live);
 do {if(live>=XZ_EXTRA_ORDER_SLOTS)return NULL;}while(!atomic_compare_exchange_weak(&order_live,&live,live+1));
 struct xz_extra_order *o=malloc(sizeof *o+(size_t)count*sizeof *ids);
 if(!o){atomic_fetch_sub(&order_live,1);return NULL;}
 atomic_init(&o->refs,1);o->source=source;o->media_generation=media_generation;o->count=count;
 for(uint32_t i=0;i<count;i++)o->id[i]=kinds[i]==track_kind?ids[i]:0;
 return o;
}
void xz_extra_order_retain(struct xz_extra_order *o){if(o)atomic_fetch_add(&o->refs,1);}
void xz_extra_order_release(struct xz_extra_order *o){if(o&&atomic_fetch_sub(&o->refs,1)==1){free(o);atomic_fetch_sub(&order_live,1);}}
uint32_t xz_extra_order_count(const struct xz_extra_order *o){return o?o->count:0;}
uint32_t xz_extra_order_id(const struct xz_extra_order *o,uint32_t row){return o&&row<o->count?o->id[row]:0;}
uint64_t xz_extra_order_generation(const struct xz_extra_order *o){return o?o->media_generation:0;}
int xz_extra_order_matches(const struct xz_extra_order *o,int source,uint64_t generation,uint32_t row,uint32_t id){
 return o&&o->source==source&&o->media_generation==generation&&row<o->count&&o->id[row]&&o->id[row]==id;
}

struct reader {
#ifdef XZ_XP_SERVICE_PROOF
 struct xp_sp_private *sp; uint32_t (*sp_clock)(void);
#endif
 struct xz_stem_media *media;
 uint32_t rate;
 uint64_t frames, begin;
 int cached;
 struct xz_preread *preread;  /* the deck's decoded cue points (cue_preread.h) */
 int64_t media_at;            /* the frame after the last one read from media, or -1 */
 int slot;                    /* the pre-read slot the last read came from, or -1 */
 float pcm[(CACHE + 1) * 2];
};
/* Immutable once published. Readers pin through a held snapshot; time alone is
   not a lifetime guarantee. Collection stays on the player/lifecycle owner. */
struct analysis { struct xz_extra_column *columns; uint32_t count, span_ms, normalization; struct xz_extra_beat *grid; uint32_t grid_count; struct xz_phrase *phrases; uint32_t phrase_count; atomic_uint readers; uint32_t retired_at; struct analysis *dispose_next; };
struct hot { int set; uint64_t at; uint32_t rgb; uint64_t end; int loop; }; /* loop: at..end */
struct memory_point { uint64_t at, end; int loop; uint32_t rgb; int32_t saved_ms,saved_end_ms; char comment[XZ_EXTRA_CUE_COMMENT]; };
/* Accepted output provenance. Worker-owned, bounded, no render-time allocation. */
#define OUTPUT_SPANS 64u
struct key_output { uint32_t revision; int cents; double pitch_rate; enum xz_key_audio_state state; };
/* tempo_step: the part of step set by the tempo (fader or SYNC rate), without a jog bend or the SYNC trim. */
struct output_span { uint64_t begin,end,source,step,loop_in,loop_out,tempo_step; struct key_output key; };
struct motion_span {
 uint64_t begin,end,source,after,loop_in,loop_out;
 double step;uint32_t generation;
};
struct output_history {
 struct output_span span[OUTPUT_SPANS],pending;
 unsigned head,count;
 double rate,beat_age;
 uint64_t completed,completed_source;
 double crossing;
 int32_t beat_ms;
 int32_t crossing_ms;
 int rate_valid,beat_valid,crossing_valid,key_valid;
 struct key_output key;
};
static void output_reset(struct output_history *h){
 h->head=h->count=0;h->completed=0;h->rate_valid=h->beat_valid=h->crossing_valid=h->key_valid=0;
}

static int output_source(const struct output_span *s,uint64_t frame,uint64_t *source){
 if(frame<s->begin||frame>s->end||!s->step)return 0;
 uint64_t n=frame-s->begin;
 if(n>(UINT64_MAX-s->source)/s->step)return 0;
 uint64_t at=s->source+n*s->step;
 if(s->loop_out>s->loop_in&&at>=s->loop_out)
  at=s->loop_in+(at-s->loop_in)%(s->loop_out-s->loop_in);
 *source=at;return 1;
}
static void output_accept(struct output_history *h,uint64_t begin,unsigned frames){
 if(!frames)return;
 struct output_span s=h->pending;s.begin=begin;s.end=begin+frames;
 if(h->count){
  struct output_span *last=&h->span[(h->head+h->count-1)%OUTPUT_SPANS];uint64_t at;
  if(last->end==begin&&last->step==s.step&&last->loop_in==s.loop_in&&last->loop_out==s.loop_out&&
     last->key.revision==s.key.revision&&last->key.cents==s.key.cents&&
     last->key.pitch_rate==s.key.pitch_rate&&last->key.state==s.key.state&&last->tempo_step==s.tempo_step&&
     output_source(last,begin,&at)&&at==s.source&&
     s.end-last->begin<=(UINT64_MAX-last->source)/s.step){last->end=s.end;return;}
 }
 if(h->count==OUTPUT_SPANS){h->head=(h->head+1)%OUTPUT_SPANS;h->count--;}
 h->span[(h->head+h->count++)%OUTPUT_SPANS]=s;
}
/* Invert the actual Q32 motion in a newly completed portion of one span. */
static int output_crossing(const struct output_span *s,uint64_t begin,uint64_t end,double beat,double *crossing){
  if(!s->step||begin<s->begin||end>s->end||begin>end)return 0;
  double step=(double)s->step/(double)ONE;
  double first=(double)s->source/(double)ONE;
  double last=first+(double)(end-s->begin)*step;
  double target=beat;
  if(s->loop_out>s->loop_in&&last>=(double)s->loop_out/(double)ONE){
   double lo=(double)s->loop_in/(double)ONE,hi=(double)s->loop_out/(double)ONE,length=hi-lo;
   if(beat<lo||beat>=hi)return 0;
   target+=floor((last-beat)/length)*length;
  }
  if(target>=first&&target<=last){
   *crossing=(double)s->begin+(target-first)/step;
   return isfinite(*crossing)&&*crossing>=(double)begin&&*crossing<=(double)end;
  }
 return 0;
}

#define SYNC_SEGMENTS 64u
struct sync_segment { uint64_t begin,end; double phase,beat_step,nominal_bps; };
struct sync_clock {
 int available,playing,loop_aligned,manual,loaded;
 int bending; /* manual is a side nudge (jog bend), not a platter-top scratch */
 uint32_t route,load,generation,at_ms;
 uint64_t wire_frame,underrun;
 double phase,beats_per_second,nominal_beats_per_second,period_frames,tempo_bps;
 uint64_t output_frame;
 unsigned segment_count;
 struct sync_segment segment[SYNC_SEGMENTS];
};

/* Only accepted stateful holds reserve an extra slot for their matching release.
   Ordinary traffic cannot consume these slots. All entries still use one FIFO. */
#define RELEASE_SLOTS (8u + XZ_EXTRA_HOT_CUES) /* CUE, TOUCH, LOOP_IN, REV, pads, SEARCH, 4/8BEAT, MT. */
#define MODE_SLOTS 3u
/* One more for a stick that goes (xz_xp_release_source): it never takes a slot the others count on. */
#define SOURCE_SLOTS 1u
#define QUEUE_SLOTS (XZ_XP_QUEUE + RELEASE_SLOTS + MODE_SLOTS + SOURCE_SLOTS)
#define CONTROL_BUDGET (XZ_XP_QUEUE + 3u) /* Preserve the existing per-pass bound. */
/* gone: such an entry carries no deck event; what goes is in the deck's gone list. */
struct queued_control { struct xz_extra_deck_event event; uint32_t epoch, at, master_choice, operator_epoch; struct xz_performance_settings settings; int jump_beats;
 unsigned gone; };
/* A port ("/media/usbN/", every stick on it) or one stick (usb_stick.h) that goes. */
struct gone_stick { int slot, port, pulled; uint32_t stop; char stick[192]; }; /* pulled: nobody asked for it */
static unsigned release_bit(const struct xz_extra_deck_event *e) {
 if(e->kind==XZ_EXTRA_IN_HOT_CUE)
  return e->hot_cue>=0&&e->hot_cue<XZ_EXTRA_HOT_CUES?1u<<(4u+(unsigned)e->hot_cue):0u;
 return e->kind==XZ_EXTRA_IN_CUE?1u:e->kind==XZ_EXTRA_IN_JOG_TOUCH?2u:
        e->kind==XZ_EXTRA_IN_LOOP_IN?4u:e->kind==XZ_EXTRA_IN_REVERSE?8u:
        e->kind==XZ_EXTRA_IN_SEARCH&&e->hot_cue>=0&&e->hot_cue<2?1u<<(4u+XZ_EXTRA_HOT_CUES+(unsigned)e->hot_cue):
        e->kind==XZ_EXTRA_IN_LOOP_4_8?1u<<(6u+XZ_EXTRA_HOT_CUES):
        e->kind==XZ_EXTRA_IN_MASTER_TEMPO?1u<<(7u+XZ_EXTRA_HOT_CUES):0u;
}
/* Both SEARCH buttons' release bits. */
#define SEARCH_BITS (3u<<(4u+XZ_EXTRA_HOT_CUES))
static unsigned release_count(unsigned mask) {
 unsigned count=0;for(;mask;mask&=mask-1)count++;return count;
}
/* The mixed track (extra_stems.h), worker only. The reader's cache keeps the track itself; what an output sample is made
   from is mixed here, a short run at a time, at the exact source frame. Runs last one render block, so nothing
   mixed is older than that. A level the DJ changed moves over STEM_FADE frames as they play, forward or backward:
   while it moves the runs are single frames. */
#define STEM_RUN 128u
#define STEM_FADE 128u            /* 2.9 ms at 44.1 kHz, as decks 1 and 2 (audio/overcue_stream.c STARVE_RAMP_FRAMES) */
#define STEM_RUNS 4u
struct stem_run { uint64_t begin; unsigned count; float pcm[STEM_RUN*2]; };
struct stem_mix {
 struct xz_xp_stem_block block;   /* held only inside render() and step's hint */
 float applied[XZ_XP_STEMS];      /* the levels the last mixed frame had */
 int silent;                      /* the deck stood still: nothing sounds that a change would have to fade from */
 struct stem_run run[STEM_RUNS]; unsigned next;
 uint64_t last;                   /* the frame asked for last: which way the audio runs */
 int back;
 /* The track's own frames the stretcher read last, by the frame it asked for: a level change mixes them again
    without reading the file a second time. */
 float heard[XZ_XP_STEMS];        /* the levels of the stretcher's cached source */
 int64_t raw_first; unsigned raw_count;
 float raw[XZ_STRETCH_SOURCE*2];
 int32_t anchor[XZ_XP_STEM_ANCHORS];unsigned anchors; /* as the stream at anchored was last told them */
 const void *anchored;
};
enum pad_hold { PAD_HOLD_NONE, PAD_HOLD_LOOP, PAD_HOLD_CUE };

struct deck {
#ifdef XZ_XP_SERVICE_PROOF
 struct xp_sp_private sp;
#endif
 int index;
 pthread_mutex_t queue_lock;
 struct queued_control queue[QUEUE_SLOTS];
 unsigned head, count, release_owed;
 unsigned source_queued; /* queue_lock: a stick-gone entry waits in the ring */
 struct gone_stick gone[XZ_XP_GONE_STICKS]; unsigned gone_count; /* queue_lock: what that entry is about */
 unsigned mode_pending[MODE_SLOTS];
 int mode_target[MODE_SLOTS];
 uint32_t queue_epoch;
 struct xz_performance_settings settings; /* queue_lock; copied into every accepted command */
 struct xz_jump_deck_state jump_input; int input_pad_mode; /* queue_lock */
 struct xz_performance_settings command_settings; int command_jump_beats; /* worker only */
 atomic_int published_state;
 atomic_int published_playing;
 /* Worker only below. */
 struct gone_stick going[XZ_XP_GONE_STICKS]; unsigned going_count; /* of the stick-gone entry just taken */
 enum xz_xp_state state;
 struct reader *r;
 uint64_t pos;                      /* render head, source frames x 2^32 */
 uint64_t cue;
 struct hot hot[XZ_EXTRA_HOT_CUES];
 struct hot saved_hot[XZ_EXTRA_HOT_CUES];unsigned called_hot;
 struct xz_shell_hot_name hot_names[XZ_EXTRA_HOT_CUES]; /* the loaded track's, from its analysis */
 struct { int armed, engaged; uint64_t in,out; } active_loop;
 struct { int down,extend;uint32_t at;uint64_t in; } auto_button;
 struct { int active;unsigned head,count,start,length,read;uint64_t after;
  float pcm[EMERGENCY_FRAMES*2]; } emergency;
 int32_t tempo_x100;
 int32_t tempo_position;
 /* Where the hand left the TEMPO slider, from every fader report (also those pickup or SYNC hold back); 0 = the
    centre, deck_select's assumption before the first report. A load after SYNC off plays at it (p.64). */
 int32_t slider_position; float slider_fader; int slider_fader_known;
 float tempo_fader; int tempo_fader_known; /* the hardware fader's -1..1 value behind tempo_position, when known */
 int tempo_range, tempo_reset, vinyl, master_tempo;
 uint32_t tempo_revision;
 struct xz_stretch stretch;
 struct stem_mix stem;const struct xz_xp_stem_service *stems; /* the players' one service, set before the workers start */
 uint64_t stretch_loop_in, stretch_loop_out; /* the loop the stretcher's cached source was read under */
 struct xz_render_load render_load;
 struct xz_key_shift key_probe;
 uint32_t rendered_key_us;
 struct { struct xz_key_shift shift; int desired,engaged,mt_before,target,mode,initialized,ever_rendered,mt_owned,rendered_cents;
  uint32_t revision; struct xz_key_owner target_owner; } key;
 struct {
  enum xz_xp_state resume;
  uint64_t target,group_origin;
  double rate;
  uint32_t at, interval;
  int at_valid, releasing;
  int contact,coasting,platter_known,platter_moving,rested;
  uint32_t released_at,moved_at; /* moved_at: arrival of the last nonzero count */
  uint64_t release_end;
  int64_t ticks;
  struct scratch_segment segment[SCRATCH_SEGMENTS];
  unsigned head,count;
  int overflow,group_open;
  unsigned group_count,pending_segments;
  double group_ticks,offset,carry,pending_offset,pending_carry;
 } scratch;
 struct {
  uint64_t in, out, anchor;
  int has_in, valid, active, edit, held, in_down, in_shift;
  uint32_t edit_at, in_at;
 } loop;
 float bend; uint32_t bend_at;
 /* Pad modes, DIRECTION REV, SLIP and the VINYL SPEED ADJUST ramps (manual pp.42-62). */
 int pad_mode, active_pad, slip_pad;
 int quantize;
 int remain, auto_cue;
 int search;                        /* SEARCH held during playback: +1 forward, -1 back */
 /* Super Fast Search: the jog turned while SEARCH is held (p.41). ticks decay over XZ_XP_FAST_SEARCH_WINDOW_MS. */
 struct { int active; double ticks, rate, excess; uint32_t at, leap_at; } fast_search;
 /* Super Fast Track Search: TRACK SEARCH held, the jog steps target through the saved order (p.41). */
 struct { int held, pending; int32_t ticks; uint32_t target, at; } track_search;
 int ended_playing;                 /* reached the track end while playing forward: AUTO PLAY MODE may go on */
 int loop_pad;                      /* hot cue pad whose loop is playing; its edges follow edits (p.53) */
 uint64_t auto_cue_at;              /* where the track cued at load: TRACK SEARCH back returns here */
 uint32_t track_prev_at; int track_prev_known;
 struct memory_point memory[XZ_SHELL_MEMORY_CUES]; int memory_count;
 int slip_pause;                    /* paused with SLIP + VINYL: the background keeps playing */
 uint32_t sync_snap_at;             /* when SYNC last snapped to the beat (0: never) */
 uint32_t native_idle_since;
 int native_idle_pending,native_idle_deck;
 uint32_t native_idle_identity,native_idle_revision;
 uint32_t native_observed_identity,native_observed_revision,native_observed_choice;
 int native_observed_deck,native_observed_known,native_playing_seen;
 enum pad_hold pad_hold; /* Current action owner; mode selection cannot change it. */
 struct { unsigned held; int latched,latest; uint64_t at; } gate;
 unsigned control_down; /* Physical pad/REV edges, including superseded and inert holds. */
 int reverse, slip, slip_reverse;
 int slip_scratch;   /* p.59 Slip Scratch Play: this platter hold began SLIP's background */
 /* DIRECTION REV with QUANTIZE (p.42): the turn waits for the next beat in the playing direction (stock
    ReverseQuantize::setReverse reserves it). at: that beat, in source frames; slip: a slip reverse. */
 struct { int active, slip; uint64_t at; double period; } rev_rsv;
 /* A loop hot cue pressed mid-beat with QUANTIZE (p.116): its loop starts on the next beat (stock
    LoopQuantize::playHotLoop -> startPlayQuantize). pad: the hot cue; at: that beat. */
 struct { int active, pad; uint64_t at; double period; } hot_rsv;
 struct { int active; uint64_t anchor; uint32_t at; double rate; uint32_t reverse_ms; } slip_bg;
 _Atomic int32_t vinyl_level; /* Physical side setting, independent of route/load ownership. */
 _Atomic int vinyl_level_physical; /* 1 once a physical 0x4123 report has arrived for this side */
 struct { int active, stopping, scratch_brake; double from; uint32_t at, ms; } ramp;
 uint32_t epoch, generation; int need_flush;
 uint64_t submitted;                /* output frames accepted in this generation */
 uint64_t completed;
 struct motion_span motion[OUTPUT_SPANS];unsigned motion_head,motion_count;
 double pending_motion_step; /* signed Q32-derived source frames per output frame */
 uint32_t pending; uint64_t pending_after, block_start; float pcm[XZ_USB_BLOCK_FRAMES * 2];
 uint32_t trace_flags, trace_lead; /* this turn, for the turn trail (late_trail.h) */
 int trace_render, trace_submit; double trace_rate;
 double pending_phase,pending_beat_step,pending_nominal_bps;
 struct output_history output;
 unsigned render_limit;int sync_capture;
 unsigned segment_count;
 struct sync_segment segment[SYNC_SEGMENTS];
 uint64_t heard; uint32_t heard_at; /* last completed source tag, or the position a jump set */
 double heard_rate;
 int timeline_valid, timeline_anchor_valid;
 uint32_t timeline_revision, load_revision;
 int jog_load_pending;
 uint64_t media_generation;
 uint64_t timeline_output_frames, timeline_sink_frame, timeline_wire_completed;
 struct xz_extra_sync sync;
 enum { SYNC_INITIAL_NONE, SYNC_INITIAL_NOW, SYNC_INITIAL_AFTER_COOLDOWN, SYNC_INITIAL_EXPLICIT } sync_initial;
 int sync_hold,sync_rate_active,sync_have_master,sync_lock_count;
 int sync_native_gap_hold, sync_stationary;
 uint32_t sync_measured_at;             /* when the beat error was last measured against the master (0: never) */
 uint32_t master_playing_choice;int master_playing_seen;
 uint32_t handoff_intent_epoch;
 struct xz_master_observation master_actual,tempo_authority;
 int tempo_native_deck;
 double tempo_native_bpm;
 uint32_t tempo_native_identity,tempo_native_revision;
 int sync_master_id;
 enum xz_extra_sync_reason sync_hold_reason;
 uint64_t sync_last_wire;
 uint64_t sync_slave_underrun,underrun;
 uint64_t sync_wire_submitted;
 uint64_t lead_wire_completed;      /* wire_completed_frames of the same observation as sync_wire_submitted */
 uint32_t lead_observed_ms;          /* when that observation was published (wire_observed_at_us), 0 unknown */
 int32_t sync_legacy_bpm;
 uint32_t sync_native_identity,sync_native_source_revision;
 int sync_native_deck;
 unsigned sync_grid_seen,sync_grid_den;
 struct { int have,ready,jump; uint64_t at; double phase,bpm; uint32_t position; } native_phase;   /* jump: the phase did not run on */
 uint64_t sync_native_captured_us;
 double sync_native_bar_phase,sync_native_bpm;
 int sync_native_discontinuous;
 uint32_t sync_choice_seen;
 double sync_rate,sync_trim;
 /* Offset model (stock S4, S7, S8): after a side nudge here or on the master the measured beat offset is
    kept (beats of this grid, within one quantize step) instead of trimmed away; sync.offset shows it. */
 double sync_offset; int sync_offset_adopt;
 double sync_trim_out; uint32_t sync_trim_out_at; /* S2: the trim at SYNC off, fading out */
 /* M4: this deck, as master, held on its platter top since (VINYL). M5: it loaded a track while master. */
 uint32_t master_hold_since; int master_hold_pending,master_load_handoff,native_load_handoff;
 double render_tempo_rate; /* tempo part of the rate of the block being rendered (S8 rule 2) */
 struct sync_clock sync_master_clock;
 struct xz_extra_track track;
 struct xz_extra_order *order;
 uint32_t order_index, order_epoch;
 struct analysis *analysis;
 struct { struct analysis *a; uint32_t at; } retired[XZ_XP_RETIRE_SLOTS];
 struct analysis *retired_overflow;
 unsigned retired_count;
 uint32_t load_seq;
 uint32_t load_waits;               /* the load_seq of a load given to the loader and not taken over yet, or 0 (load_under_way) */
 int stick; /* a load on this deck's own thread has the stick (stick_claim) */
 struct xz_preread preread;
};

#define LOADER_DISPOSE_CAP 8u
struct load_request {
 uint32_t seq;
 struct xz_extra_deck_event event;
 int next, auto_play, doubles, doubles_peer, was_playing;
 uint32_t doubles_source_rev;
 int auto_cue, auto_cue_db, auto_cue_memory_fallback, hot_cue_auto_load_mode;
};
struct prepared_load {
 struct prepared_load *dispose_next;
 uint32_t seq;
 struct xz_extra_deck_event event;
 int ok, aborted, next, auto_play, doubles, doubles_peer, was_playing, saved_cues_invalid;
 uint32_t doubles_source_rev;
 char notice[64];
 struct xz_extra_track track;
 struct xz_stem_media *media;
 uint32_t stem_token; /* prepare()'s, for commit() */
 struct xz_preread_track *preread;
 uint32_t rate;
 uint64_t frames;
 struct analysis *analysis;
 struct hot hot[XZ_EXTRA_HOT_CUES], saved_hot[XZ_EXTRA_HOT_CUES];
 struct xz_shell_hot_name hot_names[XZ_EXTRA_HOT_CUES];
 struct memory_point memory[XZ_SHELL_MEMORY_CUES];
 int memory_count;
 struct { int armed; uint64_t in, out; } active_loop;
 uint64_t cue, auto_cue_at;
 int cached;
 uint64_t cache_begin;
 float cache_pcm[(CACHE + 1) * 2];
#ifdef XZ_XP_SERVICE_PROOF
 unsigned sp_resolver_n;
 int sp_resolver_rc[2];
 uint32_t sp_resolver_begin[2], sp_resolver_end[2];
#endif
};

struct xz_xp_players {
#ifdef XZ_XP_SERVICE_PROOF
 int sp_enabled;uint32_t sp_id;
#endif
 struct xz_xp_env env;
 struct xz_ram_player_service ram;
 uint64_t (*source_generation)(unsigned);
 xz_xp_release_answer release_answer; void *release_context; /* set before the workers start */
 struct deck deck[XZ_EXTRA_DECKS];
 pthread_mutex_t publish_lock;
 struct xz_extra_deck view[XZ_EXTRA_DECKS];
 struct xz_master_observation tempo_view[XZ_EXTRA_DECKS];
 struct analysis *view_analysis[XZ_EXTRA_DECKS]; /* exact view owner, publish_lock */
 struct xz_extra_deck_event duplicate_source[XZ_EXTRA_DECKS]; /* guarded by publish_lock */
 double duplicate_rate[XZ_EXTRA_DECKS]; /* nominal only; same publication lock */
 uint64_t duplicate_loop_in[XZ_EXTRA_DECKS],duplicate_loop_out[XZ_EXTRA_DECKS];
 char notice[64]; uint32_t notice_at, notice_seq;
 pthread_t thread[XZ_EXTRA_DECKS];
 struct worker { struct xz_xp_players *p; int index; } worker[XZ_EXTRA_DECKS];
 int threads;
 atomic_int quit;
 atomic_uint revision;
 atomic_int sync_master; /* requested software index, or -1 for native selection */
 atomic_int native_intent;
 atomic_uint explicit_intent;
 xz_master_observer master_observer;
 int (*key_owner_reader)(int,struct xz_key_owner *);
 atomic_uint key_active; /* Includes requests and the return-to-unity tail. */
 uint32_t key_reserved_us[2]; /* publish_lock; measured allowance until actual blocks arrive. */
 uint32_t master_admitted,admitted_operator,operator_floor,intent_operator,acknowledged_intent; /* publish_lock */
 atomic_uint sync_requests;
 atomic_uint sync_choice_epoch, sync_grid;
 atomic_int auto_play; /* UTILITY AUTO PLAY MODE (manual p.120); OFF, the stock default, until published */
 atomic_int load_lock; /* UTILITY LOAD LOCK (manual p.120); UNLOCK, the stock default, until published */
 atomic_int hot_cue_auto_load; /* UTILITY HOT CUE AUTO LOAD, stored +1 so zero (unset) means the stock default */
 atomic_int auto_cue_level; /* UTILITY AUTO CUE LEVEL getter value +1: 1..8 = -78..-36 dB, 9 MEMORY; 0 unread = MEMORY */
 atomic_int vinyl_speed_mode; /* UTILITY VINYL SPEED ADJUST: 0 TOUCH & RELEASE, 1 TOUCH (pre-poll default), 2 RELEASE */
 int (*native_sync_clock)(struct xz_sync_native_snapshot *);
 int (*native_source)(struct xz_sync_native_snapshot *, struct xz_sync_native_load *);
 xz_cue_read_fn cue_read;xz_cue_write_fn cue_write;
 struct sync_clock clock[XZ_EXTRA_DECKS]; /* copies only, protected by publish_lock */
 xz_usb_position sync_position;
 uint32_t sync_position_route,sync_position_at;
 /* When the transport's completed wire count was current: wire frame W played at about
    wire_origin_ms + W/44.1 ms. A worker sees a new position up to a pass (plus the millisecond
    clock) after the transport published it, so the earliest observation per wire frame is the
    estimate. publish_lock. */
 double wire_origin_ms; uint64_t wire_origin_seen; uint32_t wire_origin_route,wire_origin_at; int wire_origin_valid;
 /* Dedicated normal-priority background loader (active while xz_xp_start threads run). Keeps blocking
    resolver/open/analysis/cue/pre-warm I/O off the RR 59 deck workers so loads never stall playback. */
 pthread_mutex_t loader_lock;
 struct xz_wake loader_wake, loader_done_wake;
 pthread_t loader_thread;
 int loader_running;
 atomic_uint loader_ready[XZ_EXTRA_DECKS];
 atomic_uint loader_cancel[XZ_EXTRA_DECKS];
 atomic_uint loader_dropped[XZ_EXTRA_DECKS]; /* the seq of the last load that ended without a result for the deck */
 struct load_request loader_req[XZ_EXTRA_DECKS];
 int loader_has_req[XZ_EXTRA_DECKS];
 int loader_busy[XZ_EXTRA_DECKS];
 int loader_prereading[XZ_EXTRA_DECKS]; /* loader_lock: what keeps loader_busy is a cue pre-read, not a load */
 int loader_active_source[XZ_EXTRA_DECKS]; /* loader_lock: source of the active load/preread on loader_worker */
 uint32_t loader_active_seq[XZ_EXTRA_DECKS]; /* loader_lock: seq of the active load on loader_worker */
 uint64_t loader_run[XZ_EXTRA_DECKS], loader_run_seq; /* loader_lock: monotonic run token of active loader job */
 char loader_path[XZ_EXTRA_DECKS][192]; /* loader_lock: the file of the load running for the deck, "" not found yet */
 struct loader_abort {
  uint32_t max_seq;
  int slot, port;
  char stick[192];
 } loader_aborts[XZ_EXTRA_DECKS][XZ_XP_GONE_STICKS];
 unsigned loader_abort_count[XZ_EXTRA_DECKS];
 int loader_disposing;
 struct prepared_load *loader_done[XZ_EXTRA_DECKS];
 struct xz_stem_media *loader_dispose;
 struct prepared_load *loader_free_res;
 struct analysis *loader_free_analysis;
 struct deferred_release {
  int deck, slot, port, wait_preread;
  uint32_t stop, wait_req_seq;
  uint64_t wait_run;
  char stick[192];
  enum xz_xp_release what;
  struct xz_preread_track *unhold;
 } loader_releases[32];
 unsigned loader_release_count;
 _Atomic(struct xz_preread_track *) preread_retired; /* from the decks to the loader, which frees them */
 uint64_t preread_serial; /* loader only */
};
#ifdef XZ_XP_SERVICE_PROOF
#include "xp_service_proof.inc"
#else
#define SP_ONLY(x) do{}while(0)
#define SP_POSITION(p,d,q) ((p)->env.sink.position((p)->env.sink.ctx,(d)->epoch,q))
#define SP_READ(r,at,n,pcm) xz_stem_media_read((r)->media,at,n,pcm)
#endif
uint32_t xz_xp_revision(const struct xz_xp_players *p){return p?atomic_load_explicit(&p->revision,memory_order_acquire):0;}
void xz_xp_set_performance_settings(struct xz_xp_players *p,const struct xz_performance_settings *settings){
 if(!p||!settings)return;
 /* Publish to both admission queues as a single revision. No worker acquires UI state. */
 pthread_mutex_lock(&p->deck[0].queue_lock);pthread_mutex_lock(&p->deck[1].queue_lock);
 for(int i=0;i<2;i++)p->deck[i].settings=*settings;
 pthread_mutex_unlock(&p->deck[1].queue_lock);pthread_mutex_unlock(&p->deck[0].queue_lock);
}
int xz_xp_jump_snapshot(struct xz_xp_players *p,int deck,struct xz_jump_snapshot *out){
 if(!p||!out||(unsigned)deck>=2)return 0;
 struct deck *d=&p->deck[deck];pthread_mutex_lock(&d->queue_lock);
 *out=xz_jump_snapshot(&d->settings.jump,d->jump_input.page);
 pthread_mutex_unlock(&d->queue_lock);return 1;
}
void xz_xp_set_quantize_grid(struct xz_xp_players *p,unsigned denominator,int known){
 if(!p)return;
 unsigned value=known&&(denominator==1||denominator==2||denominator==4||denominator==8)?denominator:0;
 unsigned previous=atomic_load_explicit(&p->sync_grid,memory_order_acquire);
 for(;;){
  if(previous==UINT32_MAX||(previous&15u)==value)return;
  unsigned revision=previous>>4;
  unsigned next=revision==UINT32_MAX>>4?UINT32_MAX:((revision+1)<<4)|value;
  if(atomic_compare_exchange_weak_explicit(&p->sync_grid,&previous,next,memory_order_acq_rel,memory_order_acquire))return;
 }
}
void xz_xp_set_hot_cue_auto_load(struct xz_xp_players *p,int mode){
 if(p&&mode>=XZ_XP_HOT_CUE_AUTO_LOAD_OFF&&mode<=XZ_XP_HOT_CUE_AUTO_LOAD_LIBRARY)
  atomic_store_explicit(&p->hot_cue_auto_load,mode+1,memory_order_release);
}
void xz_xp_set_auto_cue_level(struct xz_xp_players *p,int raw){
 if(p&&raw>=0&&raw<=8)atomic_store_explicit(&p->auto_cue_level,raw+1,memory_order_release);
}
void xz_xp_set_vinyl_speed_mode(struct xz_xp_players *p,int mode){
 if(p&&mode>=XZ_XP_VINYL_SPEED_TOUCH_RELEASE&&mode<=XZ_XP_VINYL_SPEED_RELEASE)
  atomic_store_explicit(&p->vinyl_speed_mode,mode,memory_order_release);
}
void xz_xp_seed_vinyl_level(struct xz_xp_players *p,int deck,int32_t level){
 if(!p||(unsigned)deck>=XZ_EXTRA_DECKS)return;
 struct deck *d=&p->deck[deck];
 if(atomic_load_explicit(&d->vinyl_level_physical,memory_order_acquire))return;
 int32_t clamped=level>XZ_EXTRA_TEMPO_SPAN?XZ_EXTRA_TEMPO_SPAN:level<-XZ_EXTRA_TEMPO_SPAN?-XZ_EXTRA_TEMPO_SPAN:level;
 atomic_store_explicit(&d->vinyl_level,clamped,memory_order_relaxed);
}
static int vinyl_mode_touch(const struct xz_xp_players *p){
 return atomic_load_explicit(&p->vinyl_speed_mode,memory_order_acquire)!=XZ_XP_VINYL_SPEED_RELEASE;
}
static int vinyl_mode_release(const struct xz_xp_players *p){
 return atomic_load_explicit(&p->vinyl_speed_mode,memory_order_acquire)!=XZ_XP_VINYL_SPEED_TOUCH;
}
/* Stock playengine::VinylSpeedAdjust::INV_TIME_TBL_ (firmware 1.26, 0x3d2810): 256 knob steps from
   fully counterclockwise (0..11 = 0 ms instant) through center (127/128 = 320/330 ms) to fully clockwise
   (255 = 5540 ms). Linear speed ramp rate = 1 / ms. */
static uint32_t vinyl_ramp_ms(int32_t level){
 static const uint16_t stock_ms[256]={
  0,0,0,0,0,0,0,0,0,0,0,0,10,10,10,10,
  10,10,10,10,10,10,10,10,10,10,20,20,20,20,20,20,
  20,20,20,20,30,30,30,30,30,30,30,30,40,40,40,40,
  40,40,40,50,50,50,50,50,50,50,60,60,60,60,60,60,
  60,70,70,70,80,80,80,80,90,90,90,90,100,100,100,110,
  110,110,110,120,120,120,120,130,130,130,140,140,140,140,150,150,
  150,160,170,170,180,180,190,190,200,200,210,210,220,230,230,240,
  240,250,250,260,260,270,270,280,280,290,300,300,310,310,320,320,
  330,340,360,370,380,390,400,410,420,430,440,450,460,480,490,500,
  510,520,530,540,550,560,570,580,590,610,620,630,640,650,660,670,
  690,710,740,760,780,800,820,850,870,890,910,930,950,980,1000,1020,
  1040,1060,1080,1110,1130,1150,1170,1190,1210,1240,1260,1280,1300,1320,1350,1370,
  1410,1450,1500,1540,1580,1630,1670,1720,1760,1800,1850,1890,1930,1980,2020,2060,
  2110,2150,2190,2240,2280,2320,2370,2410,2450,2500,2540,2590,2630,2670,2720,2760,
  2850,2930,3020,3110,3190,3280,3370,3460,3540,3630,3720,3800,3890,3980,4060,4150,
  4240,4330,4410,4500,4590,4670,4760,4850,4930,5020,5110,5200,5280,5370,5460,5540
 };
 if(level<=-XZ_EXTRA_TEMPO_SPAN)return stock_ms[0];
 if(level>=XZ_EXTRA_TEMPO_SPAN)return stock_ms[255];
 int64_t idx=((int64_t)level+XZ_EXTRA_TEMPO_SPAN)*255+XZ_EXTRA_TEMPO_SPAN;
 idx/=(2*XZ_EXTRA_TEMPO_SPAN);
 if(idx<0)idx=0;
 if(idx>255)idx=255;
 return stock_ms[idx];
}
static uint32_t deck_vinyl_ramp_ms(const struct deck *d){
 return vinyl_ramp_ms(atomic_load_explicit(&d->vinyl_level,memory_order_relaxed));
}
/* Speed multiplier of a running vinyl ramp: 1 at full speed, 0 stopped. */
static double ramp_factor(const struct deck *d,uint32_t now){
 if(!d->ramp.active)return 1.0;
 double moved=d->ramp.ms?(double)(uint32_t)(now-d->ramp.at)/(double)d->ramp.ms:1.0;
 double f=d->ramp.stopping?d->ramp.from-moved:d->ramp.from+moved;
 return f<0.0?0.0:f>1.0?1.0:f;
}
/* Per-block ramp speed multiplier: evaluates at the block midpoint (plus queued lookahead on start ramps
   so the initial prefill blocks accelerate smoothly from rest instead of repeating speed 0). */
static double ramp_render_factor(const struct deck *d,uint32_t now,uint64_t queued_frames){
 if(!d->ramp.active)return 1.0;
 double ahead_ms=(!d->ramp.stopping&&d->ramp.ms)?(double)queued_frames*1000.0/(double)XZ_USB_RATE:0.0;
 double half_block_ms=(double)XZ_USB_BLOCK_FRAMES*500.0/(double)XZ_USB_RATE;
 double moved=d->ramp.ms?((double)(uint32_t)(now-d->ramp.at)+ahead_ms+half_block_ms)/(double)d->ramp.ms:1.0;
 double f=d->ramp.stopping?d->ramp.from-moved:d->ramp.from+moved;
 return f<0.0?0.0:f>1.0?1.0:f;
}
static void ramp_from(struct deck *d,int stopping,int scratch_brake,double from,uint32_t now){
 uint32_t ms=deck_vinyl_ramp_ms(d);
 if(!ms){d->ramp.active=0;d->ramp.scratch_brake=0;return;}
 d->ramp.active=1;d->ramp.stopping=stopping;d->ramp.scratch_brake=scratch_brake;
 d->ramp.from=from<0.0?0.0:from>1.0?1.0:from;
 d->ramp.at=now;d->ramp.ms=ms;
 xz_stretch_reset(&d->stretch);
}
/* AUTO CUE LEVEL (manual p.117): the threshold in dB for -78..-36 dB, or 0 for MEMORY (also while unread). */
static int auto_cue_db(struct xz_xp_players *p){
 int stored=atomic_load_explicit(&p->auto_cue_level,memory_order_acquire);
 return stored>=1&&stored<=8?-78+6*(stored-1):0;
}
/* The first frame whose sample reaches db (dBFS, either channel) in the first minute, by decoding from the start.
   Runs inside load(), which drops the worker to normal priority for the whole load. -1 = none found or unreadable. */
int64_t xz_xp_first_sound(struct xz_stem_media *m,uint64_t frames,uint32_t rate,int db){
 float pcm[1024*2];double threshold=pow(10.0,db/20.0);
 uint64_t limit=(uint64_t)rate*60u;if(limit>frames)limit=frames;
 for(uint64_t at=0;at<limit;at+=1024){
  size_t n=limit-at<1024?(size_t)(limit-at):1024;
  if(xz_stem_media_read(m,(int64_t)at,n,pcm))return -1;
  for(size_t i=0;i<n*2;i++)if(fabs(pcm[i])>=threshold)return (int64_t)(at+i/2);
 }
 return -1;
}
/* What the deck says when xz_stem_media_open_why refuses a track. */
static const char *refused_notice(int why,int next){
 switch(why){
 case XZ_MEDIA_ALAC:return "ALAC NOT SUPPORTED ON DECK 3/4";
 case XZ_MEDIA_HE_AAC:return "HE-AAC NOT SUPPORTED ON DECK 3/4";
 case XZ_MEDIA_AAC_TYPE:return "AAC TYPE NOT SUPPORTED ON DECK 3/4";
 default:return next?"NEXT TRACK CANNOT BE READ":"TRACK CANNOT BE READ";
 }
}
static int hot_cue_auto_load(struct xz_xp_players *p){
 int stored=atomic_load_explicit(&p->hot_cue_auto_load,memory_order_acquire);
 return stored?stored-1:XZ_XP_HOT_CUE_AUTO_LOAD_LIBRARY;
}
void xz_xp_set_auto_play(struct xz_xp_players *p,int on){
 if(p)atomic_store_explicit(&p->auto_play,!!on,memory_order_release);
}
static const char *load_lock_notice(int deck){
 return deck?"LOAD LOCK: DECK 4 IS PLAYING":"LOAD LOCK: DECK 3 IS PLAYING";
}
void xz_xp_set_load_lock(struct xz_xp_players *p,int on){
 if(p)atomic_store_explicit(&p->load_lock,!!on,memory_order_release);
}
int xz_xp_deck_load_locked(const struct xz_xp_players *p,int deck){
 if(!p||(unsigned)deck>=XZ_EXTRA_DECKS||!atomic_load_explicit(&p->load_lock,memory_order_acquire))return 0;
 return atomic_load_explicit(&p->deck[deck].published_playing,memory_order_acquire)!=0;
}
void xz_xp_set_master_observer(struct xz_xp_players *p,xz_master_observer observer){
 if(p&&!p->threads)p->master_observer=observer;
}
void xz_xp_set_native_sync_clock(struct xz_xp_players *p,int (*read)(struct xz_sync_native_snapshot *)){
 if(p&&!p->threads)p->native_sync_clock=read;
}
void xz_xp_set_native_source(struct xz_xp_players *p,int (*read)(struct xz_sync_native_snapshot *,struct xz_sync_native_load *)){
 if(p&&!p->threads)p->native_source=read;
}
void xz_xp_set_ram_service(struct xz_xp_players *p,const struct xz_ram_player_service *ram){
 if(p&&!p->threads)p->ram=ram?*ram:(struct xz_ram_player_service){0};
}
void xz_xp_set_source_generation(struct xz_xp_players *p,uint64_t (*generation)(unsigned)){
 if(p&&!p->threads)p->source_generation=generation;
}
void xz_xp_set_release_answer(struct xz_xp_players *p,xz_xp_release_answer answer,void *context){
 if(p&&!p->threads){p->release_answer=answer;p->release_context=context;}
}
static unsigned release_stick(struct xz_xp_players *p,int slot,int port,int pulled,const char *stick,uint32_t stop){
 if(!p||(slot!=1&&slot!=2)||!stick||!*stick||strlen(stick)>=sizeof ((struct gone_stick *)0)->stick)return 0;
 unsigned asked=0;
 for(int i=0;i<XZ_EXTRA_DECKS;i++){
  struct deck *d=&p->deck[i];
  pthread_mutex_lock(&d->queue_lock);
  /* One entry per deck at most: a second stick joins the entry still waiting, so both are answered from it. */
  if(!d->source_queued&&d->count<QUEUE_SLOTS){
   d->queue[(d->head+d->count)%QUEUE_SLOTS]=(struct queued_control){.at=p->env.now_ms(),.gone=1};
   d->count++;d->source_queued=1;d->gone_count=0;
  }
  if(d->source_queued){
   /* A newer stop of the same port or stick takes the older one's place: only the newest is waited for. */
   unsigned at=0;while(at<d->gone_count&&(d->gone[at].slot!=slot||strcmp(d->gone[at].stick,stick)))at++;
   if(at<XZ_XP_GONE_STICKS){
    int was_pulled=at<d->gone_count&&d->gone[at].pulled;
    d->gone[at]=(struct gone_stick){.slot=slot,.port=port,.pulled=pulled||was_pulled,.stop=stop};
    snprintf(d->gone[at].stick,sizeof d->gone[at].stick,"%s",stick);
    if(at==d->gone_count)d->gone_count++;
    asked++;
   }
  }
  pthread_mutex_unlock(&d->queue_lock);
 }
 return asked;
}
unsigned xz_xp_release_source(struct xz_xp_players *p,int slot,uint32_t stop){
 return release_stick(p,slot,1,0,slot==1?"/media/usb1/":"/media/usb2/",stop);
}
unsigned xz_xp_release_stick(struct xz_xp_players *p,int slot,const char *stick,uint32_t stop){
 return release_stick(p,slot,0,0,stick,stop);
}
unsigned xz_xp_stick_pulled(struct xz_xp_players *p,int slot,const char *stick,uint32_t stop){
 return release_stick(p,slot,!stick,1,stick?stick:slot==1?"/media/usb1/":"/media/usb2/",stop);
}
static void prefault_pages(void *base, size_t bytes) {
 volatile unsigned char *p = (volatile unsigned char *)base;
 for (size_t off = 0; off < bytes; off += 4096u) p[off] = 0;
 if (bytes) p[bytes - 1u] = 0;
}
static __attribute__((noinline)) void prefault_stack(void) {
 unsigned char touch[65536];
 prefault_pages(touch, sizeof touch);
}
static void loader_dispose_media(struct xz_xp_players *p, struct xz_stem_media *media) {
 if (!media) return;
 if (!p->loader_running) { xz_stem_media_close(media); return; }
 pthread_mutex_lock(&p->loader_lock);
 xz_stem_media_dispose_push(&p->loader_dispose, media);
 pthread_mutex_unlock(&p->loader_lock);
 xz_wake_set(&p->loader_wake);
}
static void retire_reader(struct xz_xp_players *p,struct deck *d){
 struct xz_stem_media *media=d->r->media;d->r->media=NULL;d->r->cached=0;d->r->media_at=d->r->slot=-1;
 xz_preread_retire(&d->preread,&p->preread_retired);
 if(!media)return;
 if(p->ram.retire)p->ram.retire(p->ram.context,(unsigned)d->index,media);
 else loader_dispose_media(p,media);
}
void xz_xp_set_cue_store(struct xz_xp_players *p,xz_cue_read_fn read,xz_cue_write_fn write){
 if(p&&!p->threads){p->cue_read=read;p->cue_write=write;}
}
int xz_xp_needs_native_sync(const struct xz_xp_players *p){
 return p&&(p->master_observer||atomic_load(&p->sync_master)<0)&&atomic_load(&p->sync_requests)!=0;
}
static struct xz_master_intent master_intent_locked(const struct xz_xp_players *p){
 int selected=atomic_load(&p->sync_master);
 return (struct xz_master_intent){selected>=0?selected+2:atomic_load(&p->native_intent),
  atomic_load(&p->sync_choice_epoch),atomic_load(&p->explicit_intent),p->intent_operator};
}
static uint32_t observe_operator(struct xz_xp_players *p){
 struct xz_master_observation value={.deck=XZ_MASTER_UNKNOWN};
 return p->master_observer&&p->master_observer(&value)?value.operator_epoch:0;
}
static void consume_operator_locked(struct xz_xp_players *p,uint32_t operator_epoch){
 if(operator_epoch>p->operator_floor)p->operator_floor=operator_epoch;
 if(atomic_load(&p->sync_master)>=0&&p->intent_operator<p->operator_floor){
  atomic_store(&p->sync_master,-1);atomic_store(&p->native_intent,XZ_MASTER_NONE);
  atomic_store(&p->explicit_intent,0);p->intent_operator=p->operator_floor;p->acknowledged_intent=0;
  atomic_fetch_add_explicit(&p->revision,1,memory_order_release);
 }
}
static uint32_t reserve_master_locked(struct xz_xp_players *p,uint32_t operator_epoch){
 uint32_t next=p->master_admitted,applied=atomic_load(&p->sync_choice_epoch);
 if(applied>next)next=applied;
 if(next==UINT32_MAX)return 0;
 p->master_admitted=next+1;p->admitted_operator=operator_epoch;return next+1;
}
static int request_master(struct xz_xp_players *p,int logical,int explicit_choice,uint32_t admitted,uint32_t operator_epoch){
 pthread_mutex_lock(&p->publish_lock);
 consume_operator_locked(p,operator_epoch);
 struct xz_master_intent old=master_intent_locked(p);
 if(admitted){
  if(admitted!=p->master_admitted||!operator_epoch||operator_epoch<p->operator_floor){pthread_mutex_unlock(&p->publish_lock);return 0;}
 }else{
  int pending=p->master_admitted!=old.epoch&&p->admitted_operator&&p->admitted_operator>=p->operator_floor;
  if((!explicit_choice&&(pending||old.deck==logical))||
     (logical==XZ_MASTER_NONE&&old.explicit_choice&&old.deck>=0&&old.deck<2)||
     (logical>=2&&(!operator_epoch||operator_epoch<p->operator_floor||explicit_choice))){
   pthread_mutex_unlock(&p->publish_lock);return 0;
  }
  admitted=reserve_master_locked(p,operator_epoch);
  if(!admitted){pthread_mutex_unlock(&p->publish_lock);return 0;}
 }
 atomic_store(&p->sync_master,logical>=2?logical-2:-1);
 atomic_store(&p->native_intent,logical<2?logical:XZ_MASTER_NONE);
 atomic_store(&p->explicit_intent,!!explicit_choice);atomic_store(&p->sync_choice_epoch,admitted);
 p->intent_operator=operator_epoch;p->acknowledged_intent=0;
 atomic_fetch_add_explicit(&p->revision,1,memory_order_release);
 pthread_mutex_unlock(&p->publish_lock);return 1;
}
void xz_xp_native_master_selected(struct xz_xp_players *p,unsigned native_deck){
 if(p&&native_deck<2)(void)request_master(p,(int)native_deck,1,0,observe_operator(p));
}
static int observation_source_matches(const struct xz_extra_deck *views,
 const struct xz_master_intent *intent,const struct xz_master_observation *actual){
 if(actual->deck<2)return 1;
 if(actual->deck>3||!actual->request_epoch||!actual->lease_generation)return 0;
 const struct xz_extra_deck *v=&views[actual->deck-2];
 return v->loaded&&actual->route_epoch&&actual->load_revision&&actual->transport_generation&&
  v->timeline.route_epoch==actual->route_epoch&&v->timeline.load_revision==actual->load_revision&&
  v->timeline.transport_generation==actual->transport_generation&&
  (intent->deck!=actual->deck||intent->epoch==actual->request_epoch);
}
static void copy_master(struct xz_xp_players *p,struct xz_master_observation *out){
 *out=(struct xz_master_observation){.deck=XZ_MASTER_UNKNOWN};
 struct xz_master_observation value={.deck=XZ_MASTER_UNKNOWN};
 if(!p->master_observer||!p->master_observer(&value)||!value.revision||value.deck<XZ_MASTER_UNKNOWN||value.deck>3||
    (uint32_t)(p->env.now_ms()-value.observed_ms)>XZ_MASTER_MAX_AGE_MS)return;
 pthread_mutex_lock(&p->publish_lock);
 struct xz_master_intent intent=master_intent_locked(p);
 int valid=value.operator_epoch>=p->operator_floor&&observation_source_matches(p->view,&intent,&value);
 if(valid&&value.deck==intent.deck&&value.deck>=0)p->acknowledged_intent=intent.epoch;
 pthread_mutex_unlock(&p->publish_lock);
 if(valid)*out=value;
}
static int observed_selection(const struct xz_master_observation *actual){
 return actual->deck>=2?actual->deck-2:actual->deck>=0?-1:actual->deck==XZ_MASTER_EXTERNAL?-3:-2;
}
static int sync_selection(struct xz_xp_players *p,struct deck *d,uint32_t *choice){
 if(!p->master_observer){*choice=atomic_load(&p->sync_choice_epoch);return atomic_load(&p->sync_master);}
 copy_master(p,&d->master_actual);*choice=d->master_actual.revision;return observed_selection(&d->master_actual);
}
static int current_master(struct xz_xp_players *p,const struct deck *d){
 if(!p->master_observer)return atomic_load(&p->sync_master)==d->index;
 struct xz_master_observation actual;copy_master(p,&actual);return actual.deck==d->index+2;
}
static int authority_same(const struct xz_master_observation *a,const struct xz_master_observation *b){
 return a->deck==b->deck&&a->revision==b->revision&&a->operator_epoch==b->operator_epoch&&
  a->request_epoch==b->request_epoch&&a->lease_generation==b->lease_generation&&a->route_epoch==b->route_epoch&&
  a->load_revision==b->load_revision&&a->transport_generation==b->transport_generation;
}
/* Read observer caches before taking our lock. Under the lock recheck the own
   source tuple, so neither a load nor an intent change can reuse an old grant. */
static int authority_before(struct xz_xp_players *p,const struct deck *d){
 if(!p->master_observer)return 1;
 struct xz_master_observation actual;copy_master(p,&actual);
 return actual.deck>=0&&authority_same(&actual,&d->master_actual);
}
static int authority_locked(struct xz_xp_players *p,const struct deck *d,int selected,uint32_t choice){
 if(!d->epoch||p->env.sink.link(p->env.sink.ctx)!=d->epoch)return 0;
 if(atomic_load_explicit(&p->sync_grid,memory_order_acquire)!=d->sync_grid_seen)return 0;
 if(!p->master_observer)return atomic_load(&p->sync_master)==selected&&atomic_load(&p->sync_choice_epoch)==choice;
 struct xz_master_intent intent=master_intent_locked(p);
 return d->master_actual.operator_epoch>=p->operator_floor&&d->master_actual.revision==choice&&observed_selection(&d->master_actual)==selected&&
  observation_source_matches(p->view,&intent,&d->master_actual);
}
static int select_sync_master(struct xz_xp_players *p,int selected){
 if(p->master_observer)return request_master(p,selected<0?XZ_MASTER_NONE:selected+2,0,0,observe_operator(p));
 pthread_mutex_lock(&p->publish_lock);
 if(atomic_load(&p->sync_master)==selected){pthread_mutex_unlock(&p->publish_lock);return 0;}
 atomic_store(&p->sync_master,selected);atomic_fetch_add(&p->sync_choice_epoch,1);
 for(int i=0;i<XZ_EXTRA_DECKS;i++){
  struct xz_extra_deck *v=&p->view[i];v->master=selected==i;
  v->master_scope=v->master?XZ_EXTRA_MASTER_SCOPE_SOFTWARE:0;
  if(v->sync.requested){
   v->sync.tempo_matched=0;v->sync.master_paused=0;v->sync.source=selected==i?XZ_EXTRA_SYNC_SOURCE_LIVE:XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;
   v->sync.locked=0;v->sync.correction_ppm=0;v->sync.master_deck=selected<0?-1:selected+XZ_EXTRA_FIRST_DECK;
   v->sync.master_scope=selected<0?0:XZ_EXTRA_MASTER_SCOPE_SOFTWARE;
   v->sync.reason=selected<0?XZ_EXTRA_SYNC_WAIT_MASTER:selected==i?XZ_EXTRA_SYNC_MASTER_CLOCK:XZ_EXTRA_SYNC_DISCONTINUITY;
  }
 }
 atomic_fetch_add_explicit(&p->revision,1,memory_order_release);
 pthread_mutex_unlock(&p->publish_lock);return 1;
}
int xz_xp_use_native_master(struct xz_xp_players *p){
 if(!p)return 0;
 return select_sync_master(p,-1);
}

void xz_xp_set_key_owner_reader(struct xz_xp_players *p,int (*reader)(int,struct xz_key_owner *)){
 if(p&&!p->threads)p->key_owner_reader=reader;
}
static void key_history_reset(struct deck *d){
 xz_key_shift_init(&d->key.shift);d->key.initialized=1;d->key.mode=-1;
 (void)xz_key_shift_set_cents(&d->key.shift,d->key.desired);d->key.rendered_cents=d->key.desired;
}
static int streaming(enum xz_xp_state s) { return s == XZ_XP_PLAYING || s == XZ_XP_SAMPLING || s == XZ_XP_SCRATCHING; }
static int loaded(enum xz_xp_state s) { return s == XZ_XP_CUED || streaming(s) || s == XZ_XP_ENDED; }
static int32_t to_ms(const struct deck *d, uint64_t frames) {
 uint64_t ms = d->r->rate ? frames * 1000u / d->r->rate : 0;
 return ms > INT32_MAX ? INT32_MAX : (int32_t)ms;
}
static uint64_t to_frames(const struct deck *d, int32_t ms) {
 uint64_t f = ms > 0 ? (uint64_t)ms * d->r->rate / 1000u : 0;
 return f > d->r->frames ? d->r->frames : f;
}
/* Stored loops are bounded by their original endpoints, never by a seek clamp. */
static int stored_loop_end(const struct deck *d, int32_t ms, int32_t end_ms, uint64_t *end) {
 if (ms < 0 || end_ms <= ms) return 0;
 uint64_t first = (uint64_t)ms * d->r->rate / 1000u;
 uint64_t last = (uint64_t)end_ms * d->r->rate / 1000u;
 if (first >= d->r->frames || last <= first || last > d->r->frames) return 0;
 *end = last; return 1;
}
static double nominal(const struct deck *d) {
 /* Retain the exact applied SYNC rate until an accepted manual tempo command. */
 return d->sync_rate_active ? d->sync_rate : 1.0 + d->tempo_x100 / 10000.0;
}
static struct xz_extra_cue saved_hot(const struct deck *d,const struct hot *h){
 return h->set?(struct xz_extra_cue){1,to_ms(d,h->at),h->rgb,h->loop?to_ms(d,h->end):0}:(struct xz_extra_cue){0};
}
static void cue_snapshot(const struct deck *d,struct xz_saved_cues *out){
 memset(out,0,sizeof *out);
 for(unsigned i=0;i<8;i++)out->hot[i]=saved_hot(d,&d->saved_hot[i]);
 for(int i=0;i<d->memory_count&&i<XZ_CUE_MEMORY;i++){
  const struct memory_point *m=&d->memory[i];
  out->memory[out->memory_count++]=(struct xz_extra_cue){1,m->saved_ms,m->rgb,m->loop?m->saved_end_ms:0};
 }
}
static void cue_save(struct xz_xp_players *p,struct deck *d,const struct xz_cue_edit *edit){
 if(!p->cue_write)return;
 if(p->source_generation&&p->source_generation((unsigned)d->track.source)!=d->media_generation){
  xz_xp_notice(p,"CUES KEPT FOR THIS SESSION");return;
 }
 struct xz_saved_cues snapshot;cue_snapshot(d,&snapshot);
 if(!p->cue_write(d->index,&d->track,d->media_generation,to_ms(d,d->r->frames),&snapshot,edit))
  xz_xp_notice(p,"CUES KEPT FOR THIS SESSION");
}
/* S2: the phase trim in effect at SYNC off, fading out. */
static double trim_release(const struct deck *d,uint32_t now){
 uint32_t since=now-d->sync_trim_out_at;
 if(d->sync_trim_out==0||since>=XZ_XP_SYNC_TRIM_RELEASE_MS)return 0;
 return d->sync_trim_out*(double)(XZ_XP_SYNC_TRIM_RELEASE_MS-since)/(double)XZ_XP_SYNC_TRIM_RELEASE_MS;
}
/* d->bend is the side ring's platter speed in normal speeds (signed in the direction the audio moves),
   fading out after the last count; the bend is the stock law of that speed (extra_player.h). */
static float bend_speed_now(const struct deck *d, uint32_t now) {
 uint32_t since = now - d->bend_at;
 if (d->bend == 0.0f || since >= XZ_XP_BEND_DECAY_MS) return 0.0f;
 return d->bend * (float)(XZ_XP_BEND_DECAY_MS - since) / (float)XZ_XP_BEND_DECAY_MS;
}
static float bend_now(const struct deck *d, uint32_t now) {
 float v = bend_speed_now(d, now), over = fabsf(v) - XZ_XP_BEND_DEAD_SPEED;
 if (over <= 0.0f) return 0.0f;
 float b = over * XZ_XP_BEND_GAIN;
 if (b > XZ_XP_BEND_MAX) b = XZ_XP_BEND_MAX;
 return v < 0.0f ? -b : b;
}
/* Playback direction: DIRECTION REV, inverted while SEARCH back is held. */
static int reversed(const struct deck *d) { return d->reverse ^ (d->search < 0); }
static double speed(const struct deck *d, uint32_t now) {
 if(d->state==XZ_XP_SCRATCHING&&!(d->ramp.active&&d->ramp.scratch_brake)){
  if(!d->scratch.count)return 0;
  return d->scratch.count>d->scratch.group_count?d->scratch.segment[d->scratch.head].rate:d->scratch.rate;
 }
 if(d->search)return d->fast_search.active?d->fast_search.rate:XZ_XP_SCAN_RATE;
 double s =(d->sync_rate_active?d->sync_rate:nominal(d)) + d->sync_trim + trim_release(d,now) + bend_now(d, now);
 return s < 0.0 ? 0.0 : s;
}
static uint64_t loop_frame(const struct deck *d, uint64_t frame) {
 if (d->loop.active && d->loop.out > d->loop.in && frame >= d->loop.out)
  return d->loop.in + (frame - d->loop.in) % (d->loop.out - d->loop.in);
 return frame > d->r->frames ? d->r->frames : frame;
}

void xz_xp_notice(struct xz_xp_players *p, const char *text) {
 if (!p || !text) return;
 if(xz_diary_notice&&xz_diary_notice_code)xz_diary_notice(XZ_DIARY_DECK,xz_diary_notice_code(text));
 pthread_mutex_lock(&p->publish_lock);
 snprintf(p->notice, sizeof p->notice, "%s", text);
 p->notice_at = p->env.now_ms(); p->notice_seq++;
 atomic_fetch_add_explicit(&p->revision,1,memory_order_release);
 pthread_mutex_unlock(&p->publish_lock);
}

/* ---- reader: POC cache and linear interpolation, at a varying step ---- */
/* A read that carries on where the deck's reader ended its last one belongs to that reader: its decoder is there. Any
   other is a jump, and is copied from the decoded cue points when one of them holds it (cue_preread.h), and so is
   what follows it to the end of the slot. */
static int reader_read(struct reader *r, int64_t first, uint32_t count, float *out) {
 if (r->slot >= 0 || !(r->media_at >= 0 && first <= r->media_at && r->media_at < first + (int64_t)count)) {
  int slot = xz_preread_copy(r->preread, first, count, out);
  if (slot >= 0) { r->slot = slot; return 0; }
 }
 int bad = SP_READ(r, first, count, out);
 r->slot = -1; r->media_at = bad ? -1 : first + (int64_t)count;
 return bad;
}
static int fill_cache(struct reader *r, uint64_t at) {
 if (r->cached && at >= r->begin && at < r->begin + CACHE) return 1;
 uint64_t begin = at / CACHE * CACHE;
 if (r->cached && begin == r->begin + CACHE) {
  r->pcm[0] = r->pcm[CACHE * 2]; r->pcm[1] = r->pcm[CACHE * 2 + 1];
  if (reader_read(r, (int64_t)(begin + 1), CACHE, r->pcm + 2)) return 0;
 } else if (reader_read(r, (int64_t)begin, CACHE + 1, r->pcm)) return 0;
 r->begin = begin; r->cached = 1; return 1;
}
/* ---- stems: the track's frames as the DJ mixed them ---- */
void xz_xp_set_stem_service(struct xz_xp_players *p,const struct xz_xp_stem_service *stems){
 if(p&&!p->threads)for(int i=0;i<XZ_EXTRA_DECKS;i++)p->deck[i].stems=stems;
}
static void stem_forget(struct deck *d){
 for(unsigned i=0;i<STEM_RUNS;i++)d->stem.run[i].count=0;
}
/* Every start of a track: at unity, with nothing kept of the last one. */
static void stem_track(struct deck *d,uint32_t token){
 if(!d->stems)return;
 for(unsigned i=0;i<XZ_XP_STEMS;i++)d->stem.applied[i]=d->stem.heard[i]=1;
 d->stem.raw_count=0;d->stem.anchored=NULL;d->stem.silent=1;stem_forget(d);
 d->stems->commit(d->stems->context,d->index,token);
}
static void stem_begin(struct deck *d){
 struct stem_mix *m=&d->stem;
 m->block.stream=NULL;m->block.active=0;stem_forget(d);
 for(unsigned i=0;i<XZ_XP_STEMS;i++)m->block.level[i]=1;
 if(d->stems)d->stems->begin(d->stems->context,d->index,&m->block);
 if(!m->block.active)for(unsigned i=0;i<XZ_XP_STEMS;i++)m->applied[i]=1;
 if(!m->block.stream)m->raw_count=0;
}
static void stem_end(struct deck *d){
 if(d->stems)d->stems->end(d->stems->context,d->index,&d->stem.block);
}
/* One step of the applied levels toward the asked ones; 0 once they are there. */
static int stem_slew(struct stem_mix *m){
 int moving=0;
 for(unsigned i=0;i<XZ_XP_STEMS;i++){
  float left=m->block.level[i]-m->applied[i];
  if(left==0)continue;
  moving=1;
  m->applied[i]=fabsf(left)<=1.f/STEM_FADE?m->block.level[i]:m->applied[i]+(left>0?1.f:-1.f)/STEM_FADE;
 }
 return moving;
}
static int stem_frame(struct deck *d,uint64_t frame,float out[2]){
 struct stem_mix *m=&d->stem;struct reader *r=d->r;
 if(frame!=m->last){m->back=frame<m->last;m->last=frame;}
 for(unsigned i=0;i<STEM_RUNS;i++){
  const struct stem_run *run=&m->run[i];
  if(frame<run->begin||frame-run->begin>=run->count)continue;
  out[0]=run->pcm[(frame-run->begin)*2];out[1]=run->pcm[(frame-run->begin)*2+1];return 1;
 }
 /* The cache's extra last frame serves the one before it without the next tile, as the plain path does. */
 int tail=r->cached&&frame==r->begin+CACHE;
 if(!tail&&!fill_cache(r,frame))return 0;
 uint64_t begin=frame,limit=r->begin+CACHE;unsigned count=1;
 if(m->silent){memcpy(m->applied,m->block.level,sizeof m->applied);m->silent=0;}
 else if(!stem_slew(m)&&!tail){
  /* Backward, the frame after this one belongs to the run too: the interpolation reads it next. */
  if(m->back)begin=frame-r->begin>=STEM_RUN-2u?frame-(STEM_RUN-2u):r->begin;
  count=limit-begin<STEM_RUN?(unsigned)(limit-begin):STEM_RUN;
 }
 struct stem_run *run=&m->run[m->next];m->next=(m->next+1u)%STEM_RUNS;
 run->begin=begin;run->count=count;
 memcpy(run->pcm,r->pcm+(begin-r->begin)*2,count*2*sizeof(float));
 d->stems->mix(d->stems->context,&m->block,run->pcm,count,(int64_t)begin,m->applied);
 out[0]=run->pcm[(frame-begin)*2];out[1]=run->pcm[(frame-begin)*2+1];return 1;
}
static int sample_at(struct deck *d, uint64_t position, float out[2],int wrap_loop) {
 struct reader *r = d->r;
 uint64_t at = position >> 32;
 if(d->stem.block.active){
  float next[2],fraction=(float)(uint32_t)position*(1.0f/4294967296.0f);
  uint64_t after=wrap_loop&&d->loop.active&&at+1>=d->loop.out?d->loop.in:at+1;
  if(!stem_frame(d,at,out)||!stem_frame(d,after,next))return 0;
  d->stem.last=at; /* the way the audio runs, not the pair's order */
  for(unsigned ch=0;ch<2;ch++)out[ch]=(out[ch]+fraction*(next[ch]-out[ch]))*XZ_XP_GAIN;
  return 1;
 }
 if (!fill_cache(r, at)) return 0;
 unsigned i = (unsigned)(at - r->begin) * 2;
 float next[2] = {r->pcm[i + 2], r->pcm[i + 3]};
 out[0] = r->pcm[i]; out[1] = r->pcm[i + 1];
 if (wrap_loop && d->loop.active && at + 1 >= d->loop.out) {
  if (!fill_cache(r, d->loop.in)) return 0;
  i = (unsigned)(d->loop.in - r->begin) * 2;
  next[0] = r->pcm[i]; next[1] = r->pcm[i + 1];
 }
 float fraction = (float)(uint32_t)position * (1.0f / 4294967296.0f);
 for (unsigned ch = 0; ch < 2; ++ch) out[ch] = (out[ch] + fraction * (next[ch] - out[ch])) * XZ_XP_GAIN;
 return 1;
}
static int stretch_track(struct deck *d,int64_t first,uint32_t count,float *out) {
 if(!d->loop.active)return reader_read(d->r,first,count,out);
 uint64_t length=d->loop.out-d->loop.in;
 int64_t relative=(first-(int64_t)d->loop.in)%(int64_t)length;
 if(relative<0)relative+=(int64_t)length;
 uint64_t at=d->loop.in+(uint64_t)relative;
 uint32_t done=(uint32_t)(d->loop.out-at);
 if(done>count)done=count;
 if(reader_read(d->r,(int64_t)at,done,out))return -1;
 if(done==count)return 0;
 uint32_t period=count-done;
 if(period>length)period=(uint32_t)length;
 uint32_t start=done;
 if(reader_read(d->r,(int64_t)d->loop.in,period,out+done*2))return -1;
 done+=period;
 while(done<count){
  uint32_t n=count-done;if(n>period)n=period;
  memcpy(out+done*2,out+start*2,n*2*sizeof(float));done+=n;
 }
 return 0;
}
/* The stretcher's reader. With stems on the deck the track's frames are kept as read, and mixed on the way out. */
static int stretch_read(void *context,int64_t first,uint32_t count,float *out) {
 struct deck *d=context;struct stem_mix *m=&d->stem;
 if(!m->block.stream||count>XZ_STRETCH_SOURCE)return stretch_track(d,first,count,out);
 if(!m->raw_count||first<m->raw_first||first>m->raw_first+(int64_t)m->raw_count){m->raw_first=first;m->raw_count=0;}
 int64_t end=first+(int64_t)count,held=m->raw_first+(int64_t)m->raw_count;
 if(end>held){
  unsigned more=(unsigned)(end-held);
  if(m->raw_count+more>XZ_STRETCH_SOURCE){
   unsigned drop=m->raw_count+more-XZ_STRETCH_SOURCE;
   m->raw_count-=drop;m->raw_first+=drop;
   memmove(m->raw,m->raw+drop*2,m->raw_count*2*sizeof(float));
  }
  if(stretch_track(d,held,more,m->raw+m->raw_count*2)){m->raw_count=0;return -1;}
  m->raw_count+=more;
 }
 memcpy(out,m->raw+(first-m->raw_first)*2,(size_t)count*2*sizeof(float));
 if(!m->block.active)return 0;
 const struct xz_xp_stem_service *s=d->stems;
 uint64_t length=d->loop.active&&d->loop.out>d->loop.in?d->loop.out-d->loop.in:0;
 for(uint32_t done=0;done<count;){
  int64_t at=first+(int64_t)done;uint32_t n=count-done;
  if(length){
   int64_t in=(at-(int64_t)d->loop.in)%(int64_t)length;
   if(in<0)in+=(int64_t)length;
   if(n>length-(uint64_t)in)n=(uint32_t)(length-(uint64_t)in);
   at=(int64_t)d->loop.in+in;
  }else if(at<0){if((int64_t)n>-at)n=(uint32_t)-at;done+=n;continue;} /* before the track: silence */
  s->mix(s->context,&m->block,out+done*2,n,at,m->block.level);
  done+=n;
 }
 memcpy(m->applied,m->block.level,sizeof m->applied);m->silent=0;
 return 0;
}
static uint64_t advance_position(const struct deck *d,uint64_t position,uint64_t step) {
 uint64_t end=d->r->frames<<32;
 if(d->loop.active){
  uint64_t lo=d->loop.in<<32,hi=d->loop.out<<32,span=hi-lo;
  if(position>=hi)position=lo+(position-lo)%span;
  if(step>=hi-position)return lo+(step-(hi-position))%span;
 }
 return position+(step>end-position?end-position:step);
}
static int grid_phase(const struct deck *,uint64_t,double *,double *);
static double grid_bpm(const struct deck *,uint64_t);
/* A millisecond timestamp cannot identify the last packet until the clock moves.
   Only this worker seals groups. TOP release seals immediately, including when
   touch, turns and release all arrive in one bounded FIFO drain. */
static void scratch_seal(struct deck *d){
 if(!d->scratch.group_open)return;
 double rate=d->scratch.group_ticks*XZ_XP_SEARCH_MS_PER_REV/
             ((double)XZ_XP_JOG_TICKS_PER_REV*d->scratch.interval);
 if(rate>XZ_XP_SCRATCH_RATE_MAX)rate=XZ_XP_SCRATCH_RATE_MAX;
 double step=(double)d->r->rate/XZ_USB_RATE*rate;
 unsigned first=d->scratch.count-d->scratch.group_count;
 for(unsigned i=first;i<d->scratch.count;i++){
  struct scratch_segment *s=&d->scratch.segment[(d->scratch.head+i)%SCRATCH_SEGMENTS];
  uint64_t distance=s->end>s->begin?s->end-s->begin:s->begin-s->end;
  s->rate=s->end>s->begin?rate:-rate;
  s->frames=(double)distance/(double)ONE/step;
 }
 d->scratch.group_count=0;d->scratch.group_open=0;
}
static void accepted_scratch(struct deck *d){
 if(d->state!=XZ_XP_SCRATCHING)return;
 d->scratch.head=(d->scratch.head+d->scratch.pending_segments)%SCRATCH_SEGMENTS;
 d->scratch.count-=d->scratch.pending_segments;
 d->scratch.offset=d->scratch.pending_offset;
 d->scratch.carry=d->scratch.pending_carry;
 d->scratch.pending_segments=0;
}
/* Walk source legs in output-sample time. Across a boundary the unused part of
   this sample traverses the next leg, including an opposite direction. The
   fixed ring bounds total crossings in one render to SCRATCH_SEGMENTS. */
static void scratch_advance(struct deck *d,unsigned available,unsigned *retired,
                            double *offset,double *time){
 while(*time>0&&*retired<available){
  const struct scratch_segment *s=&d->scratch.segment[(d->scratch.head+*retired)%SCRATCH_SEGMENTS];
  double left=s->frames-*offset;
  if(*time>=left){
   *time-=left;d->pos=s->end;(*retired)++;*offset=0;
  }else{
   *offset+=*time;*time=0;
   uint64_t distance=s->end>s->begin?s->end-s->begin:s->begin-s->end;
   uint64_t moved=(uint64_t)((double)distance*(*offset/s->frames));
   d->pos=s->end>s->begin?s->begin+moved:s->begin-moved;
  }
 }
}
static void accepted_segment(struct deck *d){
 if(d->pending&&d->pending_motion_step){
  if(d->motion_count==OUTPUT_SPANS){d->motion_head=(d->motion_head+1)%OUTPUT_SPANS;d->motion_count--;}
  struct motion_span *m=&d->motion[(d->motion_head+d->motion_count++)%OUTPUT_SPANS];
  *m=(struct motion_span){.begin=d->submitted,.end=d->submitted+d->pending,
   .source=d->block_start,.after=d->pos,.step=d->pending_motion_step,.generation=d->generation};
  if(d->loop.active){m->loop_in=d->loop.in;m->loop_out=d->loop.out;}
 }
 output_accept(&d->output,d->submitted,d->pending);
 if(!d->emergency.active){
  if(d->state!=XZ_XP_PLAYING||reversed(d)||d->search||d->ramp.active){d->emergency.count=0;}
  else if(d->pending&&d->output.pending.key.revision==d->key.revision){
   unsigned first=EMERGENCY_FRAMES-d->emergency.head;if(first>d->pending)first=d->pending;
   memcpy(d->emergency.pcm+d->emergency.head*2,d->pcm,first*2*sizeof(float));
   memcpy(d->emergency.pcm,d->pcm+first*2,(d->pending-first)*2*sizeof(float));
   d->emergency.head=(d->emergency.head+d->pending)%EMERGENCY_FRAMES;
   d->emergency.count+=d->pending;if(d->emergency.count>EMERGENCY_FRAMES)d->emergency.count=EMERGENCY_FRAMES;
   d->emergency.after=d->pending_after;
  }
 }
 if(!d->pending||!isfinite(d->pending_phase)||d->state!=XZ_XP_PLAYING)return;
 if(d->segment_count){
  struct sync_segment *last=&d->segment[d->segment_count-1];
  if(last->end==d->submitted&&fabs(last->beat_step-d->pending_beat_step)<1e-12&&
     fabs(last->nominal_bps-d->pending_nominal_bps)<1e-12&&
     fabs(remainder(last->phase+(last->end-last->begin)*last->beat_step-d->pending_phase,1.))<1e-7){
   last->end+=d->pending;return;
  }
 }
 if(d->segment_count==SYNC_SEGMENTS){
  memmove(d->segment,d->segment+1,(SYNC_SEGMENTS-1)*sizeof *d->segment);d->segment_count--;
 }
 d->segment[d->segment_count++]=(struct sync_segment){d->submitted,d->submitted+d->pending,d->pending_phase,d->pending_beat_step,d->pending_nominal_bps};
}
static int render_source(struct deck *d, double rate) {
#ifdef XZ_XP_TEST_RENDER_HOOK
 extern void xz_xp_test_render_hook(void);
 xz_xp_test_render_hook();
#endif
 struct reader *r = d->r;
 memset(&d->output.pending,0,sizeof d->output.pending);d->pending_motion_step=0;
 if(d->emergency.active){
  for(unsigned i=0;i<XZ_USB_BLOCK_FRAMES;i++){
   unsigned at=(d->emergency.start+d->emergency.read)%EMERGENCY_FRAMES;
   d->pcm[i*2]=d->emergency.pcm[at*2];d->pcm[i*2+1]=d->emergency.pcm[at*2+1];
   d->emergency.read=(d->emergency.read+1)%d->emergency.length;
  }
  uint64_t frame=d->loop.in+(uint64_t)d->emergency.read*(d->loop.out-d->loop.in)/d->emergency.length;
  d->block_start=d->pos;d->pos=frame<<32;d->pending=XZ_USB_BLOCK_FRAMES;d->pending_after=frame;d->pending_phase=NAN;return 1;
 }
 uint64_t end = r->frames << 32;
 unsigned n = 0;
 unsigned limit=XZ_USB_BLOCK_FRAMES;
 if(d->render_limit&&d->render_limit<limit)limit=d->render_limit;
 d->render_limit=0;
 if(d->active_loop.armed&&d->state==XZ_XP_PLAYING&&!reversed(d)&&!d->loop.active){
  uint64_t frame=d->pos>>32;
  if(frame>=d->active_loop.in&&frame<d->active_loop.out){
   d->loop.in=d->active_loop.in;d->loop.out=d->active_loop.out;
   d->loop.has_in=d->loop.valid=d->loop.active=1;d->loop.edit=0;
   d->active_loop.armed=0;d->active_loop.engaged=1; /* Master Tempo carries on: the stretcher rereads below */
  }else if(frame<d->active_loop.in&&rate>0){
   double step=(double)r->rate/XZ_USB_RATE*rate;
   unsigned left=(unsigned)fmin((double)limit,ceil(((double)d->active_loop.in-(double)d->pos/ONE)/step));
   if(left&&left<limit)limit=left;
  }
 }
 if(d->state==XZ_XP_SCRATCHING&&d->scratch.releasing){
  uint64_t left=d->scratch.release_end>d->submitted?d->scratch.release_end-d->submitted:0;
  if(left<limit)limit=(unsigned)left;
 }
 double phase,period;
 d->pending_phase=NAN;
 if(d->sync_capture&&d->state==XZ_XP_PLAYING&&!d->reverse&&grid_phase(d,d->pos>>32,&phase,&period)&&rate>0){
  double step=(double)r->rate/XZ_USB_RATE*rate;
  double remaining=(1.-phase)*period-((double)(uint32_t)d->pos/(double)ONE);
  if(remaining>0&&remaining/step<limit)limit=(unsigned)ceil(remaining/step);
  if(!limit)limit=1;
  d->pending_phase=phase+((double)(uint32_t)d->pos/(double)ONE)/period;
  d->pending_beat_step=step/period;
  d->pending_nominal_bps=nominal(d)*grid_bpm(d,d->pos>>32)/6000.;
 }
 d->block_start = d->pos;
 if(d->state==XZ_XP_SCRATCHING&&!(d->ramp.active&&d->ramp.scratch_brake)){
  unsigned available=d->scratch.count-d->scratch.group_count,retired=0;
  double offset=d->scratch.offset,carry=d->scratch.carry;
  scratch_advance(d,available,&retired,&offset,&carry);
  while(n<limit&&retired<available){
   if(!sample_at(d,d->pos>=end?end-ONE:d->pos,d->pcm+n*2,0))return 0;
   carry=1.;scratch_advance(d,available,&retired,&offset,&carry);n++;
  }
  d->scratch.pending_segments=retired;
  d->scratch.pending_offset=offset;d->scratch.pending_carry=carry;
  d->pending=n;d->pending_after=d->pos>>32;
  /* Sub-sample motion can finish inside time already covered by the preceding
     accepted output sample. It emits no fabricated extra sample. */
  if(!n)accepted_scratch(d);
  return 1;
 }
 uint64_t step = (uint64_t)((double)r->rate / XZ_USB_RATE * rate * (double)ONE);
 if(d->state==XZ_XP_PLAYING&&!d->search&&!d->ramp.active)
  d->pending_motion_step=(reversed(d)?-1.:1.)*(double)step/(double)ONE;
 if(d->state==XZ_XP_PLAYING&&!reversed(d)&&!d->search&&!d->ramp.active){
  d->output.pending.source=d->block_start;d->output.pending.step=step;
  /* S8: a follower tracks the tempo setting, not a side nudge or the SYNC trim on top of it. */
  double tempo=d->render_tempo_rate;
  d->output.pending.tempo_step=tempo<=0||tempo==rate?step:(uint64_t)((double)r->rate/XZ_USB_RATE*tempo*(double)ONE);
  if(d->loop.active){d->output.pending.loop_in=d->loop.in<<32;d->output.pending.loop_out=d->loop.out<<32;}
 }
 if (!step) {
  if (d->ramp.active) {
   memset(d->pcm, 0, limit * 2u * sizeof(float));
   d->pending = limit; d->pending_after = d->pos >> 32;
   return 1;
  }
  d->pending = 0; return 1;
 }
 if (reversed(d)) {
  /* DIRECTION REV (p.42): the same rate toward the track start; a loop wraps from IN back to OUT.
     Pitch is not preserved in reverse or while a vinyl ramp changes speed. */
  uint64_t lo = d->loop.in << 32, hi = d->loop.out << 32;
  int looping = d->loop.active && hi > lo;
  while (n < limit) {
   if (looping && d->pos < lo) d->pos = hi - (lo - d->pos) % (hi - lo);
   if (looping && d->pos >= hi) d->pos = lo + (d->pos - lo) % (hi - lo);
   if (!looping && !d->pos) break;
   if (!sample_at(d, d->pos >= end ? end - ONE : d->pos, d->pcm + n * 2, 0)) return 0;
   if (looping) d->pos = d->pos >= lo + step ? d->pos - step : hi - (lo + step - d->pos) % (hi - lo);
   else d->pos = d->pos > step ? d->pos - step : 0;
   ++n;
  }
  d->pending = n; d->pending_after = d->pos >> 32;
  return 1;
 }
 if(d->master_tempo&&!d->ramp.active&&!d->search){
  /* A loop that engaged, moved or ended changes what stretch_read returns past OUT: the stretcher reads its source
     again but keeps its grains, so the audio runs on into the loop instead of restarting (and skipping by up to the
     search width). The loop's length lets it follow the wrap without losing its place. */
  uint64_t loop_in=d->loop.active?d->loop.in:0,loop_out=d->loop.active?d->loop.out:0;
  if(loop_in!=d->stretch_loop_in||loop_out!=d->stretch_loop_out){
   xz_stretch_reread(&d->stretch);d->stem.raw_count=0;d->stretch_loop_in=loop_in;d->stretch_loop_out=loop_out;
  }
  /* Other stem levels: the stretcher mixes its cached source again (stretch_read keeps the track's frames) and its next
     grain crossfades into it, so a mute is heard within a hop instead of after the whole cached lead. */
  if(memcmp(d->stem.heard,d->stem.block.level,sizeof d->stem.heard)){
   d->stretch.source_count=0;memcpy(d->stem.heard,d->stem.block.level,sizeof d->stem.heard);
  }
  d->stretch.period=loop_out>loop_in?(double)(loop_out-loop_in):0;
  uint64_t after=d->pos;
  while(n<limit&&after<end){after=advance_position(d,after,step);n++;}
  if(n&&!xz_stretch_render(&d->stretch,(double)d->pos/(double)ONE,(double)step/(double)ONE,
                           r->rate,stretch_read,d,d->pcm,n))return 0;
  for(unsigned i=0;i<n*2;i++)d->pcm[i]*=XZ_XP_GAIN;
  d->pos=after;d->pending=n;d->pending_after=after>>32;return 1;
 }
 while (n < limit && d->pos < end) {
  if (d->loop.active && d->pos >= d->loop.out << 32)
   d->pos = (d->loop.in << 32) + (d->pos - (d->loop.in << 32)) % ((d->loop.out - d->loop.in) << 32);
  if (!sample_at(d, d->pos, d->pcm + n * 2,1)) return 0;
  d->pos=advance_position(d,d->pos,step);
  ++n;
 }
 if (d->pos > end) d->pos = end;
 d->pending = n; d->pending_after = d->pos >> 32;
 return 1;
}

#ifndef XZ_XP_RENDER_CLOCK_US
#define XZ_XP_RENDER_CLOCK_US render_clock_us
static uint64_t render_clock_us(void) {
#ifdef _WIN32
 LARGE_INTEGER ticks,rate;
 if(!QueryPerformanceCounter(&ticks)||!QueryPerformanceFrequency(&rate))return 0;
 return (uint64_t)(ticks.QuadPart/(double)rate.QuadPart*1000000.);
#else
 struct timespec t;
 if(xz_clock_gettime_compat(CLOCK_MONOTONIC,&t))return 0;
 return (uint64_t)t.tv_sec*1000000u+(uint32_t)t.tv_nsec/1000u;
#endif
}

#endif

/* Every fresh block visits the shifter once. Pending retries retain its PCM and provenance. */
static int render_audio(struct deck *d,double rate){
 int mode=d->emergency.active?4:d->state==XZ_XP_SCRATCHING?3:
  reversed(d)||d->search||d->ramp.active?2:d->master_tempo?1:0;
 if(!d->key.initialized||d->key.mode!=mode){key_history_reset(d);d->key.mode=mode;}
 stem_begin(d);
 if(!d->stem.block.active&&streaming(d->state))d->stem.silent=0; /* the track itself sounds from here on */
 int read=render_source(d,rate);
 stem_end(d);
 if(!read)return 0;
 if(!d->pending)return 1;
 d->key.ever_rendered=1;
 struct key_output *k=&d->output.pending.key;
 k->revision=d->key.revision;k->state=mode==4?XZ_KEY_AUDIO_EMERGENCY:mode>=2?XZ_KEY_AUDIO_TRANSIENT:XZ_KEY_AUDIO_APPLIED;
 k->pitch_rate=mode==1?1:rate;
 if(mode==4)return 1; /* The emergency ring already contains processed PCM. */
 if(d->key.rendered_cents!=d->key.desired){
  (void)xz_key_shift_set_cents(&d->key.shift,d->key.desired);d->key.rendered_cents=d->key.desired;
 }
 uint64_t begin=XZ_XP_RENDER_CLOCK_US();
 if(xz_key_shift_process(&d->key.shift,d->pcm,d->pending))return 0;
 d->rendered_key_us=xz_render_us(begin,XZ_XP_RENDER_CLOCK_US());
 k->cents=(int)lround(1200.*log2(d->key.shift.ratio));
 return 1;
}

static int render(struct deck *d,double rate) {
 uint64_t begin=XZ_XP_RENDER_CLOCK_US();d->rendered_key_us=0;
 int result=render_audio(d,rate);
 uint64_t end=XZ_XP_RENDER_CLOCK_US();
 if(begin&&end>=begin) {
  uint32_t key=d->key.desired||fabsf(d->key.shift.ratio-1.f)>.0001f?d->rendered_key_us:0;
  xz_render_load_record(&d->render_load,xz_render_us(begin,end),key,
                       d->pending?d->pending:256u,(uint32_t)(end/1000u));
 }
 return result;
}

/* Exercise a wrap at the fastest supported ratio on private state. A twofold
 * reserve covers timing variation and the fine-search boundary case. No PCM,
 * transport, or requested pitch from the live deck is changed. */
static uint32_t key_probe_us(struct deck *d) {
 uint32_t peak=0;
 for(unsigned trial=0;trial<2;trial++) {
  d->key_probe=d->key.shift;
  d->key_probe.ratio=d->key_probe.target=2.f;d->key_probe.grain=512.f;d->key_probe.phase=0.f;
  float pcm[512];memcpy(pcm,d->pcm,sizeof pcm);
  uint64_t begin=XZ_XP_RENDER_CLOCK_US();
  (void)xz_key_shift_process(&d->key_probe,pcm,256);
  uint32_t cost=xz_render_us(begin,XZ_XP_RENDER_CLOCK_US());
  if(cost>peak)peak=cost;
 }
 return peak>UINT32_MAX/2u?UINT32_MAX:peak*2u;
}
static int key_admit(struct xz_xp_players *p,struct deck *d) {
 unsigned bit=1u<<d->index;
 if(atomic_load(&p->key_active)&bit)return 1;
 uint32_t probe=key_probe_us(d);
 pthread_mutex_lock(&p->publish_lock);
 struct xz_worker_load load[2]={p->view[0].worker_load,p->view[1].worker_load};
 load[d->index]=d->render_load.latest;
 unsigned active=atomic_load(&p->key_active);
 uint64_t projected=xz_render_projected(load,p->key_reserved_us,active,(unsigned)d->index,probe);
 int allowed=projected<=XZ_RENDER_SAFE_US;
 if(allowed){p->key_reserved_us[d->index]=probe;atomic_fetch_or(&p->key_active,bit);}
 pthread_mutex_unlock(&p->publish_lock);
 return allowed;
}

/* ---- the deck machine ---- */
static int motion_position(const struct deck *d,double output,double *source){
 for(unsigned i=0;i<d->motion_count;i++){
  const struct motion_span *m=&d->motion[(d->motion_head+i)%OUTPUT_SPANS];
  if(m->generation!=d->generation||output<(double)m->begin||output>(double)m->end)continue;
  double at=output==(double)m->end?(double)m->after/ONE:
   (double)m->source/ONE+(output-(double)m->begin)*m->step;
  if(m->loop_out>m->loop_in){
   double span=(double)(m->loop_out-m->loop_in);
   at=m->loop_in+fmod(at-m->loop_in,span);if(at<m->loop_in)at+=span;
  }
  if(at<0)at=0;
  if(at>d->r->frames)at=(double)d->r->frames;
  *source=at;return 1;
 }
 return 0;
}

static uint64_t heard_now(const struct deck *d, uint32_t now) {
 uint64_t head = d->pos >> 32;
 if (!streaming(d->state)) return head;
 if(!d->timeline_valid)return d->heard;
 uint32_t age=now-d->heard_at;
 if(age>150)return d->heard; /* stale or future/wrapped observation: hold its verified tag */
 double rate=d->heard_rate;
 double anchor,precise;
 if(d->timeline_sink_frame&&d->timeline_wire_completed>=d->timeline_sink_frame&&
    motion_position(d,(double)d->timeline_output_frames,&anchor)&&(uint64_t)anchor==d->heard){
  double output=(double)d->timeline_output_frames+
   (double)(d->timeline_wire_completed-d->timeline_sink_frame)+(double)age*XZ_USB_RATE/1000.;
  if(motion_position(d,output,&precise))return (uint64_t)precise;
 }
 double at=xz_extra_project_frames((double)d->heard,d->r->rate,rate,age,
  d->timeline_sink_frame,d->timeline_wire_completed,d->timeline_anchor_valid);
 if(at<0)at=0;
 if(d->state!=XZ_XP_SCRATCHING&&d->loop.active)return loop_frame(d,(uint64_t)at);
 if(rate<0&&at<head)at=(double)head;
 if(rate>=0&&at>head)at=(double)head;
 return (uint64_t)at;
}
/* Every jump discards what the transport holds and starts a new generation before the next submit. */
static void jump(struct deck *d, uint64_t frame, uint32_t now);
/* A jump to where the heard audio already is (a loop exit, a landing inside a loop): with Master Tempo the stretcher
   starts again from the content offset it had, so the audio carries on as it does without Master Tempo. Before, it
   restarted on the nominal place and the audio skipped by up to 11.6 ms at every loop exit. */
static void jump_keeping(struct deck *d, uint64_t frame, uint32_t now) {
 double carry=0;
 int keep=d->master_tempo&&xz_stretch_carry(&d->stretch,&carry);
 jump(d,frame,now);
 if(keep)xz_stretch_seed(&d->stretch,carry);
}
static void jump(struct deck *d, uint64_t frame, uint32_t now) {
 if (frame > d->r->frames) frame = d->r->frames;
 if(!d->emergency.active)d->emergency.count=0;
 else if(frame>=d->loop.in&&frame<d->loop.out) /* PLAY after a pause goes on from what was heard last */
  d->emergency.read=(unsigned)((frame-d->loop.in)*d->emergency.length/(d->loop.out-d->loop.in));
 d->scratch.releasing=0;d->ramp.active=0;d->ramp.scratch_brake=0;
 d->pos = frame << 32; d->need_flush = 1; d->pending = 0; d->submitted = d->completed = 0;
 d->segment_count=0;d->motion_head=d->motion_count=0;output_reset(&d->output);key_history_reset(d);
 d->heard = frame; d->heard_at = now;
 d->heard_rate=0;d->timeline_valid=d->timeline_anchor_valid=0;d->timeline_revision++;
 d->timeline_output_frames=d->timeline_sink_frame=d->timeline_wire_completed=0;
 if(d->state==XZ_XP_SCRATCHING){
  d->scratch.target=d->pos;d->scratch.rate=0;d->scratch.at_valid=0;d->scratch.ticks=0;
  d->scratch.head=d->scratch.count=0;d->scratch.pending_segments=d->scratch.overflow=0;
  d->scratch.group_open=0;d->scratch.group_count=0;
  d->scratch.offset=d->scratch.carry=0;
 }
 xz_stretch_reset(&d->stretch);
}
/* From now until audio submitted now is heard, from one transport observation. */
static double wire_lead_seconds(uint64_t submitted,uint64_t completed,uint32_t observed_ms,uint32_t now){
 if(!submitted||submitted<completed)return 0;
 /* The pump publishes its submitted count up to ~10 ms before that audio is committed (the same reason the SYNC
    snap adds sync_landing_delay): the age of the observation plus one pump turn, as there. With 1.5 ms alone the
    unit still landed 9-11 ms late (r93, run_unit.py jump rows). */
 uint32_t age=now-observed_ms;
 double delay=observed_ms&&age<=50u?((double)age+1.5)/1000.:.0015;
 double seconds=(double)(submitted-completed)/XZ_USB_RATE+delay;
 return seconds>.25?0:seconds;   /* not a plausible queue: keep the old aim */
}
/* Where a playing deck will be when a jump made now starts to sound. The frames already submitted to the wire
   cannot be recalled, and the new audio starts one pump turn after them (sync_landing_delay aims a SYNC snap
   the same way). A jump aimed from heard_now landed that much late, about 30 ms on the unit: the deck fell
   off its beat at every BEAT JUMP, hot cue recall and loop exit, and SYNC then trimmed at 1 % for seconds or
   jumped a second time. Both counts come from the same transport observation (stream). Where the heard
   position is not running (right after another jump, paused, scratching) this is heard_now, as before. */
static double landing_seconds(const struct deck *d,uint32_t now){
 if(d->state!=XZ_XP_PLAYING||!d->timeline_valid||d->need_flush||!d->r->rate)return 0;
 return wire_lead_seconds(d->sync_wire_submitted,d->lead_wire_completed,d->lead_observed_ms,now);
}
static uint64_t landing_now(const struct deck *d,uint32_t now){
 uint64_t heard=heard_now(d,now);
 double lead=landing_seconds(d,now)*speed(d,now)*d->r->rate;
 if(lead==0)return heard;
 double at=(double)heard+(reversed(d)?-lead:lead);
 if(at<0)at=0;
 return loop_frame(d,(uint64_t)llround(at));
}
/* Leaving a loop while the audio already rendered has not gone round it: that audio is the track's own continuation,
   so playback simply goes on from the render position and the exit is exact. Only a wrap still waiting in the deck's
   queue (the render position is behind the place the pump has reached) or, with Master Tempo, a pending grain that
   reaches past OUT (its tail came round from IN) needs the landing jump. Measured on the unit (r213, MASTER TEMPO off,
   1-beat loops): the landing jump put the audio 0-13.5 ms ahead of where it was at every exit. */
static int loop_exit_needs_jump(const struct deck *d,uint32_t now){
 if(!d->loop.active||d->state!=XZ_XP_PLAYING||reversed(d)||d->search||d->ramp.active||d->need_flush||
    d->emergency.active||d->submitted<d->completed)return 1;
 double consumed;
 if(!motion_position(d,(double)d->completed,&consumed))return 1;
 double head=(double)d->pos/ONE;
 if(head<consumed)return 1;
 /* A loop no longer than what is in flight may have gone round whole between the two. */
 double queued=(double)(d->submitted-d->completed+d->pending)*(double)d->r->rate/XZ_USB_RATE*fabs(speed(d,now));
 if(queued+(double)XZ_USB_BLOCK_FRAMES>=(double)(d->loop.out-d->loop.in))return 1;
 if(d->master_tempo&&xz_stretch_horizon(&d->stretch)>(double)d->loop.out)return 1;
 return 0;
}
static void pause_at_heard(struct deck *d, uint32_t now) {
 int scratched=d->state==XZ_XP_SCRATCHING;
 jump(d, d->scratch.releasing?d->heard:heard_now(d,now), now);
 d->state = XZ_XP_CUED;
 if(scratched)d->scratch.contact=d->scratch.coasting=d->scratch.platter_known=d->scratch.platter_moving=d->scratch.rested=0;
}
static void start(struct deck *d, uint32_t now) {
 d->heard = d->pos >> 32; d->heard_at = now;
 d->timeline_valid=0;
 d->state = XZ_XP_PLAYING;
}
static void sync_reacquire(struct deck *d,uint32_t now);
static void scratch_release(struct xz_xp_players *p,struct deck *d,uint32_t now,int allow_ramp){
 if(d->state!=XZ_XP_SCRATCHING)return;
 enum xz_xp_state resume=d->scratch.resume;
 /* A release tail retires only verified completed motion, including on timeout. A platter that
    came to rest on its own is the exception: its resting place is known, so play resumes there even
    when the tail behind it was cut short. */
 uint64_t at=loop_frame(d,d->scratch.rested?d->scratch.target>>32:d->scratch.releasing?d->heard:heard_now(d,now));
 d->slip_scratch=0;
 jump(d,at,now);
 d->state=resume;
 d->scratch.contact=d->scratch.coasting=d->scratch.platter_known=d->scratch.platter_moving=d->scratch.rested=0;
 if(allow_ramp&&resume==XZ_XP_PLAYING&&d->vinyl&&vinyl_mode_release(p)&&deck_vinyl_ramp_ms(d)>0)
  ramp_from(d,0,0,0.0,now);
}
/* Once a qualified stop (or a legacy unknown-speed release) begins draining,
   return after completion or the existing fixed drain deadline. */
static int scratch_tail_done(struct xz_xp_players *p,struct deck *d,uint32_t now){
 if(d->state!=XZ_XP_SCRATCHING||!d->scratch.releasing)return 0;
 int finished=!d->scratch.count&&!d->pending&&d->completed>=d->submitted;
 int capped=d->submitted>=d->scratch.release_end&&!d->pending&&d->completed>=d->submitted;
 if(!finished&&!capped&&(uint32_t)(now-d->scratch.released_at)<SCRATCH_RELEASE_MS)return 0;
 int rested=d->scratch.rested;
 scratch_release(p,d,now,1);
 if(!finished&&!rested)xz_xp_notice(p,"SCRATCH RELEASE TRUNCATED");
 return 1;
}
/* play_out: a platter that came to rest on its own also lets submitted, unheard motion play, so
   play resumes where the platter stopped instead of one output queue short of it. */
static void scratch_finish(struct xz_xp_players *p,struct deck *d,uint32_t now,int play_out){
 if(d->state!=XZ_XP_SCRATCHING||d->scratch.releasing)return;
 d->scratch.coasting=0;d->scratch.rested=play_out;scratch_seal(d);
 /* Already-rendered motion keeps the established release-at-heard behavior.
    Defer only when release would erase motion the worker has not submitted. */
 if(!d->scratch.count&&!d->pending&&(!play_out||d->completed>=d->submitted)){scratch_release(p,d,now,1);return;}
 d->scratch.releasing=1;d->scratch.released_at=now;
 d->scratch.release_end=d->completed+SCRATCH_RELEASE_FRAMES;
 if(d->scratch.release_end<d->submitted)d->scratch.release_end=d->submitted;
 if(d->pending>d->scratch.release_end-d->submitted){d->pos=d->block_start;d->pending=0;key_history_reset(d);}
}
/* Counts arrived within the quiet window: the platter is still turning. Speed samples can read
   zero between counts, so counts alone decide when a released platter has come to rest. */
static int coast_counting(const struct deck *d,uint32_t now){
 return d->scratch.moved_at&&(uint32_t)(now-d->scratch.moved_at)<XZ_XP_COAST_QUIET_MS;
}
/* Once per worker pass: a released platter whose counts have stopped is at rest. */
static void coast_step(struct xz_xp_players *p,struct deck *d,uint32_t now){
 if(d->state==XZ_XP_SCRATCHING&&d->scratch.coasting&&!coast_counting(d,now))scratch_finish(p,d,now,1);
}
static void slip_begin(struct deck *d, uint64_t at, uint32_t now);
static void slip_return(struct deck *d, uint32_t now);
static void scratch_touch(struct xz_xp_players *p,struct deck *d,int pressed,uint32_t now){
 if(!pressed)d->scratch.contact=0;
 if(!d->vinyl)return;
 /* Stock playengine::Player::touchJog (0x6bef0): while m_isTrackSearching is set, touching the platter top does not
    enter scratch or brake playback, so spinning the top platter with TRACK SEARCH held steps tracks cleanly. */
 if(pressed&&d->track_search.held)return;
 if(!pressed){
  if(d->state!=XZ_XP_SCRATCHING||d->scratch.releasing)return;
  /* p.59 Slip Scratch Play: releasing the top, playback starts from the position reached in the background, at once
     (a coasting platter does not delay it; stock stops VinylSpeedAdjust with no release ramp). */
  if(d->slip_scratch&&d->slip_bg.active&&d->scratch.resume==XZ_XP_PLAYING){
   d->slip_scratch=0;d->ramp.active=0;d->ramp.scratch_brake=0;d->state=XZ_XP_PLAYING;
   d->scratch.contact=d->scratch.coasting=d->scratch.platter_known=d->scratch.platter_moving=d->scratch.rested=0;
   slip_return(d,now);return;
  }
  /* Released mid-touch-brake: continue smoothly without flushing. In RELEASE/TOUCH&RELEASE mode accelerate
     back from the current factor to 1.0; in TOUCH-only mode snap back to full speed immediately. */
  if(d->ramp.active&&d->ramp.scratch_brake){
   double f=ramp_factor(d,now);
   enum xz_xp_state resume=d->scratch.resume;
   d->slip_scratch=0;
   d->scratch.contact=d->scratch.coasting=d->scratch.platter_known=d->scratch.platter_moving=d->scratch.rested=0;
   if(resume!=XZ_XP_PLAYING){pause_at_heard(d,now);return;}
   d->state=XZ_XP_PLAYING;
   if(vinyl_mode_release(p)&&deck_vinyl_ramp_ms(d)>0&&f<1.0)ramp_from(d,0,0,f,now);
   else{jump(d,heard_now(d,now),now);if(d->sync.requested)sync_reacquire(d,now);}
   return;
  }
  /* Hardware JOG packets carry a qualified finite speed. TOP-up transfers a
     known-moving gesture to coast ownership. Legacy/unknown-speed producers
     retain the old bounded release behavior instead of guessing motion. */
  if(d->scratch.platter_known&&(d->scratch.platter_moving||coast_counting(d,now))){d->scratch.coasting=1;return;}
  scratch_finish(p,d,now,0);return;
 }
 int was_slip_scratch=d->slip_scratch;
 if(d->state==XZ_XP_SCRATCHING){
  if(d->scratch.contact)return;
  /* A new TOP contact starts a fresh gesture. Old coast/drain work cannot
     overwrite its generation or inherit its arrival grouping. */
  scratch_release(p,d,now,0);
 }
 int play_braking=d->state==XZ_XP_PLAYING&&d->ramp.active&&d->ramp.stopping&&!d->ramp.scratch_brake;
 enum xz_xp_state resume=play_braking?XZ_XP_CUED:streaming(d->state)?d->state:XZ_XP_CUED;
 /* p.59: with SLIP on, normal playback continues in the background during scratch play. */
 int slip_scratch=d->slip&&d->state==XZ_XP_PLAYING&&!play_braking&&(was_slip_scratch||!d->slip_bg.active);
 if(slip_scratch)slip_begin(d,heard_now(d,now),now);   /* no-op when a coasting hold's background still runs */
 /* VINYL SPEED ADJUST touch brake (stock touchJog_core): in TOUCH or TOUCH&RELEASE mode with a non-zero knob
    setting, touching the platter top while playing decelerates smoothly to a stop before holding still. Any
    jog turn cancels the brake immediately so scratching has zero lag. */
 double prior_f=d->ramp.active?ramp_factor(d,now):1.0;
 if(resume==XZ_XP_PLAYING&&vinyl_mode_touch(p)&&deck_vinyl_ramp_ms(d)>0&&prior_f>0.0){
  memset(&d->scratch,0,sizeof d->scratch);
  d->scratch.resume=resume;d->scratch.target=d->pos;d->scratch.interval=16;d->scratch.contact=1;
  d->state=XZ_XP_SCRATCHING;d->slip_scratch=slip_scratch;
  ramp_from(d,1,1,prior_f,now);
  return;
 }
 jump(d,heard_now(d,now),now);
 memset(&d->scratch,0,sizeof d->scratch);
 d->scratch.resume=resume;d->scratch.target=d->pos;d->scratch.interval=16;d->scratch.contact=1;
 d->state=XZ_XP_SCRATCHING;d->slip_scratch=slip_scratch;
}

static void flush(struct xz_xp_players *p, struct deck *d) {
 const struct xz_xp_sink *s = &p->env.sink;
 if (!d->need_flush) return;
 uint32_t next;
 int first = streaming(d->state) && d->pending;
#ifdef XZ_XP_SERVICE_PROOF
 uint32_t sp_begin=p->env.now_ms();
#endif
 SP_ONLY(sp_capture(d,sp_begin));
 uint32_t available=s->link(s->ctx);
 xz_usb_result r = !available ? XZ_USB_STOPPED : first
  ? s->transition(s->ctx, d->epoch, d->index, d->generation, d->pcm, d->pending, d->pending_after, &next)
  : s->flush(s->ctx, d->epoch, d->index, &next);
 SP_ONLY(if(available)sp_service(&d->sp,first?XP_SP_TRANSITION:XP_SP_FLUSH,r,sp_begin,p->env.now_ms()));
 if (r == XZ_USB_OK) {
  d->generation = next; d->submitted = d->completed = 0; d->underrun=0;
  d->segment_count=0;d->motion_head=d->motion_count=0;output_reset(&d->output);
  if (first) { accepted_segment(d);accepted_scratch(d);d->submitted = d->pending; d->pending = 0; }
 }
 /* Busy/full retries keep the prepared target private. A newer command can replace it. */
 if (r != XZ_USB_BUSY && r != XZ_USB_AGAIN && r != XZ_USB_STALE) d->need_flush = 0;
 if (r == XZ_USB_STALE) {
  xz_usb_position position;
  if (SP_POSITION(p,d,&position) == XZ_USB_OK && position.requested_generation[d->index])
   d->generation = position.requested_generation[d->index];
  if(d->scratch.releasing){scratch_release(p,d,p->env.now_ms(),0);xz_xp_notice(p,"SCRATCH RELEASE TRUNCATED");}
 }
}

/* Prepare the next generation before retiring the old one, including tail-to-play resume. */
static void prepare_flush(struct xz_xp_players *p,struct deck *d,uint32_t now,uint32_t link){
 if (d->need_flush && streaming(d->state) && link && !d->pending &&
     (d->state == XZ_XP_SCRATCHING || d->pos >> 32 < d->r->frames)) {
  d->render_tempo_rate=nominal(d);
  if (!render(d, speed(d, now) * ramp_render_factor(d, now, 0))) {
   pause_at_heard(d, now); xz_xp_notice(p, "TRACK CANNOT BE READ");
  }
  if (d->state == XZ_XP_SCRATCHING && d->ramp.active && d->ramp.scratch_brake) d->scratch.target = d->pos;
 }
 flush(p, d);
}

static void retire(struct deck *d, uint32_t now) {
 /* LOAD must unpublish this analysis under publish_lock before retiring it.
    Existing held readers retain it; no new reader can acquire it afterward. */
 if (d->analysis) {
  if (d->retired_count < XZ_XP_RETIRE_SLOTS) {
   d->retired[d->retired_count].a = d->analysis; d->retired[d->retired_count].at = now; d->retired_count++;
  } else {
   d->analysis->retired_at = now;
   d->analysis->dispose_next = d->retired_overflow;
   d->retired_overflow = d->analysis;
  }
 }
 d->analysis = NULL;
}
static void free_analysis(struct analysis *a) { if (a) { free(a->columns); free(a->grid); free(a->phrases); free(a); } }
static void free_analysis_list(struct analysis *a) {
 while (a) {
  struct analysis *next = a->dispose_next;
  a->dispose_next = NULL;
  free_analysis(a);
  a = next;
 }
}
static int dispose_retired_analysis(struct xz_xp_players *p, struct analysis *a, int *woke) {
 if (!p->loader_running) { free_analysis(a); return 1; }
 if (!pthread_mutex_trylock(&p->loader_lock)) {
  a->dispose_next = p->loader_free_analysis;
  p->loader_free_analysis = a;
  pthread_mutex_unlock(&p->loader_lock);
  *woke = 1;
  return 1;
 }
 return 0;
}
static void collect(struct xz_xp_players *p, struct deck *d, uint32_t now) {
 unsigned kept = 0;
 int woke = 0;
 for (unsigned i = 0; i < d->retired_count; ++i) {
  if (now - d->retired[i].at >= XZ_XP_RETIRE_MS &&
      !atomic_load_explicit(&d->retired[i].a->readers,memory_order_acquire) &&
      dispose_retired_analysis(p, d->retired[i].a, &woke)) {
   continue;
  }
  d->retired[kept++] = d->retired[i];
 }
 struct analysis *ov = d->retired_overflow, *ov_kept = NULL;
 while (ov) {
  struct analysis *next = ov->dispose_next;
  ov->dispose_next = NULL;
  if (now - ov->retired_at >= XZ_XP_RETIRE_MS &&
      !atomic_load_explicit(&ov->readers, memory_order_acquire) &&
      dispose_retired_analysis(p, ov, &woke)) {
   /* collected */
  } else if (kept < XZ_XP_RETIRE_SLOTS) {
   d->retired[kept].a = ov; d->retired[kept].at = ov->retired_at; kept++;
  } else {
   ov->dispose_next = ov_kept; ov_kept = ov;
  }
  ov = next;
 }
 d->retired_overflow = ov_kept;
 d->retired_count = kept;
 if (woke) xz_wake_set(&p->loader_wake);
}

static double wrapped_beat(double phase){phase=fmod(phase,1.);return phase<0?phase+1:phase;}
/* SYNC lines up beat positions (manual p.64: "synchronized to the tempo (BPM) and beat positions"), whatever
   MY SETTINGS QUANTIZE BEAT VALUE says: that value sets where QUANTIZE puts hot cues, loops and jumps, not the
   SYNC phase. Aligning SYNC to the quantize sub-beat (as before) left a deck a half, quarter or eighth beat off
   while the SYNC lamp showed lock. */
#define SYNC_QUANTUM 1u
/* MP3 with a LAME/Xing gapless header: the stock player (and rekordbox's analysis, its beat grid, cues and AUTO CUE
   points) counts time from the decoder's first sample; dr_mp3 by default drops the header's encoder delay plus the
   529-sample decoder delay (about 1105 samples, 25 ms) from the start. Trimmed, a DECK 3/4 played such a file 25 ms
   ahead of its own grid: SYNC lined the grids up and the beats sounded 25 ms apart. Files without the header are
   the same either way. */
#define XZ_XP_MP3_UNTRIMMED XZ_STEM_MEDIA_STOCK_GRID
static double quantized_delta(double phase,unsigned denominator){
 return (wrapped_beat(phase*denominator+.5)-.5)/denominator;
}
static int grid_phase(const struct deck *d,uint64_t frame,double *phase,double *period){
 const struct analysis *a=d->analysis;
 if(!a||a->grid_count<2||!d->r->rate)return 0;
 double ms=(double)frame*1000/d->r->rate;unsigned lo=0,hi=a->grid_count;
 while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(a->grid[mid].ms<=ms)lo=mid+1;else hi=mid;}
 unsigned index=lo?lo-1:0;
 int32_t length=index+1<a->grid_count?a->grid[index+1].ms-a->grid[index].ms:a->grid[index].ms-a->grid[index-1].ms;
 if(length<100||length>3000||a->grid[index].beat_in_bar<1||a->grid[index].beat_in_bar>4)return 0;
 *phase=wrapped_beat((double)a->grid[index].beat_in_bar-1+(ms-a->grid[index].ms)/length);
 *period=(double)length*d->r->rate/1000;return 1;
}
/* PQTZ tempo is independent of its millisecond-quantized phase coordinates.
 * Retain local tempo changes, without commanding rate changes for 348/349 ms beats. */
static double grid_bpm(const struct deck *d,uint64_t frame){
 const struct analysis *a=d->analysis;
 if(a&&a->grid_count>=2&&d->r->rate){
  double ms=(double)frame*1000/d->r->rate;unsigned lo=0,hi=a->grid_count;
  while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(a->grid[mid].ms<=ms)lo=mid+1;else hi=mid;}
  unsigned index=lo?lo-1:0;
  double phase,period;
  if(grid_phase(d,frame,&phase,&period)){
   if(a->grid[index].bpm_x100)return a->grid[index].bpm_x100;
   return 6000.*d->r->rate/period;
  }
 }
 return d->track.track_bpm_x100;
}
static int aligned_loop(const struct deck *d){
 if(!d->loop.active)return 1;
 double a,b,pa,pb;
 if(!grid_phase(d,d->loop.in,&a,&pa)||!grid_phase(d,d->loop.out,&b,&pb))return 0;
 double error=fabs(a-b);if(error>.5)error=1-error;
 return error*pa<=2.;
}
static struct sync_clock sync_clock(const struct deck *d,uint32_t now){
 struct sync_clock c={.route=d->epoch,.load=d->load_revision,.generation=d->generation,
  .at_ms=d->heard_at,.wire_frame=d->timeline_sink_frame,.playing=d->state==XZ_XP_PLAYING,
  .loop_aligned=aligned_loop(d),.manual=d->state==XZ_XP_SCRATCHING||d->ramp.active||bend_now(d,now)!=0,.underrun=d->underrun,.loaded=loaded(d->state),
  .bending=d->state!=XZ_XP_SCRATCHING&&!d->ramp.active&&bend_now(d,now)!=0};
 if(!c.playing)c.at_ms=now;
 c.tempo_bps=nominal(d)*(double)d->track.track_bpm_x100/6000.;
 if(!grid_phase(d,d->heard,&c.phase,&c.period_frames))return c;
 c.beats_per_second=d->heard_rate*d->r->rate/c.period_frames;
 c.nominal_beats_per_second=nominal(d)*grid_bpm(d,d->heard)/6000.;
 c.tempo_bps=c.nominal_beats_per_second;
 c.output_frame=d->timeline_output_frames;c.segment_count=d->segment_count;
 memcpy(c.segment,d->segment,d->segment_count*sizeof *d->segment);
 c.available=d->timeline_valid&&d->timeline_anchor_valid&&d->timeline_sink_frame&&
  !d->need_flush&&(uint32_t)(now-d->heard_at)<=150&&c.beats_per_second>0;
 return c;
}
/* Coordinates refer to accepted PCM, never a nominal-rate prediction. */
static int segment_at_wire(const struct sync_clock *c,uint64_t wire,double *phase,double *step,uint64_t *remaining,double *nominal_bps){
 if(!c->available)return 0;
 double output=(double)c->output_frame+(double)wire-(double)c->wire_frame;
 for(unsigned i=0;i<c->segment_count;i++){
  const struct sync_segment *s=&c->segment[i];
  if(output>=s->begin&&output<s->end){
   *phase=wrapped_beat(s->phase+(output-s->begin)*s->beat_step);*step=s->beat_step;
   if(remaining)*remaining=s->end-(uint64_t)output;
   if(nominal_bps)*nominal_bps=s->nominal_bps;
   return 1;
  }
 }
 return 0;
}
static uint64_t slip_frame(const struct deck *d, uint32_t now);
/* From the LOAD's turn on the deck until its track is on it. The deck still shows, and may play, the old track. */
static int load_under_way(const struct xz_xp_players *p,const struct deck *d){
 return d->state==XZ_XP_LOADING||d->track_search.pending||(d->load_waits&&d->load_waits==d->load_seq&&
  atomic_load_explicit(&p->loader_dropped[d->index],memory_order_acquire)!=d->load_waits);
}
/* Why UNLOAD does nothing now (extra_decks.h): only a deck that stands still, paused, cued or at its end, is emptied. */
static enum xz_extra_unload unload_refusal(const struct xz_xp_players *p,const struct deck *d){
 if(load_under_way(p,d))return XZ_EXTRA_UNLOAD_LOADING;
 if(!loaded(d->state))return XZ_EXTRA_UNLOAD_EMPTY;
 if(d->state==XZ_XP_SCRATCHING)return streaming(d->scratch.resume)?XZ_EXTRA_UNLOAD_PLAYING:XZ_EXTRA_UNLOAD_HELD;
 if(streaming(d->state))return XZ_EXTRA_UNLOAD_PLAYING;
 if(d->slip_bg.active||d->slip_reverse)return XZ_EXTRA_UNLOAD_SLIP;
 return d->reverse?XZ_EXTRA_UNLOAD_REV:XZ_EXTRA_UNLOAD_READY;
}
static void publish(struct xz_xp_players *p, struct deck *d, uint32_t now) {
 struct xz_master_observation actual={.deck=XZ_MASTER_UNKNOWN};
 if(p->master_observer)copy_master(p,&actual);
 struct xz_extra_deck v;
 memset(&v, 0, sizeof v);
 v.worker_load=d->render_load.latest;
 if(xz_diary_audio)xz_diary_audio((unsigned)d->index+2,d->underrun,v.worker_load.key_max_us,v.worker_load.samples!=0);
 v.worker_load.key_active=!!(atomic_load(&p->key_active)&(1u<<d->index));
 enum xz_xp_state s = d->state;
 /* Deck modes hold with or without a track, as the stock lamps show them. */
 v.vinyl = d->vinyl; v.master_tempo = d->master_tempo; v.quantize = d->quantize;v.quantize_den=d->sync_grid_den;
 v.remain = d->remain; v.auto_cue = d->auto_cue;
 v.known = XZ_EXTRA_KNOWN(XZ_EXTRA_F_VINYL) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_MASTER_TEMPO) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_QUANTIZE) |
           XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIME_MODE);
 if (s != XZ_XP_EMPTY && s != XZ_XP_ERROR) {
  v.loaded = 1;
  snprintf(v.title, sizeof v.title, "%s", d->track.title);
  snprintf(v.artist, sizeof v.artist, "%s", d->track.artist);
  snprintf(v.key, sizeof v.key, "%s", d->track.key);
  v.source = d->track.source;
  v.physical_source = d->track.physical_source;
  v.track_id = d->track.track_id;
  v.tempo_x100 = d->tempo_x100;
  v.tempo_range = d->tempo_range;
  v.tempo_reset = d->tempo_reset;
  v.master=atomic_load(&p->sync_master)==d->index;
  v.master_scope=v.master?XZ_EXTRA_MASTER_SCOPE_SOFTWARE:XZ_EXTRA_MASTER_SCOPE_NONE;
  v.sync=d->sync;
  v.sync.quantum_unknown=d->quantize&&!d->sync_grid_den;
  if(d->emergency.active){v.sync.source=XZ_EXTRA_SYNC_SOURCE_EMERGENCY;v.sync.tempo_matched=0;v.sync.master_paused=0;}
  if(p->master_observer&&!authority_same(&actual,&d->tempo_authority))v.sync.tempo_matched=0;
  if(s!=XZ_XP_PLAYING||d->need_flush||!d->timeline_valid){
   v.sync.locked=0;if(v.sync.requested&&v.sync.reason==XZ_EXTRA_SYNC_LOCKED)v.sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;
  }
  v.tempo_revision = d->tempo_revision;
  v.known |= XZ_EXTRA_KNOWN(XZ_EXTRA_F_TITLE) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_ARTIST) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_SOURCE) |
            XZ_EXTRA_KNOWN(XZ_EXTRA_F_TEMPO) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_MASTER) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_PLAYING) |
            XZ_EXTRA_KNOWN(XZ_EXTRA_F_HOT_CUES) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_TEMPO_RANGE) |
            XZ_EXTRA_KNOWN(XZ_EXTRA_F_SYNC) |
            (v.key[0] ? XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY) : 0);
  for (int i = 0; i < XZ_EXTRA_HOT_CUES; ++i)
   if (d->hot[i].set) v.hot_cue[i] = (struct xz_extra_cue){1, to_ms(d, d->hot[i].at), d->hot[i].rgb,
                                                           d->hot[i].loop ? to_ms(d, d->hot[i].end) : 0};
  for (int i = 0; i < XZ_EXTRA_HOT_CUES; ++i)
   xz_shell_cue_copy_comment(v.hot_comment[i], sizeof v.hot_comment[i], xz_shell_hot_name(d->hot_names, i, v.hot_cue[i].set, v.hot_cue[i].ms));
  for (int i = 0; i < XZ_EXTRA_HOT_CUES; ++i) v.stored_cue[i] = saved_hot(d, &d->saved_hot[i]);
  v.hot_called = d->called_hot;
  v.memory_count=(unsigned)d->memory_count;
  for(unsigned i=0;i<v.memory_count;i++){
   v.memory_cue[i]=(struct xz_extra_cue){1,d->memory[i].saved_ms,d->memory[i].rgb,d->memory[i].loop?d->memory[i].saved_end_ms:0};
   memcpy(v.memory_comment[i],d->memory[i].comment,sizeof v.memory_comment[i]);
  }
  v.known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_MEMORY_CUES);
  double published_bpm=grid_bpm(d,d->heard);
  if (published_bpm > 0) {
   v.track_bpm_x100 = (int32_t)llround(published_bpm);
   v.bpm_x100 = (int32_t)llround(published_bpm*(d->sync_rate_active?d->sync_rate:nominal(d)));
   v.known |= XZ_EXTRA_KNOWN(XZ_EXTRA_F_BPM);
  }
 }
 v.unload = unload_refusal(p, d);
 v.reverse = d->reverse; v.slip = d->slip; v.pad_mode = d->pad_mode; v.active_pad = d->active_pad;
 if (loaded(s)) {
  v.playing = streaming(s) && s != XZ_XP_SCRATCHING;
  v.cue_play = s == XZ_XP_SAMPLING;
  if (s == XZ_XP_PLAYING && d->search) v.scan_x10 = d->search * (int)lround((d->fast_search.active ? d->fast_search.rate : XZ_XP_SCAN_RATE) * 10.);
  v.held_playing = s == XZ_XP_SCRATCHING && streaming(d->scratch.resume);
  v.platter_contact = s == XZ_XP_SCRATCHING && d->scratch.contact;
  v.slip_active = d->slip_bg.active;
  v.loop.stored = d->loop.valid; v.loop.edit = d->loop.edit;
  v.total_ms = to_ms(d, d->r->frames);
  if (streaming(s)) { v.elapsed_ms = to_ms(d, d->heard); v.elapsed_at_ms = d->heard_at; }
  else { v.elapsed_ms = to_ms(d, d->pos >> 32); v.elapsed_at_ms = now; }
  v.cue_ms = to_ms(d, d->cue);
  v.loop.active = d->loop.active;
  v.loop.in_ms = to_ms(d, d->loop.in);
  v.loop.out_ms = to_ms(d, d->loop.out);
  /* Preserve zeroed padding: the visible-state revision compares the whole published object. */
  v.timeline.source_frame=streaming(s)?d->heard:d->pos>>32;v.timeline.sink_frame=d->timeline_sink_frame;
  v.timeline.observed_wire_frame=d->timeline_wire_completed;
  v.timeline.source_rate=d->r->rate;v.timeline.at_ms=streaming(s)?d->heard_at:now;v.timeline.revision=d->timeline_revision;
  v.timeline.route_epoch=d->epoch;v.timeline.load_revision=d->load_revision;v.timeline.transport_generation=d->generation;
  v.timeline.media_generation=d->media_generation;v.timeline.rate_ppm=(int32_t)llround(d->heard_rate*1000000.);
  v.timeline.moving=streaming(s)&&(d->submitted>d->completed||d->pending);
  if(!v.timeline.moving)v.timeline.rate_ppm=0;
  v.timeline.flags=XZ_EXTRA_TIMELINE_MOTION;
  if(!streaming(s))v.timeline.flags|=XZ_EXTRA_TIMELINE_ANCHOR|XZ_EXTRA_TIMELINE_RATE;
  else if(!d->need_flush&&d->timeline_anchor_valid&&(uint32_t)(now-d->heard_at)<=150u){
   v.timeline.flags|=XZ_EXTRA_TIMELINE_ANCHOR;
   if(d->timeline_valid)v.timeline.flags|=XZ_EXTRA_TIMELINE_RATE;
   if(d->timeline_sink_frame)v.timeline.flags|=XZ_EXTRA_TIMELINE_SINK_FRAME;
   if(d->output.rate_valid){v.timeline.completed_rate=d->output.rate;v.timeline.flags|=XZ_EXTRA_TIMELINE_APPLIED_RATE;}
   if(d->output.beat_valid){
    v.timeline.completed_beat_age_frames=d->output.beat_age;v.timeline.completed_beat_ms=d->output.beat_ms;
    v.timeline.flags|=XZ_EXTRA_TIMELINE_BEAT_HISTORY;
   }
  }
  if(v.slip_active){
   v.slip_ms=to_ms(d,slip_frame(d,now));
   /* In a slip pause only this moves: twenty steps a second, not a new view on every pass. */
   if(!v.timeline.moving)v.slip_ms-=v.slip_ms%50;
   else v.slip_at_ms=now?now:1;
  }
  v.known|=XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY_STATE);
  struct xz_deck_key *k=&v.key_state;
  k->owner=(struct xz_key_owner){.route_epoch=d->epoch,.load_revision=d->load_revision,.media_generation=d->media_generation};
  k->metadata_valid=xz_music_key_parse(d->track.key,&k->original);k->engine_ready=d->epoch!=0;
  k->desired_cents=d->key.desired;k->request_revision=d->key.revision;k->engaged=d->key.engaged;
  k->mt_before=d->key.mt_before;k->master_tempo=d->master_tempo;k->target_deck=d->key.target;
  if(d->emergency.active)k->audio_state=XZ_KEY_AUDIO_EMERGENCY;
  else if(d->epoch&&d->output.key_valid&&(!streaming(s)||(uint32_t)(now-d->heard_at)<=150u)){
   k->audio_state=d->output.key.state;k->applied_cents=d->output.key.cents;
   k->applied_revision=d->output.key.revision;k->transport_generation=d->generation;
   struct xz_key_snapshot ks={.loaded=k->metadata_valid,.original=k->original,.tempo_ratio=d->output.key.pitch_rate};
   k->playing_valid=k->audio_state==XZ_KEY_AUDIO_APPLIED&&xz_key_playing(&ks,k->applied_cents,&k->playing);
  }else if(d->epoch&&!d->key.ever_rendered&&!d->key.desired){
   k->audio_state=XZ_KEY_AUDIO_PREPARED;k->playing.key=k->original;
   k->playing_valid=k->metadata_valid&&!reversed(d)&&!d->search&&!d->ramp.active&&
    (d->master_tempo||fabs(speed(d,now)-1.)<1e-10);
  }
  if(k->playing_valid)xz_music_key_format(k->playing.key,XZ_KEY_CLASSIC,v.playing_key);
  v.known |= XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_CUE) |
             XZ_EXTRA_KNOWN(XZ_EXTRA_F_LOOP);
  const struct analysis *a = d->analysis;
  if (a && a->grid_count) { v.grid = a->grid; v.grid_count = a->grid_count; v.known |= XZ_EXTRA_KNOWN(XZ_EXTRA_F_GRID); }
  if (a && a->phrase_count) { v.phrases = a->phrases; v.phrase_count = a->phrase_count; }
  if (a && a->count) {
   v.wave.columns=a->columns;v.wave.count=a->count;v.wave.span_ms=a->span_ms;v.wave.normalization=a->normalization;
   v.known |= XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE);
  }
 }
 pthread_mutex_lock(&p->publish_lock);
 p->duplicate_rate[d->index]=nominal(d);
 p->duplicate_loop_in[d->index]=d->loop.in;p->duplicate_loop_out[d->index]=d->loop.out;
 p->duplicate_source[d->index]=(struct xz_extra_deck_event){.kind=XZ_EXTRA_IN_LOAD,.pressed=1};
 if(loaded(s)){
  p->duplicate_source[d->index].load.source=d->track.source;
  p->duplicate_source[d->index].load.track_id=d->track.track_id;
  p->duplicate_source[d->index].load.media_generation=d->media_generation;
  p->duplicate_source[d->index].load.route_epoch=d->epoch;
 }
 int selected=p->master_observer?observed_selection(&actual):atomic_load(&p->sync_master);
 v.master=selected==d->index;v.master_scope=v.master?(XZ_EXTRA_MASTER_SCOPE_SOFTWARE|(p->master_observer?XZ_EXTRA_MASTER_SCOPE_NATIVE:0)):0;
 if(!p->master_observer){
 if(selected<0&&v.sync.master_scope==XZ_EXTRA_MASTER_SCOPE_SOFTWARE){
  v.sync.tempo_matched=0;v.sync.master_paused=0;v.sync.source=XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;
  v.sync.locked=0;v.sync.master_deck=-1;v.sync.master_scope=0;
  if(v.sync.requested)v.sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;
 }else if(selected>=0&&v.sync.requested&&v.sync.master_deck!=selected+XZ_EXTRA_FIRST_DECK){
  v.sync.tempo_matched=0;v.sync.master_paused=0;v.sync.source=selected==d->index?XZ_EXTRA_SYNC_SOURCE_LIVE:XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;
  v.sync.locked=0;v.sync.master_deck=selected+XZ_EXTRA_FIRST_DECK;v.sync.master_scope=XZ_EXTRA_MASTER_SCOPE_SOFTWARE;
  v.sync.reason=selected==d->index?XZ_EXTRA_SYNC_MASTER_CLOCK:XZ_EXTRA_SYNC_DISCONTINUITY;
 }
 if(selected>=0&&selected!=d->index&&v.sync.requested&&
    d->sync_choice_seen!=atomic_load(&p->sync_choice_epoch)&&(v.sync.locked||v.sync.correction_ppm)){
  v.sync.locked=0;v.sync.correction_ppm=0;v.sync.reason=XZ_EXTRA_SYNC_DISCONTINUITY;
 }
 }else if(v.sync.requested&&(actual.deck<0||v.sync.master_deck!=actual.deck)){
  v.sync.tempo_matched=0;v.sync.master_paused=0;
  if(v.sync.source!=XZ_EXTRA_SYNC_SOURCE_EMERGENCY)v.sync.source=actual.deck==XZ_MASTER_NONE?XZ_EXTRA_SYNC_SOURCE_NONE:XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;
  v.sync.locked=0;v.sync.correction_ppm=0;v.sync.master_deck=actual.deck>=0?actual.deck:-1;
  v.sync.master_scope=actual.deck<0?0:actual.deck<2?XZ_EXTRA_MASTER_SCOPE_NATIVE:XZ_EXTRA_MASTER_SCOPE_NATIVE|XZ_EXTRA_MASTER_SCOPE_SOFTWARE;
  v.sync.reason=actual.deck==d->index+2?XZ_EXTRA_SYNC_MASTER_CLOCK:actual.deck==XZ_MASTER_EXTERNAL?XZ_EXTRA_SYNC_NATIVE_MASTER_UNSUPPORTED:XZ_EXTRA_SYNC_WAIT_MASTER;
 }
 p->tempo_view[d->index]=d->tempo_authority;
 p->clock[d->index]=loaded(d->state)?sync_clock(d,now):(struct sync_clock){0};
 const struct xz_extra_deck *before=&p->view[d->index];
 v.jog_content_epoch=s==XZ_XP_LOADING&&d->jog_load_pending?
  advance_jog_content_epoch(d->index):before->jog_content_epoch;
 if(s==XZ_XP_LOADING)d->jog_load_pending=0;
 if(!v.timeline.moving&&!before->timeline.moving&&v.elapsed_ms==before->elapsed_ms&&
    v.timeline.source_frame==before->timeline.source_frame&&v.timeline.revision==before->timeline.revision){
  v.elapsed_at_ms=before->elapsed_at_ms;v.timeline.at_ms=before->timeline.at_ms;
 }
 p->view_analysis[d->index]=loaded(s)?d->analysis:NULL;
 if(memcmp(before,&v,sizeof v)){
  p->view[d->index]=v;atomic_fetch_add_explicit(&p->revision,1,memory_order_release);
 }
 pthread_mutex_unlock(&p->publish_lock);
 atomic_store_explicit(&d->published_playing, v.playing || v.held_playing, memory_order_release);
 atomic_store(&d->published_state, (int)s);
}

static struct analysis *load_analysis(const char *dir, struct xz_anlz_extra *extra) {
 struct analysis *a = calloc(1, sizeof *a);
 if (a) atomic_init(&a->readers, 0);
 xz_anlz_extra_load(dir, extra);
 if (!a || !dir || !dir[0]) return a;
 struct xz_wave_load w;
 if (!xz_shana_three_band(dir, &w)) {
  /* PWV7 bytes are low, mid, high: the column layout. */
  a->columns = (struct xz_extra_column *)w.bands; a->count = w.count;
  a->span_ms = (uint32_t)((uint64_t)w.count * 1000u / PWV7_PER_SECOND);
  a->normalization = w.normalization;
 }
 a->grid = extra->grid; a->grid_count = extra->grid_count;
 extra->grid = NULL;
 a->phrases = extra->phrases; a->phrase_count = extra->phrase_count;
 extra->phrases = NULL;
 return a;
}

/* Each pass: where the store has to be ready. The deck's own head, its cue and its hot cues, exactly; the most wanted
   first, in the order audio/runtime.c tell_anchors gives them for decks 1 and 2. */
static void stem_anchor_add(int32_t anchor[XZ_XP_STEM_ANCHORS],unsigned *n,uint64_t frame){
 if(*n>=XZ_XP_STEM_ANCHORS||frame>INT32_MAX)return;
 int32_t v=(int32_t)frame;
 for(unsigned i=0;i<*n;i++)if(anchor[i]==v)return;
 anchor[(*n)++]=v;
}
static void stem_hint(struct deck *d){
 if(!d->stems||!loaded(d->state))return;
 struct stem_mix *m=&d->stem;
 if(!streaming(d->state))m->silent=1;
 struct xz_xp_stem_block block;d->stems->begin(d->stems->context,d->index,&block);
 if(!block.stream){m->anchored=NULL;return;}
 unsigned n=0;int32_t anchor[XZ_XP_STEM_ANCHORS]={0};
 stem_anchor_add(anchor,&n,d->cue);
 if(d->active_loop.armed)stem_anchor_add(anchor,&n,d->active_loop.in);
 for(unsigned i=0;i<XZ_EXTRA_HOT_CUES;i++)if(d->hot[i].set)stem_anchor_add(anchor,&n,d->hot[i].at);
 stem_anchor_add(anchor,&n,0);
 uint64_t at=d->pos>>32,slack=d->r->rate/100u;
 const struct memory_point *next=NULL,*back=NULL;
 for(int i=0;i<d->memory_count;i++){
  const struct memory_point *mp=&d->memory[i];
  if(mp->at>at+slack&&(!next||mp->at<next->at))next=mp;
  if(mp->at+slack<at&&(!back||mp->at>back->at))back=mp;
 }
 if(next)stem_anchor_add(anchor,&n,next->at);
 if(back)stem_anchor_add(anchor,&n,back->at);
 /* Only news: the store must never see the list half written while nothing changed. */
 int same=m->anchored==block.stream&&m->anchors==n&&!memcmp(m->anchor,anchor,sizeof anchor);
 memcpy(m->anchor,anchor,sizeof anchor);m->anchors=n;m->anchored=block.stream;
 int looping=d->loop.active&&d->loop.out>d->loop.in;
 d->stems->hint(d->stems->context,&block,(int64_t)(d->pos>>32),streaming(d->state),looping?(int64_t)d->loop.in:-1,same?NULL:m->anchor,n);
 d->stems->end(d->stems->context,d->index,&block);
}
static void set_tempo(struct deck *d);
static int load_inner(struct xz_xp_players *p, struct deck *d, const struct xz_extra_deck_event *e, uint32_t now, int next) {
 if(p->ram.invalidate)p->ram.invalidate(p->ram.context,(unsigned)d->index);
 struct xz_extra_track t;
 if(e->load.route_epoch && e->load.route_epoch != p->env.sink.link(p->env.sink.ctx)) { xz_xp_notice(p,"ROUTE CHANGED / LOAD REFUSED"); return 0; }
 memset(&t, 0, sizeof t);
 int resolved;
#ifdef XZ_XP_SERVICE_PROOF
 uint32_t sp_begin=p->env.now_ms();
#endif
 if (e->load.media_generation)
  resolved = p->env.resolve_checked ? p->env.resolve_checked(e->load.source, e->load.track_id, e->load.media_generation, &t) : -1;
 else resolved = p->env.resolve ? p->env.resolve(e->load.source, e->load.track_id, &t) : -1;
 SP_ONLY(sp_service(&d->sp,XP_SP_RESOLVER,resolved,sp_begin,p->env.now_ms()));
 if (resolved) { xz_xp_notice(p, e->load.media_generation ? "SOURCE CHANGED / LOAD REFUSED" : "TRACK NOT FOUND"); return 0; }
 if(e->load.route_epoch && e->load.route_epoch != p->env.sink.link(p->env.sink.ctx)) { xz_xp_notice(p,"ROUTE CHANGED / LOAD REFUSED"); return 0; }
 t.path[sizeof t.path - 1] = t.anlz_dir[sizeof t.anlz_dir - 1] = t.title[sizeof t.title - 1] = 0;
 t.artist[sizeof t.artist - 1] = t.key[sizeof t.key - 1] = 0;
 struct xz_stem_media *prepared=NULL;int why=XZ_MEDIA_UNREADABLE;
 if(next){
  prepared=xz_stem_media_open_why(t.path,XZ_XP_MP3_UNTRIMMED,&why);
  if(!prepared){xz_xp_notice(p,refused_notice(why,1));return 0;}
  float first[XZ_USB_BLOCK_FRAMES*2];
  if(!xz_stem_media_frames(prepared)||xz_stem_media_read(prepared,0,XZ_USB_BLOCK_FRAMES,first)){
   xz_stem_media_close(prepared);xz_xp_notice(p,"NEXT TRACK CANNOT BE READ");return 0;
  }
  struct xz_extra_track verify;
 #ifdef XZ_XP_SERVICE_PROOF
  uint32_t sp_verify_begin=p->env.now_ms();
#endif
  int stale=!p->env.resolve_checked||p->env.resolve_checked(e->load.source,e->load.track_id,e->load.media_generation,&verify);
  SP_ONLY(sp_service(&d->sp,XP_SP_RESOLVER,stale,sp_verify_begin,p->env.now_ms()));
  if(stale||e->load.route_epoch!=p->env.sink.link(p->env.sink.ctx)){
   xz_stem_media_close(prepared);xz_xp_notice(p,stale?"SOURCE CHANGED / NEXT REFUSED":"ROUTE CHANGED / NEXT REFUSED");return 0;
  }
 }
 if ((d->r->media||d->emergency.active)&&!next) { jump(d, 0, now); flush(p, d); }
 if(d->key.engaged)d->master_tempo=d->key.mt_before;
 atomic_fetch_and(&p->key_active,~(1u<<d->index));
 memset(&d->render_load,0,sizeof d->render_load);
 memset(&d->key,0,sizeof d->key);d->key.target=-1;key_history_reset(d);
 d->jog_load_pending=1;
 d->state = XZ_XP_LOADING; d->track = t;
 d->emergency.active=0;d->emergency.count=0;
 memset(&d->gate,0,sizeof d->gate);
 memset(&d->loop, 0, sizeof d->loop);
 memset(d->hot, 0, sizeof d->hot);
 if(d->slip_reverse)d->reverse=0;
 d->pad_hold=PAD_HOLD_NONE;
 d->active_pad = d->slip_pad = d->loop_pad = -1; d->slip_bg.active = d->slip_reverse = 0; d->ramp.active = 0;
 d->track_prev_known=0;
 d->slip = 0; d->slip_pause = 0; d->search = 0;   /* p.60: loading a track cancels SLIP */
 d->fast_search.active = 0; d->track_search.pending = 0;
 /* p.64: after SYNC off the synced tempo stays until the slider is moved or the track is reloaded: a load plays at
    the slider's tempo. Before, the synced rate stayed on every later track. */
 if (!d->sync.requested && d->sync_rate_active) {
  d->tempo_position = d->slider_position; d->tempo_fader = d->slider_fader; d->tempo_fader_known = d->slider_fader_known;
  set_tempo(d); d->tempo_revision++;
 }
 publish(p, d, now);
 retire_reader(p,d);
 retire(d, now);
 struct xz_stem_media *media = prepared?prepared:xz_stem_media_open_why(t.path, XZ_XP_MP3_UNTRIMMED, &why);
 if (!media) { xz_extra_order_release(d->order);d->order=NULL;stem_track(d,0);d->state = XZ_XP_ERROR; xz_xp_notice(p, refused_notice(why, 0)); return 0; }
 d->r->media = media; d->r->rate = xz_stem_media_rate(media); d->r->frames = xz_stem_media_frames(media);
 struct xz_anlz_extra extra;
 d->analysis = load_analysis(t.anlz_dir, &extra);
 if (d->track.track_bpm_x100 <= 0) d->track.track_bpm_x100 = extra.grid_bpm_x100;
 for (int i = 0; i < XZ_EXTRA_HOT_CUES; ++i)
  if (extra.hot_cue[i].set) {
   d->hot[i] = (struct hot){1, to_frames(d, extra.hot_cue[i].ms), extra.hot_cue[i].rgb, 0, 0};
   d->hot[i].loop = stored_loop_end(d, extra.hot_cue[i].ms, extra.hot_cue[i].end_ms, &d->hot[i].end);
  }
 memcpy(d->hot_names,extra.hot_names,sizeof d->hot_names);
 d->called_hot=0;
 if(d->pad_mode==XZ_EXTRA_PAD_CALL)d->pad_mode=XZ_EXTRA_PAD_HOT_CUE;
 d->active_loop.armed=d->active_loop.engaged=0;d->rev_rsv.active=d->hot_rsv.active=0;
 if(extra.active_loop_found&&stored_loop_end(d,extra.active_loop.ms,extra.active_loop.end_ms,&d->active_loop.out)){
  d->active_loop.in=to_frames(d,extra.active_loop.ms);d->active_loop.armed=1;
 }
 d->cue = d->auto_cue && extra.memory_cues_count > 0 ? to_frames(d, extra.memory_cues[0].ms) : 0;
 d->auto_cue_at = d->cue;
 /* CUE/LOOP CALL steps through the track's memory points (p.51). */
 d->memory_count = 0;
 for (int i = 0; i < extra.cue_list_count && d->memory_count < XZ_SHELL_MEMORY_CUES; ++i) {
  struct memory_point *m = &d->memory[d->memory_count];
  m->at = to_frames(d, extra.cue_list[i].ms); m->end = 0;m->rgb=extra.cue_list[i].rgb;m->saved_ms=extra.cue_list[i].ms;
  m->loop = extra.cue_list[i].loop && stored_loop_end(d, extra.cue_list[i].ms, extra.cue_list[i].end_ms, &m->end);
  m->saved_end_ms=m->loop?extra.cue_list[i].end_ms:0;
  xz_shell_cue_copy_comment(m->comment,sizeof m->comment,extra.cue_list[i].comment);
  d->memory_count++;
 }
 if(p->cue_read){
  struct xz_saved_cues saved={0};int found=p->cue_read(&t,e->load.media_generation,to_ms(d,d->r->frames),&saved);
  if(found>0&&saved.memory_count<=XZ_CUE_MEMORY){
   memset(d->hot,0,sizeof d->hot);
   for(unsigned i=0;i<8;i++)if(saved.hot[i].set){
    d->hot[i]=(struct hot){1,to_frames(d,saved.hot[i].ms),saved.hot[i].rgb,0,0};
    d->hot[i].loop=stored_loop_end(d,saved.hot[i].ms,saved.hot[i].end_ms,&d->hot[i].end);
   }
   d->memory_count=(int)saved.memory_count;int active=0;
   for(unsigned i=0;i<saved.memory_count;i++){
    struct memory_point *m=&d->memory[i];m->at=to_frames(d,saved.memory[i].ms);m->end=0;m->rgb=saved.memory[i].rgb;m->saved_ms=saved.memory[i].ms;
    m->loop=stored_loop_end(d,saved.memory[i].ms,saved.memory[i].end_ms,&m->end);
    m->saved_end_ms=m->loop?saved.memory[i].end_ms:0;
    const char *match=NULL;
    for(int j=0;j<extra.cue_list_count;j++)if(extra.cue_list[j].ms==saved.memory[i].ms){match=extra.cue_list[j].comment;break;}
    xz_shell_cue_copy_comment(m->comment,sizeof m->comment,match);
    active|=m->loop&&m->at==d->active_loop.in&&m->end==d->active_loop.out;
   }
   if(!active)d->active_loop.armed=0;
   d->cue=d->auto_cue&&d->memory_count?d->memory[0].at:0;d->auto_cue_at=d->cue;
  }else if(found<0)xz_xp_notice(p,"SAVED CUES INVALID / USING EXPORT");
 }
 xz_anlz_extra_free(&extra);
 /* AUTO CUE LEVEL set to a dB level: cue at the beginning of the sound, as stock finds it; MEMORY keeps the memory cue. */
 /* Measured on the unit against a stock deck (2026-11-25, five tracks at -60 and -36 dB): stock cues a constant
    XZ_XP_AUTO_CUE_LAG_MS after the first sample at the level, and in MEMORY a track without a memory cue cues as
    at -60 dB. */
 {int db=auto_cue_db(p);
  if(d->auto_cue&&!db&&!d->memory_count&&atomic_load_explicit(&p->auto_cue_level,memory_order_acquire)==9)db=-60; /* MEMORY as read from stock */
  if(d->auto_cue&&db){
   int64_t at=xz_xp_first_sound(d->r->media,d->r->frames,d->r->rate,db);
   /* The lag was fitted (native r121, five tagged MP3s, all within 3 ms of stock's cue) on a timeline without the
      Xing/Info frame in front that timing's stock grid adds (983271e2, heard SYNC). Count the cue from where the
      sound is without that frame so both measurements hold: cue numbers as r121, audio as r132. */
   uint32_t lead=xz_stem_media_lead(d->r->media);
   if(at>=(int64_t)lead)at-=lead;
   uint64_t lag=(uint64_t)d->r->rate*XZ_XP_AUTO_CUE_LAG_MS/1000u;
   d->cue=at<0?0:(uint64_t)at+lag<d->r->frames?(uint64_t)at+lag:(uint64_t)at;d->auto_cue_at=d->cue;
  }}
 memcpy(d->saved_hot,d->hot,sizeof d->hot);
 /* HOT CUE AUTO LOAD (p.55), as decks 1/2 follow it: the stored hot cues stay callable (HOT CUE CALL) and reach
    the pads at load only when the setting says so. A track search (next) never calls them up in rekordbox
    SETTING. */
 {
  int mode=hot_cue_auto_load(p);
  int up=mode==XZ_XP_HOT_CUE_AUTO_LOAD_ON||(mode==XZ_XP_HOT_CUE_AUTO_LOAD_LIBRARY&&t.autoload_hot_cues&&!next);
  if(!up)memset(d->hot,0,sizeof d->hot);
 }
 jump(d, d->cue, now);
 /* The deck starts at its cue point, often far from the head of the file. Read the first buffer there now, at
    load priority: otherwise PLAY's first read asks the stick on the real-time thread (cold tracks started
    30-55 ms late on the unit, warm ones 1-4 ms), and the RAM service leads from where the reader last read
    (ram/extra.c, "Leading"), the head of the file, until after that read. A failure here is met again, and
    reported, by the first render. */
 (void)fill_cache(d->r, d->cue);
 xz_stem_media_warm(d->r->media, d->cue, 4u);
 stick_let_go(&d->stick); /* before the stem service, which may wait for its worker, which waits for the claim */
 stem_track(d,d->stems?d->stems->prepare(d->stems->context,d->index,t.path,d->r->rate,d->r->frames,XZ_XP_MP3_UNTRIMMED):0);
 d->state = XZ_XP_CUED;
 d->load_revision++;d->media_generation=e->load.media_generation;
 if(p->ram.bind){
  unsigned assets=XZ_RAM_CUES;
  if(d->analysis&&d->analysis->columns)assets|=XZ_RAM_WAVE;
  if(d->analysis&&d->analysis->grid_count)assets|=XZ_RAM_GRID;
  p->ram.bind(p->ram.context,(unsigned)d->index,media,(unsigned)e->load.source,e->load.track_id,d->media_generation,t.path,assets);
 }
 SP_ONLY(sp_newsession(d,now));
 struct xz_extra_order *order=xz_extra_order_matches(e->load.order,e->load.source,e->load.media_generation,e->load.order_index,e->load.track_id)?e->load.order:NULL;
 xz_extra_order_retain(order);xz_extra_order_release(d->order);d->order=order;
 d->order_index=e->load.order_index;d->order_epoch=e->load.route_epoch;
 return 1;
}

static int current_master(struct xz_xp_players *p,const struct deck *d);
static int load(struct xz_xp_players *p, struct deck *d, const struct xz_extra_deck_event *e, uint32_t now, int next) {
 unsigned mask=e->load.source==1?1u:e->load.source==2?2u:3u;
 if(xz_diary_busy_begin)xz_diary_busy_begin(mask);
 int was_master=current_master(p,d);
 /* A load is not audio. It opens the file, scans it for seek points and reads its analysis: 100 to 170 ms of
    processor time, measured on the unit. At this worker's real-time priority that outranked the stock decks'
    file reader on the same core, and the first loads after start held the core for 600 ms. The loading deck
    plays nothing meanwhile, so the load runs at normal priority. */
 int scheduling[2]={0,0};
 if(xz_extra_thread_load_priority)xz_extra_thread_load_priority(1,scheduling);
 stick_claim(&d->stick);
 int result=load_inner(p,d,e,now,next);
 stick_let_go(&d->stick);
 if(xz_extra_thread_load_priority)xz_extra_thread_load_priority(0,scheduling);
 if(result&&was_master)d->master_load_handoff=1; /* M5: master_handoff passes master on */
 if(xz_diary_busy_end)xz_diary_busy_end(mask);
 return result;
}

static int32_t to_ms_rate(uint32_t rate, uint64_t frames) {
 uint64_t ms = rate ? frames * 1000u / rate : 0;
 return ms > INT32_MAX ? INT32_MAX : (int32_t)ms;
}
static uint64_t to_frames_rate(uint32_t rate, uint64_t total_frames, int32_t ms) {
 uint64_t f = ms > 0 ? (uint64_t)ms * rate / 1000u : 0;
 return f > total_frames ? total_frames : f;
}
static int stored_loop_end_rate(uint32_t rate, uint64_t total_frames, int32_t ms, int32_t end_ms, uint64_t *end) {
 if (ms < 0 || end_ms <= ms) return 0;
 uint64_t first = (uint64_t)ms * rate / 1000u;
 uint64_t last = (uint64_t)end_ms * rate / 1000u;
 if (first >= total_frames || last <= first || last > total_frames) return 0;
 *end = last; return 1;
}
static void free_prepared_load(struct prepared_load *res) {
 if (!res) return;
 if (res->media) xz_stem_media_close(res->media);
 xz_preread_track_free(res->preread);
 if (res->analysis) free_analysis(res->analysis);
 xz_extra_order_release(res->event.load.order);
 free(res);
}
static void free_prepared_load_list(struct prepared_load *res) {
 while (res) {
  struct prepared_load *next = res->dispose_next;
  res->dispose_next = NULL;
  free_prepared_load(res);
  res = next;
 }
}
static void loader_recycle_res(struct xz_xp_players *p, struct prepared_load *res) {
 if (!res) return;
 if (!p->loader_running) { free_prepared_load(res); return; }
 pthread_mutex_lock(&p->loader_lock);
 res->dispose_next = p->loader_free_res;
 p->loader_free_res = res;
 pthread_mutex_unlock(&p->loader_lock);
 xz_wake_set(&p->loader_wake);
}
static int loader_cancelled(struct xz_xp_players *p, int deck_index, uint32_t seq) {
 return atomic_load_explicit(&p->quit, memory_order_acquire) ||
        atomic_load_explicit(&p->loader_cancel[deck_index], memory_order_acquire) != seq;
}
static void set_notice_text(char out[64], const char *text) {
 snprintf(out, 64, "%s", text);
}
static uint64_t doubles_warm_frame(struct xz_xp_players *p, const struct load_request *req, const struct prepared_load *res);
static void loader_flush_releases(struct xz_xp_players *p);
static int loader_source_port(int source) { return source <= 2 ? source : source <= 6 ? 1 : 2; }
static int loader_abort_matches(const struct loader_abort *a, const struct load_request *req, const struct xz_extra_track *t) {
 if ((int32_t)(a->max_seq - req->seq) < 0) return 0;
 const char *prefix = a->port ? (a->slot == 1 ? "/media/usb1/" : a->slot == 2 ? "/media/usb2/" : "") : a->stick;
 if (a->port && (req->event.load.source == a->slot || t->physical_source == a->slot ||
                 loader_source_port(req->event.load.source) == a->slot))
  return 1;
 return xz_usb_on_stick(t->path, prefix);
}
/* Off-RT load preparation: resolves track metadata, opens & pre-faults media, parses analysis/cues,
   computes AUTO CUE, and pre-warms initial PCM tiles at cue while the playing deck keeps streaming at RR 59. */
static void prepare_load(struct xz_xp_players *p, int deck_index, const struct load_request *req, struct prepared_load *res) {
 const struct xz_extra_deck_event *e = &req->event;
 unsigned mask = e->load.source == 1 ? 1u : e->load.source == 2 ? 2u : 3u;
 int stick = 0;
 if (xz_diary_busy_begin) xz_diary_busy_begin(mask);
 /* As load() does. Without it the RAM copies and the stem work of the other decks shared the stick with this load
    (an MP3 took 4.03 s to load, 2.75 s with it). */
 stick_claim(&stick);
 if (e->load.route_epoch && e->load.route_epoch != p->env.sink.link(p->env.sink.ctx)) {
  set_notice_text(res->notice, "ROUTE CHANGED / LOAD REFUSED");
  goto done;
 }
 struct xz_extra_track t;
 memset(&t, 0, sizeof t);
 int resolved;
#ifdef XZ_XP_SERVICE_PROOF
 uint32_t sp_begin = p->env.now_ms();
#endif
 if (e->load.media_generation)
  resolved = p->env.resolve_checked ? p->env.resolve_checked(e->load.source, e->load.track_id, e->load.media_generation, &t) : -1;
 else resolved = p->env.resolve ? p->env.resolve(e->load.source, e->load.track_id, &t) : -1;
#ifdef XZ_XP_SERVICE_PROOF
 res->sp_resolver_rc[0] = resolved; res->sp_resolver_begin[0] = sp_begin;
 res->sp_resolver_end[0] = p->env.now_ms(); res->sp_resolver_n = 1;
#endif
 if (resolved) {
  set_notice_text(res->notice, e->load.media_generation ? "SOURCE CHANGED / LOAD REFUSED" : "TRACK NOT FOUND");
  goto done;
 }
 /* Its head names the stick; a stick that goes from here on finds this load by it. If that stick or port already went
    while resolve_checked was reading export.pdb, abort before opening t.path and wake any deferred release. */
 {
  int abort_load = 0;
  pthread_mutex_lock(&p->loader_lock);
  for (unsigned k = 0; k < p->loader_abort_count[deck_index]; ++k)
   if (loader_abort_matches(&p->loader_aborts[deck_index][k], req, &t)) { abort_load = 1; break; }
  if (abort_load) res->aborted = 1;
  else snprintf(p->loader_path[deck_index], sizeof p->loader_path[deck_index], "%.*s",
                (int)sizeof p->loader_path[deck_index] - 1, t.path);
  pthread_mutex_unlock(&p->loader_lock);
  if (abort_load) goto done;
  loader_flush_releases(p);
 }
 if (loader_cancelled(p, deck_index, req->seq)) goto done;
 if (e->load.route_epoch && e->load.route_epoch != p->env.sink.link(p->env.sink.ctx)) {
  set_notice_text(res->notice, "ROUTE CHANGED / LOAD REFUSED");
  goto done;
 }
 t.path[sizeof t.path - 1] = t.anlz_dir[sizeof t.anlz_dir - 1] = t.title[sizeof t.title - 1] = 0;
 t.artist[sizeof t.artist - 1] = t.key[sizeof t.key - 1] = 0;
 int why = XZ_MEDIA_UNREADABLE;
 struct xz_stem_media *media = xz_stem_media_open_why(t.path, XZ_XP_MP3_UNTRIMMED, &why);
 if (!media) {
  set_notice_text(res->notice, refused_notice(why, req->next));
  goto done;
 }
 if (req->next) {
  float first[XZ_USB_BLOCK_FRAMES * 2];
  if (!xz_stem_media_frames(media) || xz_stem_media_read(media, 0, XZ_USB_BLOCK_FRAMES, first)) {
   xz_stem_media_close(media);
   set_notice_text(res->notice, "NEXT TRACK CANNOT BE READ");
   goto done;
  }
  struct xz_extra_track verify;
#ifdef XZ_XP_SERVICE_PROOF
  uint32_t sp_vbegin = p->env.now_ms();
#endif
  int stale = !p->env.resolve_checked || p->env.resolve_checked(e->load.source, e->load.track_id, e->load.media_generation, &verify);
#ifdef XZ_XP_SERVICE_PROOF
  res->sp_resolver_rc[1] = stale; res->sp_resolver_begin[1] = sp_vbegin;
  res->sp_resolver_end[1] = p->env.now_ms(); res->sp_resolver_n = 2;
#endif
  if (stale || e->load.route_epoch != p->env.sink.link(p->env.sink.ctx)) {
   xz_stem_media_close(media);
   set_notice_text(res->notice, stale ? "SOURCE CHANGED / NEXT REFUSED" : "ROUTE CHANGED / NEXT REFUSED");
   goto done;
  }
 }
 if (loader_cancelled(p, deck_index, req->seq)) { xz_stem_media_close(media); goto done; }
 res->media = media;
 res->rate = xz_stem_media_rate(media);
 res->frames = xz_stem_media_frames(media);
 res->track = t;
 struct xz_anlz_extra extra;
 res->analysis = load_analysis(t.anlz_dir, &extra);
 if (res->track.track_bpm_x100 <= 0) res->track.track_bpm_x100 = extra.grid_bpm_x100;
 for (int i = 0; i < XZ_EXTRA_HOT_CUES; ++i)
  if (extra.hot_cue[i].set) {
   res->hot[i] = (struct hot){1, to_frames_rate(res->rate, res->frames, extra.hot_cue[i].ms), extra.hot_cue[i].rgb, 0, 0};
   res->hot[i].loop = stored_loop_end_rate(res->rate, res->frames, extra.hot_cue[i].ms, extra.hot_cue[i].end_ms, &res->hot[i].end);
  }
 memcpy(res->hot_names, extra.hot_names, sizeof res->hot_names);
 if (extra.active_loop_found &&
     stored_loop_end_rate(res->rate, res->frames, extra.active_loop.ms, extra.active_loop.end_ms, &res->active_loop.out)) {
  res->active_loop.in = to_frames_rate(res->rate, res->frames, extra.active_loop.ms);
  res->active_loop.armed = 1;
 }
 res->cue = req->auto_cue && extra.memory_cues_count > 0
  ? to_frames_rate(res->rate, res->frames, extra.memory_cues[0].ms) : 0;
 res->auto_cue_at = res->cue;
 res->memory_count = 0;
 for (int i = 0; i < extra.cue_list_count && res->memory_count < XZ_SHELL_MEMORY_CUES; ++i) {
  struct memory_point *m = &res->memory[res->memory_count];
  m->at = to_frames_rate(res->rate, res->frames, extra.cue_list[i].ms); m->end = 0;
  m->rgb = extra.cue_list[i].rgb; m->saved_ms = extra.cue_list[i].ms;
  m->loop = extra.cue_list[i].loop && stored_loop_end_rate(res->rate, res->frames, extra.cue_list[i].ms, extra.cue_list[i].end_ms, &m->end);
  m->saved_end_ms = m->loop ? extra.cue_list[i].end_ms : 0;
  xz_shell_cue_copy_comment(m->comment, sizeof m->comment, extra.cue_list[i].comment);
  res->memory_count++;
 }
 if (p->cue_read) {
  struct xz_saved_cues saved = {0};
  int found = p->cue_read(&t, e->load.media_generation, to_ms_rate(res->rate, res->frames), &saved);
  if (found > 0 && saved.memory_count <= XZ_CUE_MEMORY) {
   memset(res->hot, 0, sizeof res->hot);
   for (unsigned i = 0; i < 8; i++) if (saved.hot[i].set) {
    res->hot[i] = (struct hot){1, to_frames_rate(res->rate, res->frames, saved.hot[i].ms), saved.hot[i].rgb, 0, 0};
    res->hot[i].loop = stored_loop_end_rate(res->rate, res->frames, saved.hot[i].ms, saved.hot[i].end_ms, &res->hot[i].end);
   }
   res->memory_count = (int)saved.memory_count; int loop_active = 0;
   for (unsigned i = 0; i < saved.memory_count; i++) {
    struct memory_point *m = &res->memory[i];
    m->at = to_frames_rate(res->rate, res->frames, saved.memory[i].ms); m->end = 0;
    m->rgb = saved.memory[i].rgb; m->saved_ms = saved.memory[i].ms;
    m->loop = stored_loop_end_rate(res->rate, res->frames, saved.memory[i].ms, saved.memory[i].end_ms, &m->end);
    m->saved_end_ms = m->loop ? saved.memory[i].end_ms : 0;
    const char *match = NULL;
    for (int j = 0; j < extra.cue_list_count; j++) if (extra.cue_list[j].ms == saved.memory[i].ms) { match = extra.cue_list[j].comment; break; }
    xz_shell_cue_copy_comment(m->comment, sizeof m->comment, match);
    loop_active |= m->loop && m->at == res->active_loop.in && m->end == res->active_loop.out;
   }
   if (!loop_active) res->active_loop.armed = 0;
   res->cue = req->auto_cue && res->memory_count ? res->memory[0].at : 0;
   res->auto_cue_at = res->cue;
  } else if (found < 0) res->saved_cues_invalid = 1;
 }
 xz_anlz_extra_free(&extra);
 if (loader_cancelled(p, deck_index, req->seq)) goto done;
 {
  int db = req->auto_cue_db;
  if (req->auto_cue && !db && !res->memory_count && req->auto_cue_memory_fallback) db = -60;
  if (req->auto_cue && db) {
   int64_t at = xz_xp_first_sound(media, res->frames, res->rate, db);
   uint32_t lead = xz_stem_media_lead(media);
   if (at >= (int64_t)lead) at -= lead;
   uint64_t lag = (uint64_t)res->rate * XZ_XP_AUTO_CUE_LAG_MS / 1000u;
   res->cue = at < 0 ? 0 : (uint64_t)at + lag < res->frames ? (uint64_t)at + lag : (uint64_t)at;
   res->auto_cue_at = res->cue;
  }
 }
 memcpy(res->saved_hot, res->hot, sizeof res->hot);
 {
  int mode = req->hot_cue_auto_load_mode;
  int up = mode == XZ_XP_HOT_CUE_AUTO_LOAD_ON || (mode == XZ_XP_HOT_CUE_AUTO_LOAD_LIBRARY && t.autoload_hot_cues && !req->next);
  if (!up) memset(res->hot, 0, sizeof res->hot);
 }
 if (loader_cancelled(p, deck_index, req->seq)) goto done;
 {
  /* Instant Doubles starts where the source plays, not at the cue: read that place here, or the real-time worker's
     first read asks the stick while the source plays on. */
  uint64_t first = req->doubles ? doubles_warm_frame(p, req, res) : res->cue;
  uint64_t begin = first / CACHE * CACHE;
  if (!xz_stem_media_read(media, (int64_t)begin, CACHE + 1, res->cache_pcm)) {
   res->cached = 1; res->cache_begin = begin;
  }
  xz_stem_media_warm(media, first, 4u);
 }
 stick_let_go(&stick); /* all is read; and before the stem service, as in load_inner */
 const struct xz_xp_stem_service *stems = p->deck[deck_index].stems;
 if (stems) res->stem_token = stems->prepare(stems->context, deck_index, t.path, res->rate, res->frames, XZ_XP_MP3_UNTRIMMED);
 res->preread = xz_preread_track_make(media, t.path, e->load.source, e->load.media_generation, ++p->preread_serial);
 res->ok = 1;
done:
 stick_let_go(&stick);
 if (xz_diary_busy_end) xz_diary_busy_end(mask);
}
static void submit_async_load(struct xz_xp_players *p, struct deck *d, const struct xz_extra_deck_event *e,
                              int next, int auto_play, int doubles, int doubles_peer, uint32_t doubles_source_rev,
                              int was_playing) {
 d->load_seq++;
 if (!d->load_seq) d->load_seq = 1;
 uint32_t seq = d->load_seq;
 d->load_waits = seq;
 atomic_store_explicit(&p->loader_cancel[d->index], seq, memory_order_release);
 struct load_request req = {
  .seq = seq, .event = *e, .next = next, .auto_play = auto_play,
  .doubles = doubles, .doubles_peer = doubles_peer, .was_playing = was_playing,
  .doubles_source_rev = doubles_source_rev,
  .auto_cue = d->auto_cue, .auto_cue_db = auto_cue_db(p),
  .auto_cue_memory_fallback = atomic_load_explicit(&p->auto_cue_level, memory_order_acquire) == 9,
  .hot_cue_auto_load_mode = hot_cue_auto_load(p)
 };
 xz_extra_order_retain(req.event.load.order);
 struct xz_extra_order *old_order = NULL;
 struct prepared_load *old_done = NULL;
 pthread_mutex_lock(&p->loader_lock);
 if (p->loader_has_req[d->index]) old_order = p->loader_req[d->index].event.load.order;
 p->loader_req[d->index] = req;
 p->loader_has_req[d->index] = 1;
 old_done = p->loader_done[d->index];
 p->loader_done[d->index] = NULL;
 atomic_store_explicit(&p->loader_ready[d->index], 0, memory_order_release);
 if (old_done) {
  old_done->dispose_next = p->loader_free_res;
  p->loader_free_res = old_done;
 }
 pthread_mutex_unlock(&p->loader_lock);
 xz_wake_set(&p->loader_wake);
 if (old_order) xz_extra_order_release(old_order);
}
/* Instant Doubles (manual p.65). Stock copies the sync master's track (Sentinel, firmware 1.26 0xae324: GetSyncMasterPlayerNo),
   or the other local deck's when the pressed deck is the master itself; the copy starts at the source's position, playing if it
   plays, forward, without its loop. Here the master may be DECK 1/2 (DOUBLES_NATIVE) or the other software deck; with no
   master the other software deck is copied, as before. */
#define DOUBLES_NATIVE (-1)
#define DOUBLES_USUAL_LEAD_S .0335 /* 16 URBs of 8 packets and one pump turn; only where the wire cannot be read */
struct doubles_state {
 double at_ms, rate;
 int32_t tempo_x100;
 int tempo_range, reverse, playing;   /* tempo_range 0: the smallest range that holds tempo_x100 */
 int loop; uint64_t loop_in, loop_out;
};
static int doubles_from_native(struct xz_xp_players *p) {
 if (!p->native_source) return 0;
 if (p->master_observer) {
  struct xz_master_observation actual;
  copy_master(p, &actual);
  return actual.deck == 0 || actual.deck == 1;
 }
 struct xz_sync_native_snapshot clock; struct xz_sync_native_load load;
 return atomic_load(&p->sync_master) < 0 && p->native_source(&clock, &load);
}
/* The master's track as a LOAD for this deck; 0 while the master is changing its track or plays one that is not on a USB stick. */
static int doubles_native_load(struct xz_xp_players *p, const struct deck *d, struct xz_extra_deck_event *out) {
 struct xz_sync_native_snapshot clock; struct xz_sync_native_load load;
 memset(out, 0, sizeof *out);
 if (!p->native_source(&clock, &load)) return 0;
 out->kind = XZ_EXTRA_IN_LOAD; out->pressed = 1;
 out->load.source = load.source; out->load.track_id = load.track_id;
 out->load.media_generation = load.media_generation; out->load.route_epoch = d->epoch;
 return 1;
}
/* Where the source is now, or 0 when it no longer holds the track that was loaded for the copy. */
static int doubles_read(struct xz_xp_players *p, const struct xz_extra_deck_event *e, int peer, uint32_t revision,
                        struct doubles_state *out) {
 memset(out, 0, sizeof *out);
 if (peer == DOUBLES_NATIVE) {
  struct xz_sync_native_snapshot clock; struct xz_sync_native_load load;
  if (!p->native_source || !p->native_source(&clock, &load) || load.source != e->load.source || load.track_id != e->load.track_id ||
      load.media_generation != e->load.media_generation) return 0;
  /* The clock is read every 33 ms. One that has stood for longer than a second no longer says where the deck is. */
  uint32_t age = p->env.now_ms() - clock.captured_ms;
  if (age > 1000u) return 0;
  out->at_ms = clock.position_frames / 44.1;
  if (clock.playing) out->at_ms += ((double)age - (double)clock.output_latency_us / 1000.) * (double)clock.speed;
  out->rate = (double)clock.speed; out->tempo_x100 = (int32_t)lround((out->rate - 1.) * 10000.);
  out->playing = clock.playing;
  return 1;
 }
 pthread_mutex_lock(&p->publish_lock);
 struct xz_extra_deck_event current = p->duplicate_source[peer];
 struct xz_extra_deck view = p->view[peer];
 out->rate = p->duplicate_rate[peer];
 out->loop_in = p->duplicate_loop_in[peer]; out->loop_out = p->duplicate_loop_out[peer];
 pthread_mutex_unlock(&p->publish_lock);
 if (!view.loaded || view.timeline.load_revision != revision || current.load.source != e->load.source ||
     current.load.track_id != e->load.track_id || current.load.media_generation != e->load.media_generation ||
     current.load.route_epoch != e->load.route_epoch) return 0;
 out->at_ms = view.elapsed_ms;
 uint32_t now = p->env.now_ms();
 if ((uint32_t)(now - view.timeline.at_ms) <= 150u) xz_extra_project_ms_limit(&view, now, 150u, &out->at_ms);
 out->tempo_range = view.tempo_range; out->tempo_x100 = view.tempo_x100; out->reverse = view.reverse;
 out->playing = view.playing || view.held_playing; out->loop = view.loop.active;
 return 1;
}
/* The source frame that is heard lead seconds from now, within the source's loop. */
static uint64_t doubles_frame(const struct doubles_state *from, double lead, uint32_t rate, uint64_t frames) {
 double at = from->at_ms;
 if (from->playing) at += lead * 1000. * from->rate * (from->reverse ? -1. : 1.);
 double frame = at * rate / 1000.;
 if (from->loop && from->loop_out > from->loop_in && from->loop_out <= frames) {
  double in = (double)from->loop_in, length = (double)(from->loop_out - from->loop_in);
  if (from->reverse ? frame < in && from->at_ms * rate / 1000. >= in : frame >= (double)from->loop_out) {
   frame = in + fmod(frame - in, length); if (frame < in) frame += length;
  }
 }
 return frame <= 0 ? 0 : frame >= (double)frames ? frames : (uint64_t)llround(frame);
}
/* Loader thread: about where the copy will start. */
static uint64_t doubles_warm_frame(struct xz_xp_players *p, const struct load_request *req, const struct prepared_load *res) {
 struct doubles_state from;
 return doubles_read(p, &req->event, req->doubles_peer, req->doubles_source_rev, &from)
  ? doubles_frame(&from, DOUBLES_USUAL_LEAD_S, res->rate, res->frames) : res->cue;
}
/* How long after now the first frame submitted now is heard: the audio already on the USB wire, silence for a deck that
   was stopped, plays first. Read here because a stopped deck does not follow the wire (landing_seconds is for one that plays). */
static double doubles_lead(struct xz_xp_players *p, struct deck *d) {
 xz_usb_position wire; memset(&wire, 0, sizeof wire);
 for (int tries = 0; tries < 3; tries++) if (SP_POSITION(p, d, &wire) == XZ_USB_OK && wire.wire_observed_at_us)
  return wire_lead_seconds(wire.wire_submitted_frames, wire.wire_completed_frames,
                           (uint32_t)(wire.wire_observed_at_us / 1000u), p->env.now_ms());
 return DOUBLES_USUAL_LEAD_S;
}
/* The copy is on the deck: join the source. Stock aims at the master's place plus the time gone since it was read, and starts
   only once its reader is ready there (BeatSync::duplicateMaster, firmware 1.26 0x4ed78); so does this: the read that may ask
   the stick comes first, then the source is read again and the jump aimed at where it will be when this deck is heard.
   Aimed at where the source was, the copy played one wire queue (about 33 ms) behind it, plus that read. */
static void doubles_join(struct xz_xp_players *p, struct deck *d, const struct xz_extra_deck_event *e, int peer, uint32_t revision,
                         uint32_t now) {
 struct doubles_state from;
 /* The loader has read this place already. Where it has not (no loader thread, or a long wait), the source may leave the
    block that was read while the stick answered: look again. */
 for (int tries = 0; tries < 3 && doubles_read(p, e, peer, revision, &from) && from.playing; tries++) {
  uint64_t first = doubles_frame(&from, doubles_lead(p, d), d->r->rate, d->r->frames);
  if (d->r->cached && first >= d->r->begin && first < d->r->begin + CACHE) break;
  (void)fill_cache(d->r, first); xz_stem_media_warm(d->r->media, first, 4u);
 }
 if (!doubles_read(p, e, peer, revision, &from)) { xz_xp_notice(p, "DOUBLES SOURCE CHANGED"); return; }
 int range = from.tempo_range ? from.tempo_range : d->tempo_range;
 if (!from.tempo_range) while (abs(from.tempo_x100) > range * 100 && range < 100) range = range < 10 ? 10 : range < 16 ? 16 : 100;
 d->tempo_range = range; d->tempo_x100 = from.tempo_x100; d->tempo_revision++;
 d->tempo_position = (int32_t)((int64_t)d->tempo_x100 * XZ_EXTRA_TEMPO_SPAN / (d->tempo_range * 100));
 d->tempo_reset = 0; d->tempo_fader_known = 0;
 d->reverse = from.reverse; d->sync_rate = from.rate; d->sync_rate_active = 1;
 if (from.loop && from.loop_out > from.loop_in && from.loop_out <= d->r->frames) {
  d->loop.in = from.loop_in; d->loop.out = from.loop_out; d->loop.has_in = d->loop.valid = d->loop.active = 1;
 }
 jump(d, doubles_frame(&from, from.playing ? doubles_lead(p, d) : 0, d->r->rate, d->r->frames), now);
 if (from.playing) start(d, now);
}
static void commit_async_load(struct xz_xp_players *p, struct deck *d, uint32_t now) {
 if (!atomic_load_explicit(&p->loader_ready[d->index], memory_order_acquire)) return;
 if (d->retired_count >= XZ_XP_RETIRE_SLOTS) return;
 struct prepared_load *res = NULL;
 pthread_mutex_lock(&p->loader_lock);
 res = p->loader_done[d->index];
 p->loader_done[d->index] = NULL;
 atomic_store_explicit(&p->loader_ready[d->index], 0, memory_order_release);
 pthread_mutex_unlock(&p->loader_lock);
 if (!res) return;
#ifdef XZ_XP_SERVICE_PROOF
 for (unsigned i = 0; i < res->sp_resolver_n; ++i)
  sp_service(&d->sp, XP_SP_RESOLVER, res->sp_resolver_rc[i], res->sp_resolver_begin[i], res->sp_resolver_end[i]);
#endif
 if (res->seq != d->load_seq) { loader_recycle_res(p, res); return; }
 d->load_waits = 0;
 if (res->event.load.route_epoch && res->event.load.route_epoch != d->epoch) {
  if (res->ok) xz_xp_notice(p, res->next ? "ROUTE CHANGED / NEXT REFUSED" : "ROUTE CHANGED / LOAD REFUSED");
  loader_recycle_res(p, res);
  return;
 }
 if (!res->ok) {
  if (res->notice[0]) xz_xp_notice(p, res->notice);
  loader_recycle_res(p, res);
  return;
 }
 int was_master = current_master(p, d);
 int playing = d->state == XZ_XP_PLAYING || d->state == XZ_XP_SAMPLING ||
               (d->state == XZ_XP_SCRATCHING && streaming(d->scratch.resume));
 if (!res->auto_play && !res->next && playing && atomic_load_explicit(&p->load_lock, memory_order_acquire)) {
  xz_xp_notice(p, load_lock_notice(d->index));
  loader_recycle_res(p, res);
  return;
 }
 if (p->ram.invalidate) p->ram.invalidate(p->ram.context, (unsigned)d->index);
 if ((d->r->media || d->emergency.active) && !res->next) { jump(d, 0, now); flush(p, d); }
 if (d->key.engaged) d->master_tempo = d->key.mt_before;
 atomic_fetch_and(&p->key_active, ~(1u << d->index));
 memset(&d->render_load, 0, sizeof d->render_load);
 memset(&d->key, 0, sizeof d->key); d->key.target = -1; key_history_reset(d);
 d->jog_load_pending = 1;
 d->state = XZ_XP_LOADING; d->track = res->track;
 d->emergency.active = 0; d->emergency.count = 0;
 memset(&d->gate, 0, sizeof d->gate);
 memset(&d->loop, 0, sizeof d->loop);
 memset(d->hot, 0, sizeof d->hot);
 if (d->slip_reverse) d->reverse = 0;
 d->pad_hold = PAD_HOLD_NONE;
 d->active_pad = d->slip_pad = d->loop_pad = -1; d->slip_bg.active = d->slip_reverse = 0; d->ramp.active = 0;
 d->track_prev_known = 0;
 d->slip = 0; d->slip_pause = 0; d->search = 0;
 d->fast_search.active = 0; d->track_search.pending = 0;
 if (!d->sync.requested && d->sync_rate_active) {
  d->tempo_position = d->slider_position; d->tempo_fader = d->slider_fader; d->tempo_fader_known = d->slider_fader_known;
  set_tempo(d); d->tempo_revision++;
 }
 publish(p, d, now);
 retire_reader(p, d);
 retire(d, now);
 d->r->media = res->media; res->media = NULL;
 d->r->rate = res->rate; d->r->frames = res->frames;
 d->r->cached = res->cached; d->r->begin = res->cache_begin;
 if (res->cached) memcpy(d->r->pcm, res->cache_pcm, sizeof d->r->pcm);
 d->r->media_at = res->cached ? (int64_t)(res->cache_begin + CACHE + 1) : -1; /* where it was warmed: PLAY goes on there */
 d->preread.track = res->preread; res->preread = NULL; d->preread.planned = 0;
 d->analysis = res->analysis; res->analysis = NULL;
 memcpy(d->hot, res->hot, sizeof d->hot);
 memcpy(d->saved_hot, res->saved_hot, sizeof d->saved_hot);
 memcpy(d->hot_names, res->hot_names, sizeof d->hot_names);
 d->called_hot = 0;
 if (d->pad_mode == XZ_EXTRA_PAD_CALL) d->pad_mode = XZ_EXTRA_PAD_HOT_CUE;
 d->active_loop.armed = res->active_loop.armed; d->active_loop.engaged = 0;
 d->active_loop.in = res->active_loop.in; d->active_loop.out = res->active_loop.out;
 d->rev_rsv.active = d->hot_rsv.active = 0;
 d->memory_count = res->memory_count;
 if (d->memory_count > 0) memcpy(d->memory, res->memory, (size_t)d->memory_count * sizeof d->memory[0]);
 d->cue = res->cue; d->auto_cue_at = res->auto_cue_at;
 if (res->saved_cues_invalid) xz_xp_notice(p, "SAVED CUES INVALID / USING EXPORT");
 jump(d, d->cue, now);
 stem_track(d, res->stem_token);
 d->state = XZ_XP_CUED;
 d->load_revision++; d->media_generation = res->event.load.media_generation;
 if (p->ram.bind) {
  unsigned assets = XZ_RAM_CUES;
  if (d->analysis && d->analysis->columns) assets |= XZ_RAM_WAVE;
  if (d->analysis && d->analysis->grid_count) assets |= XZ_RAM_GRID;
  p->ram.bind(p->ram.context, (unsigned)d->index, d->r->media, (unsigned)res->event.load.source,
              res->event.load.track_id, d->media_generation, d->track.path, assets);
 }
 SP_ONLY(sp_newsession(d, now));
 struct xz_extra_order *order = xz_extra_order_matches(res->event.load.order, res->event.load.source,
  res->event.load.media_generation, res->event.load.order_index, res->event.load.track_id) ? res->event.load.order : NULL;
 xz_extra_order_retain(order); xz_extra_order_release(d->order); d->order = order;
 d->order_index = res->event.load.order_index; d->order_epoch = res->event.load.route_epoch;
 if (res->doubles) {
  doubles_join(p, d, &res->event, res->doubles_peer, res->doubles_source_rev, now);
 } else if (res->auto_play) {
  if (d->cue) { d->cue = d->auto_cue_at = 0; jump(d, 0, now); d->state = XZ_XP_CUED; }
  start(d, now);
 } else if ((playing || res->was_playing) && !d->auto_cue) {
  start(d, now);
 }
 if (was_master) d->master_load_handoff = 1;
 loader_recycle_res(p, res);
}
static void cancel_and_drain_loader(struct xz_xp_players *p, struct deck *d) {
 (void)d;
 if (p->loader_running) xz_wake_set(&p->loader_wake);
}
static int loader_release_busy_locked(const struct xz_xp_players *p, const struct deferred_release *r) {
 if (!p->loader_running) return 0;
 if (r->wait_preread && p->loader_prereading[r->deck]) return 1;
 if (r->wait_run && p->loader_busy[r->deck] && p->loader_run[r->deck] == r->wait_run) {
  if (p->loader_prereading[r->deck] || r->port || !p->loader_path[r->deck][0] ||
      xz_usb_on_stick(p->loader_path[r->deck], r->stick))
   return 1;
 }
 if (r->wait_req_seq) {
  if (p->loader_has_req[r->deck] && p->loader_req[r->deck].seq == r->wait_req_seq) return 1;
  if (p->loader_busy[r->deck] && !p->loader_prereading[r->deck] &&
      p->loader_active_seq[r->deck] == r->wait_req_seq &&
      (!p->loader_path[r->deck][0] || xz_usb_on_stick(p->loader_path[r->deck], r->stick)))
   return 1;
 }
 return 0;
}
static int ram_release_busy(const struct xz_xp_players *p, int port, int slot, const char *stick) {
 return p->ram.busy ? p->ram.busy(p->ram.context, port ? (unsigned)slot : 0u, stick) : 0;
}
static void loader_flush_releases(struct xz_xp_players *p) {
 for (;;) {
  struct deferred_release ready;
  int have_ready = 0;
  pthread_mutex_lock(&p->loader_lock);
  if (!p->loader_dispose && !p->loader_free_res && !p->loader_free_analysis && !p->loader_disposing) {
   for (unsigned i = 0; i < p->loader_release_count; i++) {
    const struct deferred_release *r = &p->loader_releases[i];
    if (!loader_release_busy_locked(p, r) && !ram_release_busy(p, r->port, r->slot, r->stick)) {
     ready = *r;
     memmove(&p->loader_releases[i], &p->loader_releases[i + 1],
             (p->loader_release_count - 1u - i) * sizeof p->loader_releases[0]);
     p->loader_release_count--;
     have_ready = 1;
     break;
    }
   }
  }
  pthread_mutex_unlock(&p->loader_lock);
  if (!have_ready) break;
  if (ready.unhold) atomic_store_explicit(&ready.unhold->hold, 0, memory_order_release);
  if (p->release_answer) p->release_answer(p->release_context, ready.deck, ready.slot, ready.stop, ready.what);
 }
}
static void loader_defer_or_answer_release(struct xz_xp_players *p, int deck, const struct gone_stick *g,
                                           enum xz_xp_release what, int wait_preread, uint64_t wait_run,
                                           uint32_t wait_req_seq, struct xz_preread_track *unhold) {
 const char *prefix = g->port ? (g->slot == 1 ? "/media/usb1/" : g->slot == 2 ? "/media/usb2/" : "") : g->stick;
 int defer = 0;
 if (p->loader_running) {
  struct deferred_release cand = {
   .deck = deck, .slot = g->slot, .port = g->port, .wait_preread = wait_preread,
   .stop = g->stop, .wait_req_seq = wait_req_seq, .wait_run = wait_run, .what = what, .unhold = unhold
  };
  snprintf(cand.stick, sizeof cand.stick, "%s", prefix);
  int ram_busy = ram_release_busy(p, cand.port, cand.slot, cand.stick);
  pthread_mutex_lock(&p->loader_lock);
  int active = ram_busy || loader_release_busy_locked(p, &cand) || p->loader_dispose || p->loader_free_res ||
               p->loader_free_analysis || p->loader_disposing;
  if (active && p->loader_release_count < sizeof p->loader_releases / sizeof p->loader_releases[0]) {
   p->loader_releases[p->loader_release_count++] = cand;
   defer = 1;
  }
  pthread_mutex_unlock(&p->loader_lock);
 } else if (!p->threads && !g->pulled && p->ram.busy) {
  for (int tries = 0; tries < 500 && ram_release_busy(p, g->port, g->slot, prefix); ++tries) {
   struct timespec t = {0, 1000000L};
   nanosleep(&t, NULL);
  }
 }
 if (defer) {
  xz_wake_set(&p->loader_wake);
  return;
 }
 if (unhold) atomic_store_explicit(&unhold->hold, 0, memory_order_release);
 if (p->release_answer) p->release_answer(p->release_context, deck, g->slot, g->stop, what);
}
/* ---- cue points decoded ahead (cue_preread.h) ---- */
void (*xz_preread_probe)(unsigned deck, uint64_t begin, uint32_t frames, int ready);
/* Deck's worker, a few times a second: where a button can send this deck, the most likely first. */
static void preread_plan(struct deck *d, uint32_t now) {
 struct xz_preread *b = &d->preread;
 if (!b->track || !d->r->media || (b->planned && now - b->planned_at < XZ_PREREAD_PLAN_MS)) return;
 b->planned = 1; b->planned_at = now;
 struct xz_preread_plan plan = {.count = 0};
 uint64_t frames = d->r->frames, at = d->pos >> 32, slack = d->r->rate / 100u;
 xz_preread_want(&plan, d->cue, frames);
 if (d->loop.active || d->loop.has_in) xz_preread_want(&plan, d->loop.in, frames);
 for (unsigned i = 0; i < XZ_EXTRA_HOT_CUES; i++) if (d->hot[i].set) xz_preread_want(&plan, d->hot[i].at, frames);
 if (d->active_loop.armed) xz_preread_want(&plan, d->active_loop.in, frames);
 const struct memory_point *next = NULL, *back = NULL;   /* what CUE/LOOP CALL reaches from here (memory_call) */
 for (int i = 0; i < d->memory_count; i++) {
  const struct memory_point *m = &d->memory[i];
  if (m->at > at + slack && (!next || m->at < next->at)) next = m;
  if (m->at + slack < at && (!back || m->at > back->at)) back = m;
 }
 if (next) xz_preread_want(&plan, next->at, frames);
 if (back) xz_preread_want(&plan, back->at, frames);
 xz_preread_ask(b, &plan, d->r->slot);
}
/* One pre-read under way on the loader. It opens the track, fills the slots its deck wants and closes the track
   again, and stops within one tile (93 ms of audio) for a load, an unload, a stick that goes, or shutdown. */
struct preread_job { struct xz_xp_players *p; int deck; struct xz_preread_track *track; unsigned seen[XZ_EXTRA_DECKS]; };
static int preread_track_gone(struct xz_xp_players *p, const struct xz_preread_track *t) {
 return atomic_load_explicit(&t->hold, memory_order_acquire) ||
        (t->generation && p->source_generation && p->source_generation((unsigned)t->source) != t->generation);
}
static int preread_stop(void *context) {
 const struct preread_job *j = context;
 if (atomic_load_explicit(&j->p->quit, memory_order_acquire) || preread_track_gone(j->p, j->track)) return 1;
 for (unsigned i = 0; i < XZ_EXTRA_DECKS; i++)
  if (atomic_load_explicit(&j->p->loader_cancel[i], memory_order_acquire) != j->seen[i]) return 1;
 return 0;
}
static int preread_pick(struct xz_xp_players *p, struct preread_job *job) {
 struct xz_preread_slot *best = NULL;
 for (int i = 0; i < XZ_EXTRA_DECKS; i++) {
  struct xz_preread_slot *s = xz_preread_next(&p->deck[i].preread, NULL);
  if (!s || preread_track_gone(p, s->track) || (best && best->rank <= s->rank)) continue;
  best = s; job->deck = i; job->track = s->track;
 }
 return best != NULL;
}
static void preread_run(struct preread_job *job) {
 struct xz_preread *b = &job->p->deck[job->deck].preread;
 struct xz_preread_track *t = job->track;
 struct xz_stem_media *reader = xz_preread_allocate(b) ? xz_stem_media_open_indexed(t->path, XZ_XP_MP3_UNTRIMMED, t->index) : NULL;
 if (!reader && !preread_stop(job)) xz_preread_give_up(b, t);
 struct xz_preread_slot *s;
 while (reader && (s = xz_preread_next(b, t))) {
  int filled = xz_preread_fill(b, s, reader, preread_stop, job);
  if (!filled || (filled < 0 && preread_stop(job))) break;   /* still wanted, or its stick went under the read */
  uint64_t begin = s->begin; uint32_t frames = filled > 0 ? s->frames : 0;
  xz_preread_settle(s, filled > 0);
  if (xz_preread_probe) xz_preread_probe((unsigned)job->deck, begin, frames, filled > 0);
 }
 xz_stem_media_close(reader);
}
static void preread_collect(struct xz_xp_players *p) {
 struct xz_preread *decks[XZ_EXTRA_DECKS];
 for (int i = 0; i < XZ_EXTRA_DECKS; i++) decks[i] = &p->deck[i].preread;
 xz_preread_collect(decks, XZ_EXTRA_DECKS, &p->preread_retired);
}
static void *loader_worker(void *arg) {
 struct xz_xp_players *p = arg;
#if defined(__linux__)
 prctl(PR_SET_NAME, "xz-deck-load", 0, 0, 0);
#endif
 unsigned rr = 0;
 for (;;) {
  struct xz_stem_media *dispose_media = NULL;
  struct prepared_load *free_res = NULL;
  struct analysis *free_anlz = NULL;
  struct load_request req = {0}; int have_req = 0, req_deck = -1;
  struct preread_job job = {.p = p};
  loader_flush_releases(p);
  preread_collect(p);
  int have_job = preread_pick(p, &job);
  pthread_mutex_lock(&p->loader_lock);
  dispose_media = p->loader_dispose; p->loader_dispose = NULL;
  free_res = p->loader_free_res; p->loader_free_res = NULL;
  free_anlz = p->loader_free_analysis; p->loader_free_analysis = NULL;
  int have_dispose = dispose_media || free_res || free_anlz;
  if (have_dispose) p->loader_disposing = 1;
  if (!atomic_load_explicit(&p->quit, memory_order_acquire)) {
   for (unsigned k = 0; k < XZ_EXTRA_DECKS; ++k) {
    int i = (int)((rr + k) % XZ_EXTRA_DECKS);
    if (p->loader_has_req[i]) {
     req = p->loader_req[i]; p->loader_has_req[i] = 0;
     p->loader_active_source[i] = req.event.load.source;
     p->loader_active_seq[i] = req.seq;
     p->loader_run[i] = ++p->loader_run_seq;
     p->loader_busy[i] = 1; p->loader_prereading[i] = 0; p->loader_path[i][0] = 0;
     have_req = 1; req_deck = i; rr = (unsigned)(i + 1);
     break;
    }
   }
  }
  if (!have_dispose && !have_req) {
   if (atomic_load_explicit(&p->quit, memory_order_acquire)) {
    pthread_mutex_unlock(&p->loader_lock);
    break;
   }
   /* Loads come first. Under the lock, so that cancel_and_drain_loader sees either the hold obeyed or the deck busy. */
   if (have_job && !atomic_load_explicit(&job.track->hold, memory_order_acquire)) {
    p->loader_active_source[job.deck] = job.track->source;
    p->loader_active_seq[job.deck] = 0;
    p->loader_run[job.deck] = ++p->loader_run_seq;
    snprintf(p->loader_path[job.deck], sizeof p->loader_path[0], "%.*s",
             (int)sizeof p->loader_path[0] - 1, job.track->path);
    p->loader_busy[job.deck] = p->loader_prereading[job.deck] = 1;
    for (unsigned i = 0; i < XZ_EXTRA_DECKS; i++) job.seen[i] = atomic_load_explicit(&p->loader_cancel[i], memory_order_acquire);
    pthread_mutex_unlock(&p->loader_lock);
    preread_run(&job);
    pthread_mutex_lock(&p->loader_lock);
    p->loader_busy[job.deck] = p->loader_prereading[job.deck] = 0;
    pthread_mutex_unlock(&p->loader_lock);
    loader_flush_releases(p);
    xz_wake_set(&p->loader_done_wake);
    continue;
   }
   /* The decks do not wake it for a pre-read: a wake is a system call. While a track is loaded it looks itself. */
   unsigned nap = 250;
   for (unsigned i = 0; i < XZ_EXTRA_DECKS; i++) if (atomic_load(&p->deck[i].published_state) != XZ_XP_EMPTY) nap = 50;
   if (p->loader_release_count) nap = 2;
   xz_wake_wait_locked(&p->loader_wake, &p->loader_lock, nap);
   pthread_mutex_unlock(&p->loader_lock);
   continue;
  }
  pthread_mutex_unlock(&p->loader_lock);
  if (have_dispose) {
   xz_stem_media_close_list(dispose_media);
   free_prepared_load_list(free_res);
   free_analysis_list(free_anlz);
   pthread_mutex_lock(&p->loader_lock);
   p->loader_disposing = 0;
   pthread_mutex_unlock(&p->loader_lock);
   loader_flush_releases(p);
   xz_wake_set(&p->loader_done_wake);
  }
  if (have_req) {
   struct prepared_load *res = calloc(1, sizeof *res);
   if (res) {
    res->seq = req.seq; res->event = req.event;
    res->next = req.next; res->auto_play = req.auto_play;
    res->doubles = req.doubles; res->doubles_peer = req.doubles_peer;
    res->doubles_source_rev = req.doubles_source_rev; res->was_playing = req.was_playing;
    prepare_load(p, req_deck, &req, res);
   } else {
    xz_extra_order_release(req.event.load.order);
   }
   struct prepared_load *drop = NULL;
   pthread_mutex_lock(&p->loader_lock);
   if (res) {
    if (!res->aborted && !loader_cancelled(p, req_deck, req.seq)) {
     drop = p->loader_done[req_deck];
     p->loader_done[req_deck] = res;
     atomic_store_explicit(&p->loader_ready[req_deck], 1, memory_order_release);
    } else {
     drop = res;
    }
   }
   if (!res || drop == res) atomic_store_explicit(&p->loader_dropped[req_deck], req.seq, memory_order_release);
   pthread_mutex_unlock(&p->loader_lock);
   if (drop) free_prepared_load(drop);
   pthread_mutex_lock(&p->loader_lock);
   p->loader_busy[req_deck] = 0;
   pthread_mutex_unlock(&p->loader_lock);
   loader_flush_releases(p);
   xz_wake_set(&p->loader_done_wake);
  }
 }
 return NULL;
}

/* QUANTIZE (manual, Quantize): with it on, cue, loop and hot cue points land on the nearest beat of the
   track's grid, and a hot cue played mid-beat keeps the beat position. One-beat resolution: the
   QUANTIZE BEAT VALUE setting is not readable here. Without a grid or with QUANTIZE off, points stay where
   they were pressed. */
/* The beat at or before at, in source frames; it can lie before the track start (the grid's first
   interval extended backwards). */
static int beat_start(const struct deck *d, uint64_t at, double *start, double *period) {
 double phase, length;
 if (!d->quantize || !grid_phase(d, at, &phase, &length) || length <= 0) return 0;
 *start = (double)at - (phase - floor(phase)) * length;
 *period = length;
 return 1;
}
/* Nearest beat inside the track. */
static uint64_t quantize_point(const struct deck *d, uint64_t at) {
 double start, period;
 if (!beat_start(d, at, &start, &period)) return at;
 double snapped = ((double)at - start) * 2 >= period ? start + period : start;
 if (snapped < 0) snapped += period;
 if (snapped >= (double)d->r->frames) snapped -= period;
 return snapped < 0 ? at : (uint64_t)llround(snapped);
}
/* The beat at or before at (the first beat when at precedes it). */
static uint64_t quantize_floor(const struct deck *d, uint64_t at) {
 double start, period;
 if (!beat_start(d, at, &start, &period)) return at;
 if (start < 0) start += period;
 return start >= (double)d->r->frames ? at : (uint64_t)llround(start);
}
static void cue_button(struct xz_xp_players *p, struct deck *d, int pressed, uint32_t now) {
 if(d->state==XZ_XP_SCRATCHING&&(pressed||d->scratch.resume==XZ_XP_SAMPLING))
  scratch_release(p,d,now,0);
 if (pressed) {
  memset(&d->gate,0,sizeof d->gate);d->search=0;
  if(d->slip_reverse)d->reverse=0;
  d->pad_hold=PAD_HOLD_NONE;
  d->loop.active = 0; d->loop.edit = 0; d->active_pad = d->slip_pad = d->loop_pad = -1; d->slip_bg.active = d->slip_reverse = 0;
 }
 if (!pressed) {
  if (d->state == XZ_XP_SAMPLING) { jump(d, d->cue, now); d->state = XZ_XP_CUED; }
  return;
 }
 if (d->state == XZ_XP_PLAYING || d->state == XZ_XP_ENDED) { jump(d, d->cue, now); d->state = XZ_XP_CUED; }
 else if (d->state == XZ_XP_CUED) {
  if (d->pos == d->cue << 32) { start(d, now); d->state = XZ_XP_SAMPLING; }
  else { d->cue = quantize_point(d, d->pos >> 32); d->pos = d->cue << 32; }
 }
}

static void hot_cue(struct deck *d, const struct xz_extra_deck_event *e, uint32_t now) {
 if (!e->pressed || e->hot_cue < 0 || e->hot_cue >= XZ_EXTRA_HOT_CUES) return;
 d->hot_rsv.active = 0;   /* a new pad press replaces a loop still waiting for its beat */
 struct hot *h = &d->hot[e->hot_cue];
 if (e->shift) { memset(h, 0, sizeof *h); return; }
 uint64_t at = heard_now(d, now);
 if (!h->set) {
  /* During loop playback the loop is stored on the pad (p.53). */
  if (d->loop.active && d->loop.out > d->loop.in) *h = (struct hot){1, d->loop.in, 0, d->loop.out, 1};
  else *h = (struct hot){1, quantize_point(d, at), 0, 0, 0};
  return;
 }
 if (h->loop) {
  /* QUANTIZE (p.116: hot cues "without breaking the beat"): playing forward between beats, the loop starts on the
     next beat, from its IN. Before, it jumped to IN at the press, putting the beat where the press was. */
  double beat, period;
  if (d->state == XZ_XP_PLAYING && !reversed(d) && !d->search && !d->emergency.active && !d->loop.active) {
   uint64_t land = landing_now(d, now);
   if (beat_start(d, land, &beat, &period) && (double)land - beat > 1. && beat + period < (double)d->r->frames) {
    d->hot_rsv.active = 1; d->hot_rsv.pad = e->hot_cue; d->hot_rsv.at = (uint64_t)llround(beat + period); d->hot_rsv.period = period;
    return;
   }
  }
  d->loop.in = h->at; d->loop.out = h->end; d->loop.valid = d->loop.active = d->loop.has_in = 1; d->loop.edit = 0;
  d->active_pad = -1; d->loop_pad = e->hot_cue;
  jump(d, h->at, now); start(d, now);
  return;
 }
 d->loop.active = 0; d->loop.edit = 0; d->active_pad = -1; d->loop_pad = -1;
 uint64_t to = h->at;
 if (d->state == XZ_XP_PLAYING) {
  /* QUANTIZE keeps the beat phase of where the jump lands, not of where the press was heard. */
  uint64_t land = landing_now(d, now), start = quantize_floor(d, land);
  if (start != land) { to += land - start; if (to >= d->r->frames) to = h->at; }
 }
 jump(d, to, now);
 start(d, now);
}

static uint64_t jog_target(const struct deck *d,uint64_t from,int32_t delta) {
 double target=(double)from/(double)ONE+(double)delta*d->r->rate*XZ_XP_SEARCH_MS_PER_REV/
               (1000.0*XZ_XP_JOG_TICKS_PER_REV);
 if(target<=0)return 0;
 if(target>=(double)d->r->frames)return d->r->frames<<32;
 return (uint64_t)(target*(double)ONE);
}
/* While a loop edge moves (LOOP IN / OUT ADJUST), the audio already queued for the wire plays on, so the loop
   keeps playing under the jog. Only an edge that cuts that audio restarts it from what is heard: the listener
   is already past the new OUT, or audio past the new OUT waits in the queue with no wrap before it. Any other
   move changes only where the next wrap lands. Outside forward play (reverse, search, scratch, a paused deck,
   the emergency loop) every move restarts from what is heard, as before. */
static int loop_edge_cuts_queue(const struct deck *d, uint64_t heard) {
 if (d->state != XZ_XP_PLAYING || reversed(d) || d->search || d->emergency.active) return 1;
 uint64_t head = d->pos >> 32;
 if (heard >= d->loop.out) return 1;
 return d->loop.edit == 2 && head >= heard && head > d->loop.out;
}
/* LOOP IN / OUT ADJUST (manual pp.47-48): move the edge under edit by frames (the jog and SEARCH step half a
   frame), IN within 30 frames of where it was, OUT never before IN. The stock engine keeps a loop under
   adjustment at least half a frame long (playengine::LoopAdjust::MIN_LOOP_WIDTH, 294 samples at 44.1 kHz); a
   loop already shorter than that only grows. */
static void loop_adjust_move(struct deck *d, int64_t frames, uint32_t now) {
 int64_t width = (int64_t)d->r->rate / 150, in = (int64_t)d->loop.in, out = (int64_t)d->loop.out;
 int64_t value = (d->loop.edit == 1 ? in : out) + frames, low, high;
 if (d->loop.edit == 1) {
  int64_t limit = (int64_t)d->r->rate * 30 / 75;
  low = (int64_t)d->loop.anchor - limit; if (low < 0) low = 0;
  high = (int64_t)d->loop.anchor + limit; if (high > out - width) high = out - width;
  if (high < in) high = in;
  if (low > high) low = high;
 } else {
  low = in + width; if (low > out) low = out;
  high = (int64_t)d->r->frames;
 }
 if (value < low) value = low;
 if (value > high) value = high;
 uint64_t heard = heard_now(d, now);
 if (d->loop.edit == 1) d->loop.in = (uint64_t)value;
 else d->loop.out = (uint64_t)value;
 d->loop.edit_at = now;
 if (loop_edge_cuts_queue(d, heard)) jump(d, loop_frame(d, heard), now);
}
/* TRACK SEARCH works through the saved track order of the list the deck loaded from (p.40). NULL: it can,
   otherwise the notice that says why not. */
static const char *order_refusal(struct xz_xp_players *p,const struct deck *d){
 if(!d->order)return "NO SAVED TRACK ORDER / NEXT UNAVAILABLE";
 if(!d->order_epoch||d->order_epoch!=p->env.sink.link(p->env.sink.ctx))return "ROUTE CHANGED / NEXT REFUSED";
 if(d->retired_count>=XZ_XP_RETIRE_SLOTS)return "PLAYER BUSY / NEXT REFUSED";
 return NULL;
}
/* Loads one row of the saved order; a playing deck keeps playing unless AUTO CUE holds it at the cue (p.40). */
static void load_order_row(struct xz_xp_players *p,struct deck *d,uint32_t row,uint32_t now){
 struct xz_extra_deck_event next={.kind=XZ_EXTRA_IN_LOAD,.deck=d->index};
 next.load.source=d->order->source;next.load.media_generation=d->order->media_generation;
 next.load.route_epoch=d->order_epoch;next.load.track_id=d->order->id[row];next.load.order=d->order;next.load.order_index=row;
 int playing=d->state==XZ_XP_PLAYING||d->state==XZ_XP_SAMPLING||(d->state==XZ_XP_SCRATCHING&&streaming(d->scratch.resume));
 if(p->loader_running){submit_async_load(p,d,&next,1,0,0,0,0,playing);return;}
 if(load(p,d,&next,now,1)&&playing&&!d->auto_cue)start(d,now);
}
/* Super Fast Track Search (p.41): with TRACK SEARCH held, the jog moves through the tracks of the saved order
   in its own direction, one track per XZ_XP_TRACK_SEARCH_STEP_TICKS; the deck loads the track it stops on
   (track_search_step), never each one it passes, so a fast turn costs one load. */
static int deck_load_locked(const struct xz_xp_players *p,const struct deck *d){
 return atomic_load_explicit(&p->load_lock,memory_order_acquire)&&
        (d->state==XZ_XP_PLAYING||d->state==XZ_XP_SAMPLING||(d->state==XZ_XP_SCRATCHING&&streaming(d->scratch.resume)));
}
static void track_search_turn(struct xz_xp_players *p,struct deck *d,int32_t delta,uint32_t arrived){
 const char *refused=order_refusal(p,d);
 if(refused){xz_xp_notice(p,refused);return;}
 d->track_search.ticks+=delta;
 int32_t steps=d->track_search.ticks/(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS;
 if(!steps)return;
 d->track_search.ticks-=steps*(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS;
 uint32_t row=d->track_search.pending?d->track_search.target:d->order_index,count=d->order->count,moved=row;
 for(;steps>0;steps--){uint32_t r=moved+1;while(r<count&&!d->order->id[r])r++;if(r>=count)break;moved=r;}
 for(;steps<0;steps++){uint32_t r=moved;while(r>0&&!d->order->id[r-1])r--;if(!r)break;moved=r-1;}
 if(moved==row){xz_xp_notice(p,delta>0?"END OF TRACK LIST":"START OF TRACK LIST");return;}
 d->track_search.target=moved;d->track_search.pending=moved!=d->order_index;d->track_search.at=arrived;
 char text[40];snprintf(text,sizeof text,"TRACK %u OF %u",(unsigned)moved+1u,(unsigned)count);xz_xp_notice(p,text);
}
/* Once per worker pass: the jog has rested, so the track it stopped on loads. */
static void track_search_step(struct xz_xp_players *p,struct deck *d,uint32_t now){
 if(!d->track_search.pending||(int32_t)(now-d->track_search.at)<(int32_t)XZ_XP_TRACK_SEARCH_SETTLE_MS)return;
 d->track_search.pending=0;d->track_search.ticks=0;
 if(order_refusal(p,d)||d->track_search.target>=d->order->count||!d->order->id[d->track_search.target])return;
 load_order_row(p,d,d->track_search.target,now);
}
/* Once per worker pass: AUTO PLAY MODE (pp.40, 120). A track that played to its end loads the next track of the
   order it was browsed in and plays it from its start (A. CUE does not apply in this mode); after the last
   track, or with AUTO PLAY MODE off, the deck stays at the end as stock does. */
static void auto_play_step(struct xz_xp_players *p,struct deck *d,uint32_t now){
 if(d->state!=XZ_XP_ENDED){d->ended_playing=0;return;}
 if(!d->ended_playing)return;
 d->ended_playing=0;
 if(!atomic_load_explicit(&p->auto_play,memory_order_acquire)||order_refusal(p,d))return;
 uint32_t row=d->order_index+1;
 while(row<d->order->count&&!d->order->id[row])row++;
 if(row>=d->order->count)return;
 struct xz_extra_deck_event next={.kind=XZ_EXTRA_IN_LOAD,.deck=d->index};
 next.load.source=d->order->source;next.load.media_generation=d->order->media_generation;
 next.load.route_epoch=d->order_epoch;next.load.track_id=d->order->id[row];next.load.order=d->order;next.load.order_index=row;
 if(p->loader_running){submit_async_load(p,d,&next,1,1,0,0,0,1);return;}
 if(!load(p,d,&next,now,1))return;
 if(d->cue){d->cue=d->auto_cue_at=0;jump(d,0,now);d->state=XZ_XP_CUED;}
 start(d,now);
}
/* Super Fast Search (p.41): with SEARCH held during playback, the jog scans in its own direction at a speed that
   follows how fast it turns. */
static void fast_search_turn(struct deck *d,int32_t delta,float speed,int speed_known,uint32_t arrived,uint32_t now){
 uint32_t at=arrived?arrived:now;
 double elapsed=d->fast_search.active?(double)(uint32_t)(at-d->fast_search.at):(double)XZ_XP_FAST_SEARCH_WINDOW_MS;
 double keep=elapsed>=XZ_XP_FAST_SEARCH_WINDOW_MS?0.:1.-elapsed/XZ_XP_FAST_SEARCH_WINDOW_MS;
 d->fast_search.ticks=d->fast_search.ticks*keep+fabs((double)delta);
 double turns=d->fast_search.ticks/(double)XZ_XP_JOG_TICKS_PER_REV*1000./XZ_XP_FAST_SEARCH_WINDOW_MS;
 double rate=turns*XZ_XP_FAST_SEARCH_RATE_PER_REV_S;
 /* The packet's speed value, when the jog sends one, sets the speed as it does on a stock deck. */
 int stock_speed=speed_known&&isfinite(speed)&&speed!=0.f;
 if(stock_speed){
  rate=XZ_XP_FAST_SEARCH_STOCK_BASE+XZ_XP_FAST_SEARCH_STOCK_PER_SPEED*fabs((double)speed);
  if(rate>XZ_XP_FAST_SEARCH_STOCK_MAX)rate=XZ_XP_FAST_SEARCH_STOCK_MAX;
 }
 d->fast_search.rate=rate<XZ_XP_SCAN_RATE?XZ_XP_SCAN_RATE:rate>XZ_XP_SCRATCH_RATE_MAX?XZ_XP_SCRATCH_RATE_MAX:rate;
 d->fast_search.excess=stock_speed&&rate>XZ_XP_SCRATCH_RATE_MAX?rate-XZ_XP_SCRATCH_RATE_MAX:0.;
 if(!d->fast_search.active)d->fast_search.leap_at=at;
 d->fast_search.active=1;d->fast_search.at=at;
 int dir=delta>0?1:-1;
 /* A new direction drops what was queued for the old one, as a SEARCH press does. */
 if(d->search!=dir){d->search=dir;jump(d,heard_now(d,now),now);}
}
/* Once per worker pass: the jog has stopped, so normal playback resumes (p.41); SEARCH still held scans again
   on the next turn, and its release ends the function. */
static void fast_search_step(struct deck *d,uint32_t now){
 if(!d->fast_search.active)return;
 if(!d->search||d->state!=XZ_XP_PLAYING){d->fast_search.active=0;d->fast_search.ticks=0;return;}
 if((int32_t)(now-d->fast_search.at)<(int32_t)XZ_XP_FAST_SEARCH_QUIET_MS){
  /* Faster than the renderer plays: leap the rest of the distance in short steps, as a stock skip search sounds. */
  if(d->fast_search.excess>0&&(int32_t)(now-d->fast_search.leap_at)>=(int32_t)XZ_XP_FAST_SEARCH_LEAP_MS){
   double ms=(double)(uint32_t)(now-d->fast_search.leap_at);d->fast_search.leap_at=now;
   double step=d->fast_search.excess*ms*(double)d->r->rate/1000.;
   double from=(double)heard_now(d,now),to=from+(d->search>0?step:-step);
   if(to<0)to=0;
   if(to>(double)d->r->frames-1)to=(double)d->r->frames-1;
   jump(d,(uint64_t)to,now);
  }
  return;
 }
 d->fast_search.active=0;d->fast_search.ticks=0;d->fast_search.excess=0;d->search=0;jump(d,heard_now(d,now),now);
}
static void jog(struct xz_xp_players *p,struct deck *d,int32_t delta,float platter_speed,
                int speed_known,uint32_t now,uint32_t arrived) {
 int qualified_speed=speed_known&&isfinite(platter_speed);
 if(d->track_search.held&&delta){track_search_turn(p,d,delta,arrived);return;}
 if (d->loop.edit && d->loop.active) {
  if(!delta)return;
  loop_adjust_move(d, (int64_t)delta * d->r->rate / 150, now);
  return;
 }
 if(d->state==XZ_XP_SCRATCHING){
  if(qualified_speed)d->scratch.platter_known=1;
  /* Later ticks invalidate an old stopped sample even if speed is unknown.
     Unknown-only gestures still use the existing bounded release. */
  if(delta){d->scratch.platter_moving=1;d->scratch.moved_at=arrived?arrived:1u;}
  else if(qualified_speed)d->scratch.platter_moving=platter_speed!=0.f;
  if(!delta){
   if(d->scratch.coasting&&qualified_speed&&platter_speed==0.f&&!coast_counting(d,arrived))scratch_finish(p,d,now,1);
   return;
  }
  /* Any jog motion cancels a platter-touch brake immediately (stock controlScratch_core -> VSA::stop). */
  if(d->ramp.active&&d->ramp.scratch_brake)jump(d,heard_now(d,now),now);
  if(d->scratch.overflow)return;
  if(!d->scratch.group_open||d->scratch.at!=arrived){
   scratch_seal(d);
   /* The quiet interval has elapsed before this motion arrives. Preserve an
      audible 16 ms onset, then use the current inter-arrival cadence. */
   int32_t elapsed=(int32_t)(arrived-d->scratch.at);
   d->scratch.interval=d->scratch.at_valid&&elapsed>0
    ?(elapsed>16?16u:(uint32_t)elapsed):16u;
   d->scratch.at=arrived;d->scratch.at_valid=1;
   d->scratch.group_open=1;d->scratch.group_ticks=0;
   d->scratch.group_origin=d->scratch.target;d->scratch.ticks=0;
  }
  d->scratch.group_ticks+=fabs((double)delta);
  double rate=d->scratch.group_ticks*XZ_XP_SEARCH_MS_PER_REV/
              ((double)XZ_XP_JOG_TICKS_PER_REV*d->scratch.interval);
  if(rate>XZ_XP_SCRATCH_RATE_MAX)rate=XZ_XP_SCRATCH_RATE_MAX;
  d->scratch.rate=delta>0?rate:-rate;
  unsigned tail=(d->scratch.head+d->scratch.count)%SCRATCH_SEGMENTS;
  struct scratch_segment *last=d->scratch.group_count?
    &d->scratch.segment[(tail+SCRATCH_SEGMENTS-1)%SCRATCH_SEGMENTS]:NULL;
  int merge=last&&((last->direction>0)==(delta>0));
  uint64_t from=merge?last->begin:d->scratch.target;
  /* Relative group counts keep packet splits and balanced legs on the same
     Q32 endpoint. Reset at a source clamp so a reversal starts at that edge. */
  d->scratch.ticks+=(int64_t)delta;
  double to=(double)d->scratch.group_origin/(double)ONE+(double)d->scratch.ticks*d->r->rate*XZ_XP_SEARCH_MS_PER_REV/
             (1000.0*XZ_XP_JOG_TICKS_PER_REV);
  uint64_t target=to<=0?0:to>=(double)d->r->frames?d->r->frames<<32:(uint64_t)(to*(double)ONE);
  if(to<=0||to>=(double)d->r->frames){d->scratch.group_origin=target;d->scratch.ticks=0;}
  if(target==d->scratch.target)return;
  if(!merge&&d->scratch.count==SCRATCH_SEGMENTS){
   /* Playback is behind the platter (a pass stalled, or the platter outran the rate cap). Motion in
      the same direction extends the newest leg not yet rendered: the travel is kept and that leg
      plays faster to catch up. Only a reversal on a full ring is refused. */
   struct scratch_segment *newest=&d->scratch.segment[(tail+SCRATCH_SEGMENTS-1)%SCRATCH_SEGMENTS];
   if(!d->scratch.group_count&&d->scratch.count>d->scratch.pending_segments&&
      (newest->direction>0)==(delta>0)&&newest->end==d->scratch.target){
    newest->end=target;d->scratch.target=target;return;
   }
   SP_ONLY(sp_incident(d,p->env.now_ms()));
   jump(d,d->heard,now);d->scratch.overflow=1;
   xz_xp_notice(p,"SCRATCH BUFFER FULL / RETOUCH");return;
  }
  if(merge){last->end=target;}
  else{
   d->scratch.segment[tail]=(struct scratch_segment){.begin=from,.end=target,.direction=delta>0?1:-1};
   d->scratch.count++;d->scratch.group_count++;
  }
  d->scratch.target=target;
  return;
 }
 if(!delta)return;
 if(d->state==XZ_XP_PLAYING&&(d->control_down&SEARCH_BITS)){fast_search_turn(d,delta,platter_speed,qualified_speed,arrived,now);return;}
 if (streaming(d->state)) {
  /* Playing in reverse, a forward turn pushes the audio forward: it slows the reverse (stock negates the bend). */
  float v = bend_speed_now(d, arrived) + (float)(reversed(d) ? -delta : delta) * XZ_XP_BEND_SPEED_PER_TICK;
  d->bend = v > XZ_XP_BEND_SPEED_MAX ? XZ_XP_BEND_SPEED_MAX : v < -XZ_XP_BEND_SPEED_MAX ? -XZ_XP_BEND_SPEED_MAX : v;
  d->bend_at = arrived;
  return;
 }
 uint64_t to=jog_target(d,d->pos,delta);
 jump(d,to>>32,now);
 d->pos=to; /* Keep sub-frame displacement across paused packets, as scratch does. */
 d->state = to >= (d->r->frames<<32) ? XZ_XP_ENDED : XZ_XP_CUED;
}

static void sync_request(struct xz_xp_players *p,struct deck *d,int on,uint32_t now){
 /* S2: SYNC off keeps the phase and the synced BPM: the held rate stays the master's tempo, and the phase
    trim in effect fades out over XZ_XP_SYNC_TRIM_RELEASE_MS instead of stepping the speed. Freezing it
    into the held rate would leave the deck off the synced BPM. The tempo fader picks up from the held
    rate (soft takeover). */
 d->sync_trim_out=on?0:d->sync_trim;d->sync_trim_out_at=now;
 d->sync_offset=0;d->sync_offset_adopt=0;
 d->sync=(struct xz_extra_sync){.requested=!!on,.master_deck=-1,.reason=on?XZ_EXTRA_SYNC_WAIT_MASTER:XZ_EXTRA_SYNC_OFF};
 d->sync_initial=on&&d->quantize?SYNC_INITIAL_EXPLICIT:SYNC_INITIAL_NONE;d->sync_hold=d->sync_have_master=d->sync_lock_count=0;d->sync_stationary=0;
 d->sync_native_captured_us=0;d->sync_native_discontinuous=d->sync_native_gap_hold=0;
 d->sync_hold_reason=XZ_EXTRA_SYNC_OFF;
 d->sync_trim=0;d->tempo_native_identity=d->tempo_native_revision=0;
 if(on)atomic_fetch_or(&p->sync_requests,1u<<d->index);else atomic_fetch_and(&p->sync_requests,~(1u<<d->index));
 /* Legacy embedders can supply BPM only. It is sampled once, never advertised as phase lock. */
 d->sync_legacy_bpm=on&&atomic_load(&p->sync_master)<0&&!p->native_sync_clock&&p->env.master_bpm?p->env.master_bpm():0;
}
static int sync_rate_supported(double rate){
 /* Engine envelope: WIDE already supports nominal 0..2; leave headroom for
  * bend/phase trim inside the ordinary completed-timeline rate bound (3.1).
  * Independent of the manual fader range, not stock octave policy. */
 return isfinite(rate)&&rate>0&&rate<=2.;
}
static int sync_base(struct deck *d,double rate){
 if(!sync_rate_supported(rate))return 0;
 int32_t tempo=(int32_t)llround((rate-1)*10000);
 if(tempo!=d->tempo_x100){d->tempo_x100=tempo;d->tempo_revision++;}
 d->tempo_reset=0;d->tempo_position=(int32_t)((int64_t)tempo*XZ_EXTRA_TEMPO_SPAN/(d->tempo_range*100));d->tempo_fader_known=0;
 d->sync_rate=rate;d->sync_rate_active=1;return 1;
}
static void sync_set_trim(struct deck *d,double trim){
 d->sync_trim=trim;d->sync.correction_ppm=(int32_t)llround(trim*1000000.);
}
static int sync_apply_base(struct xz_xp_players *p,struct deck *d,int selected,uint32_t *choice,double rate){
 int valid=authority_before(p,d);
 /* A revision-only publication race can converge here. Operator, source and
    route changes must be selected again by the worker before issuing a rate. */
 for(unsigned retry=0;!valid&&p->master_observer&&retry<2;retry++){
  struct xz_master_observation next,previous=d->master_actual;copy_master(p,&next);
  previous.revision=next.revision;
  if(next.deck<0||!authority_same(&previous,&next))break;
  d->master_actual=next;*choice=next.revision;valid=authority_before(p,d);
 }
 pthread_mutex_lock(&p->publish_lock);
 valid=valid&&authority_locked(p,d,selected,*choice);
 int applied=valid?sync_base(d,rate):-1;
 if(applied>0){
  d->tempo_authority=d->master_actual;d->sync.tempo_matched=1;
  if(selected<0){d->tempo_native_deck=d->sync.master_deck;
   d->tempo_native_identity=d->sync_native_identity;d->tempo_native_revision=d->sync_native_source_revision;}
 }else{d->sync.tempo_matched=0;if(applied<0)d->sync.source=XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;}
 pthread_mutex_unlock(&p->publish_lock);return applied;
}
enum {SYNC_NATIVE_GAP_NONE,SYNC_NATIVE_GAP_WAIT_PHASE,SYNC_NATIVE_GAP_HAVE_PHASE};
enum {SYNC_NATIVE_GAP_BLOCKED,SYNC_NATIVE_GAP_STAY,SYNC_NATIVE_GAP_RELEASE};
/* A forward capture gap is not an operator or identity change. Keep BPM follow,
 * anchor the first later phase sample, and require a second fresh sample to pass
 * the existing phase-progression check. Only then may the existing bounded trim
 * prove lock again. No post-gap sample is projected from the pre-gap timestamp. */
static int sync_native_gap_tempo(struct xz_xp_players *p,struct deck *d,
 const struct xz_sync_native_snapshot *native,int selected,uint32_t choice,uint32_t now){
 if(!d->sync_native_gap_hold||d->sync_hold_reason!=XZ_EXTRA_SYNC_DISCONTINUITY)return 0;
 struct sync_clock slave=sync_clock(d,now);
 uint64_t cur_us=native->captured_us?native->captured_us:(uint64_t)native->captured_ms*1000u;
 if(selected>=0||!d->sync_have_master||d->sync.master_scope!=XZ_EXTRA_MASTER_SCOPE_NATIVE||
    d->sync_master_id!=native->native_deck||d->sync_native_identity!=native->track_identity||
    d->sync_native_source_revision!=native->source_revision||d->sync_choice_seen!=choice||
    d->epoch!=d->sync_master_clock.route||d->load_revision!=d->sync_master_clock.load||
    d->generation!=d->sync_master_clock.generation||d->underrun!=d->sync_slave_underrun||
    d->state!=XZ_XP_PLAYING||!native->playing||
    !cur_us||cur_us<d->sync_native_captured_us){
  d->sync_native_gap_hold=0;return 0;
 }
 if(slave.manual||native->manual){d->sync.reason=XZ_EXTRA_SYNC_MANUAL;return 1;}
 if(d->track.track_bpm_x100<=0){d->sync.reason=XZ_EXTRA_SYNC_NO_SOURCE_BPM;return 1;}
 double source_bpm=grid_bpm(d,d->heard);
 double rate=source_bpm>0?(double)native->bpm*100./source_bpm:0.;
 int applied=sync_apply_base(p,d,selected,&choice,rate);
 if(applied<=0){d->sync.reason=applied<0?XZ_EXTRA_SYNC_ACQUIRING:XZ_EXTRA_SYNC_OUT_OF_RANGE;return 1;}
 int phase_usable=native->phase_available&&isfinite(native->bar_phase)&&native->bar_phase>=0.f&&native->bar_phase<4.f&&
  native->uncertainty_us<=XZ_SYNC_NATIVE_MAX_PHASE_UNCERTAINTY_US&&slave.available&&slave.period_frames&&slave.loop_aligned;
 if(phase_usable&&d->sync_native_gap_hold==SYNC_NATIVE_GAP_HAVE_PHASE&&cur_us>d->sync_native_captured_us){
  uint64_t elapsed_us=cur_us-d->sync_native_captured_us;
  if(elapsed_us<=150000u){
   double dt_obs=(double)elapsed_us/1000000.;
   double min_step=dt_obs*(fmin(d->sync_native_bpm,(double)native->bpm)/60.);
   double max_step=dt_obs*(fmax(d->sync_native_bpm,(double)native->bpm)/60.);
   double mid_step=.5*(min_step+max_step),tol=.5*(max_step-min_step)+.06;
   double phase_jump=wrapped_beat((double)native->bar_phase-(d->sync_native_bar_phase+mid_step)+.5)-.5;
   if(fabs(phase_jump)<=tol){
    d->sync_hold=0;d->sync_hold_reason=XZ_EXTRA_SYNC_OFF;d->sync_native_gap_hold=SYNC_NATIVE_GAP_NONE;
    d->sync_native_discontinuous=0;return SYNC_NATIVE_GAP_RELEASE;
   }
   d->sync_native_gap_hold=SYNC_NATIVE_GAP_NONE;return SYNC_NATIVE_GAP_BLOCKED;
  }
 }
 d->sync_native_captured_us=cur_us;d->sync_native_bpm=native->bpm;
 if(phase_usable){d->sync_native_bar_phase=native->bar_phase;d->sync_native_gap_hold=SYNC_NATIVE_GAP_HAVE_PHASE;}
 else d->sync_native_gap_hold=SYNC_NATIVE_GAP_WAIT_PHASE;
 d->sync.reason=XZ_EXTRA_SYNC_DISCONTINUITY;return SYNC_NATIVE_GAP_STAY;
}
/* Stock SYNC stays on until it is pressed off. A break (pause, jump, master change, clock gap, underrun)
   keeps following the tempo and finds the beat again, snapping to it when QUANTIZE is on at most once per
   XZ_XP_SYNC_RESNAP_MS; between snaps the bounded phase trim closes the gap. */
static void sync_offset_clear(struct deck *d){d->sync_offset=0;d->sync_offset_adopt=0;d->sync.offset=0;}
/* S4/S8: the first measurement after a side nudge (here or on the master) becomes the kept offset. Under
   XZ_XP_SYNC_OFFSET_MS it counts as aligned: no offset, the lamp stays steady. */
static void sync_offset_take(struct deck *d,double error,double error_seconds){
 d->sync_offset_adopt=0;d->sync_lock_count=0;
 if(fabs(error_seconds)*1000.>XZ_XP_SYNC_OFFSET_MS){d->sync_offset=error;d->sync.offset=1;}
 else{d->sync_offset=0;d->sync.offset=0;}
}
static void sync_reacquire(struct deck *d,uint32_t now){
 sync_offset_clear(d);
 d->sync_hold=0;d->sync_hold_reason=XZ_EXTRA_SYNC_OFF;d->sync_have_master=d->sync_lock_count=0;
 d->sync_native_captured_us=0;d->sync_native_discontinuous=d->sync_native_gap_hold=0;
 /* An explicit alignment survives phase gaps and bypasses the automatic cooldown. */
 d->sync_initial=!d->quantize?SYNC_INITIAL_NONE:
  d->sync_initial==SYNC_INITIAL_EXPLICIT?SYNC_INITIAL_EXPLICIT:
  d->sync_snap_at&&(uint32_t)(now-d->sync_snap_at)<XZ_XP_SYNC_RESNAP_MS?SYNC_INITIAL_AFTER_COOLDOWN:SYNC_INITIAL_NOW;
 d->sync.reason=XZ_EXTRA_SYNC_ACQUIRING;
}
static int sync_snap_ready(const struct deck *d,uint32_t now){
 return d->sync_initial==SYNC_INITIAL_EXPLICIT||d->sync_initial==SYNC_INITIAL_NOW||
  (d->sync_initial==SYNC_INITIAL_AFTER_COOLDOWN&&
   (uint32_t)(now-d->sync_snap_at)>=XZ_XP_SYNC_RESNAP_MS);
}
/* Phase acquisition needs two advancing, coherent observations. A fresh timestamp
   alone is not evidence that a broken clock has recovered. */
static int native_phase_ready(struct deck *d,const struct xz_sync_native_snapshot *n){
 uint64_t at=n->captured_us?n->captured_us:(uint64_t)n->captured_ms*1000u;
 if(!n->phase_available||!n->playing||n->manual||!isfinite(n->bar_phase)||n->bar_phase<0||
    n->bar_phase>=4||n->uncertainty_us>XZ_SYNC_NATIVE_MAX_PHASE_UNCERTAINTY_US){
  d->native_phase.have=d->native_phase.ready=d->native_phase.jump=0;return 0;
 }
 if(d->native_phase.have&&at==d->native_phase.at)return d->native_phase.ready;
 int coherent=0,jumped=0;
 if(d->native_phase.have&&at>d->native_phase.at&&at-d->native_phase.at<=150000u){
  double dt=(double)(at-d->native_phase.at)/1000000.;
  double low=dt*fmin(d->native_phase.bpm,(double)n->bpm)/60.;
  double high=dt*fmax(d->native_phase.bpm,(double)n->bpm)/60.;
  double error=wrapped_beat(n->bar_phase-d->native_phase.phase-.5*(low+high)+.5)-.5;
  coherent=n->position_frames!=d->native_phase.position&&fabs(error)<=.06+.5*(high-low);
  /* Two samples close together whose phase does not run on: the master's beat really moved (a seek, a
     jump). A late sample, or one that has not advanced, proves nothing either way. */
  jumped=n->position_frames!=d->native_phase.position&&!coherent;
 }
 d->native_phase.have=1;d->native_phase.ready=coherent;d->native_phase.jump=jumped;
 d->native_phase.at=at;d->native_phase.phase=n->bar_phase;d->native_phase.bpm=n->bpm;
 d->native_phase.position=n->position_frames;
 return coherent;
}
static double native_tempo_rate(const struct deck *d,double bpm){
 double source_bpm=grid_bpm(d,d->heard);
 return source_bpm>0?bpm*100./source_bpm:0.;
}
/* A paused deck has an exact source position but no running output clock. Apply
   the requested alignment once; retain BPM without claiming continuous phase lock. */
static int sync_snap_ready(const struct deck *,uint32_t);
static void sync_stationary(struct xz_xp_players *p,struct deck *d,int selected,uint32_t choice,
 double bpm,double master_phase,int phase_known,uint32_t now){
 (void)bpm;
 if(d->state==XZ_XP_SCRATCHING||bend_now(d,now)!=0){d->sync.reason=XZ_EXTRA_SYNC_MANUAL;return;}
 if(d->quantize&&!d->sync_grid_den){d->sync.reason=XZ_EXTRA_SYNC_NO_GRID;return;}
 if(d->quantize&&sync_snap_ready(d,now)){
  double phase,period;
  if(!phase_known){d->sync.reason=XZ_EXTRA_SYNC_NATIVE_PHASE_UNAVAILABLE;return;}
  if(!grid_phase(d,d->heard,&phase,&period)){d->sync.reason=XZ_EXTRA_SYNC_NO_GRID;return;}
  if(!aligned_loop(d)){d->sync.reason=XZ_EXTRA_SYNC_LOOP_UNALIGNED;return;}
  double delta=quantized_delta(phase-master_phase,SYNC_QUANTUM);
  double to=(double)d->heard-delta*period;
  if(d->loop.active){double span=d->loop.out-d->loop.in;to=d->loop.in+fmod(to-d->loop.in+span,span);}
  else {if(to<0)to+=period;if(to>=d->r->frames)to-=period;}
  if(to<0||to>=d->r->frames){d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;}
  int current=authority_before(p,d);
  pthread_mutex_lock(&p->publish_lock);
  current=current&&authority_locked(p,d,selected,choice);
  if(current){jump(d,(uint64_t)llround(to),now);d->sync_initial=0;d->sync_snap_at=now|1u;sync_offset_clear(d);}
  pthread_mutex_unlock(&p->publish_lock);
  if(!current){d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;}
 }
 d->sync_stationary=1;d->sync_have_master=0;d->sync.reason=XZ_EXTRA_SYNC_TEMPO_FOLLOW;
}
static unsigned sync_grid_refresh(struct xz_xp_players *p,struct deck *d){
 unsigned packed=atomic_load_explicit(&p->sync_grid,memory_order_acquire),denominator=packed&15u;
 if(denominator!=1&&denominator!=2&&denominator!=4&&denominator!=8)denominator=0;
 if(d->sync_grid_seen!=packed){
  d->sync_grid_seen=packed;d->sync_grid_den=denominator;
  if(d->sync_initial!=SYNC_INITIAL_EXPLICIT)d->sync_initial=d->quantize;
  d->sync_have_master=0;d->sync_lock_count=0;
 }
 return denominator;
}
static int wire_time_ms(struct xz_xp_players *,uint32_t,uint64_t,double *);
/* The master's samples are missing for a moment while this deck was beat-locked and nothing else changed. The
   tempo is matched, so the beat does not move in that time: the deck is still locked and is shown as locked.
   After XZ_XP_SYNC_COAST_MS without a measurement the real reason shows. No trim is applied while coasting. */
/* Where a jump lands on the wire. The audio after a jump starts in the first packet group the USB pump prepares
   once it has seen the flush, at the pump's submitted frame count of that moment. The count the worker holds
   was published up to 10 ms earlier and the pump has gone on submitting at the wire rate since, so a jump aimed
   at the published count landed late by that age: 5 to 13 ms measured on the unit, closed afterwards by a
   second or more of 1 % trim. Add the age of the published count and one pump turn. */
static double sync_landing_delay(const xz_usb_position *position,uint32_t now){
 if(!position||!position->wire_observed_at_us)return 0.;
 uint32_t age=now-(uint32_t)(position->wire_observed_at_us/1000u);
 if(age>50u)return 0.;                 /* not a current publication: no better estimate than before */
 return ((double)age+1.5)/1000.;
}
/* The speed trim that closes a beat error. The error is measured from whole-millisecond beat times and
   whole-millisecond timestamps, so it scatters by about 0.5 ms (standard deviation measured on the unit) around
   a deck that is not moving at all: both decks run from the same audio clock once the tempo is matched. The
   old rule (error / 0.25 s, dead band 45 us) answered that scatter with speed changes of up to 0.8 %, several
   times a second, which is a pitch wobble when MASTER TEMPO is off. Errors inside the dead band are left
   alone; beyond it the excess is closed with a 0.5 s time constant, still limited to 1 % by the caller. */
#define XZ_XP_SYNC_DEADBAND_S .0006
#define XZ_XP_SYNC_TRIM_TAU_S .5
static double sync_trim_for(double error_seconds,double rate){
 double excess=fabs(error_seconds)-XZ_XP_SYNC_DEADBAND_S;
 if(excess<=0)return 0;
 return (error_seconds>0?-excess:excess)*rate/XZ_XP_SYNC_TRIM_TAU_S;
}
#define XZ_XP_SYNC_COAST_MS 500u
#define XZ_XP_SYNC_CREEP_LIMIT_S .025   /* beyond this beat error, jump to the beat instead of trimming */
static void sync_coast(struct deck *d,uint32_t now){
 if(d->sync_lock_count>=3&&d->sync_measured_at&&(uint32_t)(now-d->sync_measured_at)<=XZ_XP_SYNC_COAST_MS&&
    d->state==XZ_XP_PLAYING){d->sync.locked=1;d->sync.reason=XZ_EXTRA_SYNC_LOCKED;}
}
static void sync_update(struct xz_xp_players *p,struct deck *d,const xz_usb_position *position,uint32_t now){
 d->sync_trim=0;d->sync.correction_ppm=0;d->sync.locked=0;
 if(!d->sync.requested)return;
 unsigned grid=sync_grid_refresh(p,d);
 d->sync.tempo_matched=0;d->sync.master_paused=0;d->sync.quantum_unknown=d->quantize&&!grid;
 d->sync.source=XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;
 if(d->emergency.active){d->sync.source=XZ_EXTRA_SYNC_SOURCE_EMERGENCY;d->sync.reason=XZ_EXTRA_SYNC_NATIVE_PHASE_UNAVAILABLE;return;}
 uint32_t choice;int selected=sync_selection(p,d,&choice);
 if(selected< -1){
  d->native_phase.have=d->native_phase.ready=0;
  if(d->master_actual.deck!=XZ_MASTER_UNKNOWN)d->tempo_native_identity=d->tempo_native_revision=0;
  if(p->master_observer&&d->master_actual.deck==XZ_MASTER_NONE)d->sync.source=XZ_EXTRA_SYNC_SOURCE_NONE;
  d->sync.reason=selected==-3?XZ_EXTRA_SYNC_NATIVE_MASTER_UNSUPPORTED:XZ_EXTRA_SYNC_WAIT_MASTER;return;
 }
 if(selected>=0||(p->master_observer&&d->master_actual.deck!=d->tempo_native_deck))d->tempo_native_identity=d->tempo_native_revision=0;
 if(selected==d->index){d->sync.source=XZ_EXTRA_SYNC_SOURCE_LIVE;d->sync.master_paused=d->state!=XZ_XP_PLAYING&&d->state!=XZ_XP_SCRATCHING&&d->state!=XZ_XP_SAMPLING;d->sync.master_deck=selected+XZ_EXTRA_FIRST_DECK;d->sync.master_scope=XZ_EXTRA_MASTER_SCOPE_SOFTWARE;d->sync.reason=XZ_EXTRA_SYNC_MASTER_CLOCK;return;}
 if(selected<0){
  if(d->sync.master_scope==XZ_EXTRA_MASTER_SCOPE_SOFTWARE){
   d->sync_hold=d->sync_have_master=0;d->sync.master_scope=0;d->sync.master_deck=-1;
   d->sync_native_captured_us=0;d->sync_native_discontinuous=d->sync_native_gap_hold=0;
  }
  struct xz_sync_native_snapshot native={0};
  int32_t bpm=d->sync_legacy_bpm;
  if(p->native_sync_clock){
   int copied=p->native_sync_clock(&native);
   if(!copied&&native.reason==XZ_SYNC_NATIVE_TIME_INVALID&&
      !(native.evidence&XZ_SYNC_NATIVE_BOUNDARY_OBSERVED)&&(int32_t)(now-native.captured_ms)>150&&
      d->sync_rate_active&&d->tempo_native_identity&&d->tempo_native_deck==native.native_deck&&
      d->tempo_native_identity==native.track_identity&&d->tempo_native_revision==native.source_revision){
    /* Older cache adapters report phase expiry as unavailable. No new tempo
       is accepted from them; reuse only this exact source's applied tempo. */
    copied=native.available=1;native.phase_available=0;native.bpm=(float)d->tempo_native_bpm;
   }
   if(native.reason==XZ_SYNC_NATIVE_EXTERNAL_MASTER){d->sync.reason=XZ_EXTRA_SYNC_NATIVE_MASTER_UNSUPPORTED;d->sync.master_scope=0;return;}
   if(!copied||!native.available||native.native_deck<0||native.native_deck>1||
      (p->master_observer&&native.native_deck!=d->master_actual.deck)||
      !native.source_revision||!native.track_identity||!isfinite(native.bpm)||native.bpm<=0||native.bpm>(double)INT32_MAX/100.||
      (int32_t)(now-native.captured_ms)<0){
    if(!p->master_observer&&native.reason==XZ_SYNC_NATIVE_MASTER_UNAVAILABLE&&native.master_id==-1)d->sync.source=XZ_EXTRA_SYNC_SOURCE_NONE;
    d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;
   }
   int fresh=(uint32_t)(now-native.captured_ms)<=150u;
   int retained=d->sync_rate_active&&d->tempo_native_deck==native.native_deck&&
    d->tempo_native_identity==native.track_identity&&d->tempo_native_revision==native.source_revision;
   if(!fresh&&!retained){d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;}
   if(!fresh)native.bpm=(float)d->tempo_native_bpm;
   if(!fresh)native.phase_available=0;
   if(d->sync_native_identity!=native.track_identity||d->sync_native_source_revision!=native.source_revision||
      d->sync_native_deck!=native.native_deck){
    sync_reacquire(d,now);d->native_phase.have=d->native_phase.ready=0;
    d->sync_have_master=d->sync_lock_count=0;
    d->sync_native_captured_us=0;d->sync_native_discontinuous=d->sync_native_gap_hold=0;
    d->sync_native_identity=native.track_identity;d->sync_native_source_revision=native.source_revision;
    d->sync_native_deck=native.native_deck;
   }
   bpm=(int32_t)llround(native.bpm*100);d->sync.master_deck=native.native_deck;d->sync.master_scope=XZ_EXTRA_MASTER_SCOPE_NATIVE;
  }
  if(bpm<=0){if(!p->native_sync_clock&&!p->master_observer)d->sync.source=XZ_EXTRA_SYNC_SOURCE_NONE;d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;}
  d->sync.source=XZ_EXTRA_SYNC_SOURCE_LIVE;d->sync.master_paused=p->native_sync_clock&&!native.playing;
  double base=native_tempo_rate(d,p->native_sync_clock?native.bpm:(double)bpm/100.);
  if(base<=0){d->sync.reason=XZ_EXTRA_SYNC_NO_SOURCE_BPM;return;}
  int tempo_applied=sync_apply_base(p,d,selected,&choice,base);
  if(tempo_applied<=0){d->sync.reason=tempo_applied<0?XZ_EXTRA_SYNC_ACQUIRING:XZ_EXTRA_SYNC_OUT_OF_RANGE;
   if(tempo_applied<0)d->sync.source=XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;
   return;}
  if(p->native_sync_clock)d->tempo_native_bpm=native.bpm;
  if(native.manual||d->state==XZ_XP_SCRATCHING||d->ramp.active||bend_now(d,now)!=0){
   if(native.manual)d->native_phase.have=d->native_phase.ready=0;
   int scratch=d->state==XZ_XP_SCRATCHING||d->ramp.active,platter=native.manual&&!native.playing;
   if(d->quantize&&scratch)d->sync_initial=SYNC_INITIAL_EXPLICIT;
   /* A side nudge on this deck or on the master (playing, manual) is an alignment offset on stock (S4,
      S8): once it ends the measured offset is kept, not trimmed away or re-snapped. A hold on the native
      master's platter top (VINYL: reads manual, not playing) stops its beat, and this deck's own
      platter-top scratch moves its position: after either, this deck finds the beat again. */
   if(scratch||platter)d->sync_offset_adopt=0;else if(d->sync_have_master)d->sync_offset_adopt=1;
   d->sync_hold=1;
   d->sync_native_gap_hold=d->sync_have_master&&!platter?SYNC_NATIVE_GAP_WAIT_PHASE:SYNC_NATIVE_GAP_NONE;
   /* After a platter hold the master's first samples do not pair yet. With the master still held as
      measured, the late-sample check below took that for a capture gap and released the hold without
      finding the beat: with a kept nudge offset the deck then crept at 1 % for seconds. Dropping the
      measured master sends the release through sync_reacquire instead. */
   if(platter)d->sync_have_master=0;
   d->sync_hold_reason=XZ_EXTRA_SYNC_DISCONTINUITY;d->sync.reason=XZ_EXTRA_SYNC_MANUAL;return;
  }
  if(p->native_sync_clock&&(!native.playing||d->state==XZ_XP_CUED||d->state==XZ_XP_ENDED)){
   int phase_known=native.phase_available&&isfinite(native.bar_phase)&&native.bar_phase>=0&&
    native.bar_phase<4&&native.uncertainty_us<=XZ_SYNC_NATIVE_MAX_PHASE_UNCERTAINTY_US;
   double phase=native.bar_phase;
   if(native.playing)phase+=((double)(uint32_t)(now-native.captured_ms)/1000.-(native.captured_us%1000u)/1000000.-native.output_latency_us/1000000.)*native.bpm/60.;
   sync_stationary(p,d,selected,choice,native.bpm,wrapped_beat(phase),phase_known,now);return;
  }
  if(d->sync_stationary){d->sync_stationary=0;sync_reacquire(d,now);
   if(d->sync_initial!=SYNC_INITIAL_EXPLICIT)d->sync_initial=d->quantize;}
  if(d->quantize&&!grid){d->sync.reason=XZ_EXTRA_SYNC_NO_GRID;return;}
  if(!position){d->sync.reason=XZ_EXTRA_SYNC_TEMPO_FOLLOW;return;}
  if(p->native_sync_clock&&native.phase_available&&d->quantize&&!native_phase_ready(d,&native)){
   /* The stock master's samples come from the stock interface thread, which is often late or preempted
      mid-read. A sample that is late or does not yet pair with the one before it says nothing about the
      master's beat: its clock ran on. Measured on the unit: this happened every few seconds, and as a plain
      hold it made the deck find the beat again with a jump that landed about 10 ms late and took a second
      or two of trimming to close, so a locked deck was audibly in and out of place. A capture gap keeps
      the tempo, checks that the phase still runs on as expected, and resumes the trim without a jump. */
   if(d->sync_have_master){
    d->sync_hold=1;d->sync_hold_reason=XZ_EXTRA_SYNC_DISCONTINUITY;
    if(d->native_phase.jump)d->sync_native_gap_hold=SYNC_NATIVE_GAP_NONE;   /* the beat moved: find it again */
    else if(!d->sync_native_gap_hold)d->sync_native_gap_hold=SYNC_NATIVE_GAP_WAIT_PHASE;
   }
   d->sync.reason=XZ_EXTRA_SYNC_TEMPO_FOLLOW;if(!d->native_phase.jump)sync_coast(d,now);return;
  }
  if(d->sync_hold){
   int recovered=sync_native_gap_tempo(p,d,&native,selected,choice,now);
   if(recovered==SYNC_NATIVE_GAP_STAY){sync_coast(d,now);return;}
   if(recovered!=SYNC_NATIVE_GAP_RELEASE){
    sync_reacquire(d,now);
    d->sync_native_identity=native.track_identity;d->sync_native_source_revision=native.source_revision;
   }
  }
  if(!native.phase_available||!d->quantize){
   d->native_phase.have=d->native_phase.ready=0;d->sync_have_master=0;
   d->sync_native_bpm=native.bpm;
   d->sync.reason=d->quantize?XZ_EXTRA_SYNC_NATIVE_PHASE_UNAVAILABLE:XZ_EXTRA_SYNC_TEMPO_FOLLOW;
   if(d->quantize)sync_coast(d,now);
   return;
  }
  struct sync_clock slave=sync_clock(d,now);
  if(!native.playing){
   if(d->sync_have_master)d->sync_native_discontinuous=1;
   d->sync_native_gap_hold=0;
   d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;
  }
  uint64_t cur_us=native.captured_us?native.captured_us:(uint64_t)native.captured_ms*1000u;
  if(d->sync_have_master&&d->sync_native_captured_us){
   int gap=!d->sync_native_discontinuous&&cur_us>=d->sync_native_captured_us&&
    cur_us-d->sync_native_captured_us>150000u;
   if(d->sync_native_discontinuous||cur_us<d->sync_native_captured_us||gap){
    d->sync_native_gap_hold=gap?SYNC_NATIVE_GAP_WAIT_PHASE:SYNC_NATIVE_GAP_NONE;
    d->sync_hold=1;d->sync_lock_count=0;
    d->sync_hold_reason=d->sync.reason=XZ_EXTRA_SYNC_DISCONTINUITY;
    if(gap)(void)sync_native_gap_tempo(p,d,&native,selected,choice,now);
    return;
   }
   double dt_obs=(double)(cur_us-d->sync_native_captured_us)/1000000.;
   double min_step=dt_obs*(fmin(d->sync_native_bpm,(double)native.bpm)/60.);
   double max_step=dt_obs*(fmax(d->sync_native_bpm,(double)native.bpm)/60.);
   double mid_step=.5*(min_step+max_step),tol=.5*(max_step-min_step)+.06;
   double phase_jump=wrapped_beat((double)native.bar_phase-(d->sync_native_bar_phase+mid_step)+.5)-.5;
   if(fabs(phase_jump)>tol){
    d->sync_native_gap_hold=0;d->sync_hold=1;d->sync_hold_reason=d->sync.reason=XZ_EXTRA_SYNC_DISCONTINUITY;return;
   }
  }
  d->sync_native_captured_us=cur_us;d->sync_native_bar_phase=native.bar_phase;d->sync_native_bpm=native.bpm;
  if(!slave.period_frames){
   d->sync.reason=d->track.track_bpm_x100<=0?XZ_EXTRA_SYNC_NO_SOURCE_BPM:XZ_EXTRA_SYNC_NO_GRID;return;
  }
  if(!slave.loop_aligned){d->sync.reason=XZ_EXTRA_SYNC_LOOP_UNALIGNED;return;}
  if(!isfinite(native.bar_phase)||native.bar_phase<0.f||native.bar_phase>=4.f||
     native.uncertainty_us>XZ_SYNC_NATIVE_MAX_PHASE_UNCERTAINTY_US){
   d->sync.reason=XZ_EXTRA_SYNC_NATIVE_PHASE_UNAVAILABLE;return;
  }
  double master_bps=(double)native.bpm/60.;
  if(native.manual||d->state!=XZ_XP_PLAYING||slave.manual){d->sync.reason=XZ_EXTRA_SYNC_MANUAL;return;}
  if(!slave.available){d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;}
  if(d->sync_have_master&&(d->epoch!=d->sync_master_clock.route||d->load_revision!=d->sync_master_clock.load||
     d->sync_choice_seen!=choice||d->underrun!=d->sync_slave_underrun)){
   d->sync_native_gap_hold=0;d->sync_hold=1;d->sync_hold_reason=d->sync.reason=XZ_EXTRA_SYNC_DISCONTINUITY;return;
  }
  int64_t sub_ms_us=native.captured_us?(int64_t)(native.captured_us-(uint64_t)native.captured_ms*1000u):0;
  if(sub_ms_us<-1000||sub_ms_us>1000)sub_ms_us=0;
  int64_t dt_us=(int64_t)(int32_t)(slave.at_ms-native.captured_ms)*1000-sub_ms_us-(int64_t)native.output_latency_us;
  double block_age_sec=d->timeline_wire_completed>=slave.wire_frame
   ?(double)(d->timeline_wire_completed-slave.wire_frame)/(double)XZ_USB_RATE:0.;
  double dt_sec=(double)dt_us/1000000.-block_age_sec;
  /* Time this deck's completed block from when the transport published it, not from when this
     worker happened to look: a pass of observation lag would otherwise reach the phase trim as
     noise (tempo flutter, a lock that comes and goes). */
  double block_ms;
  if(wire_time_ms(p,d->epoch,slave.wire_frame,&block_ms)){
   double est=(block_ms-(double)native.captured_ms)/1000.-((double)sub_ms_us+(double)native.output_latency_us)/1000000.;
   if(fabs(est-dt_sec)<.05)dt_sec=est;
  }
  if(fabs(dt_sec)>.25){d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;}
  double target_phase=wrapped_beat((double)native.bar_phase+dt_sec*master_bps);
  double error=quantized_delta(slave.phase-target_phase,SYNC_QUANTUM);
  if(d->sync_offset_adopt)sync_offset_take(d,error,error/master_bps);
  /* The trim holds the kept offset (zero unless a nudge made one), never closes it (S4, S7). */
  error=quantized_delta(error-d->sync_offset,SYNC_QUANTUM);
  double error_seconds=error/master_bps;
  d->sync.phase_error_us=(int32_t)llround(error_seconds*1000000.);
  d->sync_master_clock=(struct sync_clock){.route=d->epoch,.load=d->load_revision,.generation=d->generation};
  d->sync_have_master=1;d->sync_master_id=native.native_deck;d->sync_slave_underrun=d->underrun;d->sync_choice_seen=choice;
  if(sync_snap_ready(d,now)){
   uint64_t wire=position->wire_submitted_frames>slave.wire_frame?position->wire_submitted_frames:slave.wire_frame;
   double horizon_sec=(double)(wire-slave.wire_frame)/(double)XZ_USB_RATE+sync_landing_delay(position,now);
   double desired=wrapped_beat(target_phase+horizon_sec*master_bps);
   double delta=quantized_delta(slave.phase-desired,SYNC_QUANTUM);
   double to=(double)d->heard-delta*slave.period_frames;
   if(d->loop.active){
    double span=(double)(d->loop.out-d->loop.in),relative=fmod(to-d->loop.in,span);
    if(relative<0)relative+=span;
    to=d->loop.in+relative;
   }else{
    if(to<0)to+=slave.period_frames;
    if(to>=d->r->frames)to-=slave.period_frames;
    if(to<0||to>=d->r->frames){d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;}
   }
   uint64_t target=(uint64_t)llround(to);
   if(d->loop.active)target=loop_frame(d,target);
   else if(target>=d->r->frames)target=d->r->frames-1;
   int current=authority_before(p,d);
   pthread_mutex_lock(&p->publish_lock);
   current=current&&authority_locked(p,d,selected,choice);
   if(current){d->sync_initial=0;d->sync_lock_count=d->sync_have_master=0;jump(d,target,now);d->sync_snap_at=now|1u;sync_offset_clear(d);}
   pthread_mutex_unlock(&p->publish_lock);
   if(!current){d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;}
   d->sync.reason=XZ_EXTRA_SYNC_ACQUIRING;return;
  }
  /* The trim moves the deck 10 ms a second at most. An error far beyond that is not drift: a break got past
     the checks above (the master moved during a capture gap, a silent gap on the USB bus). Find the beat
     with one jump, as after any other break, not with many seconds of audible creep. */
  if(fabs(error_seconds)>XZ_XP_SYNC_CREEP_LIMIT_S&&!d->sync_offset&&
     (!d->sync_snap_at||(uint32_t)(now-d->sync_snap_at)>=XZ_XP_SYNC_RESNAP_MS)){
   d->sync_initial=SYNC_INITIAL_NOW;d->sync_lock_count=0;d->sync.reason=XZ_EXTRA_SYNC_ACQUIRING;return;
  }
  double trim=sync_trim_for(error_seconds,d->sync_rate);
  double limit=.01*d->sync_rate;
  if(trim>limit)trim=limit;
  if(trim< -limit)trim=-limit;
  int current=authority_before(p,d);
  pthread_mutex_lock(&p->publish_lock);
  current=current&&authority_locked(p,d,selected,choice);
  if(current)sync_set_trim(d,trim);
  pthread_mutex_unlock(&p->publish_lock);
  if(!current){d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;}
  if(slave.wire_frame!=d->sync_last_wire){
   /* Lock is proved by three completions within 1 ms and lost only beyond 3 ms: the measurement itself
      scatters by about 1 ms, and at one threshold the lamp and the state flickered while the deck held. */
   d->sync_lock_count=fabs(error_seconds)<=.001?(d->sync_lock_count<3?d->sync_lock_count+1:3):
    d->sync_lock_count>=3&&fabs(error_seconds)<=.003?3:0;
   d->sync_last_wire=slave.wire_frame;
  }
  d->sync_measured_at=now?now:1u;
  d->sync.locked=d->sync_lock_count>=3;
  d->sync.reason=d->sync.locked?XZ_EXTRA_SYNC_LOCKED:XZ_EXTRA_SYNC_ACQUIRING;
  return;
 }
 d->sync.master_deck=selected+XZ_EXTRA_FIRST_DECK;
 d->sync.master_scope=XZ_EXTRA_MASTER_SCOPE_SOFTWARE;
 if(d->sync_hold){
  /* A side nudge (here or on the master) keeps the alignment it left as an offset (S4, S8). */
  if(d->sync_offset_adopt&&d->sync_hold_reason==XZ_EXTRA_SYNC_MANUAL){d->sync_hold=0;d->sync_hold_reason=XZ_EXTRA_SYNC_OFF;}
  else sync_reacquire(d,now);
 }
 struct sync_clock master;
 pthread_mutex_lock(&p->publish_lock);master=p->clock[selected];pthread_mutex_unlock(&p->publish_lock);
 struct sync_clock slave=sync_clock(d,now);
 if(!master.loaded){d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;}
 d->sync.master_paused=!master.playing;
 d->sync.source=XZ_EXTRA_SYNC_SOURCE_LIVE;
 double bpm=master.tempo_bps*60.,rate=native_tempo_rate(d,bpm);
 if(bpm<=0||rate<=0){d->sync.reason=XZ_EXTRA_SYNC_NO_SOURCE_BPM;return;}
 int applied=sync_apply_base(p,d,selected,&choice,rate);
 if(applied<=0){d->sync.reason=applied<0?XZ_EXTRA_SYNC_ACQUIRING:XZ_EXTRA_SYNC_OUT_OF_RANGE;
  if(applied<0)d->sync.source=XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;
  return;}
 if(master.manual||slave.manual){
  /* A platter-top scratch or vinyl ramp (here or on the master) moves the beat: find it again after. A side
     nudge becomes a kept offset once it ends (S4, S8). */
  int scratch=d->state==XZ_XP_SCRATCHING||d->ramp.active||(master.manual&&!master.bending);
  if((d->state==XZ_XP_SCRATCHING||d->ramp.active)&&d->quantize)d->sync_initial=SYNC_INITIAL_EXPLICIT;
  if(scratch)d->sync_offset_adopt=0;else if(d->sync_have_master)d->sync_offset_adopt=1;
  d->sync_hold=1;d->sync_hold_reason=XZ_EXTRA_SYNC_MANUAL;d->sync.reason=XZ_EXTRA_SYNC_MANUAL;return;
 }
 if(d->quantize&&!grid){d->sync.reason=XZ_EXTRA_SYNC_NO_GRID;return;}
 if(!master.playing||d->state==XZ_XP_CUED||d->state==XZ_XP_ENDED){
  int phase_known=master.period_frames>0&&(!master.playing||master.available)&&
   (uint32_t)(now-master.at_ms)<=150u;
  sync_stationary(p,d,selected,choice,bpm,master.phase,phase_known,now);return;
 }
 if(d->sync_stationary){d->sync_stationary=0;sync_reacquire(d,now);
   if(d->sync_initial!=SYNC_INITIAL_EXPLICIT)d->sync_initial=d->quantize;}
 if(!d->quantize||!position){d->sync.reason=XZ_EXTRA_SYNC_TEMPO_FOLLOW;return;}
 if(!master.period_frames){d->sync.reason=XZ_EXTRA_SYNC_NO_GRID;return;}
 if(!master.available||(uint32_t)(now-master.at_ms)>150u){d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;}
 if(!slave.period_frames){d->sync.reason=XZ_EXTRA_SYNC_NO_GRID;return;}
 if(!master.loop_aligned||!slave.loop_aligned){d->sync.reason=XZ_EXTRA_SYNC_LOOP_UNALIGNED;return;}
 if(!d->quantize){d->sync.reason=XZ_EXTRA_SYNC_TEMPO_FOLLOW;return;}
 if(master.manual||d->state!=XZ_XP_PLAYING||slave.manual){d->sync.reason=XZ_EXTRA_SYNC_MANUAL;return;}
 if(!slave.available){d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;}
 if(d->sync_have_master&&(master.route!=d->sync_master_clock.route||master.load!=d->sync_master_clock.load||
    master.generation!=d->sync_master_clock.generation||d->sync_master_id!=selected||d->sync_choice_seen!=choice||
    master.underrun!=d->sync_master_clock.underrun||d->underrun!=d->sync_slave_underrun)){
  d->sync_hold=1;d->sync_hold_reason=d->sync.reason=XZ_EXTRA_SYNC_DISCONTINUITY;return;
 }
 double wire_delta=(double)slave.wire_frame-(double)master.wire_frame;
 if(fabs(wire_delta)>XZ_USB_RATE*.15){d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;}
 double target_phase,master_step;
 if(!segment_at_wire(&master,slave.wire_frame,&target_phase,&master_step,NULL,NULL)){
  d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;
 }
 double error=quantized_delta(slave.phase-target_phase,SYNC_QUANTUM);
 if(d->sync_offset_adopt)sync_offset_take(d,error,error/(master_step*XZ_USB_RATE));
 error=quantized_delta(error-d->sync_offset,SYNC_QUANTUM);
 double error_seconds=error/(master_step*XZ_USB_RATE);
 d->sync.phase_error_us=(int32_t)llround(error_seconds*1000000.);
 d->sync_master_clock=master;d->sync_have_master=1;d->sync_master_id=selected;d->sync_slave_underrun=d->underrun;d->sync_choice_seen=choice;
 if(sync_snap_ready(d,now)){
  uint64_t wire=position->wire_submitted_frames?position->wire_submitted_frames:slave.wire_frame;
  wire+=(uint64_t)llround(sync_landing_delay(position,now)*(double)XZ_USB_RATE);   /* where the jump really lands */
  double desired,forecast_step;
  if(!segment_at_wire(&master,wire,&desired,&forecast_step,NULL,NULL)){
   d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;
  }
  double delta=quantized_delta(slave.phase-desired,SYNC_QUANTUM);
  double to=(double)d->heard-delta*slave.period_frames;
  if(d->loop.active){
   double span=(double)(d->loop.out-d->loop.in),relative=fmod(to-d->loop.in,span);
   if(relative<0)relative+=span;
   to=d->loop.in+relative; /* integer-beat loops preserve phase without seeking outside the loop */
  }else{
   if(to<0)to+=slave.period_frames;
   if(to>=d->r->frames)to-=slave.period_frames;
   if(to<0||to>=d->r->frames){d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;return;}
  }
  uint64_t target=(uint64_t)llround(to);
  if(d->loop.active)target=loop_frame(d,target);
  else if(target>=d->r->frames)target=d->r->frames-1;
  int current=authority_before(p,d);
  pthread_mutex_lock(&p->publish_lock);
  current=current&&authority_locked(p,d,selected,choice);
  if(current){d->sync_initial=0;d->sync_lock_count=d->sync_have_master=0;jump(d,target,now);d->sync_snap_at=now|1u;sync_offset_clear(d);}
  pthread_mutex_unlock(&p->publish_lock);
  if(!current){d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;}
  d->sync.reason=XZ_EXTRA_SYNC_ACQUIRING;return;
 }
 /* Bounded 250 ms phase trim; delayed/noisy completion acceptance measures its settling. */
 double trim=sync_trim_for(error_seconds,d->sync_rate);
 double limit=.01*d->sync_rate;
 if(trim>limit)trim=limit;
 if(trim< -limit)trim=-limit;
 int current=authority_before(p,d);
 pthread_mutex_lock(&p->publish_lock);
 current=current&&authority_locked(p,d,selected,choice);
 if(current)sync_set_trim(d,trim);
 pthread_mutex_unlock(&p->publish_lock);
 if(!current){d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;return;}
 if(slave.wire_frame!=d->sync_last_wire){
  d->sync_lock_count=fabs(error_seconds)<=.001?(d->sync_lock_count<3?d->sync_lock_count+1:3):
   d->sync_lock_count>=3&&fabs(error_seconds)<=.003?3:0;   /* proved within 1 ms, lost beyond 3 ms */
  d->sync_last_wire=slave.wire_frame;
 }
 d->sync.locked=d->sync_lock_count>=3;
 d->sync.reason=d->sync.locked?XZ_EXTRA_SYNC_LOCKED:XZ_EXTRA_SYNC_ACQUIRING;
}
static void slip_begin(struct deck *d, uint64_t at, uint32_t now);
static void slip_return(struct deck *d, uint32_t now);
static double beat_frames(const struct deck *d, uint64_t at);
static void set_tempo(struct deck *d) {
 d->sync_rate_active=0;
 /* Stock playengine::Tempo::setSliderPosition (firmware 1.26, 0x74bf0; STEP_TBL 6/2, 10/5, 16/5, 100/50): the fader
    times the range, in whole steps truncated toward zero. Rounding to the nearest step instead (as before) put a
    deck 3/4 one step (0.02 % at +-6, 0.05 % at +-10/16) faster or slower than a stock deck at the same fader for
    half of all fader positions. With the hardware fader's own value the arithmetic is stock's, operation for
    operation (float fader x range, double x scale x 100, truncated); otherwise the position stands in for it. */
 int32_t step = d->tempo_range <= 6 ? 2 : d->tempo_range <= 16 ? 5 : 50;
 int64_t steps;
 if (d->tempo_fader_known) {
  double scale = d->tempo_range <= 6 ? .5 : d->tempo_range <= 16 ? .2 : .02;
  double units = (double)(d->tempo_fader * (float)d->tempo_range) * scale * 100.;
  steps = (int64_t)units;
 } else {
  int64_t raw = (int64_t)d->tempo_position * d->tempo_range * 100;
  steps = raw / ((int64_t)step * XZ_EXTRA_TEMPO_SPAN);
 }
 d->tempo_x100 = d->tempo_reset ? 0 : (int32_t)(steps * step);
}
/* A loop called from a hot cue pad keeps that pad's loop in step with edits (p.53). */
static void loop_pad_store(struct xz_xp_players *p,struct deck *d) {
 if (d->loop_pad < 0 || d->loop_pad >= XZ_EXTRA_HOT_CUES) return;
 struct hot *h = &d->hot[d->loop_pad];
 if (!h->set || !h->loop || !d->loop.valid) { d->loop_pad = -1; return; }
 if(h->at==d->loop.in&&h->end==d->loop.out)return;
 h->at = d->loop.in; h->end = d->loop.out;d->saved_hot[d->loop_pad]=*h;
 struct xz_cue_edit edit={.kind=XZ_CUE_EDIT_HOT,.pad=(unsigned)d->loop_pad,.point=saved_hot(d,h)};cue_save(p,d,&edit);
}
/* The deck leaves its loop without a loop button: LOOP IN / OUT ADJUST ends with it, and the moved edge is kept as when
   the adjust ends by itself. */
static void loop_left(struct xz_xp_players *p,struct deck *d) {
 d->loop.active = 0;
 if (d->loop.edit) { d->loop.edit = 0; loop_pad_store(p, d); }
}
/* CUE/LOOP CALL outside loop playback (p.51): the stored point before (back) or after (forward) the
   position; the track jumps there and pauses. A memory loop is set, so PLAY starts loop playback. */
static void memory_call(struct xz_xp_players *p, struct deck *d, int forward, uint32_t now) {
 if (!d->memory_count) { xz_xp_notice(p, "NO STORED POINTS"); return; }
 uint64_t at = heard_now(d, now), slack = d->r->rate / 100u;
 int pick = -1;
 for (int i = 0; i < d->memory_count; ++i) {
  uint64_t m = d->memory[i].at;
  if (forward ? m > at + slack && (pick < 0 || m < d->memory[pick].at)
              : m + slack < at && (pick < 0 || m > d->memory[pick].at)) pick = i;
 }
 if (pick < 0) { xz_xp_notice(p, forward ? "NO LATER POINT" : "NO EARLIER POINT"); return; }
 const struct memory_point *m = &d->memory[pick];
 if(d->slip_reverse)d->reverse=0;
  d->slip_reverse=0;d->slip_bg.active=0;d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;d->search=0;
 d->loop.edit = 0; d->active_pad = d->loop_pad = -1;
 if (m->loop) { d->loop.in = m->at; d->loop.out = m->end; d->loop.valid = d->loop.active = d->loop.has_in = 1; }
 else d->loop.active = 0;
 d->cue = m->at;
 jump(d, m->at, now);
 d->state = XZ_XP_CUED;
}
/* Loop Cutter / Loop Double (p.49) on the active loop, from IN; at is where the deck is heard. */
static void loop_resize(struct xz_xp_players *p, struct deck *d, int half, uint64_t at, uint32_t now) {
 uint64_t length = d->loop.out - d->loop.in;
 if (half) length = length > 1 ? length / 2 : 1;
 else if (length <= (d->r->frames - d->loop.in) / 2) length *= 2;
 else length = d->r->frames - d->loop.in;
 d->loop.out = d->loop.in + length;
 d->loop.edit = 0; jump(d, loop_frame(d, at), now);
 loop_pad_store(p,d);
 xz_xp_notice(p,half?"LOOP HALF":"LOOP DOUBLE");
}
static void loop_button(struct xz_xp_players *p, struct deck *d, const struct xz_extra_deck_event *e, uint32_t now) {
 if (!e->pressed) {
  if(e->kind==XZ_EXTRA_IN_LOOP_IN){d->loop.held=0;d->loop.in_down=0;}
  return;
 }
 if(e->kind==XZ_EXTRA_IN_LOOP_IN&&!e->held){
  d->loop.in_down=1;d->loop.in_at=now;d->loop.in_shift=e->shift;
 }
 uint64_t at = heard_now(d, now);
 if (e->kind == XZ_EXTRA_IN_LOOP_IN && e->held) {
  if(d->loop.held||!d->loop.in_down||d->loop.in_shift||now-d->loop.in_at<1000u||
     !streaming(d->state)||d->state==XZ_XP_SCRATCHING)return;
  d->loop.held = 1;
  /* p.49: the 4-beat loop runs "from the point where you press the button"; the press set IN. A second later
     the deck is still inside those four beats and plays on: the loop wraps when OUT is reached. Before, the press
     having set IN always read as "not inside", so the hold jumped back to IN and the last second repeated. */
  d->loop.in = d->loop.has_in ? d->loop.in : quantize_floor(d, at);
  uint64_t length = (uint64_t)llround(4.0 * beat_frames(d, d->loop.in));
  d->loop.out = length > d->r->frames - d->loop.in ? d->r->frames : d->loop.in + length;
  d->loop.valid = d->loop.out > d->loop.in;
  d->loop.active = d->loop.valid; d->loop.edit = 0; d->loop.has_in = 1;
  if (d->loop.active) {
   if (d->slip) slip_begin(d, at, now);
   /* Outside the four beats (a slow track held long): land where the loop would be, keeping the beat. */
   if (at < d->loop.in) { jump(d, d->loop.in, now); start(d, now); }
   else if (at >= d->loop.out) { uint64_t land = landing_now(d, now); jump_keeping(d, loop_frame(d, land), now); start(d, now); }
   xz_xp_notice(p,"4 BEAT LOOP");
  }
  return;
 }
 if (e->kind == XZ_EXTRA_IN_LOOP_IN) {
  if (d->loop.active && e->shift) { jump(d, d->loop.in, now); start(d, now); return; }
  if (d->loop.active) {
   d->loop.edit = d->loop.edit == 1 ? 0 : 1;
   d->loop.anchor = d->loop.in; d->loop.edit_at = now;
   xz_xp_notice(p,d->loop.edit?"LOOP IN ADJUST":"LOOP ADJUST DONE");
  } else {
   d->loop.in = quantize_point(d, at); d->loop.has_in = 1; d->loop.valid = 0; d->cue = d->loop.in;
   xz_xp_notice(p,"LOOP IN SET");
  }
 } else if (e->kind == XZ_EXTRA_IN_LOOP_OUT) {
  if (d->loop.active) {
   d->loop.edit = d->loop.edit == 2 ? 0 : 2; d->loop.edit_at = now;
   if(!d->loop.edit)loop_pad_store(p,d);
   xz_xp_notice(p,d->loop.edit?"LOOP OUT ADJUST":"LOOP ADJUST DONE");return;
  }
  /* p.47: LOOP IN is optional when the cue point is the IN point. A refused press leaves the stored loop alone: with
     its IN moved already, RELOOP played it from the new IN to the old OUT, backwards when that lies before. */
  uint64_t in = d->cue, out = quantize_point(d, at);
  if (out <= in) { xz_xp_notice(p, "LOOP OUT MUST FOLLOW LOOP IN"); return; }
  if (d->slip && out - in > 8u * (uint64_t)d->r->rate) { xz_xp_notice(p, "LOOP OVER 8 SECONDS"); return; }
  /* p.47 and p.116 ("a slight delay due to quantization"): playing forward, the loop begins where OUT is, not at
     the press. OUT snapped ahead: play on and wrap there (re-rendered only when the queue already holds audio past
     OUT). OUT behind (snapped back, or QUANTIZE off and the press already heard): land where the loop is by now,
     so the beat is kept. Before, every press jumped to IN at once: up to half a beat early or late. */
  int forward = d->state == XZ_XP_PLAYING && !reversed(d) && !d->search && !d->emergency.active;
  uint64_t land = forward ? landing_now(d, now) : 0;
  d->loop.in = in; d->loop.out = out; d->loop.valid = d->loop.active = d->loop.has_in = 1; d->loop.edit = 0;
  if (d->slip) slip_begin(d, at, now);
  if (!forward) { jump(d, d->loop.in, now); start(d, now); }
  else if (land >= out) jump_keeping(d, loop_frame(d, land), now);
  /* With Master Tempo the stretcher's pending grain already reaches past the render position. */
  else if ((d->pos >> 32) > out || (d->master_tempo && xz_stretch_horizon(&d->stretch) > (double)out))
   jump_keeping(d, land, now);
  xz_xp_notice(p,"LOOP ON");
 } else if (e->kind == XZ_EXTRA_IN_RELOOP) {
  d->loop.edit = 0;
  if (d->loop.active) {
   uint64_t land = landing_now(d, now);   /* before the loop goes: the in-flight audio still wraps */
   int jumps = loop_exit_needs_jump(d, now);
   d->loop.active = 0; d->active_pad = -1;
   if (d->slip_bg.active) slip_return(d, now); else if (jumps) jump_keeping(d, land, now);
   xz_xp_notice(p,"LOOP EXIT");
  } else if (d->loop.valid) {
   /* p.58, p.61: with SLIP on, RELOOP is loop playback like any other: normal playback goes on in the background
      and EXIT returns to it. */
   if (d->slip) slip_begin(d, heard_now(d, now), now);
   d->loop.active = 1; jump(d, d->loop.in, now); start(d, now); xz_xp_notice(p,"RELOOP");
  } else xz_xp_notice(p, "SET A LOOP FIRST");
 } else if (!d->loop.active || !streaming(d->state)) {
  memory_call(p, d, e->kind == XZ_EXTRA_IN_LOOP_DOUBLE, now);
  return;
 } else if (d->loop.active) loop_resize(p, d, e->kind == XZ_EXTRA_IN_LOOP_HALF, at, now);
 if (d->loop.active) loop_pad_store(p,d); else d->loop_pad = -1;
}

/* ---- pad modes, DIRECTION REV, SLIP and VINYL SPEED ADJUST (manual pp.42-62) ---- */
/* One beat at a source frame: the beat grid's local period, else the track BPM, else 120 BPM (p.56). */
static double beat_frames(const struct deck *d, uint64_t at) {
 double phase, period;
 if (grid_phase(d, at, &phase, &period) && period > 0) return period;
 uint32_t bpm = d->track.track_bpm_x100 > 0 ? (uint32_t)d->track.track_bpm_x100 : 12000u;
 return (double)d->r->rate * 6000.0 / bpm;
}
/* Once per worker pass: a finished touch brake holds still at heard_now; a finished PAUSE brake pauses where
   the platter stopped; a finished start returns to ordinary (Master Tempo) rendering and reacquires SYNC. */
static void ramp_step(struct deck *d, uint32_t now) {
 if (!d->ramp.active) return;
 if (d->ramp.scratch_brake) {
  if (d->state != XZ_XP_SCRATCHING) { d->ramp.active = 0; d->ramp.scratch_brake = 0; xz_stretch_reset(&d->stretch); return; }
  if (ramp_factor(d, now) <= 0.0) {
   d->ramp.active = 0; d->ramp.scratch_brake = 0;
   jump(d, heard_now(d, now), now);
  }
  return;
 }
 if (d->state != XZ_XP_PLAYING) { d->ramp.active = 0; xz_stretch_reset(&d->stretch); return; }
 double f = ramp_factor(d, now);
 if (d->ramp.stopping && f <= 0.0) pause_at_heard(d, now);
 else if (!d->ramp.stopping && f >= 1.0) {
  d->ramp.active = 0; xz_stretch_reset(&d->stretch);
  if (d->sync.requested && d->sync.master_deck != d->index + XZ_EXTRA_FIRST_DECK) sync_reacquire(d, now);
 }
}
/* SLIP (pp.58-62): from at, playback continues silently at the playing speed and direction. */
static void slip_begin(struct deck *d, uint64_t at, uint32_t now) {
 if (d->slip_bg.active || d->state != XZ_XP_PLAYING) return;
 double rate = (d->sync_rate_active ? d->sync_rate : nominal(d)) * (d->reverse ? -1.0 : 1.0);
 d->slip_bg.active = 1; d->slip_bg.anchor = at; d->slip_bg.at = now; d->slip_bg.rate = rate;
 d->slip_bg.reverse_ms = 0;
}
/* Where the background is by now, for the readouts. */
static uint64_t slip_frame(const struct deck *d, uint32_t now) {
 double at = (double)d->slip_bg.anchor + (double)(uint32_t)(now - d->slip_bg.at) / 1000.0 * d->slip_bg.rate * d->r->rate;
 return at < 0 ? 0 : at > (double)d->r->frames ? d->r->frames : (uint64_t)at;
}
static void slip_return(struct deck *d, uint32_t now) {
 if (!d->slip_bg.active) return;
 d->slip_bg.active = 0; d->slip_pad = -1; d->pad_hold=PAD_HOLD_NONE;
 /* The background as it will be when the return's audio starts (landing_now). */
 double at = (double)d->slip_bg.anchor + ((double)(uint32_t)(now - d->slip_bg.at) / 1000.0 + landing_seconds(d,now)) * d->slip_bg.rate * d->r->rate;
 if (at < 0) at = 0;
 if (at > (double)d->r->frames) at = (double)d->r->frames;
 jump(d, (uint64_t)at, now);
}
static void loop_off(struct deck *d, uint32_t now) {
 /* Play on from where the loop will be when the new audio starts; the in-flight loop audio still sounds. */
 uint64_t at = landing_now(d, now);
 int jumps = loop_exit_needs_jump(d, now);
 d->loop.active = 0; d->loop.edit = 0; d->active_pad = -1;
 d->pad_hold=PAD_HOLD_NONE;d->slip_pad=-1;
 if (d->slip_bg.active) slip_return(d, now); else if (jumps) jump_keeping(d, at, now);
}
static const double beat_loop_beats[XZ_EXTRA_HOT_CUES] = {0.25, 0.5, 1, 2, 4, 8, 16, 32};               /* p.56 */
static const double slip_loop_beats[XZ_EXTRA_HOT_CUES] = {1.0/16, 1.0/8, 0.25, 0.5, 1, 2, 1.0/3, 0.75}; /* p.62 */
/* BEAT LOOP: a press loops the pad's length from where it was pressed; the running loop's pad exits it;
   another pad resizes it from the same IN. SLIP LOOP: the loop lasts while the pad is held, with playback
   continuing in the background. With SLIP, loops over eight seconds are refused (pp.61-62). */
static void pad_loop(struct xz_xp_players *p, struct deck *d, int pad, int pressed, int slip_loop, uint32_t now) {
 if (!pressed) { if (slip_loop && d->active_pad == pad) loop_off(d, now); return; }
 if (!slip_loop && d->loop.active && d->active_pad == pad) { loop_off(d, now); xz_xp_notice(p, "LOOP EXIT"); return; }
 uint64_t at = heard_now(d, now);
 uint64_t in = d->loop.active && d->active_pad >= 0 ? d->loop.in : quantize_floor(d, at);
 double length = (slip_loop ? slip_loop_beats : beat_loop_beats)[pad] * beat_frames(d, in);
 int slip = slip_loop || d->slip;
 if (slip && length > 8.0 * d->r->rate) { xz_xp_notice(p, "LOOP OVER 8 SECONDS"); return; }
 uint64_t out = in + (uint64_t)llround(length < 1 ? 1 : length);
 if (out > d->r->frames) out = d->r->frames;
 if (out <= in) return;
 d->search=0;
 if(d->slip_reverse){d->slip_reverse=0;d->reverse=0;}
 d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;
 if (slip) slip_begin(d, at, now);
 if (slip_loop) { d->slip_pad = pad; d->pad_hold=PAD_HOLD_LOOP; }
 d->loop.in = in; d->loop.out = out; d->loop.valid = d->loop.active = d->loop.has_in = 1; d->loop.edit = 0;
 d->active_pad = pad;
 if (!streaming(d->state)) jump(d, in, now);
}
/* Walk beat coordinates, preserving fractional phase and the edge interval outside the grid. */
static int jump_target(const struct deck *d,uint64_t at,int beats,double *target){
 const struct analysis *a=d->analysis;
 if(a&&a->grid_count>=2){
  double ms=(double)at*1000/d->r->rate;unsigned lo=0,hi=a->grid_count;
  while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(a->grid[mid].ms<=ms)lo=mid+1;else hi=mid;}
  unsigned index=lo?lo-1:0;
  unsigned edge=index+1<a->grid_count?index:index-1;
  double length=(double)a->grid[edge+1].ms-a->grid[edge].ms;
  if(length<=0)return 0;
  double coordinate=index+(ms-a->grid[index].ms)/length+beats;
  double base=floor(coordinate),fraction=coordinate-base,result;
  if(base<0)result=a->grid[0].ms+coordinate*(a->grid[1].ms-a->grid[0].ms);
  else if(base>=a->grid_count-1)result=a->grid[a->grid_count-1].ms+
   (coordinate-(a->grid_count-1))*(a->grid[a->grid_count-1].ms-a->grid[a->grid_count-2].ms);
  else{unsigned i=(unsigned)base;result=a->grid[i].ms+fraction*(a->grid[i+1].ms-a->grid[i].ms);}
  *target=result*d->r->rate/1000;return isfinite(*target);
 }
 /* Manual p.56: without a detected BPM, BEAT JUMP uses 120 BPM. */
 int32_t bpm=d->track.track_bpm_x100>0?d->track.track_bpm_x100:12000;
 *target=(double)at+beats*(double)d->r->rate*6000/bpm;return isfinite(*target);
}
static void pad_jump_beats(struct xz_xp_players *p,struct deck *d,int beats,uint32_t now){
 /* Aim from where the deck will be when the jump's audio starts, so the beat it lands on is the one it
    would have played N beats later (stock BEAT JUMP keeps the beat). */
 uint64_t at=landing_now(d,now);double to;
 if(!jump_target(d,at,beats,&to)){xz_xp_notice(p,"JUMP UNAVAILABLE: NO BEAT GRID OR BPM");return;}
 double delta=to-(double)at;
 if(d->loop.active){
  double in=(double)d->loop.in+delta,out=(double)d->loop.out+delta;
  if(in<0||out>(double)d->r->frames){xz_xp_notice(p,"JUMP UNAVAILABLE: LOOP MOVE OUT OF TRACK");return;}
  if(d->slip_reverse){d->slip_reverse=0;d->reverse=0;}
  d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;
  d->loop.in=(uint64_t)llround(in);d->loop.out=(uint64_t)llround(out);d->loop.edit=0;
  jump(d,loop_frame(d,(uint64_t)llround(to)),now);loop_pad_store(p,d);return;
 }
 if(to<0){xz_xp_notice(p,"JUMP UNAVAILABLE: BEFORE TRACK START");return;}
 if(to>=(double)d->r->frames){xz_xp_notice(p,"JUMP UNAVAILABLE: AFTER TRACK END");return;}
 if(d->slip_reverse){d->slip_reverse=0;d->reverse=0;}
 d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;d->slip_bg.active=0;
 jump(d,(uint64_t)llround(to),now);
}
/* Pads A..H in the deck's pad mode. With SLIP on, a held hot cue plays from the cue and its release
   returns to the background position (p.58). */
static void pad(struct xz_xp_players *p, struct deck *d, const struct xz_extra_deck_event *e, uint32_t now) {
 int index = e->hot_cue;
 if (index < 0 || index >= XZ_EXTRA_HOT_CUES) return;
 switch (d->pad_mode) {
 case XZ_EXTRA_PAD_HOT_CUE:
  if(!e->shift&&d->hot[index].set){
   if(d->slip_reverse){d->slip_reverse=0;d->reverse=0;}
   d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;
   if(!d->slip)d->slip_bg.active=0;
  }
  if (d->slip && !e->shift && d->hot[index].set && d->state == XZ_XP_PLAYING) {
   uint64_t at = heard_now(d, now);
   slip_begin(d, at, now); d->slip_pad = index; d->pad_hold=PAD_HOLD_CUE;
   double rate = fabs(d->slip_bg.rate) > 0.01 ? fabs(d->slip_bg.rate) : 1.0;
   d->slip_bg.reverse_ms = (uint32_t)llround(4.0 * beat_frames(d, d->hot[index].at) * 1000.0 / d->r->rate / rate);
  }
  {
   struct hot before=d->hot[index];hot_cue(d,e,now);
   /* Native follow-memory applies only to a successful recall of an existing cue. */
   if(before.set&&!e->shift&&d->hot[index].set&&d->hot[index].at==before.at){
    if(d->command_settings.smart)d->cue=before.at;
    if(d->command_settings.gate){
     if(!d->gate.held)d->gate.latched=0;
     d->gate.held|=1u<<index;d->gate.latest=index;d->gate.at=before.at;
     d->slip_bg.active=0;d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;
    }else memset(&d->gate,0,sizeof d->gate);
   }
   const struct hot *after=&d->hot[index];
   if(before.set!=after->set||before.at!=after->at||before.end!=after->end||before.rgb!=after->rgb||before.loop!=after->loop){
    d->saved_hot[index]=*after;
    struct xz_cue_edit edit={.kind=XZ_CUE_EDIT_HOT,.pad=(unsigned)index,.point=saved_hot(d,after)};cue_save(p,d,&edit);
   }
  }
  break;
 case XZ_EXTRA_PAD_BEAT_LOOP: pad_loop(p, d, index, e->pressed, 0, now); break;
 case XZ_EXTRA_PAD_SLIP_LOOP: pad_loop(p, d, index, e->pressed, 1, now); break;
 case XZ_EXTRA_PAD_BEAT_JUMP: if(e->pressed&&d->command_jump_beats)pad_jump_beats(p,d,d->command_jump_beats,now); break;
 default: break;
 }
}
/* DIRECTION REV (p.42) toggles reverse playback. With SLIP on it is held (p.59): reverse while down,
   then the background position on release or after eight beats. */
/* The direction change itself: a slip reverse from at (its background starts at at), else a toggle; the audio
   continues from target. */
static void reverse_now(struct deck *d, uint64_t at, uint64_t target, int slip, uint32_t now) {
 if (slip) {
  slip_begin(d, at, now);
  double rate = fabs(d->slip_bg.rate) > 0.01 ? fabs(d->slip_bg.rate) : 1.0;
  d->slip_bg.reverse_ms = (uint32_t)llround(8.0 * beat_frames(d, at) * 1000.0 / d->r->rate / rate);
  d->slip_reverse = 1; d->reverse = 1; jump(d, target, now);
  return;
 }
 d->reverse = !d->reverse;
 if (d->state == XZ_XP_PLAYING || d->state == XZ_XP_SAMPLING) jump(d, target, now);
}
static void reverse_button(struct deck *d, int pressed, uint32_t now) {
 if (!pressed) {
  if (d->rev_rsv.active && d->rev_rsv.slip) d->rev_rsv.active = 0;   /* released before its beat: nothing */
  if (d->slip_reverse) { d->slip_reverse = 0; d->reverse = 0; slip_return(d, now); }
  return;
 }
 /* A second press before the reserved beat takes the reservation back (the direction never changed). */
 if (d->rev_rsv.active) { d->rev_rsv.active = 0; return; }
 uint64_t at = heard_now(d, now);
 if(d->pad_hold==PAD_HOLD_LOOP){d->loop.active=0;d->loop.edit=0;d->active_pad=-1;}
 d->pad_hold=PAD_HOLD_NONE;d->slip_pad=-1;
 if(!d->slip)d->slip_bg.active=0;
 int slip = d->slip && !d->reverse && d->state == XZ_XP_PLAYING;
 /* QUANTIZE (p.42 "a slight delay due to quantization", p.116 "reverse playback ... without breaking the beat"):
    playing with a grid and no loop, the turn is reserved for the next beat in the playing direction. */
 double start, period;
 if (d->state == XZ_XP_PLAYING && !d->search && !d->loop.active && !d->emergency.active &&
     beat_start(d, at, &start, &period)) {
  double beat = d->reverse ? start : start + period;
  if (beat >= 0 && beat <= (double)d->r->frames) {
   d->rev_rsv.active = 1; d->rev_rsv.slip = slip; d->rev_rsv.at = (uint64_t)llround(beat); d->rev_rsv.period = period;
   return;
  }
 }
 reverse_now(d, at, at, slip, now);
}
/* Once per worker pass while a reserved turn waits: when the audio about to be sent reaches the beat, turn there.
   Found a little past it (one pass late), the audio continues the mirror of that overshoot, so the beat the reverse
   plays lands when the forward one would have. A jump away (a seek, a hot cue) or a pause drops the reservation. */
static void reverse_reserve_step(struct deck *d, uint32_t now) {
 if (!d->rev_rsv.active) return;
 if (d->state != XZ_XP_PLAYING || d->search || d->loop.active || d->emergency.active) { d->rev_rsv.active = 0; return; }
 int forward = !d->reverse;
 double land = (double)landing_now(d, now), x = (double)d->rev_rsv.at, period = d->rev_rsv.period;
 double past = forward ? land - x : x - land;
 if (past < -1.5 * period || past > .5 * period) { d->rev_rsv.active = 0; return; }
 if (past < 0) return;
 int slip = d->rev_rsv.slip; d->rev_rsv.active = 0;
 double target = forward ? x - past : x + past;
 if (target < 0) target = 0;
 if (target > (double)d->r->frames) target = (double)d->r->frames;
 reverse_now(d, heard_now(d, now), (uint64_t)llround(target), slip, now);
}
/* Worker pass: slip reverse ends after eight beats; reverse playback stops at the track start. */
/* Once per worker pass while a loop hot cue waits for its beat: when the audio about to be sent reaches it, the loop
   starts from IN, a pass's overshoot into it so the beat lands on time. Pause, reverse, search or a jump away drop
   it. */
static void hot_reserve_step(struct deck *d, uint32_t now) {
 if (!d->hot_rsv.active) return;
 const struct hot *h = &d->hot[d->hot_rsv.pad];
 if (d->state != XZ_XP_PLAYING || reversed(d) || d->search || d->emergency.active || d->loop.active ||
     !h->set || !h->loop || h->end <= h->at) { d->hot_rsv.active = 0; return; }
 double land = (double)landing_now(d, now), past = land - (double)d->hot_rsv.at, period = d->hot_rsv.period;
 if (past < -1.5 * period || past > .5 * period) { d->hot_rsv.active = 0; return; }
 if (past < 0) return;
 d->hot_rsv.active = 0;
 d->loop.in = h->at; d->loop.out = h->end; d->loop.valid = d->loop.active = d->loop.has_in = 1; d->loop.edit = 0;
 d->active_pad = -1; d->loop_pad = d->hot_rsv.pad;
 jump(d, loop_frame(d, h->at + (uint64_t)llround(past)), now);
}
static void direction_step(struct deck *d, uint32_t now) {
 reverse_reserve_step(d, now);
 hot_reserve_step(d, now);
 /* A rekordbox active loop engaged by the renderer (p.61): with SLIP on its background starts where the deck is
    heard, which is still the straight run into the loop. One flag test per pass. */
 if (d->active_loop.engaged) {
  d->active_loop.engaged = 0;
  if (d->slip && d->loop.active) slip_begin(d, heard_now(d, now), now);
 }
 /* Slip Hot Cue (p.59): four beats after it began, playback continues from the background position. */
 if (d->pad_hold == PAD_HOLD_CUE && d->slip_bg.active && d->slip_bg.reverse_ms &&
     (uint32_t)(now - d->slip_bg.at) >= d->slip_bg.reverse_ms) {
  d->pad_hold = PAD_HOLD_NONE; slip_return(d, now);
 }
 if (d->slip_reverse && d->slip_bg.active && (uint32_t)(now - d->slip_bg.at) >= d->slip_bg.reverse_ms) {
  d->slip_reverse = 0; d->reverse = 0; slip_return(d, now);
 }
 if (reversed(d) && d->state == XZ_XP_PLAYING && !d->loop.active && !d->pos && !d->pending &&
     d->completed >= d->submitted) { jump(d, 0, now); d->state = XZ_XP_CUED; }
}

/* ---- master handoff (stock behaviour) ----
   One deck is master. When it stops, the next playing deck in deck order (1, 2, 3, 4) becomes master,
   and every synced deck follows the new one without another SYNC press. Native DECK 1 and DECK 2 are one
   candidate: the firmware's own master, which moves between them itself. A software deck takes over from a
   stopped native master only after XZ_XP_MASTER_HANDOFF_MS, so the firmware's own handoff wins the race.
   Channel-fader-down handoff needs the fader positions, which this runtime does not read yet. */
static int state_playing(int s){return s==XZ_XP_PLAYING||s==XZ_XP_SAMPLING||s==XZ_XP_SCRATCHING;}
/* The native clock cache is only published while a software deck has SYNC on (xz_xp_needs_native_sync);
   without it the native master's state is unknown and reads as not playing and not absent. */
static int native_master_playing(struct xz_xp_players *p,uint32_t now,int *absent,struct xz_sync_native_snapshot *stopped){
 struct xz_sync_native_snapshot n={0};*absent=0;
 if(!p->native_sync_clock||(!atomic_load(&p->sync_requests)&&!p->master_observer))return 0;
 int copied=p->native_sync_clock(&n);
 int fresh=(uint32_t)(now-n.captured_ms)<=150u;
 if(!stopped&&fresh&&n.playing_native_mask)return 1;
 if(!copied)return 0;
 if(n.reason==XZ_SYNC_NATIVE_EXTERNAL_MASTER)return 0;
 if(n.reason==XZ_SYNC_NATIVE_MASTER_UNAVAILABLE){*absent=1;return 0;}
 if(!n.available||!fresh)return 0;
 if(stopped)*stopped=n;
 if(!n.playing){*absent=1;if(stopped)*stopped=n;return 0;}
 return 1;
}
/* p.64: with no master yet, the deck that first plays an analysed track becomes master. Stock cannot
   see DECK 3/4 until one claims, so a DECK 3/4 claims it here: only while the engine names no master
   and nobody has chosen one since start (operator epoch 1). A native deck playing an analysed track
   would already be master; of two DECK 3/4 starts the first claim wins (the second sees it pending). */
static int first_play_master(const struct deck *d){
 if(d->master_actual.deck!=XZ_MASTER_NONE||d->master_actual.operator_epoch!=1)return 0;
 if((d->state!=XZ_XP_PLAYING&&d->state!=XZ_XP_SAMPLING)||(d->ramp.active&&d->ramp.stopping))return 0;
 return d->analysis&&d->analysis->grid_count>=2;
}
static void master_handoff(struct xz_xp_players *p,struct deck *d,uint32_t now){
 uint32_t authority_choice;int selected=sync_selection(p,d,&authority_choice),own=0;
 if(p->master_observer){
  uint32_t intent_epoch=atomic_load(&p->sync_choice_epoch);
  if(d->handoff_intent_epoch!=intent_epoch){
   d->handoff_intent_epoch=intent_epoch;d->master_playing_seen=0;d->native_observed_known=0;d->native_idle_pending=0;
  }
  pthread_mutex_lock(&p->publish_lock);struct xz_master_intent intent=master_intent_locked(p);
  int pending_intent=p->acknowledged_intent!=intent.epoch;pthread_mutex_unlock(&p->publish_lock);
  /* The engine confirmed this deck for the current intent. The bridge withdraws
     a stopping source before this worker sees it stop, so the observation alone
     would lose the handoff. Operator events replace the intent instead. */
  own=!pending_intent&&intent.deck==d->index+2;
  if(own)authority_choice=intent.epoch;
  else if(intent.deck==XZ_MASTER_NONE&&!intent.explicit_choice&&first_play_master(d)){
   if(select_sync_master(p,d->index))xz_xp_notice(p,d->index?"MASTER: DECK 4":"MASTER: DECK 3");
   return;
  }else if(selected< -1||(pending_intent&&intent.explicit_choice&&intent.deck!=d->master_actual.deck))return;
 }
 int other=1-d->index,other_playing=state_playing(atomic_load(&p->deck[other].published_state));
 /* The stock-parity rules below (M2, M4, M5) apply with the observer; without it (legacy embedders, review
    fixtures) the handoffs stay as before. */
 int parity=p->master_observer!=NULL;
 int other_synced=parity&&other_playing&&(atomic_load(&p->sync_requests)&(1u<<other));
 int absent;
 if(selected==d->index||own){
  d->native_idle_pending=0;d->native_load_handoff=0;
  uint32_t choice=authority_choice;
  if(d->master_playing_choice!=choice){d->master_playing_choice=choice;d->master_playing_seen=0;d->master_hold_pending=0;}
  /* M4: held on its platter top (VINYL) for the hold time, the master passes on as at a stop; the
     platter's own playback resumes on release. M5: a new track loaded on the master passes master to
     the other playing deck; the loading deck keeps SYNC. */
  int held=parity&&d->state==XZ_XP_SCRATCHING&&d->scratch.contact&&streaming(d->scratch.resume);
  if(!held)d->master_hold_pending=0;
  else if(!d->master_hold_pending){d->master_hold_pending=1;d->master_hold_since=now;}
  int hold_due=held&&(uint32_t)(now-d->master_hold_since)>=XZ_XP_MASTER_HANDOFF_MS;
  int load_due=parity&&d->master_load_handoff;d->master_load_handoff=0;
  /* A pause in VINYL mode brakes first; the master leaves at the press, as in CDJ mode. */
  if(state_playing(d->state)&&!hold_due&&!load_due){d->master_playing_seen=1;if(!(d->ramp.active&&d->ramp.stopping))return;}
  if(loaded(d->state)&&!d->master_playing_seen&&!load_due)return;
  struct xz_sync_native_snapshot candidate={0};
  int native=native_master_playing(p,now,&absent,NULL),native_deck=-1;
  if(p->master_observer&&p->native_sync_clock){
   (void)p->native_sync_clock(&candidate);
   if((uint32_t)(now-candidate.captured_ms)<=150u){
    if(candidate.playing_native_mask&1u)native_deck=0;
    else if(candidate.playing_native_mask&2u)native_deck=1;
    else if(candidate.available&&candidate.playing&&(unsigned)candidate.native_deck<2)native_deck=candidate.native_deck;
   }
   native=native_deck>=0;
  }
  /* M4: a playing deck with SYNC on comes first. Then after DECK 3 comes DECK 4, then the native decks;
     after DECK 4 come the native decks, then DECK 3. */
  int next=other_synced?other:d->index==0?(other_playing?other:native?-1:d->index):(native?-1:other_playing?other:d->index);
  if(next!=d->index&&(next<0&&p->master_observer?request_master(p,native_deck,0,0,observe_operator(p)):select_sync_master(p,next)))xz_xp_notice(p,next<0?"MASTER: NATIVE DECK":next?"MASTER: DECK 4":"MASTER: DECK 3");
  return;
 }
 /* Without the observer, as before: only a playing deck reads the native clock here. */
 if(selected>=0||(!p->master_observer&&(!state_playing(d->state)||d->state==XZ_XP_SCRATCHING))){d->native_idle_pending=0;return;}
 struct xz_sync_native_snapshot stopped={0};
 int native_playing=native_master_playing(p,now,&absent,&stopped);
 /* An operator event is a new choice. The observation revision also moves when
    the stock consumer pauses, which must not forget that the master played. */
 uint32_t choice=p->master_observer?d->master_actual.operator_epoch:authority_choice;
 if(!stopped.available||(p->master_observer&&stopped.native_deck!=d->master_actual.deck)){
  d->native_idle_pending=0;return;
 }
 if(!d->native_observed_known||d->native_observed_choice!=choice||
    d->native_observed_deck!=stopped.native_deck||d->native_observed_identity!=stopped.track_identity||
    d->native_observed_revision!=stopped.source_revision){
  /* M5: the native master took a new track after it played: the other playing deck becomes master.
     With the observer only; without it (legacy embedders, review fixtures) behaviour is unchanged. */
  d->native_load_handoff=p->master_observer&&d->native_observed_known&&d->native_playing_seen&&
   d->native_observed_choice==choice&&d->native_observed_deck==stopped.native_deck&&
   d->native_observed_identity!=stopped.track_identity;
  d->native_observed_known=1;d->native_observed_choice=choice;d->native_observed_deck=stopped.native_deck;
  d->native_observed_identity=stopped.track_identity;d->native_observed_revision=stopped.source_revision;
  d->native_playing_seen=0;d->native_idle_pending=0;
 }
 /* Stock moves master between its own decks 1/2 (M2, M5): with the other native deck playing, it decides. */
 int other_native=!!(stopped.playing_native_mask&(1u<<(1-stopped.native_deck)));
 int me_synced=parity&&d->sync.requested,first=!(other_playing&&atomic_load(&p->deck[other].published_state)!=XZ_XP_SCRATCHING&&
  (d->index==1?other_synced||!me_synced:other_synced&&!me_synced)); /* DECK 3 first, a synced deck before either */
 /* A deck braking to a stop (its own VINYL pause) never takes master. */
 int braking=d->ramp.active&&d->ramp.stopping;
 if(d->native_load_handoff){
  d->native_load_handoff=0;
  if(state_playing(d->state)&&d->state!=XZ_XP_SCRATCHING&&!braking&&!other_native&&first){
   d->native_idle_pending=0;
   if(select_sync_master(p,d->index))xz_xp_notice(p,d->index?"MASTER: DECK 4":"MASTER: DECK 3");
   return;
  }
 }
 if(native_playing){d->native_playing_seen=1;d->native_idle_pending=0;return;}
 /* A paused deck still records that the native master played; only a playing deck takes over. */
 if(!state_playing(d->state)||d->state==XZ_XP_SCRATCHING||(parity&&braking)){d->native_idle_pending=0;return;}
 if(!absent||!d->native_playing_seen){d->native_idle_pending=0;return;}
 if(!d->native_idle_pending||d->native_idle_deck!=stopped.native_deck||
    d->native_idle_identity!=stopped.track_identity||d->native_idle_revision!=stopped.source_revision||
    (int32_t)(now-d->native_idle_since)<0){
  d->native_idle_pending=1;d->native_idle_since=now;
  d->native_idle_deck=stopped.native_deck;d->native_idle_identity=stopped.track_identity;
  d->native_idle_revision=stopped.source_revision;return;
 }
 /* M2: a paused native master hands over at once. The hold time applies to a hold on its platter top
    (M4, reads manual) and, so stock's own 1/2 handoff wins, while the other native deck plays. Without
    the observer (legacy embedders, review fixtures) the hold time applies to every stop, as before. */
 if((stopped.manual||other_native||!p->master_observer)&&(uint32_t)(now-d->native_idle_since)<XZ_XP_MASTER_HANDOFF_MS)return;
 if(!first)return;
 d->native_idle_pending=0;
 if(select_sync_master(p,d->index))xz_xp_notice(p,d->index?"MASTER: DECK 4":"MASTER: DECK 3");
}

static int key_target_current(struct xz_xp_players *p,const struct xz_key_command *c){
 struct xz_master_observation m;copy_master(p,&m);
 if(!c->target_valid||!authority_same(&m,&c->master))return 0;
 struct xz_key_owner owner={0};
 if(c->target_deck<2){
  if(!p->key_owner_reader||!p->key_owner_reader(c->target_deck,&owner))return 0;
 }else if(c->target_deck<4){
  pthread_mutex_lock(&p->publish_lock);
  const struct xz_extra_deck *v=&p->view[c->target_deck-2];
  if(v->loaded&&(v->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_KEY_STATE)))owner=v->key_state.owner;
  pthread_mutex_unlock(&p->publish_lock);
 }
 return xz_key_owner_equal(c->target_deck,c->target_owner,owner);
}
static void key_command(struct xz_xp_players *p,struct deck *d,const struct xz_key_command *c){
 struct xz_key_owner own={.route_epoch=d->epoch,.load_revision=d->load_revision,.media_generation=d->media_generation};
 if(!loaded(d->state)||!xz_key_owner_equal(d->index+2,own,c->source_owner)){
  xz_xp_notice(p,"TRACK CHANGED / RETRY KEY CONTROL");return;
 }
 if(d->emergency.active){xz_xp_notice(p,xz_key_refusal_text(XZ_KEY_EMERGENCY));return;}
 int cents=d->key.desired,mt=d->master_tempo,engaged=0,mt_before=d->key.mt_before;
 if(c->kind==XZ_KEY_RESET)cents=0;
 else if(c->kind==XZ_KEY_STEP&&(c->step==-1||c->step==1))cents+=100*c->step;
 else if(c->kind==XZ_KEY_SYNC_TOGGLE){
  if(d->key.engaged){cents=0;mt=d->key.mt_before;}
  else{
   if(!key_target_current(p,c)){xz_xp_notice(p,"MASTER CHANGED / RETRY KEY SYNC");return;}
   struct xz_key_snapshot s={.loaded=1,.tempo_ratio=1,.master_tempo=1};
   if(!xz_music_key_parse(d->track.key,&s.original)||!xz_key_sync_cents(&s,&c->target,&cents)){
    xz_xp_notice(p,xz_key_refusal_text(XZ_KEY_NO_SOURCE));return;
   }
   mt_before=mt;mt=1;engaged=1;
  }
 }else return;
 if(cents < -1200||cents>1200){xz_xp_notice(p,xz_key_refusal_text(XZ_KEY_RANGE));return;}
 if(cents&&!key_admit(p,d)){
  xz_xp_notice(p,"KEY SHIFT REFUSED: AUDIO LOAD TOO HIGH");return;
 }
 if(mt!=d->master_tempo)xz_stretch_reset(&d->stretch);
 d->master_tempo=mt;d->key.desired=cents;d->key.engaged=engaged;d->key.mt_before=mt_before;
 d->key.target=engaged?c->target_deck:-1;d->key.target_owner=c->target_owner;d->key.revision++;
 d->emergency.count=0;
 if(!cents&&!streaming(d->state))key_history_reset(d);
 xz_xp_notice(p,cents?"KEY REQUEST QUEUED / PLAY TO VERIFY":"KEY RESET QUEUED");
}
static void unload_button(struct xz_xp_players *p,struct deck *d,const struct xz_extra_deck_event *e,uint32_t now);
static void command(struct xz_xp_players *p, struct deck *d, const struct xz_extra_deck_event *e, uint32_t now, uint32_t arrived,uint32_t master_choice,uint32_t operator_epoch) {
 if(e->kind==XZ_EXTRA_IN_UNLOAD){unload_button(p,d,e,now);return;} /* also in an Emergency Loop that is paused */
 if(e->kind==XZ_EXTRA_IN_PLAY&&e->pressed&&!e->held&&d->gate.held&&!d->gate.latched){
  d->gate.latched=1;return; /* Native Gate Cue consumes PLAY to latch the recall. */
 }
 if(e->kind==XZ_EXTRA_IN_KEY){if(e->pressed&&!e->held)key_command(p,d,&e->key);return;}
 if(e->kind==XZ_EXTRA_IN_SYNC&&e->shift){
  if(e->pressed&&!e->held)xz_xp_notice(p,"SET UP KEYS / KEY TARGET NOT CAPTURED");
  return;
 }
 if(e->kind==XZ_EXTRA_IN_MEMORY||e->kind==XZ_EXTRA_IN_MEMORY_DELETE){
  if(!e->pressed||e->held||!loaded(d->state)||d->emergency.active)return;
  uint64_t at=d->loop.active?d->loop.in:d->cue,end=d->loop.active?d->loop.out:0;
  int index=0;while(index<d->memory_count&&d->memory[index].at<at)index++;
  int exists=index<d->memory_count&&d->memory[index].at==at;
  uint32_t rgb=exists?d->memory[index].rgb:0;
  int32_t saved_ms=exists?d->memory[index].saved_ms:to_ms(d,at);
  int32_t saved_end_ms=end>at?(exists&&d->memory[index].loop&&d->memory[index].end==end?d->memory[index].saved_end_ms:to_ms(d,end)):0;
  if(e->kind==XZ_EXTRA_IN_MEMORY&&end>at){
   if(saved_end_ms<to_ms(d,d->r->frames)&&to_frames(d,saved_end_ms)<end)saved_end_ms++;
   if(saved_end_ms<=saved_ms){xz_xp_notice(p,"LOOP KEPT FOR THIS SESSION");return;}
  }
  if(e->kind==XZ_EXTRA_IN_MEMORY_DELETE){
   if(!exists){xz_xp_notice(p,"NO MEMORY POINT AT CUE");return;}
   memmove(d->memory+index,d->memory+index+1,(size_t)(d->memory_count-index-1)*sizeof *d->memory);d->memory_count--;
   if(d->active_loop.in==at)d->active_loop.armed=0;
   xz_xp_notice(p,"MEMORY POINT DELETED");
  }else{
   if(!exists){
    if(d->memory_count==XZ_SHELL_MEMORY_CUES){xz_xp_notice(p,"MEMORY POINTS FULL");return;}
    memmove(d->memory+index+1,d->memory+index,(size_t)(d->memory_count-index)*sizeof *d->memory);d->memory_count++;
   }
   char comment[XZ_EXTRA_CUE_COMMENT]={0};
   if(exists)memcpy(comment,d->memory[index].comment,sizeof comment);
   d->memory[index]=(struct memory_point){.at=at,.end=end,.loop=end>at,.rgb=rgb,.saved_ms=saved_ms,.saved_end_ms=saved_end_ms};
   memcpy(d->memory[index].comment,comment,sizeof comment);
   xz_xp_notice(p,"MEMORY POINT SET");
  }
  struct xz_cue_edit edit={.kind=e->kind==XZ_EXTRA_IN_MEMORY?XZ_CUE_EDIT_MEMORY:XZ_CUE_EDIT_DELETE,
   .point={1,saved_ms,rgb,saved_end_ms}};cue_save(p,d,&edit);return;
 }
 if(d->emergency.active&&e->kind!=XZ_EXTRA_IN_LOAD&&e->kind!=XZ_EXTRA_IN_INSTANT_DOUBLES){
  if(e->pressed&&(e->kind==XZ_EXTRA_IN_PLAY||e->kind==XZ_EXTRA_IN_CUE)){
   if(streaming(d->state))pause_at_heard(d,now);else if(e->kind==XZ_EXTRA_IN_PLAY)start(d,now);
  }
  return;
 }
 if(e->kind==XZ_EXTRA_IN_BEAT_LOOP||e->kind==XZ_EXTRA_IN_BEAT_JUMP){
  /* Private bench: the BEAT LOOP / BEAT JUMP pad actions themselves, independent of the pad mode. */
  if(!e->pressed||e->held||!loaded(d->state))return;
  if(e->kind==XZ_EXTRA_IN_BEAT_LOOP){if(e->hot_cue>=0&&e->hot_cue<XZ_EXTRA_HOT_CUES)pad_loop(p,d,e->hot_cue,1,0,now);}
  else if(e->beats&&e->beats>=-256&&e->beats<=256)pad_jump_beats(p,d,e->beats,now);
  return;
 }
 if(e->kind==XZ_EXTRA_IN_LOOP_4_8){
  if(!e->pressed){d->auto_button.down=0;return;}
  if(!loaded(d->state))return;
  if(e->held){
   if(!d->auto_button.down||!d->auto_button.extend||(uint32_t)(arrived-d->auto_button.at)<1000u)return;
   d->auto_button.extend=0;
  }else{
   if(d->auto_button.down)return;
   d->auto_button.down=1;d->auto_button.at=arrived;d->auto_button.extend=!d->loop.active;
   if(d->loop.active){
    /* p.49: 4/8BEAT cuts the loop (SHIFT doubles it), playing or paused inside it. It is not a CALL button: before,
       a paused deck went through CUE/LOOP CALL's rule and called a memory point (jump, loop dropped, cue moved). */
    loop_resize(p,d,!e->shift,heard_now(d,now),now);return;
   }
   d->auto_button.in=quantize_floor(d,heard_now(d,now));
  }
  uint64_t at=heard_now(d,now),in=d->auto_button.in;
  uint64_t length=(uint64_t)llround((e->held?8.:4.)*beat_frames(d,in));
  if(d->slip&&length>8u*(uint64_t)d->r->rate){xz_xp_notice(p,"LOOP OVER 8 SECONDS");return;}
  uint64_t end=length>d->r->frames-in?d->r->frames:in+length;
  if(end<=in)return;
  d->loop.in=in;d->loop.out=end;d->loop.has_in=d->loop.valid=d->loop.active=1;d->loop.edit=0;
  if(d->slip&&!d->slip_bg.active)slip_begin(d,at,now);
  if(d->state==XZ_XP_SCRATCHING)scratch_release(p,d,now,0);
  jump(d,loop_frame(d,at),now);start(d,now);return;
 }
 if(e->pressed&&(e->kind==XZ_EXTRA_IN_LOAD||e->kind==XZ_EXTRA_IN_CUE||e->kind==XZ_EXTRA_IN_SEEK||e->kind==XZ_EXTRA_IN_HOT_CUE))d->auto_button.down=0;
 /* A loop hot cue still waiting for its beat gives way to any later transport press. */
 if(e->pressed&&!e->held&&(e->kind==XZ_EXTRA_IN_LOAD||e->kind==XZ_EXTRA_IN_CUE||e->kind==XZ_EXTRA_IN_SEEK||
    e->kind==XZ_EXTRA_IN_PLAY||e->kind==XZ_EXTRA_IN_LOOP_IN||e->kind==XZ_EXTRA_IN_LOOP_OUT||e->kind==XZ_EXTRA_IN_RELOOP||
    e->kind==XZ_EXTRA_IN_TRACK_NEXT||e->kind==XZ_EXTRA_IN_TRACK_PREV||e->kind==XZ_EXTRA_IN_REVERSE))d->hot_rsv.active=0;
 if(e->kind==XZ_EXTRA_IN_INSTANT_DOUBLES){
  if(!e->pressed)return;
  if(deck_load_locked(p,d)){xz_xp_notice(p,load_lock_notice(d->index));return;}
  int peer=1-d->index;struct xz_extra_deck_event source;uint32_t source_revision=0;
  if(doubles_from_native(p)){
   if(!doubles_native_load(p,d,&source)){xz_xp_notice(p,"DOUBLES: MASTER TRACK NOT READY");return;}
   peer=DOUBLES_NATIVE;
  }else{
   int source_loaded;
   pthread_mutex_lock(&p->publish_lock);
   source=p->duplicate_source[peer];source_loaded=p->view[peer].loaded;source_revision=p->view[peer].timeline.load_revision;
   pthread_mutex_unlock(&p->publish_lock);
   if(!source.load.track_id||!source_loaded){xz_xp_notice(p,"LOAD OTHER SOFTWARE DECK FIRST");return;}
  }
  source.deck=d->index;
  if(p->loader_running){submit_async_load(p,d,&source,source.load.media_generation!=0,0,1,peer,source_revision,0);return;}
  if(!load(p,d,&source,now,source.load.media_generation!=0))return;
  doubles_join(p,d,&source,peer,source_revision,now);
  return;
 }
 if(e->kind==XZ_EXTRA_IN_HOT_CUE&&d->pad_mode==XZ_EXTRA_PAD_CALL){
  if(e->pressed&&!e->held&&e->hot_cue>=0&&e->hot_cue<XZ_EXTRA_HOT_CUES&&d->saved_hot[e->hot_cue].set){
   d->hot[e->hot_cue]=d->saved_hot[e->hot_cue];d->called_hot|=1u<<e->hot_cue;
  }
  return;
 }
 /* A later transport/source gesture follows release in FIFO order and supersedes its tail.
    Settings and inert button-up traffic do not discard accepted motion or renew the deadline. */
 /* A release belongs to its accepted press, before current-mode or scratch cancellation gates.
    Repeat notifications and duplicate downs cannot acquire a new action or toggle REV. */
 if(e->kind==XZ_EXTRA_IN_HOT_CUE||e->kind==XZ_EXTRA_IN_REVERSE){
  unsigned bit=release_bit(e);if(!bit)return;
  if(e->pressed){
   if(e->held||(d->control_down&bit))return;
   d->control_down|=bit;
   /* Ordinary HOT CUE also has one-shot callers. Only a momentary action needs an up edge. */
   if(e->kind==XZ_EXTRA_IN_HOT_CUE&&d->pad_mode==XZ_EXTRA_PAD_HOT_CUE&&
      (!d->slip||e->shift||!d->hot[e->hot_cue].set||d->state!=XZ_XP_PLAYING)&&
       !(d->command_settings.gate&&!e->shift&&d->hot[e->hot_cue].set))d->control_down&=~bit;
  }else{
   d->control_down&=~bit;
   if(e->kind==XZ_EXTRA_IN_HOT_CUE&&(d->gate.held&(1u<<e->hot_cue))){
    d->gate.held&=~(1u<<e->hot_cue);
    const struct hot *latest=&d->hot[d->gate.latest];
    if(!d->gate.held&&!d->gate.latched&&latest->set&&latest->at==d->gate.at){
     pause_at_heard(d,now);loop_left(p,d);d->ramp.active=0;
     d->slip_bg.active=0;d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;
     jump(d,d->gate.at,now);d->state=XZ_XP_CUED;
    }
   }
   if(e->kind==XZ_EXTRA_IN_REVERSE)reverse_button(d,0,now);
   else if(d->slip_pad==e->hot_cue){
    if(d->pad_hold==PAD_HOLD_LOOP)loop_off(d,now);
    else if(d->pad_hold==PAD_HOLD_CUE)slip_return(d,now);
    d->pad_hold=PAD_HOLD_NONE;d->slip_pad=-1;
   }
   return;
  }
 }
 if(e->kind==XZ_EXTRA_IN_SEARCH){
  unsigned bit=release_bit(e);if(!bit)return;
  if(e->pressed){if(e->held||(d->control_down&bit))return;d->control_down|=bit;}
  else{
   d->control_down&=~bit;
   /* Super Fast Search ends when SEARCH is released (p.41), whichever way the jog last turned. */
   if(d->fast_search.active){
    if(d->control_down&SEARCH_BITS)return;
    d->fast_search.active=0;d->fast_search.ticks=0;
    if(d->search){d->search=0;jump(d,heard_now(d,now),now);}
    return;
   }
   if(d->search==(e->hot_cue?-1:1)){d->search=0;jump(d,heard_now(d,now),now);}
   return;
  }
 }
 if(e->kind==XZ_EXTRA_IN_HOT_CUE&&d->pad_mode==XZ_EXTRA_PAD_NONE)return;
 if(e->kind==XZ_EXTRA_IN_LOAD&&deck_load_locked(p,d)){
  xz_xp_notice(p,load_lock_notice(d->index));return;
 }
 int superseded_release=d->scratch.releasing||
  (d->state==XZ_XP_SCRATCHING&&!d->scratch.contact);
 /* p.63 (NEEDLE LOCK: "while the jog wheel is being pressed with the mode set to [VINYL]") and p.43: a needle search
    under a held platter moves the position and the deck stays held; it plays from there when the hand lets go. */
 int later_transport=e->kind==XZ_EXTRA_IN_LOAD||(e->kind==XZ_EXTRA_IN_SEEK&&!d->scratch.contact)||
    (e->kind==XZ_EXTRA_IN_CUE&&(e->pressed||d->scratch.resume==XZ_XP_SAMPLING))||
    (e->pressed&&(e->kind==XZ_EXTRA_IN_HOT_CUE||e->kind==XZ_EXTRA_IN_VINYL||
     e->kind==XZ_EXTRA_IN_MASTER_TEMPO||e->kind==XZ_EXTRA_IN_TRACK_NEXT||e->kind==XZ_EXTRA_IN_TRACK_PREV||
     e->kind==XZ_EXTRA_IN_LOOP_IN||e->kind==XZ_EXTRA_IN_LOOP_OUT||
     e->kind==XZ_EXTRA_IN_RELOOP||e->kind==XZ_EXTRA_IN_LOOP_HALF||e->kind==XZ_EXTRA_IN_LOOP_DOUBLE));
 int unheld_play=e->kind==XZ_EXTRA_IN_PLAY&&e->pressed&&!d->scratch.contact;
 if((d->scratch.releasing&&(
    e->kind==XZ_EXTRA_IN_LOAD||e->kind==XZ_EXTRA_IN_SEEK||
    (e->kind==XZ_EXTRA_IN_JOG_TURN&&e->jog.delta)||
    (e->kind==XZ_EXTRA_IN_CUE&&(e->pressed||d->scratch.resume==XZ_XP_SAMPLING))||
    (e->pressed&&(e->kind==XZ_EXTRA_IN_PLAY||e->kind==XZ_EXTRA_IN_JOG_TOUCH||
     e->kind==XZ_EXTRA_IN_HOT_CUE||e->kind==XZ_EXTRA_IN_VINYL||
     e->kind==XZ_EXTRA_IN_MASTER_TEMPO||e->kind==XZ_EXTRA_IN_TRACK_NEXT||e->kind==XZ_EXTRA_IN_TRACK_PREV||
     e->kind==XZ_EXTRA_IN_LOOP_IN||e->kind==XZ_EXTRA_IN_LOOP_OUT||
      e->kind==XZ_EXTRA_IN_RELOOP||e->kind==XZ_EXTRA_IN_LOOP_HALF||e->kind==XZ_EXTRA_IN_LOOP_DOUBLE))))||
    (d->state==XZ_XP_SCRATCHING&&(later_transport||unheld_play)))
  scratch_release(p,d,now,0);
 if (e->kind == XZ_EXTRA_IN_LOAD) {
  int playing = d->state == XZ_XP_PLAYING || d->state == XZ_XP_SAMPLING;
  if (p->loader_running) { submit_async_load(p, d, e, 0, 0, 0, 0, 0, playing); return; }
  if (load(p, d, e, now, 0) && playing && !d->auto_cue) start(d, now);
  return;
 }
 if(e->kind==XZ_EXTRA_IN_MASTER){
  if(e->pressed&&loaded(d->state)){
   if(p->master_observer){
    /* M1: as on stock, the MASTER lamps show the change when it commits; no pending notice. */
    (void)request_master(p,d->index+2,1,master_choice,operator_epoch);
    return;
   }
   d->master_playing_seen=state_playing(d->state);
   (void)select_sync_master(p,d->index);d->master_playing_choice=atomic_load(&p->sync_choice_epoch);
   d->sync_trim=0;
   d->sync_initial=d->sync_hold=d->sync_have_master=0;d->sync.locked=0;
   d->sync.master_deck=d->index+XZ_EXTRA_FIRST_DECK;
   d->sync.master_scope=XZ_EXTRA_MASTER_SCOPE_SOFTWARE;
   d->sync.reason=d->sync.requested?XZ_EXTRA_SYNC_MASTER_CLOCK:XZ_EXTRA_SYNC_OFF;
   xz_xp_notice(p,"SOFTWARE CLOCK MASTER");
  }
  return;
 }
 if(e->kind==XZ_EXTRA_IN_TRACK_NEXT||e->kind==XZ_EXTRA_IN_TRACK_PREV){
  /* Super Fast Track Search (p.41): while TRACK SEARCH is held the jog steps through the tracks. Its release
     loads the track the jog reached at once, without waiting for the jog to rest. */
  if(!e->pressed){
   d->track_search.held=0;d->track_search.ticks=0;
   if(d->track_search.pending){d->track_search.at=now-XZ_XP_TRACK_SEARCH_SETTLE_MS;track_search_step(p,d,now);}
   return;
  }
  if(!e->held){d->track_search.held=1;d->track_search.ticks=0;d->track_search.pending=0;}
 }
 if(e->kind==XZ_EXTRA_IN_TRACK_NEXT){
  const char *refused=order_refusal(p,d);
  if(refused){xz_xp_notice(p,refused);return;}
  uint32_t row=d->order_index+1;
  while(row<d->order->count&&!d->order->id[row])row++;
  if(row>=d->order->count){xz_xp_notice(p,"END OF TRACK LIST");return;}
  load_order_row(p,d,row,now);
  return;
 }
 if(e->kind==XZ_EXTRA_IN_TRACK_PREV){
  if(!e->pressed||!loaded(d->state))return;
  int twice=d->track_prev_known&&(uint32_t)(arrived-d->track_prev_at)<XZ_XP_TRACK_PREV_MS;
  d->track_prev_at=arrived;d->track_prev_known=1;
  int playing=d->state==XZ_XP_PLAYING||d->state==XZ_XP_SAMPLING||(d->state==XZ_XP_SCRATCHING&&streaming(d->scratch.resume));
  if(twice&&d->order&&d->order_epoch&&d->order_epoch==p->env.sink.link(p->env.sink.ctx)&&
     d->retired_count<XZ_XP_RETIRE_SLOTS&&d->order_index>0){
   /* p.40: pressed twice quickly, the beginning of the previous track. */
   uint32_t row=d->order_index;
   while(row>0&&!d->order->id[row-1])row--;
   if(row>0){
    struct xz_extra_deck_event prev={.kind=XZ_EXTRA_IN_LOAD,.deck=d->index};
    prev.load.source=d->order->source;prev.load.media_generation=d->order->media_generation;
    prev.load.route_epoch=d->order_epoch;prev.load.track_id=d->order->id[row-1];prev.load.order=d->order;prev.load.order_index=row-1;
    d->track_prev_known=0;
    if(p->loader_running){submit_async_load(p,d,&prev,1,0,0,0,0,playing);return;}
    if(load(p,d,&prev,now,1)&&playing&&!d->auto_cue)start(d,now);
    return;
   }
  }
  /* p.40: the beginning of the current track, the point it cued to at load. */
  if(d->slip_reverse)d->reverse=0;
  d->slip_reverse=0;d->slip_bg.active=0;d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;d->search=0;
  if(d->state==XZ_XP_SCRATCHING)scratch_release(p,d,now,0);
  d->loop.active=0;d->loop.edit=0;d->active_pad=d->loop_pad=-1;
  d->cue=d->auto_cue_at;jump(d,d->cue,now);
  if(!streaming(d->state))d->state=XZ_XP_CUED;
  return;
 }
 if (e->kind == XZ_EXTRA_IN_TEMPO) {
  int32_t at = e->tempo_position;
  if (at > XZ_EXTRA_TEMPO_SPAN) at = XZ_EXTRA_TEMPO_SPAN;
  if (at < -XZ_EXTRA_TEMPO_SPAN) at = -XZ_EXTRA_TEMPO_SPAN;
  d->slider_position = at;
  d->slider_fader_known = e->tempo_fader_known && isfinite(e->tempo_fader);
  d->slider_fader = d->slider_fader_known ? (e->tempo_fader > 1.f ? 1.f : e->tempo_fader < -1.f ? -1.f : e->tempo_fader) : 0.f;
  if (e->held) return;   /* a report of the hand only (deck_select slider_report) */
  /* A synced deck takes its tempo from the master (stock): the fader is ignored until SYNC is off. */
  if(d->sync.requested&&!current_master(p,d))return;
  d->tempo_position = at;
  d->tempo_fader_known = e->tempo_fader_known && isfinite(e->tempo_fader);
  d->tempo_fader = d->tempo_fader_known ? (e->tempo_fader > 1.f ? 1.f : e->tempo_fader < -1.f ? -1.f : e->tempo_fader) : 0.f;
  set_tempo(d);
  return;
 }
 if (e->kind == XZ_EXTRA_IN_TEMPO_RANGE) {
  if(d->sync.requested&&!current_master(p,d))return;
  if (e->pressed) {
   d->tempo_range = d->tempo_range == 6 ? 10 : d->tempo_range == 10 ? 16 : d->tempo_range == 16 ? 100 : 6;
   if(d->sync_rate_active){
    /* RANGE remaps pickup while the exact matched rate remains held. */
    d->tempo_position=(int32_t)((int64_t)d->tempo_x100*XZ_EXTRA_TEMPO_SPAN/(d->tempo_range*100));d->tempo_fader_known=0;
    d->tempo_revision++;
   }else set_tempo(d);
  }
  return;
 }
 if (e->kind == XZ_EXTRA_IN_TEMPO_RESET) {
  if (!e->pressed) return;
  /* Stock PlayEngine::setTempoReset (firmware 1.26, 0x499dc): turning TEMPO RESET on for a deck that follows SYNC
     (not the master) first turns its SYNC off (SyncMgr::setSyncEnable(deck, 0)), then resets: the track plays at its
     own speed (p.35). Turning it off under SYNC only clears the setting; SYNC keeps the tempo. Before, the press was
     ignored on a synced deck. */
  if (d->sync.requested && !current_master(p,d)) {
   if (d->tempo_reset) { d->tempo_reset = 0; xz_xp_notice(p,"TEMPO RESET OFF"); return; }
   sync_request(p,d,0,now);
  }
  /* A tempo held from SYNC (or from a copied deck) is no place of the slider and may lie far beyond its range. TEMPO RESET ends
     it, and what counts from then on is where the slider stands (stock Tempo::setReset, 0x74ffc, and setRange, 0x74d44).
     Before, +16 % held at +-6 became +265 % when RANGE was pressed after TEMPO RESET on and off. */
  if (d->sync_rate_active) { d->tempo_position = d->slider_position; d->tempo_fader = d->slider_fader; d->tempo_fader_known = d->slider_fader_known; }
  d->tempo_reset = !d->tempo_reset; set_tempo(d);
  xz_xp_notice(p,d->tempo_reset?"TEMPO RESET ON":"TEMPO RESET OFF");
  return;
 }
 if (e->kind == XZ_EXTRA_IN_VINYL) {
  if (e->pressed) {
   scratch_release(p, d, now, 0);
   d->vinyl = !d->vinyl;
   if (!d->vinyl && d->ramp.active) {
    if (d->ramp.stopping) pause_at_heard(d, now);
    else {
     jump(d, heard_now(d, now), now);
     if (d->sync.requested) sync_reacquire(d, now);
    }
   }
  }
  return;
 }
 if (e->kind == XZ_EXTRA_IN_PAD_MODE) {
  if(e->pressed&&!e->held&&!e->shift&&e->hot_cue==XZ_EXTRA_PAD_HOT_CUE){
   if(d->pad_mode==XZ_EXTRA_PAD_CALL){
    for(unsigned i=0;i<XZ_EXTRA_HOT_CUES;i++)if(!(d->called_hot&(1u<<i)))d->hot[i].set=0;
    d->pad_mode=XZ_EXTRA_PAD_HOT_CUE;
   }else if(d->pad_mode==XZ_EXTRA_PAD_HOT_CUE){d->pad_mode=XZ_EXTRA_PAD_CALL;d->called_hot=0;}
   else d->pad_mode=XZ_EXTRA_PAD_HOT_CUE;
   return;
  }
  /* SHIFT+BEAT JUMP selects page 2; SHIFT on a jump pad is inert (native forwards to stock). */
  if (e->pressed && e->hot_cue >= XZ_EXTRA_PAD_HOT_CUE && e->hot_cue <= XZ_EXTRA_PAD_BEAT_JUMP &&
      (!e->shift || e->hot_cue == XZ_EXTRA_PAD_HOT_CUE || e->hot_cue == XZ_EXTRA_PAD_BEAT_JUMP))
   d->pad_mode = e->shift && e->hot_cue==XZ_EXTRA_PAD_HOT_CUE ? XZ_EXTRA_PAD_NONE : e->hot_cue;
  return;
 }
 if (e->kind == XZ_EXTRA_IN_QUANTIZE || e->kind == XZ_EXTRA_IN_TIME_MODE || e->kind == XZ_EXTRA_IN_AUTO_CUE ||
     e->kind == XZ_EXTRA_IN_MODE_SET) {
  if (!e->pressed) return;
  int mode = e->kind == XZ_EXTRA_IN_MODE_SET ? e->hot_cue / 2 : e->kind == XZ_EXTRA_IN_QUANTIZE ? XZ_EXTRA_MODE_QUANTIZE :
             e->kind == XZ_EXTRA_IN_TIME_MODE ? XZ_EXTRA_MODE_REMAIN : XZ_EXTRA_MODE_AUTO_CUE;
  int *flag = mode == XZ_EXTRA_MODE_QUANTIZE ? &d->quantize : mode == XZ_EXTRA_MODE_REMAIN ? &d->remain :
              mode == XZ_EXTRA_MODE_AUTO_CUE ? &d->auto_cue : NULL;
  if (!flag) return;
  int on = e->kind == XZ_EXTRA_IN_MODE_SET ? e->hot_cue % 2 : !*flag;
  if (on != *flag) {
   *flag = on;
   /* Turning QUANTIZE on while synced snaps to the beat; off keeps the tempo and leaves the position. */
   if (mode == XZ_EXTRA_MODE_QUANTIZE && d->sync.requested) sync_reacquire(d, now);
  }
  if (e->kind == XZ_EXTRA_IN_QUANTIZE) xz_xp_notice(p, on ? "QUANTIZE ON" : "QUANTIZE OFF");
  if (e->kind == XZ_EXTRA_IN_AUTO_CUE) xz_xp_notice(p, on ? "AUTO CUE ON" : "AUTO CUE OFF");
  return;
 }
 if (e->kind == XZ_EXTRA_IN_SLIP) {
  if (e->pressed) {
   d->slip = !d->slip;
   if (!d->slip) {
    if(d->pad_hold==PAD_HOLD_LOOP){d->loop.active=0;d->loop.edit=0;d->active_pad=-1;}
    if(d->slip_reverse)d->reverse=0;
    slip_return(d,now);d->slip_bg.active=d->slip_reverse=0;d->slip_pad=-1;d->pad_hold=PAD_HOLD_NONE;
   }
  }
  return;
 }
 if (e->kind == XZ_EXTRA_IN_VINYL_SPEED) {
  int32_t at = e->tempo_position;
  atomic_store_explicit(&d->vinyl_level,
   at > XZ_EXTRA_TEMPO_SPAN ? XZ_EXTRA_TEMPO_SPAN : at < -XZ_EXTRA_TEMPO_SPAN ? -XZ_EXTRA_TEMPO_SPAN : at,
   memory_order_relaxed);
  atomic_store_explicit(&d->vinyl_level_physical, 1, memory_order_release);
  return;
 }
 if (e->kind == XZ_EXTRA_IN_REVERSE && !loaded(d->state)) { if (e->pressed) d->reverse = !d->reverse; return; }
 if (e->kind == XZ_EXTRA_IN_MASTER_TEMPO) {
  if(d->key.mt_owned){if(!e->pressed)d->key.mt_owned=0;return;}
  if(e->pressed&&!e->held&&!e->shift&&d->key.engaged){
   struct xz_key_command c={.kind=XZ_KEY_SYNC_TOGGLE,.source_owner={.route_epoch=d->epoch,
    .load_revision=d->load_revision,.media_generation=d->media_generation}};
   key_command(p,d,&c);if(!d->key.engaged)d->key.mt_owned=1;return;
  }
  if(d->emergency.active){if(e->pressed)xz_xp_notice(p,xz_key_refusal_text(XZ_KEY_EMERGENCY));return;}
  if(e->pressed){
   if(loaded(d->state))jump(d,heard_now(d,now),now);
   d->master_tempo=!d->master_tempo;
   /* Persistent deck/lamp state is the feedback; ordinary toggles do not replace notices. */
  }
  return;
 }
 if (!loaded(d->state)) return;
 switch (e->kind) {
 case XZ_EXTRA_IN_PLAY:
  if (!e->pressed) break;
  d->search=0;
  if(d->state==XZ_XP_SCRATCHING){
   d->scratch.resume=d->scratch.resume==XZ_XP_PLAYING?XZ_XP_CUED:XZ_XP_PLAYING;
   break;
  }
  /* VINYL mode (manual pp.45, 120; stock playengine::VinylSpeedAdjust):
     TOUCH & RELEASE decelerates on PAUSE and accelerates on PLAY; TOUCH decelerates on PAUSE only;
     RELEASE accelerates on PLAY only. Knob 0..11 (fully CCW) is 0 ms instant in every mode. */
  if (d->vinyl && d->state == XZ_XP_PLAYING && !superseded_release) {
   if (d->ramp.active && d->ramp.stopping) {
    if (d->slip_pause) {
     d->ramp.active = 0; d->ramp.scratch_brake = 0; xz_stretch_reset(&d->stretch);
     d->slip_pause = 0; slip_return(d, now);
    } else if (vinyl_mode_release(p) && deck_vinyl_ramp_ms(d) > 0) {
     ramp_from(d, 0, 0, ramp_factor(d, now), now);
    } else {
     jump(d, heard_now(d, now), now);
     if (d->sync.requested) sync_reacquire(d, now);
    }
   } else {
    if (d->slip && !d->slip_bg.active) { slip_begin(d, heard_now(d, now), now); d->slip_pause = 1; }
    if (!vinyl_mode_touch(p) || deck_vinyl_ramp_ms(d) == 0) pause_at_heard(d, now);
    else ramp_from(d, 1, 0, ramp_factor(d, now), now);
   }
   break;
  }
  if (d->state == XZ_XP_CUED && d->slip_pause && d->slip_bg.active) {
   /* p.59: PLAY cancels the slip pause from the position reached in the background. */
   d->slip_pause = 0; slip_return(d, now); start(d, now);
  } else if (d->state == XZ_XP_CUED) {
   start(d, now);
   if (d->vinyl && !superseded_release && vinyl_mode_release(p) && deck_vinyl_ramp_ms(d) > 0)
    ramp_from(d, 0, 0, 0.0, now);
  }
  else if (d->state == XZ_XP_PLAYING) pause_at_heard(d, now);
  else if (d->state == XZ_XP_SAMPLING) d->state = XZ_XP_PLAYING;
  break;
 case XZ_EXTRA_IN_CUE: cue_button(p, d, e->pressed, now); break;
 case XZ_EXTRA_IN_HOT_CUE: pad(p, d, e, now); break;
 case XZ_EXTRA_IN_REVERSE: reverse_button(d, e->pressed, now); break;
 case XZ_EXTRA_IN_SEARCH: {
  /* SEARCH (pp.40, 45, 47-48): during loop IN/OUT adjust each press moves that edge half a frame; paused,
     each press moves the position half a frame (CUE then sets it); playing, held, it scans the track. */
  int dir = e->hot_cue ? -1 : 1;
  if (!e->pressed) break;
  uint64_t half = d->r->rate / 150u;
  if (d->loop.edit && d->loop.active) {
   loop_adjust_move(d, dir > 0 ? (int64_t)half : -(int64_t)half, now);
   break;
  }
  if (d->state == XZ_XP_CUED || d->state == XZ_XP_ENDED) {
   uint64_t at = d->pos >> 32;
   uint64_t to = dir > 0 ? (at + half > d->r->frames ? d->r->frames : at + half) : (at > half ? at - half : 0);
   jump(d, to, now); d->state = to >= d->r->frames ? XZ_XP_ENDED : XZ_XP_CUED;
   break;
  }
  if (d->state == XZ_XP_PLAYING || d->state == XZ_XP_SAMPLING) { d->fast_search.active = 0; d->search = dir; jump(d, heard_now(d, now), now); }
  break;
 }
 case XZ_EXTRA_IN_JOG_TURN: jog(p,d,e->jog.delta,e->jog.speed,e->jog.speed_known,now,arrived); break;
 case XZ_EXTRA_IN_JOG_TOUCH: if(e->pressed&&d->vinyl)d->search=0;scratch_touch(p,d,e->pressed,now); break;
 case XZ_EXTRA_IN_SYNC: {
  int on=e->hot_cue==XZ_EXTRA_SYNC_SET_ON?1:e->hot_cue==XZ_EXTRA_SYNC_SET_OFF?0:!d->sync.requested;
  if (e->pressed&&on!=d->sync.requested) sync_request(p,d,on,now);
  break;
 }
 case XZ_EXTRA_IN_LOOP_IN: case XZ_EXTRA_IN_LOOP_OUT: case XZ_EXTRA_IN_RELOOP:
 case XZ_EXTRA_IN_LOOP_HALF: case XZ_EXTRA_IN_LOOP_DOUBLE: loop_button(p, d, e, now); break;
 case XZ_EXTRA_IN_SEEK: {
  if(d->sync.requested){d->sync_hold=1;d->sync.locked=0;}
  uint64_t to = to_frames(d, e->seek_ms);
  if (d->loop.active && (to < d->loop.in || to >= d->loop.out)) loop_left(p, d);
  jump(d, to, now);
  if (!streaming(d->state)) d->state = to >= d->r->frames ? XZ_XP_ENDED : XZ_XP_CUED;
  break;
 }
 default: break;
 }
}

static int take(struct xz_xp_players *p,struct deck *d, struct queued_control *q) {
 /* The gone list travels with its entry, under the same lock. */
 pthread_mutex_lock(&d->queue_lock);
 SP_ONLY(d->sp.queue_depth=d->count;if(d->count>d->sp.queue_max)d->sp.queue_max=d->count);
 int got = d->count > 0;
 if (got) {
  *q = d->queue[d->head];
  /* A producer can observe recovery after this worker sampled the old route.
     Leave that fresh command queued until the next step reconciles the route. */
  if(!q->gone && q->epoch!=d->epoch && q->epoch==p->env.sink.link(p->env.sink.ctx))got=0;
  /* Stale loads must release their references even while current loads wait for retire slots. */
  else if (q->epoch==d->epoch && q->event.kind == XZ_EXTRA_IN_LOAD &&
      d->retired_count >= XZ_XP_RETIRE_SLOTS) got = 0;
  else { d->head = (d->head + 1) % QUEUE_SLOTS; d->count--;
   if(q->gone){d->source_queued=0;d->going_count=d->gone_count;memcpy(d->going,d->gone,sizeof d->going);}
   else if(q->event.kind==XZ_EXTRA_IN_MODE_SET)d->mode_pending[q->event.hot_cue/2]--;
   SP_ONLY(d->sp.controls++;d->sp.last_arrival=q->at;d->sp.arrival_seen=1); }
 }
 pthread_mutex_unlock(&d->queue_lock);
 return got;
}

static void completed_output(struct deck *d,const xz_usb_deck_position *q){
 struct output_history *h=&d->output;h->rate_valid=h->beat_valid=h->key_valid=0;
 uint64_t end=q->source_completed_output_frames;
 if(!end||end>q->completed_frames||end<h->completed||q->applied_generation!=d->generation){h->crossing_valid=0;return;}
 for(unsigned i=0;i<h->count;i++){
  const struct output_span *s=&h->span[(h->head+i)%OUTPUT_SPANS];
  if(end>s->begin&&end<=s->end){h->key=s->key;h->key_valid=1;break;}
 }
 const struct analysis *a=d->analysis;
 for(unsigned i=0;i<h->count;i++){
  const struct output_span *s=&h->span[(h->head+i)%OUTPUT_SPANS];uint64_t source,first;
  if(s->end<=h->completed||s->begin>=end)continue;
  uint64_t begin=h->completed>s->begin?h->completed:s->begin;
  uint64_t last=end<s->end?end:s->end;
  if(begin!=h->completed||!output_source(s,begin,&first)||
     (h->completed&&first!=h->completed_source))h->crossing_valid=0;
  if(!output_source(s,last,&source)){h->crossing_valid=0;h->completed=last;continue;}
  if(!s->loop_out&&source>(d->r->frames<<32))source=d->r->frames<<32;
  h->completed=last;h->completed_source=source;
  if(a&&a->grid_count){
  double ms=(double)source/(double)ONE*1000./d->r->rate;
  unsigned lo=0,hi=a->grid_count;
  while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(a->grid[mid].ms<=ms)lo=mid+1;else hi=mid;}
  if(s->loop_out>s->loop_in&&(!lo||(double)a->grid[lo-1].ms*d->r->rate/1000.<(double)s->loop_in/ONE)){
   lo=0;hi=a->grid_count;
   while(lo<hi){unsigned mid=lo+(hi-lo)/2;if((double)a->grid[mid].ms*d->r->rate/1000.<(double)s->loop_out/ONE)lo=mid+1;else hi=mid;}
  }
  if(lo){
  h->beat_ms=a->grid[lo-1].ms;
  double beat=(double)h->beat_ms*d->r->rate/1000.,crossing;
  if(output_crossing(s,begin,last,beat,&crossing)){
   h->crossing=crossing;h->crossing_ms=h->beat_ms;h->crossing_valid=1;
  }
  if(s->loop_out>s->loop_in&&(beat<(double)s->loop_in/ONE||beat>=(double)s->loop_out/ONE))h->crossing_valid=0;
  }else h->crossing_valid=0;
  }else h->crossing_valid=0;
  if(last==end){
   if((source>>32)!=q->source_after_completed){h->key_valid=h->crossing_valid=0;return;}
   /* The published applied rate is the tempo part: a jog bend or the SYNC trim moves the beat position
      (an offset), never the tempo a native follower takes (stock S8). */
   h->rate=(double)(s->tempo_step?s->tempo_step:s->step)/(double)ONE*XZ_USB_RATE/d->r->rate;h->rate_valid=1;
   h->beat_valid=h->crossing_valid&&h->crossing_ms==h->beat_ms&&h->crossing<=(double)end;
   if(h->beat_valid)h->beat_age=(double)end-h->crossing;
   return;
  }
 }
 h->crossing_valid=0;
}

/* Source tags are a USB completion-boundary proxy, not an exact DAC-time observation. */
static void completed_timeline(struct deck *d,const xz_usb_deck_position *q,uint64_t wire_completed,uint32_t now){
 if(q->completed_frames<d->completed||q->source_completed_output_frames<d->timeline_output_frames)return;
 d->completed=q->completed_frames;
 if(!q->source_completed_output_frames||q->source_completed_output_frames==d->timeline_output_frames)return;
 completed_output(d,q);
 uint64_t frames=q->source_completed_output_frames-d->timeline_output_frames;
 int valid=q->source_completed_output_frames>d->timeline_output_frames&&
  q->source_completed_output_frames<=q->completed_frames&&q->source_after_completed<=d->r->frames&&d->r->rate;
 double distance=(double)q->source_after_completed-(double)d->heard;
 double max_rate=d->state==XZ_XP_SCRATCHING?8.1:3.1;
 /* Reverse playback inside a loop winds the opposite way; its tags hold the last position only. */
 if(valid&&d->state!=XZ_XP_SCRATCHING&&reversed(d)&&d->loop.active)valid=0;
 if(valid&&d->state!=XZ_XP_SCRATCHING&&!reversed(d)&&d->loop.active){
  double length=(double)(d->loop.out-d->loop.in);
  /* More than one possible winding cannot be recovered from an opaque end tag. */
  if(!length||(double)frames*d->r->rate/XZ_USB_RATE*max_rate>=length)valid=0;
  else if(distance<0){distance+=length;d->timeline_revision++;}
 }
 double rate=valid?distance*XZ_USB_RATE/((double)frames*d->r->rate):0;
 if(!isfinite(rate)||fabs(rate)>max_rate||(d->state!=XZ_XP_SCRATCHING&&(reversed(d)?rate>0:rate<0)))valid=0;
 d->heard_rate=valid?rate:0;d->timeline_valid=valid;
 if(q->source_after_completed<=d->r->frames){d->heard=q->source_after_completed;d->heard_at=now;d->timeline_anchor_valid=1;}
 d->timeline_output_frames=q->source_completed_output_frames;
 d->timeline_sink_frame=q->source_completed_wire_frame<=wire_completed?q->source_completed_wire_frame:0;
 d->timeline_wire_completed=wire_completed;
}
/* Lower envelope of (observation time - wire time), allowed to rise 5 ms a second for the
   USB and CPU clocks drifting apart: a USB clock slower than the CPU clock raises every sample,
   and an envelope that cannot follow skews every wire time (0.5 ms/s broke SYNC past 500 ppm).
   A new route restarts the wire count. publish_lock. */
static void wire_origin_observe(struct xz_xp_players *p,uint32_t route,uint64_t wire,uint32_t at){
 if(!wire)return;
 double sample=(double)at-(double)wire*1000./XZ_USB_RATE;
 if(!p->wire_origin_valid||route!=p->wire_origin_route||wire<p->wire_origin_seen){
  p->wire_origin_ms=sample;p->wire_origin_valid=1;p->wire_origin_route=route;
 }else{
  p->wire_origin_ms+=(double)(uint32_t)(at-p->wire_origin_at)*.005;
  if(sample<p->wire_origin_ms)p->wire_origin_ms=sample;
 }
 p->wire_origin_seen=wire;p->wire_origin_at=at;
}
static int wire_time_ms(struct xz_xp_players *p,uint32_t route,uint64_t wire,double *ms){
 pthread_mutex_lock(&p->publish_lock);
 int ok=p->wire_origin_valid&&p->wire_origin_route==route&&wire&&wire<=p->wire_origin_seen;
 if(ok)*ms=p->wire_origin_ms+(double)wire*1000./XZ_USB_RATE;
 pthread_mutex_unlock(&p->publish_lock);
 return ok;
}
static int shared_position(struct xz_xp_players *p,uint32_t route,xz_usb_position *position,uint32_t *at,int observed){
 pthread_mutex_lock(&p->publish_lock);
 if(observed)wire_origin_observe(p,route,position->wire_completed_frames,*at);
 if(observed){
  int newer_route=!p->sync_position_route||(int32_t)(route-p->sync_position_route)>0;
  int current=route==p->sync_position_route&&(int32_t)(*at-p->sync_position_at)>=0&&
   position->wire_completed_frames>=p->sync_position.wire_completed_frames;
  if(current)for(unsigned i=0;i<XZ_EXTRA_DECKS;i++){
   if((int32_t)(position->requested_generation[i]-p->sync_position.requested_generation[i])<0||
      (int32_t)(position->deck[i].applied_generation-p->sync_position.deck[i].applied_generation)<0)current=0;
  }
  if(newer_route||current){p->sync_position=*position;p->sync_position_route=route;p->sync_position_at=*at;}
 }else if(p->sync_position_route==route&&(uint32_t)(*at-p->sync_position_at)<=150u){
  *position=p->sync_position;*at=p->sync_position_at;observed=1;
 }
 pthread_mutex_unlock(&p->publish_lock);return observed;
}
/* The last four beats of accepted PCM again, from memory, when the track cannot be read any more: a read failed, or
   its stick was pulled. The accepted output ends where those four beats end, so the loop's first sample follows it
   without a flush: nothing already queued is dropped and the beat goes on. 0: the deck was not playing forward
   normally, or fewer than four beats of it are held. */
static int emergency_loop(struct xz_xp_players *p,struct deck *d){
 if(d->state!=XZ_XP_PLAYING||d->emergency.active||reversed(d)||d->search||d->ramp.active||d->need_flush)return 0;
 /* The deck's tempo, without a side nudge or SYNC's trim of this moment: they are not in the whole of the four beats. */
 double rate=nominal(d);uint64_t source_length=(uint64_t)llround(4.*beat_frames(d,d->emergency.after));
 if(rate<=0||!source_length||source_length>d->r->frames)return 0;
 double frames=(double)source_length*XZ_USB_RATE/(d->r->rate*rate);
 if(frames<1||frames>EMERGENCY_FRAMES||frames>d->emergency.count)return 0;
 unsigned length=(unsigned)llround(frames);if(!length||length>d->emergency.count)return 0;
 d->emergency.active=1;d->emergency.length=length;d->emergency.read=0;
 d->emergency.start=(d->emergency.head+EMERGENCY_FRAMES-length)%EMERGENCY_FRAMES;
 /* Looping near the track start, four beats were heard although fewer lie behind: show the first four. */
 d->loop.out=d->emergency.after<source_length?source_length:d->emergency.after;d->loop.in=d->loop.out-source_length;
 d->loop.has_in=d->loop.valid=d->loop.active=1;d->loop.edit=0;
 d->sync_have_master=0;d->sync.locked=0;d->sync_trim=0;d->ramp.active=0;
 d->pos=d->loop.in<<32;d->pending=0; /* a block rendered and not accepted is not in the ring: the loop has its place */
 xz_xp_notice(p,"EMERGENCY LOOP / LOAD NEXT TRACK");return 1;
}
static void stream(struct xz_xp_players *p, struct deck *d, uint32_t now) {
 const struct xz_xp_sink *s = &p->env.sink;
 xz_usb_position position={0};
 uint64_t staged = 0;
 int applied = 0;
 d->trace_flags=128u;d->trace_lead=0xffffu;
 uint32_t observation_at=now;
 int observed=SP_POSITION(p,d,&position)==XZ_USB_OK;
 int observation_valid=observed&&position.wire_observed_at_us&&
  (uint32_t)(now-(uint32_t)(position.wire_observed_at_us/1000u))<=150u;
 if(observation_valid)observation_at=(uint32_t)(position.wire_observed_at_us/1000u);
 if(atomic_load(&p->sync_requests)){
  int shared=shared_position(p,d->epoch,&position,&observation_at,observation_valid);
  if(shared){observed=1;observation_valid=position.wire_observed_at_us&&
   (uint32_t)(now-(uint32_t)(position.wire_observed_at_us/1000u))<=150u;}
 }
 SP_ONLY(if(observed)sp_position_result(d,&position,observation_at));
 if (observed) {
  const xz_usb_deck_position *q = &position.deck[d->index];
  d->sync_wire_submitted=position.wire_submitted_frames;d->lead_wire_completed=position.wire_completed_frames;
  d->lead_observed_ms=position.wire_observed_at_us?(uint32_t)(position.wire_observed_at_us/1000u):0;
  applied = q->applied_generation == d->generation;
  if(!applied){d->output.key_valid=0;d->timeline_valid=d->timeline_anchor_valid=0;d->heard_rate=0;}
  if (applied) {
   int underrun_changed=d->underrun!=q->underrun_frames;
   if(underrun_changed){output_reset(&d->output);key_history_reset(d);}
   d->underrun=q->underrun_frames;
   staged = q->staged_frames;
   if (observation_valid&&(q->source_valid & 2) && q->completed_frames != d->completed) {
    completed_timeline(d,q,position.wire_completed_frames,observation_at);
   }
   if(underrun_changed||!observation_valid){d->timeline_valid=0;d->heard_rate=0;}
   if(!observation_valid){
    d->timeline_anchor_valid=0;
    if(q->completed_frames>d->completed)d->completed=q->completed_frames;
   }
   if (d->state!=XZ_XP_SCRATCHING && !d->loop.active && !d->pending && d->pos >> 32 >= d->r->frames && q->completed_frames >= d->submitted) {
    d->ended_playing = d->state == XZ_XP_PLAYING && !reversed(d);
    d->state = XZ_XP_ENDED; d->pos = d->r->frames << 32; d->heard = d->r->frames;
    return;
   }
  }
 }
 if(applied&&observation_valid)sync_update(p,d,&position,now);
 else if(d->sync.requested){
  uint64_t queued=d->submitted>d->completed?d->submitted-d->completed:0;
  uint32_t age=now-d->heard_at;
  if(d->timeline_valid&&d->timeline_anchor_valid&&!d->need_flush&&age<=150u&&
     (double)age*XZ_USB_RATE/1000.<queued){
   xz_usb_position cached={.wire_submitted_frames=d->sync_wire_submitted};sync_update(p,d,&cached,now);
  }else sync_update(p,d,NULL,now);
 }
 /* A SYNC jump targets this pass's wire horizon; submit it before that horizon moves. */
 if(d->need_flush){prepare_flush(p,d,now,d->epoch);applied=0;staged=0;}
 if(scratch_tail_done(p,d,now)){
  /* Resumed playback must be primed in this pass. An extra worker interval adds
     silence/phase lag after a tail whose last block has already completed. */
  prepare_flush(p,d,now,d->epoch);applied=0;staged=0;
 }
 d->trace_flags=(observed?1u:0u)|(applied?2u:0u)|(observation_valid?4u:0u)|(d->need_flush?8u:0u)|(streaming(d->state)?16u:0u);
 d->trace_lead=applied&&d->submitted>=staged?(uint32_t)(d->submitted-staged):0xffffu;
 if(d->need_flush||!streaming(d->state))return;
 for (int blocks = 0; blocks < 16; ++blocks) {
  if (!d->pending) {
   if ((d->state!=XZ_XP_SCRATCHING&&d->pos >> 32 >= d->r->frames) ||
       d->submitted - (applied ? staged : 0) >= XZ_XP_AHEAD_FRAMES) return;
   if(d->sync.requested&&d->sync.tempo_matched&&!d->emergency.active&&!d->ramp.active&&d->sync_have_master&&!sync_snap_ready(d,now)&&!d->sync_hold&&d->timeline_anchor_valid&&
      d->sync.master_scope==XZ_EXTRA_MASTER_SCOPE_SOFTWARE&&d->state==XZ_XP_PLAYING){
    struct sync_clock master;
    pthread_mutex_lock(&p->publish_lock);master=p->clock[d->sync_master_id];pthread_mutex_unlock(&p->publish_lock);
    if(master.route!=d->sync_master_clock.route||master.load!=d->sync_master_clock.load||
       master.generation!=d->sync_master_clock.generation||master.underrun!=d->sync_master_clock.underrun){
     d->sync_hold=1;d->sync_hold_reason=d->sync.reason=XZ_EXTRA_SYNC_DISCONTINUITY;d->sync.locked=0;return;
    }
    if(!master.available||(uint32_t)(now-master.at_ms)>150u){
     d->sync.locked=0;d->sync.reason=XZ_EXTRA_SYNC_WAIT_ANCHOR;
     d->sync_trim=0;d->sync.correction_ppm=0;goto render_ready;
    }
    double own_phase,period,phase,beat_step,nominal_bps;uint64_t remaining;
    uint64_t wire=d->timeline_sink_frame+d->submitted-d->timeline_output_frames;
    if(!grid_phase(d,d->pos>>32,&own_phase,&period)){
     d->sync.locked=0;d->sync.reason=XZ_EXTRA_SYNC_NO_GRID;
     d->sync_trim=0;d->sync.correction_ppm=0;goto render_ready;
    }
    /* Waiting at the produced horizon emits no speculative PCM. Current lock
       still refers only to the independently checked completed anchors. */
    if(!segment_at_wire(&master,wire,&phase,&beat_step,&remaining,&nominal_bps)){
     if(d->submitted-d->completed>2*XZ_USB_BLOCK_FRAMES)return;
     /* Future PCM is unavailable, but the completed-position measurement above
        remains valid. Retain that verdict while rendering at the held tempo;
        never infer a future phase or extend accepted history. */
     d->sync_trim=0;d->sync.correction_ppm=0;goto render_ready;
    }
    uint32_t choice;int selected=sync_selection(p,d,&choice);
    if(selected!=d->sync_master_id||choice!=d->sync_choice_seen){
     d->sync.locked=0;d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;
     d->sync_trim=0;d->sync.correction_ppm=0;goto render_ready;
    }
    int applied=sync_apply_base(p,d,selected,&choice,nominal_bps*6000./grid_bpm(d,d->pos>>32));
    if(applied<=0){
     d->sync.locked=0;d->sync.reason=applied<0?XZ_EXTRA_SYNC_ACQUIRING:XZ_EXTRA_SYNC_OUT_OF_RANGE;
     d->sync_trim=0;d->sync.correction_ppm=0;goto render_ready;
    }
    d->render_limit=remaining>XZ_USB_BLOCK_FRAMES?XZ_USB_BLOCK_FRAMES:(unsigned)remaining;
   }else if(d->sync.requested&&d->sync.tempo_matched&&!d->emergency.active&&!d->ramp.active&&d->sync_have_master&&!sync_snap_ready(d,now)&&!d->sync_hold&&d->timeline_anchor_valid&&
            d->sync.master_scope==XZ_EXTRA_MASTER_SCOPE_NATIVE&&d->state==XZ_XP_PLAYING&&d->sync_native_bpm>0){
    double own_phase,period;
    if(!grid_phase(d,d->pos>>32,&own_phase,&period)){
     d->sync.locked=0;d->sync.reason=XZ_EXTRA_SYNC_NO_GRID;
     d->sync_trim=0;d->sync.correction_ppm=0;goto render_ready;
    }
    uint32_t choice;int selected=sync_selection(p,d,&choice);
    if(selected>=0||choice!=d->sync_choice_seen){
     d->sync.locked=0;d->sync.reason=XZ_EXTRA_SYNC_WAIT_MASTER;
     d->sync_trim=0;d->sync.correction_ppm=0;goto render_ready;
    }
    int applied=sync_apply_base(p,d,selected,&choice,d->sync_native_bpm*100./grid_bpm(d,d->pos>>32));
    if(applied<=0){
     d->sync.locked=0;d->sync.reason=applied<0?XZ_EXTRA_SYNC_ACQUIRING:XZ_EXTRA_SYNC_OUT_OF_RANGE;
     d->sync_trim=0;d->sync.correction_ppm=0;goto render_ready;
    }
   }
render_ready:
   d->render_tempo_rate=nominal(d);
   {
    uint64_t queued = d->submitted > (applied ? staged : 0) ? d->submitted - (applied ? staged : 0) : 0;
    d->trace_rate = speed(d, now) * ramp_render_factor(d, now, queued);
   }
   d->trace_render=1;
   if (!render(d, d->trace_rate)) {
    if(emergency_loop(p,d))continue;
    pause_at_heard(d, now); xz_xp_notice(p, "TRACK CANNOT BE READ");
    return;
   }
   if (d->state == XZ_XP_SCRATCHING && d->ramp.active && d->ramp.scratch_brake) d->scratch.target = d->pos;
   d->trace_render=d->pending?3:2;
   if (!d->pending) return;
  }
#ifdef XZ_XP_SERVICE_PROOF
  uint32_t sp_begin=p->env.now_ms();
#endif
  SP_ONLY(sp_capture(d,sp_begin));
  xz_usb_result r = s->submit(s->ctx, d->epoch, d->index, d->generation, d->pcm, d->pending, d->pending_after);
  d->trace_submit=(int)r;
  SP_ONLY(sp_service(&d->sp,XP_SP_SUBMIT,r,sp_begin,p->env.now_ms()));
  if (r == XZ_USB_OK) { accepted_segment(d);accepted_scratch(d);d->submitted += d->pending; d->pending = 0; continue; }
  if (r == XZ_USB_STALE) {
   if(d->scratch.releasing){scratch_release(p,d,now,0);xz_xp_notice(p,"SCRATCH RELEASE TRUNCATED");}
   else {d->pos=d->block_start;d->pending=0;d->need_flush=1;key_history_reset(d);}
  }
  else if (r != XZ_USB_AGAIN && r != XZ_USB_BUSY) { d->pos = d->block_start; d->pending = 0; key_history_reset(d); }
  return;
 }
}

/* ---- a stick that goes (USB STOP or pulled, usb_release.h) ---- */
/* The whole port goes by its number too: the drives of a hub are sources 3 and up, their physical_source is the port. */
static int track_goes(const struct deck *d,const struct gone_stick *g){
 return (g->port&&(d->track.source==g->slot||d->track.physical_source==g->slot))||xz_usb_on_stick(d->track.path,g->stick);
}
/* One stick of several goes: is this deck's load, running or done and not taken over yet, from it? A load that has not
   found its file yet will not find it: the stick's mounts are hidden before the decks are asked. */
static const char *gone_prefix(const struct gone_stick *g){
 return g->port?(g->slot==1?"/media/usb1/":g->slot==2?"/media/usb2/":""):g->stick;
}
/* The port of a LOAD's source: 1 and 2 themselves, then four more drives a port (shell_media.h). */
static int source_port(int source){return loader_source_port(source);}
/* Record a gone stick/port against any in-flight/queued load <= d->load_seq, cancel only loads belonging to what went
   (preserving a newer queued load on another stick/port), and return the exact loader job/request tokens to wait on. */
static void settle_loader_for_gone(struct xz_xp_players *p,struct deck *d,const struct gone_stick *g,
                                   uint64_t *wait_run,uint32_t *wait_req_seq){
 const char *prefix=gone_prefix(g);
 struct xz_extra_order *drop_order=NULL;
 int wake=0;
 *wait_run=0;*wait_req_seq=0;
 if(!p->loader_running)return;
 pthread_mutex_lock(&p->loader_lock);
 if(d->load_seq){
  unsigned at=0;
  while(at<p->loader_abort_count[d->index]&&
        (p->loader_aborts[d->index][at].slot!=g->slot||p->loader_aborts[d->index][at].port!=g->port||
         strcmp(p->loader_aborts[d->index][at].stick,g->stick)))
   at++;
  if(at==XZ_XP_GONE_STICKS){
   memmove(&p->loader_aborts[d->index][0],&p->loader_aborts[d->index][1],
           (XZ_XP_GONE_STICKS-1u)*sizeof p->loader_aborts[0][0]);
   at=XZ_XP_GONE_STICKS-1u;
  }else if(at==p->loader_abort_count[d->index]){
   p->loader_abort_count[d->index]++;
  }
  p->loader_aborts[d->index][at]=(struct loader_abort){.max_seq=d->load_seq,.slot=g->slot,.port=g->port};
  snprintf(p->loader_aborts[d->index][at].stick,sizeof p->loader_aborts[0][0].stick,"%s",g->stick);
 }
 int queued_goes=p->loader_has_req[d->index]&&g->port&&source_port(p->loader_req[d->index].event.load.source)==g->slot;
 if(queued_goes){
  drop_order=p->loader_req[d->index].event.load.order;
  p->loader_has_req[d->index]=0;
 }else if(!g->port&&p->loader_has_req[d->index]&&source_port(p->loader_req[d->index].event.load.source)==g->slot){
  *wait_req_seq=p->loader_req[d->index].seq;
 }
 struct prepared_load *done=p->loader_done[d->index];
 int done_goes=done&&((g->port&&(done->track.source==g->slot||done->track.physical_source==g->slot))||
                      xz_usb_on_stick(done->track.path,prefix));
 if(done_goes){
  done->dispose_next=p->loader_free_res;
  p->loader_free_res=done;
  p->loader_done[d->index]=NULL;
  atomic_store_explicit(&p->loader_ready[d->index],0,memory_order_release);
  wake=1;
 }
 int active_cur=p->loader_busy[d->index]&&!p->loader_prereading[d->index]&&
                p->loader_active_seq[d->index]==d->load_seq;
 int active_cancel=active_cur&&
                   ((g->port&&source_port(p->loader_active_source[d->index])==g->slot)||
                    (p->loader_path[d->index][0]&&xz_usb_on_stick(p->loader_path[d->index],prefix)));
 if(queued_goes||done_goes||active_cancel){
  d->load_seq++;
  if(!d->load_seq)d->load_seq=1;
  atomic_store_explicit(&p->loader_cancel[d->index],d->load_seq,memory_order_release);
  wake=1;
 }
 if(p->loader_busy[d->index]){
  int wait_active=0;
  if(p->loader_prereading[d->index])
   wait_active=(g->port&&source_port(p->loader_active_source[d->index])==g->slot)||
               xz_usb_on_stick(p->loader_path[d->index],prefix);
  else if(p->loader_path[d->index][0])
   wait_active=(g->port&&source_port(p->loader_active_source[d->index])==g->slot)||
               xz_usb_on_stick(p->loader_path[d->index],prefix);
  else
   wait_active=source_port(p->loader_active_source[d->index])==g->slot;
  if(wait_active)*wait_run=p->loader_run[d->index];
 }
 pthread_mutex_unlock(&p->loader_lock);
 if(drop_order)xz_extra_order_release(drop_order);
 if(wake)xz_wake_set(&p->loader_wake);
}
/* The deck's track is on the stick and no complete RAM copy plays it: unload, as the stock decks are unloaded at
   USB STOP. Audio stops at once (the queued output is flushed), the deck shows empty, and the file goes to the RAM
   service (or is closed) like the reader a LOAD replaces. Settings of the deck (modes, tempo, SYNC) stay. */
static void unload_track(struct xz_xp_players *p,struct deck *d,uint32_t now){
 int was_master=current_master(p,d);
 if(p->ram.invalidate)p->ram.invalidate(p->ram.context,(unsigned)d->index);
 jump(d,0,now);flush(p,d);
 if(d->key.engaged)d->master_tempo=d->key.mt_before;
 atomic_fetch_and(&p->key_active,~(1u<<d->index));
 memset(&d->render_load,0,sizeof d->render_load);
 memset(&d->key,0,sizeof d->key);d->key.target=-1;key_history_reset(d);
 d->state=XZ_XP_EMPTY;
 d->emergency.active=0;d->emergency.count=0;
 memset(&d->gate,0,sizeof d->gate);
 memset(&d->loop,0,sizeof d->loop);
 memset(d->hot,0,sizeof d->hot);memset(d->saved_hot,0,sizeof d->saved_hot);
 d->memory_count=0;d->active_loop.armed=0;d->called_hot=0;
 if(d->slip_reverse)d->reverse=0;
 d->pad_hold=PAD_HOLD_NONE;
 d->active_pad=d->slip_pad=d->loop_pad=-1;d->slip_bg.active=d->slip_reverse=0;d->ramp.active=0;
 d->track_prev_known=0;d->slip=0;d->slip_pause=0;d->search=0;
 d->fast_search.active=0;d->track_search.pending=0;d->rev_rsv.active=d->hot_rsv.active=0;
 xz_extra_order_release(d->order);d->order=NULL;
 d->load_revision++;
 if(was_master)d->master_load_handoff=1; /* master passes on as at a stop */
 stem_track(d,0);
 publish(p,d,now); /* unpublishes the analysis before it is retired */
 retire_reader(p,d);
 retire(d,now);
 memset(&d->track,0,sizeof d->track);d->media_generation=0;
}
/* MASTER pressed on a deck that stands still waits for it to play. When the deck is emptied that wish goes with the track:
   it is not for the next one, and the other deck, which it held back, takes over from a native master that stopped
   meanwhile. A master that was one passes on as at a stop (unload_track, master_handoff). */
static void master_unwish(struct xz_xp_players *p,const struct deck *d,uint32_t now){
 if(!p->master_observer)return;
 pthread_mutex_lock(&p->publish_lock);
 struct xz_master_intent intent=master_intent_locked(p);
 int waits=intent.deck==d->index+2&&p->acknowledged_intent!=intent.epoch;
 pthread_mutex_unlock(&p->publish_lock);
 if(!waits)return;
 struct xz_sync_native_snapshot stopped={0};int absent,other=1-d->index;
 int native=native_master_playing(p,now,&absent,&stopped);
 (void)select_sync_master(p,!native&&absent&&state_playing(atomic_load(&p->deck[other].published_state))?other:-1);
}
/* UNLOAD, on the deck's worker and in queue order: a LOAD pressed before it is under way by now and wins, one pressed
   after it finds the deck empty. The track goes as at a USB STOP, and SYNC with it: the deck is as after start-up. */
static void unload_button(struct xz_xp_players *p,struct deck *d,const struct xz_extra_deck_event *e,uint32_t now){
 if(!e->pressed||e->held)return;
 enum xz_extra_unload why=unload_refusal(p,d);
 if(!why&&e->unload_revision&&e->unload_revision!=d->load_revision)why=XZ_EXTRA_UNLOAD_CHANGED;
 if(!why){
  int scheduling[2]={0,0};
  if(xz_extra_thread_load_priority)xz_extra_thread_load_priority(1,scheduling); /* not audio: source_gone */
  if(d->sync.requested)sync_request(p,d,0,now);
  master_unwish(p,d,now);
  unload_track(p,d,now);
  if(xz_extra_thread_load_priority)xz_extra_thread_load_priority(0,scheduling);
 }
 xz_xp_notice(p,xz_extra_unload_text(d->index,why));
}
/* On the deck's worker, in queue order. Answers once per port or stick of the entry. Like a load, this is not audio
   (an unload, a file handed over, a log line): it runs at normal priority. */
static int preread_goes(const struct deck *d,const struct gone_stick *g){
 const struct xz_preread_track *t=d->preread.track;
 if(!t)return 0;
 return (g->port&&t->source==g->slot)||xz_usb_on_stick(t->path,gone_prefix(g));
}
/* Before a drain: the loader has closed the track when that returns, and opens it again only without the hold. */
static int preread_hold(struct deck *d,const struct gone_stick *g){
 if(!preread_goes(d,g))return 0;
 atomic_store_explicit(&d->preread.track->hold,1,memory_order_release);
 return 1;
}
/* The deck plays on as an Emergency Loop: it was in one (a read of the going stick failed first), or the stick was
   pulled under a playing deck that has no complete RAM copy. The loop is in memory, so every file of the track goes
   as at a LOAD. Audio runs: nothing here waits for the loader, whose open files on a pulled stick end by themselves;
   at a USB STOP or an eject the unmount waits for them, so there the deck does too. */
static int loops_on(struct xz_xp_players *p,struct deck *d,const struct gone_stick *g){
 if(!d->r->media||!track_goes(d,g))return 0;
 if(!d->emergency.active){
  if(!g->pulled)return 0;
  if(p->ram.status){
   struct xz_ram_status copy;p->ram.status(p->ram.context,(unsigned)d->index,&copy);
   if(copy.retained_assets&XZ_RAM_AUDIO)return 0;
  }
  if(!emergency_loop(p,d))return 0;
 }
 (void)preread_hold(d,g);
 if(p->ram.invalidate)p->ram.invalidate(p->ram.context,(unsigned)d->index);
 stem_track(d,0); /* the loop holds the stems as they were mixed */
 retire_reader(p,d);
 if(!g->pulled)cancel_and_drain_loader(p,d);
 return 1;
}
static void source_gone(struct xz_xp_players *p,struct deck *d,uint32_t now){
 int scheduling[2]={0,0},dropped=0;
 for(unsigned i=0;i<d->going_count;i++){
  const struct gone_stick *g=&d->going[i];
  int hold_this=preread_goes(d,g);
  uint64_t wait_run=0;uint32_t wait_req_seq=0;
  settle_loader_for_gone(p,d,g,&wait_run,&wait_req_seq);
  if(loops_on(p,d,g)){
   loader_defer_or_answer_release(p,d->index,g,XZ_XP_RELEASE_LOOPED,hold_this,wait_run,wait_req_seq,NULL);
   continue;
  }
  if(preread_hold(d,g)){hold_this=1;if(p->loader_running)xz_wake_set(&p->loader_wake);}
  enum xz_xp_release what=XZ_XP_RELEASE_NOTHING;
  int kept_this=0;
  if(d->r->media&&track_goes(d,g)){
   if(p->ram.release&&p->ram.release(p->ram.context,(unsigned)d->index,d->r->media)>0){what=XZ_XP_RELEASE_KEPT;kept_this=1;}
   else{
    if(!dropped&&xz_extra_thread_load_priority){xz_extra_thread_load_priority(1,scheduling);dropped=1;}
    unload_track(p,d,now);what=XZ_XP_RELEASE_UNLOADED;
   }
  }
  struct xz_preread_track *unhold=(hold_this&&!kept_this)?d->preread.track:NULL;
  loader_defer_or_answer_release(p,d->index,g,what,hold_this,wait_run,wait_req_seq,unhold);
 }
 d->going_count=0;
 if(dropped&&xz_extra_thread_load_priority)xz_extra_thread_load_priority(0,scheduling);
}

void xz_xp_step(struct xz_xp_players *p, int index) {
 if (!p || index < 0 || index >= XZ_EXTRA_DECKS) return;
 uint64_t part_at=xz_late_us();
 struct deck *d = &p->deck[index];
 const struct xz_xp_sink *s = &p->env.sink;
 uint32_t now = p->env.now_ms();
 SP_ONLY(struct xp_sp_private *v=&d->sp;
  v->step_begin=now;v->controls=0;v->current[XP_SP_CURRENT_WORKER_START]=now;
  uint32_t gap=v->have_start?sp_elapsed(now,v->last_start,&v->clock_future):0;
  v->current[XP_SP_CURRENT_WORKER_GAP]=gap;
  if(gap!=XP_SP_UNKNOWN&&gap>v->current[XP_SP_CURRENT_MAX_WORKER_GAP])v->current[XP_SP_CURRENT_MAX_WORKER_GAP]=gap;
  v->last_start=now;v->have_start=1;
  if(gap==XP_SP_UNKNOWN||gap>=8)sp_history(d,now,2));
 if (d->loop.edit && now - d->loop.edit_at >= 10000u) { d->loop.edit = 0; loop_pad_store(p,d); }
 collect(p, d, now);
 uint32_t link = s->link(s->ctx);
 if(p->ram.reading&&d->r->media){
  /* Where this deck's reader is in its file, for the track that still plays from the stick (ram/extra.h). */
  uint64_t at=xz_stem_media_source_offset(d->r->media);
  uint32_t unit=at?(uint32_t)((at-1u)>>12)+1u:0u;
  if(d->r->slot>=0)unit=d->preread.slot[d->r->slot].resume; /* playing a decoded cue point: where its reader goes on */
  p->ram.reading(p->ram.context,(unsigned)index,unit&&d->state==XZ_XP_PLAYING&&reversed(d)?unit|XZ_RAM_READING_BACK:unit);
 }
 if(p->ram.step&&d->r->media&&p->ram.step(p->ram.context,(unsigned)index,d->r->media,
    XZ_RAM_STEP_LOADED|(streaming(d->state)?XZ_RAM_STEP_PLAYING:0))<0){
  pause_at_heard(d,now);stem_track(d,0);d->state=XZ_XP_ERROR;xz_xp_notice(p,"RAM HANDOFF FAILED / LOAD ANOTHER TRACK");
 }
 if (link != d->epoch) {
  /* A new route instance starts its queues at the initial generation; a lost one took the audio. */
  if (streaming(d->state)) pause_at_heard(d, now);
  SP_ONLY(d->sp.contact=0;d->sp.history_dirty=1);
  d->epoch = link; d->generation = XZ_USB_INITIAL_GENERATION;d->key.mt_owned=0;
  d->timeline_revision++;d->timeline_valid=d->timeline_anchor_valid=0;d->heard_rate=0;
  d->motion_head=d->motion_count=0;
  output_reset(&d->output);key_history_reset(d);
  d->need_flush = 0; d->pending = 0; d->submitted = d->completed = 0;
  d->loop.in_down=d->loop.held=0;
  if(d->pad_hold==PAD_HOLD_LOOP){d->loop.active=0;d->loop.edit=0;d->active_pad=-1;}
  if(d->slip_reverse)d->reverse=0;
  memset(&d->gate,0,sizeof d->gate);
  d->auto_button.down=0;d->track_prev_known=0;d->search=0;d->control_down=0;d->pad_hold=PAD_HOLD_NONE;d->slip_pad=-1;d->slip_bg.active=d->slip_reverse=0;d->rev_rsv.active=d->hot_rsv.active=0;
  memset(&d->fast_search,0,sizeof d->fast_search);memset(&d->track_search,0,sizeof d->track_search);
  d->load_seq++;if(!d->load_seq)d->load_seq=1;
  atomic_store_explicit(&p->loader_cancel[d->index],d->load_seq,memory_order_release);
 }
 commit_async_load(p,d,now);
 XP_PART(0);
 (void)sync_grid_refresh(p,d);
 uint32_t operator_epoch=observe_operator(p);
 if(operator_epoch){pthread_mutex_lock(&p->publish_lock);consume_operator_locked(p,operator_epoch);pthread_mutex_unlock(&p->publish_lock);}
 struct queued_control q;
 /* Fixed queue-capacity budget: producers cannot prolong a worker drain indefinitely. */
 for(unsigned controls=0;controls<CONTROL_BUDGET&&take(p,d,&q);controls++) {
  if(q.gone){source_gone(p,d,now);continue;} /* any route: the stick goes whether or not audio flows */
  /* Keep the captured route gate across LOAD's potentially blocking resolver. */
  if(q.event.kind==XZ_EXTRA_IN_LOAD&&!q.event.load.route_epoch)q.event.load.route_epoch=q.epoch;
  if(q.epoch && q.epoch==d->epoch && q.epoch==s->link(s->ctx)){
   SP_ONLY(if(q.event.kind==XZ_EXTRA_IN_JOG_TOUCH){if(q.event.pressed&&!d->sp.contact)d->sp.attempt++;d->sp.contact=!!q.event.pressed;d->sp.history_dirty=1;});
   d->command_settings=q.settings;d->command_jump_beats=q.jump_beats;
   command(p,d,&q.event,now,q.at,q.master_choice,q.operator_epoch);
   SP_ONLY(sp_capture(d,now));
  }
  if(q.master_choice){
   pthread_mutex_lock(&p->publish_lock);
   if(p->master_admitted==q.master_choice&&atomic_load(&p->sync_choice_epoch)!=q.master_choice)p->admitted_operator=0;
   pthread_mutex_unlock(&p->publish_lock);
  }
  if(q.event.kind==XZ_EXTRA_IN_LOAD)xz_extra_order_release(q.event.load.order);
 }
 commit_async_load(p,d,now);
 XP_PART(1);
 if(d->state==XZ_XP_SCRATCHING&&d->scratch.group_open&&(int32_t)(now-d->scratch.at)>0)scratch_seal(d);
 coast_step(p,d,now);fast_search_step(d,now);track_search_step(p,d,now);auto_play_step(p,d,now);
 d->sync_capture=atomic_load(&p->sync_requests)!=0;
 ramp_step(d,now);direction_step(d,now);master_handoff(p,d,now);
 stem_hint(d);
 if(!streaming(d->state)&&d->sync.requested){xz_usb_position none={0};sync_update(p,d,&none,now);}
 if(link&&d->loop.in_down&&!d->loop.held&&now-d->loop.in_at>=1000u){
  struct xz_extra_deck_event held={.kind=XZ_EXTRA_IN_LOOP_IN,.pressed=1,.held=1};
  if(loaded(d->state))loop_button(p,d,&held,now);
 }
 /* Expiry precedes an initial transition retry, where no tail PCM was accepted.
    Submitted tails first observe completion in stream before deciding expiry. */
 if(d->need_flush)(void)scratch_tail_done(p,d,now);
 prepare_flush(p,d,now,link);
 XP_PART(2);
 if (streaming(d->state) && link && !d->need_flush) stream(p, d, now);
 if(scratch_tail_done(p,d,now))flush(p,d);
 if(!d->key.desired&&fabsf(d->key.shift.ratio-1.f)<=.0001f)atomic_fetch_and(&p->key_active,~(1u<<d->index));
 XP_PART(3);
 publish(p, d, now);
 preread_plan(d, now);
 XP_PART(4);
 SP_ONLY(struct xp_sp_private *v=&d->sp;uint32_t end=p->env.now_ms();
  uint32_t cost=sp_elapsed(end,v->step_begin,&v->clock_future);
  v->current[XP_SP_CURRENT_WORKER_COST]=cost;
  if(cost!=XP_SP_UNKNOWN&&cost>v->current[XP_SP_CURRENT_MAX_WORKER_COST])v->current[XP_SP_CURRENT_MAX_WORKER_COST]=cost;
  sp_capture(d,end);
  if(v->history_dirty||(uint32_t)(end-v->history_at)>=16u)sp_history(d,end,1);
  struct xp_sp_current_block *b=&xz_mods_xp_service_proof_v1.deck[index].current;
  sp_publish(&b->seq,b->word,v->current,XP_SP_CURRENT_WORDS+XP_SP_SERVICE_WORDS));
}

/* One ordered slot per mode remains available beyond ordinary traffic. Admit
   a global change to both FIFOs together, never from one worker to the other. */
static void queue_epoch(struct xz_xp_players *p,struct deck *d,uint32_t epoch){
 if(d->queue_epoch==epoch)return;
 d->queue_epoch=epoch;d->release_owed=0;
 d->jump_input.down=d->jump_input.owned=d->jump_input.mode_down=0;
 pthread_mutex_lock(&p->publish_lock);
 d->mode_target[0]=p->view[d->index].quantize;d->mode_target[1]=p->view[d->index].remain;
 d->mode_target[2]=p->view[d->index].auto_cue;
 pthread_mutex_unlock(&p->publish_lock);
}
static int mode_input(struct xz_xp_players *p,const struct xz_extra_deck_event *e,uint32_t epoch){
 if(!e->pressed)return 1;
 int mode=e->kind==XZ_EXTRA_IN_MODE_SET?e->hot_cue/2:e->kind==XZ_EXTRA_IN_QUANTIZE?0:e->kind==XZ_EXTRA_IN_TIME_MODE?1:2;
 if(mode<0||mode>2||(e->kind==XZ_EXTRA_IN_MODE_SET&&(e->hot_cue<0||e->hot_cue>5)))return 0;
 int first=e->shift||e->kind==XZ_EXTRA_IN_MODE_SET?e->deck:0;
 int last=e->shift||e->kind==XZ_EXTRA_IN_MODE_SET?e->deck:1;
 pthread_mutex_lock(&p->deck[0].queue_lock);pthread_mutex_lock(&p->deck[1].queue_lock);
 int ok=epoch==p->env.sink.link(p->env.sink.ctx);
 if(ok){queue_epoch(p,&p->deck[0],epoch);queue_epoch(p,&p->deck[1],epoch);}
 for(int i=first;i<=last;i++){
  struct deck *d=&p->deck[i];unsigned count=d->count-d->source_queued;
  ok=ok&&(count<XZ_XP_QUEUE||!d->mode_pending[mode])&&count+1+release_count(d->release_owed)<=QUEUE_SLOTS-SOURCE_SLOTS;
 }
 if(ok){
  int on=e->kind==XZ_EXTRA_IN_MODE_SET?e->hot_cue%2:!p->deck[e->deck].mode_target[mode];
  for(int i=first;i<=last;i++){
   struct deck *d=&p->deck[i];struct xz_extra_deck_event set={.deck=i,.kind=XZ_EXTRA_IN_MODE_SET,.pressed=1,.hot_cue=mode*2+on};
   d->queue[(d->head+d->count)%QUEUE_SLOTS]=(struct queued_control){.event=set,.epoch=epoch,.at=p->env.now_ms()};
   d->count++;d->mode_pending[mode]++;d->mode_target[mode]=on;
  }
 }
 pthread_mutex_unlock(&p->deck[1].queue_lock);pthread_mutex_unlock(&p->deck[0].queue_lock);return ok;
}
int xz_xp_input(struct xz_xp_players *p, const struct xz_extra_deck_event *e) {
 if (!p || !e || e->deck < 0 || e->deck >= XZ_EXTRA_DECKS || (unsigned)e->kind >= XZ_EXTRA_INPUT_COUNT) return 0;
 /* The knob is a physical side setting, not queued transport work. Both native
    selection and a disconnected route must retain its latest observed position. */
 if(e->kind==XZ_EXTRA_IN_VINYL_SPEED){
  int32_t at=e->tempo_position;
  atomic_store_explicit(&p->deck[e->deck].vinyl_level,
   at>XZ_EXTRA_TEMPO_SPAN?XZ_EXTRA_TEMPO_SPAN:at< -XZ_EXTRA_TEMPO_SPAN? -XZ_EXTRA_TEMPO_SPAN:at,memory_order_relaxed);
  atomic_store_explicit(&p->deck[e->deck].vinyl_level_physical,1,memory_order_release);
  return 1;
 }
 uint32_t epoch=p->env.sink.link(p->env.sink.ctx);
 if(!epoch){SP_ONLY(sp_input(&p->deck[e->deck],e,p->env.now_ms(),0,atomic_load(&p->deck[e->deck].published_state),0,XP_SP_NO_ROUTE,XP_SP_UNKNOWN,XP_SP_UNKNOWN,0));return 0;}
 if(e->kind==XZ_EXTRA_IN_QUANTIZE||e->kind==XZ_EXTRA_IN_TIME_MODE||e->kind==XZ_EXTRA_IN_AUTO_CUE||e->kind==XZ_EXTRA_IN_MODE_SET)
  return mode_input(p,e,epoch);
 if (e->kind == XZ_EXTRA_IN_LOAD && !p->env.resolve) { SP_ONLY(sp_input(&p->deck[e->deck],e,p->env.now_ms(),epoch,atomic_load(&p->deck[e->deck].published_state),0,XP_SP_NO_RESOLVER,XP_SP_UNKNOWN,XP_SP_UNKNOWN,0));xz_xp_notice(p, "TRACK NOT FOUND"); return 0; }
 if ((e->kind == XZ_EXTRA_IN_LOAD || (e->kind == XZ_EXTRA_IN_INSTANT_DOUBLES && e->pressed)) &&
     xz_xp_deck_load_locked(p, e->deck)) {
  SP_ONLY(sp_input(&p->deck[e->deck],e,p->env.now_ms(),epoch,atomic_load(&p->deck[e->deck].published_state),0,XP_SP_STATE_REFUSED,XP_SP_UNKNOWN,XP_SP_UNKNOWN,0));
  xz_xp_notice(p, load_lock_notice(e->deck));
  return 0;
 }
 struct deck *d = &p->deck[e->deck];
 int state = atomic_load(&d->published_state);
 int button = e->kind != XZ_EXTRA_IN_TEMPO && e->kind != XZ_EXTRA_IN_JOG_TURN &&
              e->kind != XZ_EXTRA_IN_SEEK && e->kind != XZ_EXTRA_IN_LOAD && e->kind != XZ_EXTRA_IN_VINYL_SPEED;
 int release = button && !e->pressed;
 int setting = e->kind == XZ_EXTRA_IN_TEMPO || e->kind == XZ_EXTRA_IN_TEMPO_RANGE ||
               e->kind == XZ_EXTRA_IN_TEMPO_RESET || e->kind == XZ_EXTRA_IN_VINYL ||
               e->kind == XZ_EXTRA_IN_MASTER_TEMPO || e->kind == XZ_EXTRA_IN_PAD_MODE ||
               e->kind == XZ_EXTRA_IN_REVERSE || e->kind == XZ_EXTRA_IN_SLIP || e->kind == XZ_EXTRA_IN_VINYL_SPEED ||
               e->kind == XZ_EXTRA_IN_QUANTIZE || e->kind == XZ_EXTRA_IN_MODE_SET || (e->kind==XZ_EXTRA_IN_SYNC&&e->shift) ||
               e->kind == XZ_EXTRA_IN_TIME_MODE || e->kind == XZ_EXTRA_IN_AUTO_CUE;
 if ((state == XZ_XP_EMPTY || state == XZ_XP_ERROR) && !release && e->kind != XZ_EXTRA_IN_LOAD && e->kind!=XZ_EXTRA_IN_INSTANT_DOUBLES && !setting)
  {SP_ONLY(sp_input(d,e,p->env.now_ms(),epoch,state,0,XP_SP_STATE_REFUSED,XP_SP_UNKNOWN,XP_SP_UNKNOWN,0));return 0;}
 int master_input=p->master_observer&&e->kind==XZ_EXTRA_IN_MASTER&&e->pressed;
 uint32_t operator_epoch=master_input?observe_operator(p):0,master_choice=0;
 if(master_input&&!operator_epoch){xz_xp_notice(p,"MASTER REQUEST NOT READY");return 0;}
 pthread_mutex_lock(&d->queue_lock);
 if(epoch!=p->env.sink.link(p->env.sink.ctx)){SP_ONLY(sp_input(d,e,p->env.now_ms(),epoch,state,0,XP_SP_ROUTE_CHANGED,d->count,d->release_owed,0));pthread_mutex_unlock(&d->queue_lock);return 0;}
 queue_epoch(p,d,epoch);
 unsigned bit=release_bit(e),owed=d->release_owed;
 int completing=release && (owed&bit);
 if(bit){
  if(!e->pressed)owed&=~bit;
  else if(!e->held||(e->kind!=XZ_EXTRA_IN_HOT_CUE&&e->kind!=XZ_EXTRA_IN_REVERSE))owed|=bit;
 }
 unsigned others=d->count-d->source_queued;
 int taken=(others<XZ_XP_QUEUE || completing) && others+1+release_count(owed)<=QUEUE_SLOTS-SOURCE_SLOTS;
 if(taken&&master_input){
  pthread_mutex_lock(&p->publish_lock);consume_operator_locked(p,operator_epoch);
  if(operator_epoch>=p->operator_floor)master_choice=reserve_master_locked(p,operator_epoch);
  taken=master_choice!=0;pthread_mutex_unlock(&p->publish_lock);
 }
 if (taken) {
  if(e->kind==XZ_EXTRA_IN_LOAD)xz_extra_order_retain(e->load.order);
   int jump_beats=0;
   if(e->kind==XZ_EXTRA_IN_PAD_MODE||e->kind==XZ_EXTRA_IN_HOT_CUE){
    struct xz_jump_input ji={.mode_button=-1,.pad=-1,.pad_page=d->input_pad_mode,.shift=e->shift,.operation=e->pressed?(e->held?1:0):2};
    if(e->kind==XZ_EXTRA_IN_PAD_MODE){
     ji.mode_button=e->hot_cue;
     if(e->pressed&&!e->held&&(!e->shift||e->hot_cue==XZ_EXTRA_PAD_BEAT_JUMP||e->hot_cue==XZ_EXTRA_PAD_HOT_CUE))
      d->input_pad_mode=e->shift&&e->hot_cue==XZ_EXTRA_PAD_HOT_CUE?XZ_EXTRA_PAD_NONE:e->hot_cue;
    }else ji.pad=e->hot_cue;
    struct xz_jump_settings cfg=d->settings.jump;
    /* No firmware fallback exists here: page-1 OFF resolves through shared stock defaults. */
    if(!d->jump_input.page&&!cfg.enabled)cfg=xz_jump_defaults();
    jump_beats=xz_jump_resolve(&d->jump_input,&cfg,&ji).signed_beats;
   }
   d->queue[(d->head+d->count)%QUEUE_SLOTS]=(struct queued_control){.event=*e,.epoch=epoch,.at=p->env.now_ms(),.master_choice=master_choice,.operator_epoch=operator_epoch,.settings=d->settings,.jump_beats=jump_beats};
  d->count++;d->release_owed=owed;
 }
 SP_ONLY(uint32_t at=taken?d->queue[(d->head+d->count-1)%QUEUE_SLOTS].at:p->env.now_ms();
  struct xp_sp_deck_wire *w=&xz_mods_xp_service_proof_v1.deck[e->deck];
  if(d->count>atomic_load(&w->counter[XP_SP_COUNTER_MAX_DEPTH]))atomic_store(&w->counter[XP_SP_COUNTER_MAX_DEPTH],d->count);
  sp_input(d,e,at,epoch,state,taken,taken?XP_SP_ADMITTED:XP_SP_FIFO_FULL,d->count,d->release_owed,completing));
 pthread_mutex_unlock(&d->queue_lock);
 return taken;
}

static int read_view(struct xz_xp_players *p,struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold) {
 if (!p || !out) return 0;
 if(hold)for(unsigned i=0;i<XZ_EXTRA_DECKS;i++)if(hold->analysis[i])return 0;
 struct xz_master_observation actual={.deck=XZ_MASTER_UNKNOWN};
 if(p->master_observer)copy_master(p,&actual);
 pthread_mutex_lock(&p->publish_lock);
 struct xz_master_observation tempo_view[XZ_EXTRA_DECKS];
 memcpy(tempo_view,p->tempo_view,sizeof tempo_view);
 memcpy(out->deck, p->view, sizeof out->deck);
 for(unsigned i=0;i<XZ_EXTRA_DECKS;i++){
  struct analysis *a=p->view_analysis[i];
  if(hold&&a&&(out->deck[i].wave.columns||out->deck[i].grid||out->deck[i].phrases)&&
     atomic_load_explicit(&a->readers,memory_order_relaxed)<UINT32_MAX){
   atomic_fetch_add_explicit(&a->readers,1,memory_order_relaxed);hold->analysis[i]=a;
  }else{out->deck[i].wave.columns=NULL;out->deck[i].grid=NULL;out->deck[i].phrases=NULL;}
 }
 memcpy(out->notice, p->notice, sizeof out->notice);
 out->notice_at_ms = p->notice_at; out->notice_seq = p->notice_seq;
 out->snapshot_revision=atomic_load_explicit(&p->revision,memory_order_acquire);
 out->master_intent=master_intent_locked(p);
 pthread_mutex_unlock(&p->publish_lock);
 if(!observation_source_matches(out->deck,&out->master_intent,&actual))actual=(struct xz_master_observation){.deck=XZ_MASTER_UNKNOWN};
 out->master_actual=actual;
 if(p->master_observer)for(int i=0;i<2;i++){
  struct xz_extra_deck *v=&out->deck[i];v->master=v->loaded&&actual.deck==i+2;
  v->master_scope=v->master?XZ_EXTRA_MASTER_SCOPE_SOFTWARE|XZ_EXTRA_MASTER_SCOPE_NATIVE:0;
  if(v->sync.requested){
   if(!authority_same(&actual,&tempo_view[i])){
    v->sync.tempo_matched=0;v->sync.locked=0;v->sync.correction_ppm=0;
   }
   v->sync.quantum_unknown=v->quantize&&!v->quantize_den;
   if(actual.deck<0||v->sync.master_deck!=actual.deck){
    v->sync.locked=0;v->sync.correction_ppm=0;v->sync.tempo_matched=0;v->sync.master_paused=0;
    if(v->sync.source!=XZ_EXTRA_SYNC_SOURCE_EMERGENCY)v->sync.source=actual.deck==XZ_MASTER_NONE?XZ_EXTRA_SYNC_SOURCE_NONE:XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST;
   }
   v->sync.master_deck=actual.deck>=0?actual.deck:-1;
   v->sync.master_scope=actual.deck<0?0:actual.deck<2?XZ_EXTRA_MASTER_SCOPE_NATIVE:XZ_EXTRA_MASTER_SCOPE_NATIVE|XZ_EXTRA_MASTER_SCOPE_SOFTWARE;
   if(actual.deck<0)v->sync.reason=actual.deck==XZ_MASTER_EXTERNAL?XZ_EXTRA_SYNC_NATIVE_MASTER_UNSUPPORTED:XZ_EXTRA_SYNC_WAIT_MASTER;
  }
 }
 return 1;
}
int xz_xp_worker_load(struct xz_xp_players *p,struct xz_worker_load out[2]) {
 if(!p||!out||pthread_mutex_trylock(&p->publish_lock))return 0;
 unsigned active=atomic_load(&p->key_active);
 for(unsigned i=0;i<2;i++){out[i]=p->view[i].worker_load;out[i].key_active=!!(active&(1u<<i));}
 pthread_mutex_unlock(&p->publish_lock);return 1;
}
void xz_xp_read(struct xz_xp_players *p,struct xz_extra_decks *out){(void)read_view(p,out,NULL);}
int xz_xp_read_held(struct xz_xp_players *p,struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){
 return hold?read_view(p,out,hold):0;
}
void xz_xp_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){
 if(!hold)return;
 for(unsigned i=0;i<XZ_EXTRA_DECKS;i++){
  struct analysis *a=hold->analysis[i];hold->analysis[i]=NULL;
  if(out){out->deck[i].wave.columns=NULL;out->deck[i].grid=NULL;out->deck[i].phrases=NULL;}
  if(a)atomic_fetch_sub_explicit(&a->readers,1,memory_order_release);
 }
}

enum xz_extra_wave_copy_result xz_xp_copy_wave(struct xz_xp_players *p, int deck,
 const struct xz_extra_wave_key *expected, uint32_t first, struct xz_extra_wave_chunk *out) {
 if(!p||!out||(unsigned)deck>=XZ_EXTRA_DECKS)return XZ_EXTRA_WAVE_COPY_INVALID;
 if(pthread_mutex_trylock(&p->publish_lock))return XZ_EXTRA_WAVE_COPY_BUSY;
 const struct xz_extra_deck *v=&p->view[deck];
 enum xz_extra_wave_copy_result result=XZ_EXTRA_WAVE_COPY_OK;
 struct xz_extra_wave_key key={0};
 key.media_generation=v->timeline.media_generation;key.route_epoch=v->timeline.route_epoch;
 key.load_revision=v->timeline.load_revision;key.source=v->source;
 key.column_count=v->wave.count;key.span_ms=v->wave.span_ms;key.normalization=v->wave.normalization;
 if(!v->loaded||!(v->known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE))||
    !v->wave.columns||!key.column_count||!key.span_ms)
  result=expected?XZ_EXTRA_WAVE_COPY_CHANGED:XZ_EXTRA_WAVE_COPY_ABSENT;
 else if(expected&&(expected->media_generation!=key.media_generation||expected->route_epoch!=key.route_epoch||
  expected->load_revision!=key.load_revision||expected->source!=key.source||
  expected->column_count!=key.column_count||expected->span_ms!=key.span_ms||expected->normalization!=key.normalization))
  result=XZ_EXTRA_WAVE_COPY_CHANGED;
 else if(first>key.column_count)result=XZ_EXTRA_WAVE_COPY_INVALID;
 if(result==XZ_EXTRA_WAVE_COPY_OK){
  uint32_t count=key.column_count-first;
  if(count>XZ_EXTRA_WAVE_CHUNK_COLUMNS)count=XZ_EXTRA_WAVE_CHUNK_COLUMNS;
  out->key=key;out->first=first;out->count=count;
  if(count)memcpy(out->columns,v->wave.columns+first,count*sizeof out->columns[0]);
 }
 pthread_mutex_unlock(&p->publish_lock);
 return result;
}

void xz_xp_debug(struct xz_xp_players *p, int index, struct xz_xp_debug *out) {
 const struct deck *d = &p->deck[index];
 *out = (struct xz_xp_debug){d->state, d->pos >> 32, d->cue, d->generation, d->r->rate, d->retired_count,
                             speed(d, p->env.now_ms()), d->loop.in, d->loop.out, d->loop.active,
                             d->loop.edit, d->tempo_range, d->tempo_reset,d->scratch.target>>32};
}

struct xz_xp_players *xz_xp_create(const struct xz_xp_env *env) {
 if (!env || !env->sink.link || !env->sink.submit || !env->sink.flush || !env->sink.position || !env->sink.transition || !env->now_ms) return NULL;
 struct xz_xp_players *p = calloc(1, sizeof *p);
 if (!p) return NULL;
 /* Pre-fault all anonymous mmap pages (including emergency PCM buffers) so RT deck workers never fault behind mmap_sem. */
 prefault_pages(p, sizeof *p);
 p->env = *env;
#ifdef XZ_XP_SERVICE_PROOF
 uint32_t sp_id=atomic_fetch_add(&sp_instance,1)+1;
 if(!sp_id)sp_id=atomic_fetch_add(&sp_instance,1)+1;
#endif
 int mutexes = 0;
 if (xz_mutex_init(&p->publish_lock)) { free(p); return NULL; }
 if (xz_mutex_init(&p->loader_lock)) { pthread_mutex_destroy(&p->publish_lock); free(p); return NULL; }
 for (int i = 0; i < XZ_EXTRA_DECKS; ++i) {
  atomic_init(&p->loader_ready[i], 0);
  atomic_init(&p->loader_cancel[i], 0);
  atomic_init(&p->loader_dropped[i], 0);
 }
 for (; mutexes < XZ_EXTRA_DECKS; ++mutexes) {
  struct deck *d = &p->deck[mutexes];
  d->settings=(struct xz_performance_settings){.revision=1,.jump=xz_jump_defaults()};
  d->index = mutexes; d->generation = XZ_USB_INITIAL_GENERATION;
  d->tempo_range = 10;
  d->sync.master_deck=-1;
  d->active_pad = d->slip_pad = -1;
  d->vinyl = !!env->start_in_vinyl; d->quantize = !!env->start_with_quantize; d->remain = 0;
  d->auto_cue = 1; d->loop_pad = -1;
  d->mode_target[0]=d->quantize;d->mode_target[1]=d->remain;d->mode_target[2]=d->auto_cue;
  xz_stretch_reset(&d->stretch);key_history_reset(d);
  for(unsigned i=0;i<XZ_XP_STEMS;i++)d->stem.applied[i]=d->stem.heard[i]=1;
  atomic_init(&d->published_state, XZ_XP_EMPTY);
  atomic_init(&d->published_playing, 0);
  atomic_init(&d->vinyl_level,0);
  atomic_init(&d->vinyl_level_physical,0);
  if (!(d->r = calloc(1, sizeof *d->r)) || xz_mutex_init(&d->queue_lock)) { free(d->r); break; }
  prefault_pages(d->r, sizeof *d->r);
  d->r->preread = &d->preread; d->r->media_at = d->r->slot = -1;
 }
 if (mutexes < XZ_EXTRA_DECKS) {
  while (mutexes--) { pthread_mutex_destroy(&p->deck[mutexes].queue_lock); free(p->deck[mutexes].r); }
  pthread_mutex_destroy(&p->loader_lock);
  pthread_mutex_destroy(&p->publish_lock); free(p); return NULL;
 }
#ifdef XZ_XP_SERVICE_PROOF
 unsigned sp_free=0;p->sp_id=sp_id;
 p->sp_enabled=atomic_compare_exchange_strong(&sp_owner,&sp_free,sp_id);
#endif
 SP_ONLY(for(int i=0;i<XZ_EXTRA_DECKS;i++){
  struct deck *d=&p->deck[i];d->sp.current[XP_SP_CURRENT_INSTANCE]=sp_id;d->r->sp=&d->sp;d->r->sp_clock=env->now_ms;
  for(unsigned op=0;op<XP_SP_OPS;op++)d->sp.current[XP_SP_CURRENT_WORDS+op*8]=XP_SP_UNKNOWN;
  struct xp_sp_deck_wire *w=&xz_mods_xp_service_proof_v1.deck[i];
  for(unsigned j=0;j<XP_SP_COUNTER_WORDS;j++)atomic_store(&w->counter[j],0);
  uint32_t zero[XP_SP_LATCH_WORDS]={0};
  sp_publish(&w->current.seq,w->current.word,d->sp.current,XP_SP_CURRENT_WORDS+XP_SP_SERVICE_WORDS);
  sp_publish(&w->latest.seq,w->latest.word,zero,XP_SP_INPUT_WORDS);sp_publish(&w->last_refusal.seq,w->last_refusal.word,zero,XP_SP_INPUT_WORDS);
  for(unsigned h=0;h<XP_SP_HISTORY;h++)sp_publish(&w->history[h].seq,w->history[h].word,zero,XP_SP_HISTORY_WORDS);
  sp_publish(&w->first.seq,w->first.word,zero,XP_SP_LATCH_WORDS);
  sp_publish(&w->previous.seq,w->previous.word,zero,XP_SP_LATCH_WORDS);
 });
 atomic_init(&p->key_active,0);
 atomic_init(&p->quit, 0);
 atomic_init(&p->preread_retired, NULL);
 atomic_init(&p->revision,0);
 atomic_init(&p->sync_master,-1);atomic_init(&p->sync_requests,0);
 atomic_init(&p->sync_choice_epoch,1);atomic_init(&p->sync_grid,0);
 atomic_init(&p->load_lock,0);
 /* Default TOUCH preserves instant PLAY start + default VINYL PAUSE brake before stock UTILITY is polled.
    On hardware, extra_decks.c stock_vinyl_poll() immediately reads stock PlayEngine's live UTILITY mode. */
 atomic_init(&p->vinyl_speed_mode,XZ_XP_VINYL_SPEED_TOUCH);
 atomic_init(&p->native_intent,XZ_MASTER_NONE);atomic_init(&p->explicit_intent,0);p->master_admitted=1;
 for(int i=0;i<XZ_EXTRA_DECKS;i++)p->view[i].jog_content_epoch=advance_jog_content_epoch(i);
 return p;
}
void xz_xp_set_start_remain(struct xz_xp_players *p, int on) {
 if (!p || p->threads || p->loader_running) return;
 for (int i = 0; i < XZ_EXTRA_DECKS; ++i) {
  p->deck[i].remain = !!on;
  p->deck[i].mode_target[1] = !!on;
 }
}

static void pause_ms(unsigned ms) { struct timespec t = {0, (long)ms * 1000000L}; nanosleep(&t, NULL); }
/* Each deck worker's late turns, quoted by the dropout line (late_trail.h). */
struct xz_late_trail xz_extra_late_trail[XZ_EXTRA_DECKS];
struct xz_turn_trail xz_extra_turn_trail[XZ_EXTRA_DECKS];
static void *worker(void *arg) {
 const struct worker *w = arg;
 struct xz_late_trail *late = &xz_extra_late_trail[w->index];
 prefault_stack();
#if defined(__arm__) && defined(__ARM_FP)
 {
  unsigned fpscr;
  __asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
  fpscr |= 1u << 24;
  __asm__ volatile("vmsr fpscr, %0" : : "r"(fpscr));
 }
#endif
 if (w->p->env.worker_enter) w->p->env.worker_enter(w->index);
 while (!atomic_load(&w->p->quit)) {
  struct deck *turn_deck = &w->p->deck[w->index];
  uint64_t turn_from = turn_deck->submitted;
  turn_deck->trace_flags = 64u; turn_deck->trace_lead = 0xffffu;
  turn_deck->trace_render = 0; turn_deck->trace_submit = -1; turn_deck->trace_rate = 0;
  unsigned turn_bits = turn_deck->pending ? 1u : 0u;
  xz_xp_step(w->p, w->index);
  turn_bits |= (turn_deck->ramp.active ? 2u : 0u) | (turn_deck->search ? 4u : 0u) | (turn_deck->scratch.count ? 8u : 0u) |
               (turn_deck->emergency.active ? 16u : 0u) |
               (turn_deck->state != XZ_XP_SCRATCHING && turn_deck->r && turn_deck->pos >> 32 >= turn_deck->r->frames ? 32u : 0u) |
               (turn_deck->loop.active ? 64u : 0u) |
               (turn_deck->need_flush ? 128u : 0u);
  xz_turn_note(&xz_extra_turn_trail[w->index], turn_deck->submitted >= turn_from ? (uint32_t)(turn_deck->submitted - turn_from) : 0xffffu,
               turn_deck->trace_lead, turn_deck->trace_flags, (unsigned)turn_deck->state, (unsigned)turn_deck->trace_render,
               turn_deck->trace_submit, turn_deck->trace_rate, turn_bits);
  /* Without the route a deck only waits for it; a cable-less XZ should not pay for the players. */
  unsigned ms = streaming(w->p->deck[w->index].state) ? 2 : w->p->env.sink.link(w->p->env.sink.ctx) ? 5 : 20;
  if (ms == 2) xz_late_worked(late, 3000u, 3000u); else late->primed = 0;
  pause_ms(ms);
  if (ms == 2) xz_late_woke(late, 2000u);
 }
 return NULL;
}

int xz_xp_start(struct xz_xp_players *p) {
 if (!p || p->threads || p->loader_running) return -1;
 SP_ONLY(for(unsigned i=0;i<2;i++)atomic_fetch_add(&xz_mods_xp_service_proof_v1.deck[i].counter[XP_SP_COUNTER_START_REQUESTS],1));
 atomic_store(&p->quit, 0);
 /* Start the normal-priority background loader before the RT deck workers so loads never block audio. Placed like
    every other worker (xz_thread.c), off the display's core: the deck workers free memory it allocated and take
    loader_lock, and a loader preempted there holds an allocator or queue lock for as long as the display runs. */
 p->loader_running = 1;
 if (XZ_WORKER_CREATE(&p->loader_thread, loader_worker, p)) {
  p->loader_running = 0;
  return -1;
 }
 for (; p->threads < XZ_EXTRA_DECKS; ++p->threads)
{
  p->worker[p->threads] = (struct worker){p, p->threads};
  if (XZ_THREAD_CREATE(&p->thread[p->threads], worker, &p->worker[p->threads])) { xz_xp_stop(p); return -1; }
 }
 return 0;
}

void xz_xp_stop(struct xz_xp_players *p) {
 if (!p) return;
 SP_ONLY(for(unsigned i=0;i<2;i++)atomic_fetch_add(&xz_mods_xp_service_proof_v1.deck[i].counter[XP_SP_COUNTER_STOP_REQUESTS],1));
 atomic_store(&p->quit, 1);
 xz_wake_set(&p->loader_wake);
 while (p->threads) pthread_join(p->thread[--p->threads], NULL);
 if (p->loader_running) {
  xz_wake_set(&p->loader_wake);
  pthread_join(p->loader_thread, NULL);
  p->loader_running = 0;
 }
 for (int i = 0; i < XZ_EXTRA_DECKS; ++i) {
  if (p->loader_has_req[i]) {
   xz_extra_order_release(p->loader_req[i].event.load.order);
   p->loader_has_req[i] = 0;
  }
  free_prepared_load(p->loader_done[i]);
  p->loader_done[i] = NULL;
  p->loader_abort_count[i] = 0;
  atomic_store_explicit(&p->loader_ready[i], 0, memory_order_release);
 }
 xz_stem_media_close_list(p->loader_dispose); p->loader_dispose = NULL;
 free_prepared_load_list(p->loader_free_res); p->loader_free_res = NULL;
 free_analysis_list(p->loader_free_analysis); p->loader_free_analysis = NULL;
 loader_flush_releases(p);
 if(p->ram.retire)for(unsigned i=0;i<XZ_EXTRA_DECKS;i++){
  struct deck *d=&p->deck[i];retire_reader(p,d);d->state=XZ_XP_EMPTY;
  publish(p,d,p->env.now_ms());
 }
 preread_collect(p); /* no loader any more: this thread stands in for it */
}

void xz_xp_destroy(struct xz_xp_players *p) {
 if (!p) return;
 xz_xp_stop(p);
 for (int i = 0; i < XZ_EXTRA_DECKS; ++i) {
  struct deck *d = &p->deck[i];
  xz_extra_order_release(d->order);
  for(unsigned q=0;q<d->count;q++){struct xz_extra_deck_event *e=&d->queue[(d->head+q)%QUEUE_SLOTS].event;if(e->kind==XZ_EXTRA_IN_LOAD)xz_extra_order_release(e->load.order);}
  retire_reader(p,d);
  /* Teardown is off callback threads and cannot invalidate an outstanding hold.
     The owner has stopped new reads before destruction; release needs no p. */
  while(d->analysis&&atomic_load_explicit(&d->analysis->readers,memory_order_acquire))pause_ms(1);
  free_analysis(d->analysis);
  for (unsigned k = 0; k < d->retired_count; ++k){
   while(atomic_load_explicit(&d->retired[k].a->readers,memory_order_acquire))pause_ms(1);
   free_analysis(d->retired[k].a);
  }
  while (d->retired_overflow) {
   struct analysis *ov = d->retired_overflow;
   d->retired_overflow = ov->dispose_next;
   ov->dispose_next = NULL;
   while(atomic_load_explicit(&ov->readers,memory_order_acquire))pause_ms(1);
   free_analysis(ov);
  }
  pthread_mutex_destroy(&d->queue_lock);
  free(d->r);
 }
 preread_collect(p);
 for (int i = 0; i < XZ_EXTRA_DECKS; ++i) free(p->deck[i].preread.pcm);
#ifdef XZ_XP_SERVICE_PROOF
 if(p->sp_enabled)atomic_store(&sp_owner,0);
#endif
 pthread_mutex_destroy(&p->loader_lock);
 pthread_mutex_destroy(&p->publish_lock);
 free(p);
}
