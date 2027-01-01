/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "overcue.h"
#include "foreign_stems.h"
#include "stem_media.h"
#include "../ram/lowzone.h"
#include "overcue_flat.h"
#include "../usb_stick.h"
#include "../clock_compat.h"
#include "../xz_wake.h"
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__linux__) && defined(__arm__)
#include <sched.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#endif

#define WINDOW XZ_OC_WINDOW_FRAMES
#define CAPTURE 2048u
#define SEARCH 8192
/* At 44.1 kHz: <=2.90 ms fades. Decks 1/2 hold a muted mix for as long as the worker can still decode the part
   (after a jump, just after a load, that can take longer than any fixed time: the stick is busy with the tracks). The
   1.5 s limit is for stems that may never come: a RAM copy that was refused, and on decks 3/4 a track not lined up yet or
   a store the pool has no room for (they have no windows). Decks 3/4 lined up and with a store hold like decks 1/2: a muted
   stem came back 1.5 s after a jump there, and only there. */
#define STARVE_RAMP_FRAMES 128u
#define STARVE_UNITY_AFTER_MS 1500u
/* A block this far from the last one is a jump (hot cue, beat jump, search), not play, jog or the time-stretcher. */
#define JUMP_FRAMES 16384
/* Prepared frames a window keeps ahead of playback, in the playing direction. */
#define HEADROOM 72000
/* Consecutive same-direction blocks before reverse playback moves the windows. */
#define DIRECTION_BLOCKS 4
int xz_oc_worker_schedule(void){
#if defined(__linux__) && defined(__arm__)
    if(sysconf(_SC_NPROCESSORS_ONLN)<4)return -1;
    cpu_set_t mask;CPU_ZERO(&mask);CPU_SET(0,&mask);CPU_SET(2,&mask); /* core 1 is the display core, 97% real-time */
    struct sched_param priority={0};
    if(pthread_setschedparam(pthread_self(),SCHED_OTHER,&priority))return -1;
    if(pthread_setaffinity_np(pthread_self(),sizeof(mask),&mask))return -1;
    /* Last in line on the two worker cores (this thread only). At the player's own priority the stem workers
       shared core 0 evenly with the exFAT helper, which serves every track load, and with telnet. */
    setpriority(PRIO_PROCESS,0,10);
    prctl(PR_SET_NAME,"XZStemWorker",0,0,0);
#endif
    return 0;
}
/* This worker's deck plays and is about to run out of stems, or has none: just after a jump. A page takes 6 to 7 ms to
   decode, and last in line on cores 0 and 2 beside four playing decks it took 250 to 300 ms, nearly all of it waiting for a
   core (unit, 2026-12-28; the stick was 30 ms of it), so a deck with a stem muted was silent for up to 2.5 s after a jump.
   Core 3 has the stock audio thread alone, FIFO 99, and is about 60 % idle: until the deck has its seconds the worker runs
   there, where that thread takes the core from it at any moment. The core has to be said: the kernel's balancer moves no
   thread this light, and with core 3 merely allowed nothing changed. The caller asks for this once per change. */
#define HURRY_NICE 0
static void xz_oc_worker_hurry(int on){
#if defined(__linux__) && defined(__arm__)
    cpu_set_t mask;CPU_ZERO(&mask);
    if(on)CPU_SET(3,&mask);else{CPU_SET(0,&mask);CPU_SET(2,&mask);}
    setpriority(PRIO_PROCESS,0,on?HURRY_NICE:10);
    (void)pthread_setaffinity_np(pthread_self(),sizeof(mask),&mask);
#else
    (void)on;
#endif
}
struct window { int64_t first; float *pcm[3]; unsigned masks; int access, valid; };
/* Worker only: one time without stems at the playhead of a playing deck, from when the worker sees it to when it is over.
   What the audio thread counted of it is in frames it played without the stems (starve_last_frames): no clock is read there. */
struct stem_wait {
    int on, jump, taken;          /* it runs; it began within a second of a jump; the playhead's segment had no memory yet */
    uint32_t began_ms, runs_idle; /* runs_idle: starve_runs when the deck last had its stems */
    uint32_t seen_frames;         /* frames already played without stems when the worker saw it */
    uint32_t first_ms, stick_ms, stick_bytes, steps; /* until the first chunk was built; of that in reads; chunks built in all */
    uint32_t stick_ms_0, stick_bytes_0;
    uint32_t store_ms;            /* how long the deck's store had been there when the worker saw it: less than seen_ms, and it waited for the store */
    int32_t aimed_frames;         /* how far ahead of the playhead the first chunk was begun (xz_oc_flat_aim) */
    uint8_t sum, minus;
    uint8_t did; uint32_t did_ms, did_cpu_ms; /* the longest single thing the worker did before it saw the wait: what, how long, its own CPU time in it */
    uint32_t cpu_0, first_cpu_ms;            /* the worker's own CPU time in first_ms */
};
/* Worker only: the things that can keep a worker from looking at its deck. One at a time; a page's read, decoding and hash
   are told by the file (xz_oc_file note) and end with the thing they are part of. */
enum { DO_LOOK, DO_SLEEP, DO_ALIGN, DO_CHECK, DO_STORE, DO_EXTENT, DO_READERS, DO_PAGE_READ, DO_PAGE_DECODE, DO_PAGE_HASH, DO_AHEAD, DO_TRACK_HASH, DO_WINDOW, DO_KINDS };
static const char *const doing_name[DO_KINDS]={"look","sleep","align","check","store","extent","readers","page_read","page_decode","page_hash","read_ahead","track_hash","window"};
struct stem_doing { uint8_t now, outer, worst; uint32_t at_ms, at_cpu_ms, worst_ms, worst_cpu_ms; };
/* The deck's own audio, as the audio thread sees it, for lining the stems up: blocks of the track at their source
   positions. Without key lock the blocks follow each other. With MASTER TEMPO on, the stock time-stretcher reads the
   track in its own pattern, and a capture that began again at every block that did not continue the last one never
   held more than one block (unit, r199, both decks: 280 frames, never the 1024 an estimate needs, so prepared stems
   never lined up while key lock was on, and the deck played its full mix as if the stem controls did nothing).
   Blocks are kept by position instead: up to CAPTURE_RUNS runs, all within CAPTURE_SPAN frames, and the estimate
   correlates each run at its own place. A block that continues the newest run extends it; one already held adds
   nothing; one elsewhere in the span opens a run. Blocks outside the span are counted: CAPTURE_STRAY of them in a row
   (the deck moved: a seek, a jump) and the capture begins again there. */
#define CAPTURE_RUNS 32u
#define CAPTURE_SPAN 22050
#define CAPTURE_STRAY 8u
struct capture_run { int64_t position; uint32_t at, count; };
struct deck_capture {
    size_t count;            /* frames held, all runs */
    int64_t low, high;       /* the runs' span: [low, high) */
    unsigned runs, stray;
    struct capture_run run[CAPTURE_RUNS];
    float pcm[CAPTURE*2];
};
/* The capture is one run of `frames` frames from `position`, already in pcm (the track file's decode). */
static void capture_whole(struct deck_capture *c,int64_t position,size_t frames){
    __atomic_store_n(&c->runs,1u,__ATOMIC_RELAXED);c->stray=0;
    __atomic_store_n(&c->count,frames,__ATOMIC_RELAXED);
    __atomic_store_n(&c->low,position,__ATOMIC_RELAXED);
    __atomic_store_n(&c->high,position+(int64_t)frames,__ATOMIC_RELAXED);
    c->run[0]=(struct capture_run){position,0,(uint32_t)frames};
}
/* Audio thread, holding the capture (its state 1): one block of the deck's track. */
static void capture_add(struct deck_capture *c,const float *pcm,size_t frames,int64_t position){
    size_t cur_count=__atomic_load_n(&c->count,__ATOMIC_RELAXED);
    unsigned cur_runs=__atomic_load_n(&c->runs,__ATOMIC_RELAXED);
    if(!cur_count){cur_runs=0;__atomic_store_n(&c->runs,0u,__ATOMIC_RELAXED);}
    if(cur_count>=CAPTURE||!frames)return;
    int64_t end=position+(int64_t)frames;
    if(cur_runs){
        int64_t cur_low=__atomic_load_n(&c->low,__ATOMIC_RELAXED);
        int64_t cur_high=__atomic_load_n(&c->high,__ATOMIC_RELAXED);
        struct capture_run *last=&c->run[cur_runs-1];
        int64_t last_end=last->position+(int64_t)last->count;
        if(position>=last->position&&position<=last_end&&end>last_end&&last->at+last->count==cur_count){
            size_t skip=(size_t)(last_end-position),n=frames-skip;
            if(n>CAPTURE-cur_count)n=CAPTURE-cur_count;
            memcpy(c->pcm+cur_count*2,pcm+skip*2,n*2*sizeof(float));
            last->count+=(uint32_t)n;
            __atomic_store_n(&c->count,cur_count+n,__ATOMIC_RELAXED);
            if(last_end+(int64_t)n>cur_high)__atomic_store_n(&c->high,last_end+(int64_t)n,__ATOMIC_RELAXED);
            c->stray=0;return;
        }
        for(unsigned k=0;k<cur_runs;k++)
            if(position>=c->run[k].position&&end<=c->run[k].position+(int64_t)c->run[k].count){c->stray=0;return;}
        int64_t low=position<cur_low?position:cur_low,high=end>cur_high?end:cur_high;
        if(high-low<=CAPTURE_SPAN){
            if(cur_runs>=CAPTURE_RUNS)return;
            size_t n=frames;if(n>CAPTURE-cur_count)n=CAPTURE-cur_count;
            memcpy(c->pcm+cur_count*2,pcm,n*2*sizeof(float));
            c->run[cur_runs]=(struct capture_run){position,(uint32_t)cur_count,(uint32_t)n};
            __atomic_store_n(&c->runs,cur_runs+1u,__ATOMIC_RELAXED);
            __atomic_store_n(&c->count,cur_count+n,__ATOMIC_RELAXED);
            __atomic_store_n(&c->low,low,__ATOMIC_RELAXED);
            if(position+(int64_t)n>cur_high)__atomic_store_n(&c->high,position+(int64_t)n,__ATOMIC_RELAXED);
            c->stray=0;return;
        }
        if(++c->stray<CAPTURE_STRAY)return;
    }
    size_t n=frames<CAPTURE?frames:CAPTURE;
    memcpy(c->pcm,pcm,n*2*sizeof(float));
    c->run[0]=(struct capture_run){position,0,(uint32_t)n};
    __atomic_store_n(&c->runs,1u,__ATOMIC_RELAXED);
    __atomic_store_n(&c->count,n,__ATOMIC_RELAXED);
    __atomic_store_n(&c->low,position,__ATOMIC_RELAXED);
    __atomic_store_n(&c->high,position+(int64_t)n,__ATOMIC_RELAXED);
    c->stray=0;
}
#define MIX_CACHE_FRAMES 512u
/* Per planned single: where it lies in a chunk's base (overcue_flat.h layout), and its gain. */
struct flat_render {float source,gain[3];size_t single[3];unsigned count;};
/* Audio thread only. With MASTER TEMPO off the stock player asks for its track a frame at a time, 55,000 times a second and
   deck, and each call worked everything out again: 2,100 to 2,700 instructions, half of core 3 for two decks with a stem
   muted (unit, 2026-12-28). What the last full pass found is kept here, for blocks inside the same chunk at the same
   levels. xz_oc_stream_mix_again uses it, or says that the full pass is needed. */
enum mix_kind { MIX_FULL, MIX_STORE, MIX_HELD, MIX_TRACK }; /* stems of the store; the share every stem has; every stem at 100 % */
#define MIX_NEWS_FRAMES 64u /* how old the position the worker reads may be */
struct mix_fast {
    enum mix_kind kind;
    uint32_t level[4];
    uint32_t low, count;           /* deck frames of the chunk */
    const struct xz_oc_flat *flat; /* NULL: no store */
    int16_t *const *slot; const int16_t *extent, *base; const uint8_t *ready;
    struct xz_oc_need need;        /* MIX_STORE: the stems it uses; else what a mix from the store would need */
    uint8_t sum;                   /* MIX_STORE of the track less a stem: the stems of the sum, which goes before it; else 0 */
    int minus_ok, built;           /* as it was then; built: the chunk had what the mix needs, and has to now, or not to, as then */
    int64_t said;                  /* the position last told to the worker */
    uint32_t held_most;            /* MIX_HELD: frames after which the share gives way to the track */
    struct flat_render render;
};
struct mix_frame {int64_t position,window_first;uint32_t epoch;float native[2],raw[2],mixed[2];};
static int window_acquire(struct window *w){
    int readers=__atomic_load_n(&w->access,__ATOMIC_ACQUIRE);
    for(int attempt=0;attempt<3&&readers>=0;attempt++)
        if(__atomic_compare_exchange_n(&w->access,&readers,readers+1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return 1;
    return 0;
}
static void window_release(struct window *w){__atomic_fetch_sub(&w->access,1,__ATOMIC_RELEASE);}

struct xz_oc_stream {
    struct xz_oc_assets assets;
    struct xz_foreign_stems *foreign;
    unsigned role_count, source_rate;
    uint32_t rate;
    pthread_t worker;
    /* Set by whoever gives the worker something new to do (worker_rest): the audio thread for a jump, other levels or
       a full capture, the engine for the rest. Lock-free, one system call, never for a block that just follows. */
    struct xz_wake wake;
    int running, published, state, capture_state;
    int64_t desired, previous_position;
    struct deck_capture capture; /* audio thread while capture_state is 1, else the worker */
    /* Audio thread writes, the worker's wait log reads (racy, diagnostics only): the last blocks seen. */
    int64_t seen_position[8]; uint32_t seen_frames[8], seen_count;
    struct window window[4];
    void *window_block; size_t window_block_bytes; /* the unit: one mapping behind every window buffer (lazy) */
    size_t window_bytes; /* atomic: bytes currently allocated for window buffers (0 until first window refill) */
    int loop_published;
    int32_t loop_start;
    int starved, starve_fallback; /* enum xz_oc_starvation, audio-thread writer */
    uint32_t starve_frames, starve_last_frames, starve_max_frames, starve_runs;
    float held_source, last_output[2];
    int last_output_valid;
    double offset, scale;
    uint64_t published_offset, published_scale;
    int published_ready;
    int confirmations, attempts;
    int reverse, direction_run; /* audio-thread writer */
    int64_t last_position;
    float score;
    uint32_t blocks, misses;
    uint32_t previous_levels[4], request_masks;
    uint32_t mix_cache_busy,mix_cache_epoch,mix_cache_levels[4];
    /* Segmented store (overcue_flat.h). `flat` is published once by the worker and stays until close; its segments
       come and go with the stem pool's grant. */
    struct xz_oc_flat *flat;
    int flat_policy, flat_failed;
    int flat_released; /* worker only: the store holds and has built the whole track (the name predates segments) */
    int flat_yielding; /* worker only: the grant takes the playhead's segments; the windows come up first */
    int flat_stepped;  /* worker only: the last store pass built a chunk */
    int ram_only, pinned, pin_tried, waiting_ram, flat_active; /* flat_active: audio thread only */
    int store_first; /* worker only: build the store from the stem files, no compressed RAM copy */
    uint32_t flat_refused_ms; int flat_refusal_said; /* worker only */
    uint32_t pin_retry_ms;
    uint32_t flat_chunks_now, flat_built_now;
    uint32_t flat_retry_ms, flat_began_ms, flat_took_ms, flat_service_ms;
    int engaged; uint32_t released_ms; /* engine writes: a stem level is off unity; when they last all returned to it */
    uint32_t anchor_count; int32_t anchor[XZ_OC_FLAT_ANCHORS - 1]; /* engine writes: deck frames to keep ready */
    uint8_t klass; uint32_t order; /* worker only: the pool class asked for, and the claim taken when it last rose */
    uint32_t store_held, store_grant, store_need, store_class, store_lead_ms, store_behind_ms; /* worker writes */
    int stems_whole; /* worker writes: the stems need nothing more from the stick (whole store, or a RAM copy) */
    /* A stick that goes (xz_oc_stream_source_gone): lock-free FIFO queue so simultaneous multi-stick/hub
       releases never overwrite an unanswered request. */
    struct { char prefix[192]; xz_oc_gone_done done; uint32_t token, ready; } gone_q[8];
    uint32_t gone_asked;
    uint32_t gone_seen; /* worker, then close: the last request answered */
    int source_gone; /* worker only: 1 the files are closed and the whole store plays on (KEPT); 2 the stems ended */
    int files_closed; /* worker only */
    char gone_why[96]; /* worker only */
    char source[1024]; /* the track's path, for the stick it is on */
    /* Worker writes, any thread reads (xz_oc_stream_diag): where the worker is, since when, and what the
       alignment estimates gave. Diagnostics only. */
    int diag_phase; uint32_t diag_since_ms, diag_said_ms, diag_estimates, diag_missing, diag_weak; float diag_best;
    /* A live stream (xz_oc_stream_open_live): the stems come from a page source, not from files. Store only. */
    int live;
    const struct xz_oc_page_source *live_source; void *live_context;
    size_t ram_bytes; /* worker writes, any thread reads */
    /* A live stream lines up from the track file while the deck does not play (file_align, worker only): 0 not
       tried yet, 1 trying, 2 lined up from it, -1 not for this track (the playing deck lines it up). */
    int file_align; unsigned file_try; uint32_t file_at_ms; int64_t file_base;
    /* A prepared stream lines up from the track file the same way, once the runtime has said how long the stock
       reader's track is (xz_oc_stream_track_frames: atomic, set once). Never set (tests): the playing deck only. */
    int file_ready;
    int64_t file_shift; /* deck frame f is file frame f - file_shift (the stock reader's length minus the file's) */
    struct xz_stem_media *media; uint64_t deck_frames;
    int aligned_from; /* enum xz_oc_aligned_from, worker writes */
    int32_t checked_milli; /* worker writes (atomic): the playing deck's offset in 1/1000 deck frames */
    /* The playing deck's check of a file's alignment: the audio thread fills verify[] while verify_wanted. */
    int verify_wanted, verify_state; /* atomics: verify_state 0 wanted, 1 the audio thread captures, 2 full */
    struct deck_capture verify;
    unsigned verify_tries; int verify_differed; double verify_other; /* worker only */
    /* A software deck's stream (xz_oc_stream_open_owned): the deck reads its track through owned_media's own decode, so
       the track file is the deck's audio, frame for frame. Store only, as a live stream, but with a prepared stream's
       rules for a part the store does not hold. Set before the worker starts. */
    int owned, owned_media;
    uint32_t step_ms[2]; /* worker only: how long the last two chunks took. Two chunks share a page, so the longer one is a chunk's cost */
    /* Worker only: the same for chunks built while the deck had nothing at its playhead: [1] those whose pages were in memory,
       [0] those read from the stick; and how many of each there were (out_cost). */
    uint32_t out_step_ms[2][2], out_steps[2];
    int64_t moved_at; uint32_t moved_ms; /* worker only: the deck's position last seen, and when it last changed */
    int short_flag, yield_next; /* worker only: counted in live_short; the next pass yields to a deck that is short */
    int onair_flag; /* worker only: counted in onair_short */
    int critical_flag; /* worker only: counted in onair_critical */
    /* Track minus stem. need_word: what the levels in force need (struct xz_oc_need, a byte each), the audio thread's; 0 until
       it has asked. minus_ok: the deck's own audio is the sum of the stems, at the place the store has them; the worker's. */
    uint32_t need_word; int minus_ok, lossless;
    int turn; uint32_t turn_ms; /* worker only: holds one of onair_turns; since when it waits for one */
    int out_flag; uint32_t out_ms; /* worker only: counted in onair_out; since when the playhead's part is not built */
    struct stem_wait wait; /* worker only: where the time of that goes (STEM_WAIT) */
    void *probe; /* the window of address space its files ask the kernel's cache through (xz_oc_cache_has) */
    struct xz_oc_later later; int later_said; /* worker only: what its stick does when asked for later; said once */
    int patient, read_later; /* worker only: this pass of the store builds for later; a page of it is on its way from the stick */
    uint32_t keep_asked_ms;  /* worker only: when the piece that is on its way was asked for */
    struct stem_doing doing; /* worker only: what it is at, and the longest thing since the deck last had its stems */
    int urgent_flag; /* worker only: counted in stems_urgent */
    /* Worker only: the stems this mix needs, and those of mixes before it, that are held in memory packed (keep_ahead). */
    unsigned keep_roles, keep_old; int keep_said, keep_rest, keep_failed, keep_is_off, keep_holder; uint32_t keep_ms, keep_new_ms, near_most;
    int covered; /* worker only: the deck had stems at its playhead when this pass began to build (jumped_away) */
    int hurried; /* worker only: it runs on core 3 (xz_oc_worker_hurry) */
    int store_coming; /* the worker's: lined up and the store has its room, so a part that is missing will be built */
    /* Worker only: the playing deck's check runs, and gives way when the deck has no stems (check_gives_way). When the deck last
       jumped, for taking it up again. */
    int checking; uint32_t jump_ms;
    uint32_t check_wait_ms; /* worker only: when a full check capture began to wait for the store (check_waits) */
    /* Pages of stem files found damaged (single << 16 | page), under damaged_lock. */
    uint32_t damaged[32]; unsigned damaged_count;
    struct xz_oc_flat *retired; /* worker only: a store given up for a new alignment; freed at close (readers may hold it) */
    int deck_paused, pause_seen; /* engine writes (atomic): 1 while paused; pause_seen latches across resume. Beside fast, which every block looks at */
    struct mix_fast fast;
    struct mix_frame mix_cache[MIX_CACHE_FRAMES];
    int converted; /* xz_oc_stream_converted: atomic, set once */
};
static float sample(const float *pcm,size_t frames,double at,int channel){
    if(at<0||at>=(double)(frames-1))return 0;
    size_t i=(size_t)at;double fraction=at-(double)i;
    return (float)(((1-fraction)*pcm[i*2+(unsigned)channel]+fraction*pcm[(i+1)*2+(unsigned)channel]));
}
static unsigned stem_count(const struct xz_oc_stream *s){return s->role_count==4?4:3;}
/* A raw four-stem set (RAW4.md): four singles from files, no full mix; the singles add up to the track. */
static int raw_set(const struct xz_oc_stream *s){return !s->foreign&&!s->live&&s->assets.roles==4;}
static unsigned stem_rate(const struct xz_oc_stream *s){return s->source_rate?s->source_rate:XZ_OC_RATE;}
static uint64_t stem_frames(const struct xz_oc_stream *s){return s->foreign?xz_foreign_frames(s->foreign):s->assets.frames;}
unsigned xz_oc_stream_stem_count(const struct xz_oc_stream *s){return s?stem_count(s):3;}
const char *xz_oc_stream_format(const struct xz_oc_stream *s){
    if(s&&s->live)return "LIVE 3";
    if(!s||!s->foreign)return s&&raw_set(s)?"XZ RAW 4":"OVERCUE 3";
    return xz_foreign_format(s->foreign)==XZ_FOREIGN_AZ?"AZ MODS 4":stem_count(s)==4?"RX3 MODS 4":"RX3 MODS 3";
}
static int plan_levels(const float *levels,unsigned count,struct xz_oc_plan *out){
    if(!levels||!out||(count!=3&&count!=4))return -1;
    unsigned order[4]={0,1,2,3};
    for(unsigned i=0;i<count;i++)if(!isfinite(levels[i])||levels[i]<0||levels[i]>2)return -1;
    for(unsigned i=0;i<count;i++)for(unsigned j=i+1;j<count;j++)if(levels[order[j]]<levels[order[i]]){unsigned t=order[i];order[i]=order[j];order[j]=t;}
    *out=(struct xz_oc_plan){0};out->source=levels[order[0]];
    for(unsigned i=0;i+1<count;i++){
        out->gain[i]=levels[order[i+1]]-levels[order[i]];
        if(out->gain[i])for(unsigned j=i+1;j<count;j++)out->mask[i]|=1u<<order[j];
    }
    return 0;
}
int xz_oc_plan_levels(const float levels[3],struct xz_oc_plan *out){return plan_levels(levels,3,out);}
int xz_oc_plan_levels4(const float levels[4],struct xz_oc_plan *out){return plan_levels(levels,4,out);}
static unsigned plan_masks(const struct xz_oc_plan *p){return p->mask[0]|p->mask[1]<<4|p->mask[2]<<8;}
/* OverCue pairs are always mixed from the singles, as OverCue firmware 0.13.1+
 * does, so four-file and seven-file bundles share one path. The lowest stem is
 * never selected, so at most two singles are needed (three of a raw set's four): the deck's own audio carries that
 * stem's level for all of them. For a raw set, whose stems add up to the track, this is the sum of the four stems at
 * their levels, less one multiply-add, and with every stem at 100% the track's own samples. */
static int stream_plan(const struct xz_oc_stream *s,const float *levels,struct xz_oc_plan *out);
/* The mix that takes the fewest stems: the deck's own audio, the sum of all, at the level most stems have, and more or less
 * of the others. One stem muted: the track less that stem, one single to decode where the sum of the rest takes three. */
static struct xz_oc_need least_plan(const float *levels,unsigned count,int minus,struct xz_oc_plan *out){
    struct xz_oc_need need={0,0,0};
    float low=levels[0],base=levels[0];unsigned most=0,k=0;
    for(unsigned r=0;r<count;r++){
        unsigned same=0;
        for(unsigned i=0;i<count;i++)same+=levels[i]==levels[r];
        if(same>most||(same==most&&levels[r]>base)){most=same;base=levels[r];}
        if(levels[r]<low)low=levels[r];
    }
    for(unsigned r=0;r<count;r++)if(levels[r]>low)need.sum|=(uint8_t)(1u<<r);
    if(!need.sum){need.sum=(uint8_t)((1u<<count)-1u);return need;} /* any stem may be asked for next */
    if(!minus||count-most>=(unsigned)__builtin_popcount(need.sum))return need;
    *out=(struct xz_oc_plan){.source=base};
    for(unsigned r=0;r<count;r++)if(levels[r]!=base){
        need.minus|=(uint8_t)(1u<<r);if(levels[r]<base)need.below|=(uint8_t)(1u<<r);
        out->mask[k]=1u<<r;out->gain[k++]=levels[r]-base;
    }
    return need;
}
static int stream_plan(const struct xz_oc_stream *s,const float *levels,struct xz_oc_plan *out){
    if(plan_levels(levels,stem_count(s),out))return -1;
    if(s->foreign)return 0;
    struct xz_oc_plan singles={.source=out->source};unsigned k=0;
    for(unsigned r=0;r<stem_count(s);r++){
        float coefficient=0;
        for(unsigned i=0;i<3;i++)if(out->mask[i]&(1u<<r))coefficient+=out->gain[i];
        if(coefficient){singles.mask[k]=1u<<r;singles.gain[k++]=coefficient;}
    }
    *out=singles;return 0;
}
static int ahead(const struct window *w,int64_t at,int reverse){
    return reverse?at-HEADROOM>=w->first&&at<w->first+WINDOW:at>=w->first&&at+HEADROOM<w->first+WINDOW;
}
#if defined(__linux__)
extern void xz_log(const char *) __attribute__((weak));
#else
static void (*xz_log)(const char *);
#endif
/* A damaged page: 1 when it is noted (from now on it is not read again), 0 when it is one too many. */
static pthread_mutex_t damaged_lock=PTHREAD_MUTEX_INITIALIZER; /* worker threads of one stream; never the audio thread */
static int damaged_known(struct xz_oc_stream *s,uint32_t key){
    int known=0;
    pthread_mutex_lock(&damaged_lock);
    for(unsigned i=0;i<s->damaged_count;i++)known|=s->damaged[i]==key;
    pthread_mutex_unlock(&damaged_lock);
    return known;
}
static int damaged_note(struct xz_oc_stream *s,uint32_t key){
    static const char *const three[]={"drums","harmonics","vocal"},*const four[]={"drums","inst","vocal","bass"};
    const unsigned most=sizeof s->damaged/sizeof *s->damaged;
    pthread_mutex_lock(&damaged_lock);
    int room=s->damaged_count<most;
    if(room)s->damaged[s->damaged_count++]=key;
    pthread_mutex_unlock(&damaged_lock);
    if(xz_log){
        char line[200];
        snprintf(line,sizeof line,"STEMS page %u of %s is damaged on the stick: %s",(unsigned)(key&0xffffu),
                 (s->assets.roles==4?four:three)[key>>16],room?"that stem is silent there":"too many such pages, the stems end for this track");
        xz_log(line);
    }
    return room;
}
/* Frames of one single for a store or a window. The stick sometimes stores a block wrong, and a set is a hundred megabytes:
   the stem is silent for such a page (0.7 s) and plays on after it. Ending the stems there instead brought every muted
   stem back, for the rest of the track. */
static int single_read(struct xz_oc_stream *s,unsigned single,struct xz_oc_file *file,int64_t first,size_t frames,int16_t *output,int *marred){
    const int64_t page=XZ_OC_PAGE/4;
    if(!s->live&&__atomic_load_n(&s->damaged_count,__ATOMIC_RELAXED)==0){
        int got=xz_oc_read(file,first,frames,output);
        if(got!=XZ_OC_DAMAGED)return got;
    }else if(s->live)return xz_oc_read(file,first,frames,output);
    for(size_t done=0;done<frames;){
        int64_t at=first+(int64_t)done,left=at<0?-at:page-at%page;
        size_t n=frames-done;if((int64_t)n>left)n=(size_t)left;
        uint32_t key=(uint32_t)single<<16|(uint32_t)(at<0?0:at/page);
        int known=at>=0&&damaged_known(s,key),got=known?XZ_OC_DAMAGED:xz_oc_read(file,at,n,output+done*2);
        if(got==XZ_OC_DAMAGED&&(known||damaged_note(s,key))){memset(output+done*2,0,n*4);got=0;if(marred)*marred=1;}
        if(got)return got;
        done+=n;
    }
    return 0;
}
/* Worker, inside the check of the alignment: the deck has jumped to a place without stems, so its worker is needed there. */
static int check_gives_way(struct xz_oc_stream *s);
/* A raw set's full mix: its four stems added up, which is the track it was made from, sample for sample. */
static int raw_reference(struct xz_oc_stream *s,int64_t first,size_t frames,float *output){
    int16_t raw[2048];
    memset(output,0,frames*2*sizeof(*output));
    for(size_t offset=0;offset<frames;){
        size_t n=frames-offset;if(n>1024)n=1024;
        int32_t sum[2048]={0};
        for(unsigned r=0;r<4;r++){
            if(check_gives_way(s))return 1; /* asked for every 1024 frames of a stem: a page at most */
            int got=xz_oc_read(&s->assets.role[r],first+(int64_t)offset,n,raw);
            if(got)return got;
            for(size_t i=0;i<n*2;i++)sum[i]+=raw[i];
        }
        for(size_t i=0;i<n*2;i++)output[offset*2+i]=(float)sum[i]/32768.0f;
        offset+=n;
    }return 0;
}
static int prepared_read(struct xz_oc_stream *s,unsigned mask,int64_t first,size_t frames,float *output){
    if(s->foreign)return mask?xz_foreign_read(s->foreign,mask,first,frames,output):xz_foreign_reference(s->foreign,first,frames,output);
    if(!mask&&raw_set(s))return raw_reference(s,first,frames,output);
    struct xz_oc_file *file=mask?xz_oc_mix_file(&s->assets,mask):&s->assets.reference;
    if(!file)return -1;
    const int single=mask==1?0:mask==2?1:mask==4?2:mask==8?3:-1; /* below 0: a full mix, which is not a stem to leave silent */
    int16_t raw[4096];
    for(size_t offset=0;offset<frames;){
        size_t n=frames-offset;if(n>2048)n=2048;
        if(check_gives_way(s))return 1;
        int got=single<0?xz_oc_read(file,first+(int64_t)offset,n,raw):single_read(s,(unsigned)single,file,first+(int64_t)offset,n,raw,NULL);
        if(got)return got; /* 1: a live page is not published yet */
        for(size_t i=0;i<n*2;i++)output[offset*2+i]=raw[i]/32768.0f;
        offset+=n;
    }return 0;
}
/* Bound only MODS-owned workers; retain default scheduling inheritance. */
#define STEM_WORKER_STACK_BYTES (2u*1024u*1024u)
static int stem_worker_create(pthread_t *thread,void *(*entry)(void *),void *context){
    pthread_attr_t attributes;
    int rc=pthread_attr_init(&attributes);
    if(rc)return rc;
    rc=pthread_attr_setstacksize(&attributes,STEM_WORKER_STACK_BYTES);
    if(!rc)rc=pthread_create(thread,&attributes,entry,context);
    pthread_attr_destroy(&attributes);
    return rc;
}
struct refill { struct xz_oc_stream *stream; unsigned mask; int64_t first; float *output; int result; };
static void *refill_role(void *context){struct refill *j=context;j->result=prepared_read(j->stream,j->mask,j->first,WINDOW,j->output);return NULL;}
static int refill_window(struct xz_oc_stream *s,struct window *w){
    struct refill jobs[3];pthread_t threads[3];int spawned[3]={0,0,0};
    unsigned count=stem_count(s)-1;
    for(unsigned r=0;r<count;r++){
        unsigned mask=(w->masks>>(r*4))&15;
        jobs[r]=(struct refill){s,mask,w->first,w->pcm[r],0};
        if(!mask)continue;
        /* Foreign masks share decoder handles. The worker serializes seeks. */
        if(!s->foreign&&(w->masks&15)&&((w->masks>>4)&15))spawned[r]=stem_worker_create(threads+r,refill_role,jobs+r)==0;
        if(!spawned[r])refill_role(jobs+r);
    }
    int ok=1;for(unsigned r=0;r<count;r++){if(spawned[r])pthread_join(threads[r],NULL);if(jobs[r].result)ok=0;}return ok;
}
/* Worker only: lazily allocate the 4 stereo-float fallback window buffers (11.7 MiB per 3-stem deck,
 * 23.4 MiB across 2 decks) only when a window refill actually runs. Streams served by the segmented flat
 * store or left at unity never allocate these buffers. */
static int ensure_windows(struct xz_oc_stream *s){
    if(s->live||s->owned)return -1;
    unsigned count=stem_count(s)-1;
    size_t total=(size_t)4u*count*WINDOW*2*sizeof(float);
#if defined(__arm__) && defined(__linux__)
    if(s->window_block)return 0;
    /* One mapping for all window buffers. Every mapping in the mods' address zone starts on its own step, and
       separate 1.5 MiB buffers took 4 MiB each on r42 (64 MiB for two streams). */
    void *block=xz_lowzone_alloc(total);
    if(!block)return -1;
    s->window_block=block;s->window_block_bytes=total;
    for(unsigned i=0;i<4;i++)for(unsigned r=0;r<count;r++)
        s->window[i].pcm[r]=(float *)((char *)block+(size_t)(i*count+r)*WINDOW*2*sizeof(float));
#else
    if(s->window[0].pcm[0])return 0;
    for(unsigned i=0;i<4;i++)for(unsigned r=0;r<count;r++){
        if(s->window[i].pcm[r])continue;
        s->window[i].pcm[r]=xz_lowzone_alloc(WINDOW*2*sizeof(float));
        if(!s->window[i].pcm[r]){
            for(unsigned ii=0;ii<4;ii++)for(unsigned rr=0;rr<count;rr++){
                xz_lowzone_free(s->window[ii].pcm[rr],WINDOW*2*sizeof(float));
                s->window[ii].pcm[rr]=NULL;
            }
            return -1;
        }
    }
#endif
    __atomic_store_n(&s->window_bytes,total,__ATOMIC_RELEASE);
    return 0;
}
static int fill_slot(struct xz_oc_stream *s,int slot,int64_t first,unsigned masks){
    struct window *w=&s->window[slot];
    /* A selection may return before the previous request reached the audio
     * thread. Keep its already-valid cache readable instead of refilling it. */
    if(w->valid&&w->first==first&&w->masks==masks)return 1;
    if(ensure_windows(s))return -1;
    int idle=0;
    if(!__atomic_compare_exchange_n(&w->access,&idle,-1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return 0;
    w->valid=0;w->first=first;w->masks=masks;
    int ok=refill_window(s,w);w->valid=ok;
    __atomic_store_n(&w->access,0,__ATOMIC_RELEASE);
    return ok?1:-1;
}
static int fill_loop_slot(struct xz_oc_stream *s,int current,int64_t first,unsigned masks){
    int candidate=current==2?3:2;
    int ok=fill_slot(s,candidate,first,masks);
    if(ok>0)__atomic_store_n(&s->loop_published,candidate,__ATOMIC_SEQ_CST);
    return ok;
}
static int window_has(const struct window *w,const struct xz_oc_plan *p){
    if(!plan_masks(p))return 1;if(!w||!w->valid)return 0;
    for(unsigned r=0;r<3;r++)if(p->mask[r]&&p->mask[r]!=(w->masks&15)&&p->mask[r]!=((w->masks>>4)&15)&&p->mask[r]!=((w->masks>>8)&15))return 0;
    return 1;
}
static double stream_offset(const struct xz_oc_stream *s){
    if(!__atomic_load_n(&s->published_ready,__ATOMIC_ACQUIRE))return 0.0;
    uint64_t bits=__atomic_load_n(&s->published_offset,__ATOMIC_RELAXED);
    double v;memcpy(&v,&bits,8);return v;
}
static double stream_scale(const struct xz_oc_stream *s){
    if(!__atomic_load_n(&s->published_ready,__ATOMIC_ACQUIRE))return 1.0;
    uint64_t bits=__atomic_load_n(&s->published_scale,__ATOMIC_RELAXED);
    double v;memcpy(&v,&bits,8);return v;
}
static void publish_alignment(struct xz_oc_stream *s){
    if(raw_set(s)){
        /* The stems are the track's own samples in parts, never level-changed: the factor is one, and where the deck
           reads the track at their rate the place is a whole frame. Without the measurement's last digits a store is
           the files' samples bit for bit, and a muted stem leaves exactly the other three. */
        /* The common-band comparison measures interpolation's pass-band loss too. A raw set's
           level is defined by its PCM sum; that comparison must never turn up the mixed stems. */
        if(stem_rate(s)!=s->rate||fabs(s->scale-1)<0.01)s->scale=1;
        if(stem_rate(s)==s->rate&&fabs(s->offset-floor(s->offset+0.5))<=0.25)s->offset=floor(s->offset+0.5);
    }
    uint64_t ob,sb;memcpy(&ob,&s->offset,8);memcpy(&sb,&s->scale,8);
    __atomic_store_n(&s->published_offset,ob,__ATOMIC_RELAXED);
    __atomic_store_n(&s->published_scale,sb,__ATOMIC_RELAXED);
    __atomic_store_n(&s->published_ready,1,__ATOMIC_RELEASE);
}
static void prefault_stream(struct xz_oc_stream *s){
    volatile unsigned char *p=(volatile unsigned char *)s;
    for(size_t off=0;off<sizeof(*s);off+=4096u)p[off]=0;
    p[sizeof(*s)-1u]=0;
}
struct render_plan {float source,gain[3];unsigned active[3],slot[3];};
static struct render_plan render_plan(const struct xz_oc_stream *s,const struct window *w,const struct xz_oc_plan *p){
    struct render_plan out={.source=p->source};
    double scale=stream_scale(s);
    for(unsigned r=0;r<3;r++)if(p->mask[r]){
        out.active[r]=1;out.slot[r]=p->mask[r]==(w->masks&15)?0:p->mask[r]==((w->masks>>4)&15)?1:2;
        out.gain[r]=(float)(scale*p->gain[r]/(s->foreign?1:xz_oc_mix_gain(&s->assets,p->mask[r])));
    }
    return out;
}
static float planned_sample(const struct window *w,const struct render_plan *p,double at,int channel,float native){
    float result=native*p->source;
    for(unsigned r=0;r<3;r++)if(p->active[r]){
        result+=sample(w->pcm[p->slot[r]],WINDOW,at,channel)*p->gain[r];
    }
    return result;
}
static uint32_t worker_ms(void){struct timespec t;if(xz_clock_gettime_compat(CLOCK_MONOTONIC,&t))return 0;return (uint32_t)((uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u);}
static void ram_bytes_publish(struct xz_oc_stream *s){
    const struct xz_oc_flat *flat=s->flat;size_t copy=xz_oc_assets_ram_bytes(&s->assets);
    size_t packed=0;for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++)packed+=xz_oc_hold_have(&s->assets.role[r]);
    __atomic_store_n(&s->ram_bytes,copy+((flat?(size_t)__atomic_load_n(&flat->held,__ATOMIC_RELAXED):0)+packed)*XZ_STEM_EXTENT_BYTES,__ATOMIC_RELEASE);
    __atomic_store_n(&s->stems_whole,s->flat_released||copy>0,__ATOMIC_RELAXED);
}
#if defined(__linux__)
extern int xz_ram_track_load_window(void) __attribute__((weak));
extern int xz_ram_track_load_busy(void) __attribute__((weak));
#else
static int (*xz_ram_track_load_window)(void);
static int (*xz_ram_track_load_busy)(void);
#endif
/* One stem copy from the USB at a time: the first deck is in RAM sooner than two copies sharing the stick. */
static pthread_mutex_t pin_turn=PTHREAD_MUTEX_INITIALIZER;
/* Asked during the copy. A stream being closed abandons it; a track that is loading on any deck has the USB. */
static int pin_poll(void *context){
    struct xz_oc_stream *s=context;
    if(!__atomic_load_n(&s->running,__ATOMIC_ACQUIRE))return -1;
    if(__atomic_load_n(&s->gone_asked,__ATOMIC_ACQUIRE)!=s->gone_seen)return -1; /* a stick goes: answer it first */
    return xz_ram_track_load_busy&&xz_ram_track_load_busy()?1:0;
}
#if defined(__linux__)
extern uint64_t xz_ram_available_now(void) __attribute__((weak));
#else
static uint64_t (*xz_ram_available_now)(void);
#endif
static int flat_read(void *context,unsigned single,int64_t first,size_t frames,int16_t *stereo){
    struct xz_oc_stream *s=context;struct xz_oc_file *file=xz_oc_mix_file(&s->assets,1u<<single);
    if(!file)return -1;
    if(s->read_later)return 1; /* one page at a time is asked of the stick for later */
    file->patient=s->patient;
    for(size_t done=0;done<frames;){
        size_t n=frames-done;if(n>96000u)n=96000u;
        int marred=0,got=single_read(s,single,file,first+(int64_t)done,n,stereo+done*2,&marred);
        file->patient=0;
        if(marred&&s->flat)s->flat->marred=1;
        if(got>0&&!s->live)s->read_later=1;
        if(got)return got<0?-1:1;
        file->patient=s->patient;
        done+=n;
    }
    file->patient=0;
    return 0;
}
/* Live streams: are the pages behind stem frames [first, first + frames) of all three singles published? */
static int flat_have(void *context,int64_t first,size_t frames){
    struct xz_oc_stream *s=context;
    int64_t last=first+(int64_t)frames-1,end=(int64_t)s->assets.frames-1;
    if(first<0)first=0;
    if(last>end)last=end;
    if(last<first)return 1; /* wholly outside the file: silence, nothing to fetch */
    uint32_t page=(uint32_t)((uint64_t)first*4/XZ_OC_PAGE),count=(uint32_t)((uint64_t)last*4/XZ_OC_PAGE)-page+1;
    for(unsigned r=0;r<3;r++)if(!s->live_source->have(s->live_context,r,page,count))return 0;
    return 1;
}
/* Worker: a window holds the requested stems with headroom at the playhead (or no stem is requested). */
static int windows_cover_playhead(struct xz_oc_stream *s){
    unsigned masks=__atomic_load_n(&s->request_masks,__ATOMIC_ACQUIRE);
    if(!masks)return 1;
    int reverse=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
    int64_t at=(int64_t)floor(((double)__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE)+s->offset)*stem_rate(s)/s->rate);
    for(unsigned i=0;i<4;i++){const struct window *w=&s->window[i];if(w->valid&&w->masks==masks&&ahead(w,at,reverse))return 1;}
    return 0;
}
static uint32_t claims; /* pool claim order: a class that rises takes the next */
/* Live streams whose store does not cover their playhead yet (atomic). The stems server serves every deck's pages one
   at a time (OverCue Desktop: about 4 chunks a second in all), so a deck whose store already covers its playhead
   30 s ahead waits while another deck is short: unit, r150, both decks playing: the second deck was usable only
   150 s after its last page, once the first deck had built its whole track. */
static int live_short;
#define XZ_OC_LIVE_YIELD_LEAD_MS 30000u
/* Prepared streams on air and short (atomic): playing, with less than XZ_OC_ONAIR_FLOOR_S of the store built ahead
   and the track's end not built yet. Such a deck builds through another deck's track load, and prepared decks that are
   paused or further ahead stand back for it. Unit, r202, 2026-12-04: every prepared worker stood back for a whole
   track load (6 s and more, then the RAM copy of the new track's file), so a deck that had started with 4-6 s built
   ran out: deck 1 played 1.75 s without its stems; in another run deck 2 came down to 0.13 s. */
static int onair_short;
#define XZ_OC_ONAIR_FLOOR_S 12u
/* Those of them with less than XZ_OC_ONAIR_CRITICAL_S ahead (atomic). Only for these does a deck at its cue point wait
   with its first two seconds of stems; a deck that is merely below the floor keeps gaining while those are built. */
static int onair_critical;
#define XZ_OC_ONAIR_CRITICAL_S 3u
/* Those of them whose playhead stands on a part that is not built (atomic): just after a jump. A deck with a second
   ahead leaves the stick and the two cores to them. Counted for XZ_OC_ONAIR_OUT_MS at most, so a deck whose part never
   comes holds nobody. */
static int onair_out;
static uint32_t any_out_ms; /* atomic: when that last began for any deck, 0 never. A loop, and a jump to a built place, are not in it */
int xz_oc_stems_out(void){return __atomic_load_n(&onair_out,__ATOMIC_RELAXED)>0;}
/* As many of them build at a time as there are worker cores (atomic: the turns taken): four at once each took four times
   as long, and the first was back when the last was. A deck waits for a turn for XZ_OC_ONAIR_OUT_MS at most and then builds
   without one: whoever holds it may be stuck in a read, or have a grant that never gives it a second ahead. */
#define XZ_OC_ONAIR_TURNS 2
static int onair_turns;
static int turn_take(int *mine){
    if(*mine)return 1;
    int taken=__atomic_load_n(&onair_turns,__ATOMIC_RELAXED);
    while(taken<XZ_OC_ONAIR_TURNS)
        if(__atomic_compare_exchange_n(&onair_turns,&taken,taken+1,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED))return *mine=1;
    return 0;
}
static void turn_give(int *mine){if(*mine){__atomic_sub_fetch(&onair_turns,1,__ATOMIC_RELAXED);*mine=0;}}
#define XZ_OC_ONAIR_OUT_MS 3000u
/* Prepared streams needing urgent USB priority to prime <3 s on air or <2 s at cue (atomic).
   ram/cache.c pauses non-urgent bulk copy pieces while > 0, keeping playing consumer pieces flowing. */
static int stems_urgent, stems_opening;
static _Thread_local int stems_opening_self;
int xz_oc_stems_urgent(void){return __atomic_load_n(&stems_urgent,__ATOMIC_RELAXED)>0||__atomic_load_n(&stems_opening,__ATOMIC_RELAXED)>0;}
int xz_oc_stems_opening_held(void){return stems_opening_self>0;}
void xz_oc_stems_opening(int on){
    int delta=on?1:-1;
    stems_opening_self+=delta;
    if(stems_opening_self<0)stems_opening_self=0;
    __atomic_add_fetch(&stems_opening,delta,__ATOMIC_RELAXED);
}
/* Worker: what the deck plays, for the order the store is built in. */
static void need_take(struct xz_oc_stream *s){
    struct xz_oc_flat *flat=s->flat;
    if(!flat||s->live)return;
    /* The deck's audio less a stem is the other stems only where both are the same samples at the same place. A deck of 3/4
       reads the file the stems were lined up from. On decks 1/2 the playing deck has to have confirmed the place, but for a
       lossless track of the stock reader's length whose stems start with it. */
    const int sure=s->owned||s->aligned_from==XZ_OC_ALIGNED_PLAYING||s->aligned_from==XZ_OC_ALIGNED_FILE_CHECKED||
        s->aligned_from==XZ_OC_ALIGNED_FILE_CORRECTED||(s->lossless&&!s->file_shift&&!flat->direct_shift);
    const int ok=sure&&!__atomic_load_n(&s->converted,__ATOMIC_ACQUIRE)&&raw_set(s)&&flat->direct&&s->scale==1;
    if(ok!=s->minus_ok)__atomic_store_n(&s->minus_ok,ok,__ATOMIC_RELEASE);
    const uint32_t word=__atomic_load_n(&s->need_word,__ATOMIC_ACQUIRE);
    flat->need=(struct xz_oc_need){word&255u?(uint8_t)word:flat->all,ok?(uint8_t)(word>>8):0,(uint8_t)(word>>16)};
}
_Static_assert(XZ_OC_STREAM_ANCHORS==XZ_OC_FLAT_ANCHORS-1,"the loop start is the store's last anchor");
/* Worker: the deck is about to run out, or has nothing: the pages of what it plays next are asked for at once. The page reader
   takes a page in two or three reads (its buffer is a cluster of the stick), and behind other readers and the recording
   each of them waited for its turn; so did each page after it.
   While a deck has nothing at its playhead (this one: `out`) only the chunk that is built next is asked for: the first pages
   of other decks that jumped too would wait behind the rest. And a deck asks when it is its turn to build, not before: by
   then the playhead has left the page it would have asked for. In a model of the busy stick (verify_stem_jumps.py --bench)
   decks were 8 % of the time without stems instead of 9, and three seconds ahead a third sooner. */
#define ASK_S 3u
static void ask_ahead(struct xz_oc_stream *s,const struct xz_oc_flat *flat,int64_t at,int reverse,int out){
    const unsigned which=flat->need.minus?flat->need.minus:flat->need.sum;
    const int one=out||__atomic_load_n(&onair_out,__ATOMIC_RELAXED)>0;
    const uint64_t span=one?1u:(uint64_t)s->rate*(which&(which-1u)?1u:ASK_S); /* one stem: all of it; several: a second of each */
    if(out)at=xz_oc_flat_aim(flat,at,reverse);
    else if(one){uint64_t lead=0,behind=0;xz_oc_flat_reach(flat,at,reverse,&lead,&behind);at+=reverse?-(int64_t)lead-1:(int64_t)lead;}
    int64_t from=reverse?at-(int64_t)span:at,to=reverse?at:at+(int64_t)span;
    if(from<0)from=0;
    if((uint64_t)to>=flat->frames)to=(int64_t)flat->frames-1;
    if(to<from)return;
    uint32_t a=(uint32_t)((uint64_t)from/XZ_OC_FLAT_CHUNK),b=(uint32_t)((uint64_t)to/XZ_OC_FLAT_CHUNK);
    while(a<b&&xz_oc_flat_plays(flat->ready[a],&flat->need))a++;
    while(b>a&&xz_oc_flat_plays(flat->ready[b],&flat->need))b--;
    int64_t low,high;size_t count,last;
    xz_oc_flat_chunk_span(flat,a,&low,&count);xz_oc_flat_chunk_span(flat,b,&high,&last);
    for(unsigned r=0;r<stem_count(s);r++)if(which>>r&1u)xz_oc_ask(xz_oc_mix_file(&s->assets,1u<<r),low,(size_t)(high-low)+last);
}
static int check_gives_way(struct xz_oc_stream *s){
    if(!s->checking||!s->flat||s->flat_failed)return 0;
    const int64_t at=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
    need_take(s);
    return at>=0&&(uint64_t)at<s->flat->frames&&!xz_oc_flat_covers_for(s->flat,at,1,&s->flat->need);
}
/* Worker, in the middle of a chunk that was begun for a deck with stems at its playhead: the deck has jumped to a place without.
   A deck with three seconds ahead is built for last in line on cores 0 and 2, all four stems of a chunk, and the jump was
   noticed when the chunk was done: 0.45 to 1.6 s of the silence after a jump were over before its worker knew of it (unit,
   2026-12-28). So it is looked for after every stem, and while a page is decoded; the worker then hurries through the page it
   is at (core 3, no SHA-256) and leaves the rest of the chunk. */
static int jumped_away(void *context){
    struct xz_oc_stream *s=context;const struct xz_oc_flat *flat=s->flat;
    if(!s->covered||!flat)return 0;
    const int64_t at=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
    return at>=0&&(uint64_t)at<flat->frames&&!xz_oc_flat_covers_for(flat,at,1,&flat->need);
}
static void page_poll(void *context){
    struct xz_oc_stream *s=context;
    if(s->hurried||!jumped_away(s))return;
    s->hurried=1;xz_oc_worker_hurry(1);
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++)s->assets.role[r].hurry=1;
}
/* Worker, in a pass without flat_service: the store builds nothing, and keeps nothing that another deck is waiting for. */
static void keep_trim(struct xz_oc_stream *s);
static void keep_end(struct xz_oc_stream *s);
static void shed(struct xz_oc_stream *s,int aligned){
    keep_trim(s);
    if(aligned&&s->flat&&!s->flat_failed&&!s->live)
        (void)xz_oc_flat_shed(s->flat,__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE),__atomic_load_n(&s->reverse,__ATOMIC_RELAXED));
}
/* ---- what the worker is at ----
   A worker that is inside one read from the stick, one new extent, or asleep cannot see that its deck has jumped. STEM_WAIT
   says how late it saw the wait (seen_ms) but not why. So each thing that can take long says when it begins; the longest one
   since the deck last had its stems is kept, with the worker's own CPU time in it: long with little CPU is a wait (the stick,
   the kernel, or no core to run on), long with as much CPU is work. Two clock calls a thing. */
static uint32_t worker_cpu_ms(void){struct timespec t;if(xz_clock_gettime_compat(CLOCK_THREAD_CPUTIME_ID,&t))return 0;return (uint32_t)((uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u);}
static void doing(struct xz_oc_stream *s,int what){
    struct stem_doing *d=&s->doing;const uint32_t now=worker_ms(),cpu=worker_cpu_ms(),took=now-d->at_ms;
    if(d->at_ms&&took>=d->worst_ms){d->worst=d->now;d->worst_ms=took;d->worst_cpu_ms=cpu-d->at_cpu_ms;}
    d->now=(uint8_t)what;d->at_ms=now?now:1u;d->at_cpu_ms=cpu;
}
/* A thing of the worker's loop; the parts of a page inside it return to it. */
static void doing_outer(struct xz_oc_stream *s,int what){s->doing.outer=(uint8_t)what;doing(s,what);}
static void doing_page(void *context,int what){
    struct xz_oc_stream *s=context;
    doing(s,what==1?DO_PAGE_READ:what==2?DO_PAGE_DECODE:what==3?DO_PAGE_HASH:s->doing.outer);
}
static void doing_room(void *context,int what){
    struct xz_oc_stream *s=context;
    doing(s,what==1?DO_EXTENT:what==2?DO_READERS:s->doing.outer);
}
/* ---- where a wait goes (STEM_WAIT) ----
   One line for each time a playing deck was heard without its stems: how long, how late the worker saw it, how long the first
   chunk then took and how much of that was the read, whether the segment had to get memory first, how far ahead of the playhead
   the first chunk was aimed, and which stems the mix needed. Nothing is changed by it. */
static void wait_stick(const struct xz_oc_stream *s,uint32_t *ms,uint32_t *bytes){
    *ms=*bytes=0;
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++){*ms+=s->assets.role[r].stick_ms;*bytes+=s->assets.role[r].stick_bytes;}
}
static void wait_begin(struct xz_oc_stream *s,uint32_t now){
    struct stem_wait *w=&s->wait;const uint32_t idle=w->runs_idle;
    *w=(struct stem_wait){.on=1,.began_ms=now,.runs_idle=idle};
    w->jump=s->jump_ms&&(uint32_t)(now-s->jump_ms)<1000u;
    if(__atomic_load_n(&s->starve_runs,__ATOMIC_RELAXED)!=idle)w->seen_frames=__atomic_load_n(&s->starve_last_frames,__ATOMIC_RELAXED);
    wait_stick(s,&w->stick_ms_0,&w->stick_bytes_0);
    w->store_ms=now-s->flat_began_ms;
    w->did=s->doing.worst;w->did_ms=s->doing.worst_ms;w->did_cpu_ms=s->doing.worst_cpu_ms;w->cpu_0=worker_cpu_ms();
}
/* Before a pass of the store. */
static void wait_aim(struct xz_oc_stream *s,const struct xz_oc_flat *flat,int64_t near,int reverse){
    struct stem_wait *w=&s->wait;
    if(!w->on||w->steps||near<0||(uint64_t)near>=flat->frames)return;
    w->aimed_frames=(int32_t)(xz_oc_flat_aim(flat,near,reverse)-near);
    w->taken=!flat->seg[xz_oc_flat_segment_of(flat,near)];
    w->sum=flat->need.sum;w->minus=flat->need.minus;
}
/* After a pass that built a chunk. */
static void wait_step(struct xz_oc_stream *s){
    struct stem_wait *w=&s->wait;
    if(!w->on)return;
    if(!w->steps++){
        uint32_t ms,bytes;wait_stick(s,&ms,&bytes);
        w->first_ms=worker_ms()-w->began_ms;w->stick_ms=ms-w->stick_ms_0;w->stick_bytes=bytes-w->stick_bytes_0;
        w->first_cpu_ms=worker_cpu_ms()-w->cpu_0;
    }
}
/* The deck has its stems again, or stands, or the wait is given up. Said only when it was heard. */
static void wait_end(struct xz_oc_stream *s,uint32_t now){
    struct stem_wait *w=&s->wait;const uint32_t runs=__atomic_load_n(&s->starve_runs,__ATOMIC_RELAXED);
    if(w->on&&runs!=w->runs_idle&&xz_log&&s->rate){
        char line[400];
        snprintf(line,sizeof line,"STEM_WAIT: deck=%s cause=%s silent_ms=%u runs=%u seen_ms=%u first_ms=%u stick_ms=%u stick_kib=%u segment=%s aimed_ms=%d steps=%u total_ms=%u minus=%x sum=%x store_ms=%u doing=%s doing_ms=%u doing_cpu_ms=%u first_cpu_ms=%u",
                 s->owned?"3/4":"1/2",w->jump?"jump":"ran_dry",
                 (unsigned)((uint64_t)__atomic_load_n(&s->starve_last_frames,__ATOMIC_RELAXED)*1000u/s->rate),(unsigned)(runs-w->runs_idle),
                 (unsigned)((uint64_t)w->seen_frames*1000u/s->rate),(unsigned)w->first_ms,(unsigned)w->stick_ms,(unsigned)((w->stick_bytes+512u)>>10),
                 w->taken?"new":"held",(int)((int64_t)w->aimed_frames*1000/(int64_t)s->rate),(unsigned)w->steps,(unsigned)(now-w->began_ms),
                 (unsigned)w->minus,(unsigned)w->sum,(unsigned)w->store_ms,
                 doing_name[w->did<DO_KINDS?w->did:0],(unsigned)w->did_ms,(unsigned)w->did_cpu_ms,(unsigned)w->first_cpu_ms);
        xz_log(line);
    }
    w->on=0;w->runs_idle=runs;
}
/* ---- what the first chunk after a jump costs ----
   xz_oc_flat_aim builds first the chunk the playhead will be in when it is done, and went by the last two chunks of any kind.
   Those are mostly chunks built at leisure: every stem, with SHA-256, last in line on cores 0 and 2, behind whatever the stick
   does, 50 ms to 3 s. The chunk after a jump is the needed stems only, in a hurry on core 3: 11 ms with its pages in memory.
   Aimed by the slow figure it was begun up to 2 s ahead of the playhead, and the deck was silent until it got there, with the
   stems for the place it stood on a few milliseconds away. So chunks built for a deck without stems are timed by themselves,
   those from memory apart from those from the stick, and the aim goes by the kind that is about to be built. Before the first
   of a kind: from memory nothing is assumed (the playhead's own chunk; if that is too late once, the figure is there), from
   the stick the old figure. */
static int out_in_memory(struct xz_oc_stream *s,const struct xz_oc_flat *flat,int64_t near){
    if(near<0||(uint64_t)near>=flat->frames)return 0;
    const uint32_t c=(uint32_t)((uint64_t)near/XZ_OC_FLAT_CHUNK);const unsigned which=xz_oc_flat_wanted(flat,c);
    int64_t low;size_t count;xz_oc_flat_chunk_span(flat,c,&low,&count);
    for(unsigned r=0;r<flat->singles;r++)
        if((which>>r&1u)&&!(flat->ready[c]>>r&1u)&&!xz_oc_hold_has(xz_oc_mix_file(&s->assets,1u<<r),low,count))return 0;
    return 1;
}
static uint32_t out_cost(struct xz_oc_stream *s,const struct xz_oc_flat *flat,int64_t near,uint32_t usual){
    const int memory=out_in_memory(s,flat,near);
    if(!s->out_steps[memory])return memory?0u:usual;
    return s->out_step_ms[memory][0]>s->out_step_ms[memory][1]?s->out_step_ms[memory][0]:s->out_step_ms[memory][1];
}
static void out_step(struct xz_oc_stream *s,int memory,uint32_t ms){
    s->out_step_ms[memory][1]=s->out_steps[memory]?s->out_step_ms[memory][0]:ms;s->out_step_ms[memory][0]=ms;
    if(s->out_steps[memory]<UINT32_MAX)s->out_steps[memory]++;
}
#define FLAT_RETRY_MS 200u
/* Worker, after alignment: the store asks the pool for room, slides its bubble after the playhead, builds a chunk. */
static int flat_service_now(struct xz_oc_stream *s);
static int flat_service(struct xz_oc_stream *s){
    doing_outer(s,DO_STORE);const int result=flat_service_now(s);doing_outer(s,DO_LOOK);
    if(s->later.off&&!s->later_said){
        s->later_said=1;
        if(xz_log)xz_log("STEMS ahead: this USB does not read ahead when asked; its stems are read and waited for, as before");
    }
    return result;
}
static int flat_service_now(struct xz_oc_stream *s){
    if(!s->flat_policy||s->foreign||s->flat_failed)return 0;
    struct xz_oc_flat *flat=s->flat;uint32_t now=worker_ms();
    if(!flat){
        /* Asked for again five times a second. It was every five seconds: a track loaded while all four places of the pool were
           still taken (the track before it not closed yet, or the second track of a deck of 3/4) then had no store for up to five
           seconds after a place was free, and a deck that played with a stem muted waited that long for it. Asking costs a few
           small allocations. */
        if(s->flat_retry_ms&&(uint32_t)(now-s->flat_retry_ms)<FLAT_RETRY_MS)return 0;
        s->flat_retry_ms=now?now:1u;
        if(!xz_oc_flat_need(s->rate,stem_rate(s),stem_frames(s),s->offset)){__atomic_store_n(&s->flat_failed,1,__ATOMIC_RELAXED);return 0;}
        /* No pool holder free, or no memory for the tables: the windows play and the store is asked for again. */
        flat=xz_oc_flat_create(s->rate,stem_rate(s),stem_frames(s),s->offset,stem_count(s),flat_read,s);
        if(!flat)return 0;
        if(s->live)flat->have=flat_have;
        else flat->leave=jumped_away;
        flat->note=doing_room;
        s->flat_began_ms=now;s->klass=XZ_STEM_IDLE;
        __atomic_store_n(&s->flat_chunks_now,flat->chunks,__ATOMIC_RELAXED);__atomic_store_n(&s->flat_built_now,0,__ATOMIC_RELAXED);
        __atomic_store_n(&s->store_need,flat->segments,__ATOMIC_RELAXED);
        __atomic_store_n(&s->flat,flat,__ATOMIC_SEQ_CST);
    }
    /* Engaged while a stem level is off unity and for two minutes after: a deck whose stems are in use is held whole
       first when its track fits. */
    keep_trim(s);
    uint32_t released=__atomic_load_n(&s->released_ms,__ATOMIC_ACQUIRE);
    uint8_t klass=__atomic_load_n(&s->engaged,__ATOMIC_ACQUIRE)||(released&&(uint32_t)(now-released)<XZ_OC_ENGAGED_DECAY_MS)?
        XZ_STEM_ENGAGED:XZ_STEM_PRELOAD;
    if(klass>s->klass)s->order=__atomic_add_fetch(&claims,1,__ATOMIC_RELAXED);
    s->klass=klass;xz_oc_flat_want(flat,klass,s->order);
    if(!s->flat_service_ms||(uint32_t)(now-s->flat_service_ms)>=250u){xz_stem_pool_service();s->flat_service_ms=now?now:1u;}
    int32_t anchors[XZ_OC_FLAT_ANCHORS];unsigned count=0,told=__atomic_load_n(&s->anchor_count,__ATOMIC_ACQUIRE);
    if(told>XZ_OC_FLAT_ANCHORS-1)told=XZ_OC_FLAT_ANCHORS-1;
    /* The loop that plays comes first: the deck is back there every few beats, whether or not there is room for every cue. */
    int32_t loop=__atomic_load_n(&s->loop_start,__ATOMIC_ACQUIRE);
    if(loop>=0)anchors[count++]=loop;
    for(unsigned i=0;i<told;i++)anchors[count++]=__atomic_load_n(&s->anchor[i],__ATOMIC_RELAXED);
    int64_t near=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);int reverse=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
    uint16_t held=__atomic_load_n(&flat->held,__ATOMIC_RELAXED);
    /* The playhead's segments go only when the windows hold the playhead: a grant too small for a store (a track
       load refused, the other deck's floor) would otherwise leave the deck with neither until a refill lands. While
       the store yields, stream_worker keeps the windows filled although the store still covers. */
    /* A live stream has no windows to fall back to: a grant taken away is given back at once and the deck plays
       the full mix. */
    uint32_t cost=s->step_ms[0]>s->step_ms[1]?s->step_ms[0]:s->step_ms[1];
    const int out=!s->live&&s->out_ms!=0; /* nothing at the playhead of a playing deck: this pass builds for that */
    if(out)cost=out_cost(s,flat,near,cost);
    uint32_t stick_ms=0,stick_bytes=0;if(out)wait_stick(s,&stick_ms,&stick_bytes);
    flat->moves=!s->live&&s->moved_ms&&(uint32_t)(now-s->moved_ms)<500u?(uint32_t)((uint64_t)(cost<2000u?cost:2000u)*s->rate/1000u):0;
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++)s->assets.role[r].hurry=s->onair_flag; /* playing and under 12 s ahead */
    /* A playing deck that is short itself builds beside others that are. Its own lead, then: the cues and the rest wait until
       every other deck has its twelve seconds and no track loads. */
    flat->modest=!s->live&&(__atomic_load_n(&onair_short,__ATOMIC_RELAXED)>s->onair_flag||(xz_ram_track_load_busy&&xz_ram_track_load_busy()));
    s->covered=!s->live&&near>=0&&(uint64_t)near<flat->frames&&xz_oc_flat_covers_for(flat,near,1,&flat->need);
    wait_aim(s,flat,near,reverse);
    /* With three seconds ahead, what is built now is for later: no read of it is waited for (xz_oc_file patient). */
    s->patient=!s->live&&!out&&!s->critical_flag&&!s->urgent_flag;s->read_later=0;
    int step=xz_oc_flat_pass_keep(flat,near,reverse,anchors,count,!s->live&&!s->owned&&held&&!windows_cover_playhead(s));
    if(step>0)wait_step(s);
    s->flat_stepped=step>0;
    const int left=jumped_away(s);s->covered=0; /* a chunk that was left says nothing about what one costs */
    if(step>0&&!left){
        const uint32_t took=worker_ms()-now;
        if(out){uint32_t ms,bytes;wait_stick(s,&ms,&bytes);out_step(s,bytes==stick_bytes,took);}
        else{s->step_ms[1]=s->step_ms[0];s->step_ms[0]=took;}
    }
    unsigned grant=xz_oc_flat_grant(flat);
    if(step<0){
        /* A stem file cannot be read: nothing more can be built, so the pool gets every segment back, and the extents that
           hold packed stems with them: no later pass of a failed store would give those back before the unload. */
        __atomic_store_n(&s->flat_failed,1,__ATOMIC_RELAXED);
        keep_end(s);
        struct xz_stem_want none={XZ_STEM_IDLE,0,0,0,0};xz_stem_pool_want(flat->holder,&none);
        for(uint32_t g=0;g<flat->segments;g++)xz_oc_flat_drop(flat,g);
        grant=0;
    }
    int reason=xz_stem_pool_refusal();
    if(reason>0&&reason<5&&s->flat_refusal_said!=reason+1&&xz_log){ /* once per reason */
        static const char *const why[]={"no reason recorded","RAM ledger","RAM-disk space","RAM-disk file","address zone"};
        char line[176];
        snprintf(line,sizeof line,"STEMS store refused: %s; wanted %u MiB, ledger counts %u MiB available, RAM disk has %u MiB free%s",
                 why[reason],(unsigned)(((uint64_t)flat->segments*XZ_STEM_EXTENT_BYTES)>>20),
                 xz_ram_available_now?(unsigned)(xz_ram_available_now()>>20):0u,xz_stem_pool_disk_free_mib(),
                 s->store_first?"; asking again for 30 s":"");
        xz_log(line);s->flat_refusal_said=reason+1;
    }
    if(s->flat_refusal_said&&__atomic_load_n(&flat->held,__ATOMIC_RELAXED)>held){
        if(xz_log)xz_log("STEMS store admitted after a refusal");
        s->flat_refusal_said=0;
    }
    /* Store first, and the pool grants too little for a store for half a minute (the other deck may hold it, or
       the memory is short): the stem files go to RAM and the windows play from that copy. The store keeps asking. */
    if(grant>=XZ_OC_FLAT_MIN_GRANT||grant>=flat->segments)s->flat_refused_ms=0;
    else if(s->store_first&&!s->flat_failed&&!s->live&&!s->owned){
        if(!s->flat_refused_ms)s->flat_refused_ms=now?now:1u;
        if((uint32_t)(now-s->flat_refused_ms)>=30000u){
            __atomic_store_n(&s->store_first,0,__ATOMIC_RELAXED);
            if(xz_log)xz_log("STEMS store still refused after 30 s: the stem files go to RAM and the windows play");
        }
    }
    s->flat_yielding=!s->flat_failed&&__atomic_load_n(&flat->held,__ATOMIC_RELAXED)&&grant<XZ_OC_FLAT_MIN_GRANT&&grant<flat->segments;
    uint64_t lead,behind;xz_oc_flat_reach(flat,near,reverse,&lead,&behind);
    __atomic_store_n(&s->store_held,__atomic_load_n(&flat->held,__ATOMIC_RELAXED),__ATOMIC_RELAXED);
    __atomic_store_n(&s->store_grant,grant,__ATOMIC_RELAXED);
    __atomic_store_n(&s->store_class,s->flat_failed?(uint32_t)XZ_STEM_IDLE:klass,__ATOMIC_RELAXED);
    __atomic_store_n(&s->store_lead_ms,(uint32_t)(lead*1000u/s->rate),__ATOMIC_RELAXED);
    __atomic_store_n(&s->store_behind_ms,(uint32_t)(behind*1000u/s->rate),__ATOMIC_RELAXED);
    __atomic_store_n(&s->flat_built_now,__atomic_load_n(&flat->built,__ATOMIC_ACQUIRE),__ATOMIC_RELAXED);
    if(xz_oc_flat_complete(flat)){
        /* The whole track is built. The stem files stay open for segments given back later. A stem copy in RAM
           stays too: the copy took the place of the stick file (ram/pin.c), so it is all there is to decode from. */
        if(!s->flat_released&&!__atomic_load_n(&s->flat_took_ms,__ATOMIC_RELAXED))
            __atomic_store_n(&s->flat_took_ms,(uint32_t)(now-s->flat_began_ms),__ATOMIC_RELAXED);
        s->flat_released=1;
    }else s->flat_released=0;
    ram_bytes_publish(s);
    return 0;
}
/* ---- the stems a mix needs, of the whole track, in memory ----
   What a jump to a part that is not built waits for is the stick: the first chunk is 6 ms of decoding, and its read was 0 ms from
   memory, 181 ms at nine in ten and 2.5 s at worst from a stick that also records (unit, 2026-12-28). The same read makes a
   deck that only plays run dry while another deck loads. So the stem files the deck's mix is made from are held in memory,
   packed as they are on the stick (2.5 to 6 MiB a minute each; decoded, a stem is 10): with one stem muted that one file
   (struct xz_oc_need `minus`), with two muted or one alone the files that are heard.
   The memory is the deck's own share of the stem pool: extents it is granted, used for packed pieces instead of segments
   (xz_oc_flat `lend`). No other memory, address space or RAM disk is asked for, and a track that is refused its copy takes it
   back like any extent. A deck keeps for its segments what it kept before there was any of this: XZ_OC_FLAT_FLOOR extents, or
   what its playhead and anchors wish for when that is more; only what its grant has beyond that can be lent, and nothing
   when the grant holds the whole track decoded. What does not fit is the part furthest from the playhead, read from the stick
   as before.
   A mute that changes takes nothing away: the files of the mixes before stay until this mix, or the segments, need their
   extents (the DJ brings a mute back more often than not).
   One piece of 120 KiB at a time for all decks, then a rest as long as it took, in turn with the store's own next chunk, and
   only while no playing deck is under 3 s, no track loads, the recording is not behind and no deck was without stems for ten
   seconds: read on between jumps, on a slow stick, it made the very jumps slower that it is for (model: longest silence 2.0 s
   instead of 0.75). Given back: at the unload, when the stick goes, when the whole track is decoded, and at once when the
   grant falls. /dev/shm/xz-stem-ahead.off turns it off, within two seconds. */
#define KEEP_LOOK_MS 2000u
#ifndef KEEP_OFF
#define KEEP_OFF "/dev/shm/xz-stem-ahead.off"
#endif
#if defined(__linux__)
extern int xz_rec_behind(void) __attribute__((weak));
static int keep_off(void){return !access(KEEP_OFF,F_OK);}
#else
static int (*xz_rec_behind)(void);
static int keep_off(void){return 1;}
#endif
_Static_assert(XZ_OC_HOLD_BYTES==XZ_STEM_EXTENT_BYTES,"a block of packed pieces is an extent of the pool");
/* Atomic: a deck reads a piece. One for all decks: four of them in the stick's queue were half a megabyte in front of the first page
   of a deck that jumped, and the read-ahead made worse what it is for. */
static int keep_reads;
static uint32_t keep_after; /* atomic, ms: no piece before; 0 none yet */
#define KEEP_CALM_MS 10000u
#ifndef KEEP_SETTLE_MS
#define KEEP_SETTLE_MS 5000u
#endif
/* A file of the mix that the grant has no room for (with four decks and tracks in memory a deck is often granted little more
   than its floor: 9 extents on the unit, 2026-12-30) stays in the kernel's file cache instead, as all of them did before there
   was room in the pool: read ahead by the same rules, a share of what the RAM ledger counts as free beyond its reserve, and
   the kernel takes it back when it needs the memory. Without this such a deck read every jump from the stick again. */
#define KEEP_RESERVE (64u<<20)  /* XZ_RAM_RESERVE: never counted as room */
#define KEEP_LOW (16u<<20)      /* less than this over it: all goes back */
#define KEEP_GROW (32u<<20)     /* less than this over it: no more is read */
/* Pieces a deck may leave in the cache when `free` bytes are there for `decks`, and it has `have`. */
static uint32_t keep_share(uint64_t free,int decks,uint32_t have){
    if(free<(uint64_t)KEEP_RESERVE+KEEP_LOW)return 0;
    const uint64_t over=free-KEEP_RESERVE;
    const uint32_t share=(uint32_t)(over/(unsigned)(decks>0?decks:1)/XZ_OC_KEEP_PIECE);
    return over<KEEP_GROW&&share>have?have:share;
}
/* Segments a deck has before a packed stem gets an extent. A test may lower it to see both with a short track. */
static unsigned keep_least=XZ_OC_FLAT_FLOOR;
/* Extents of this grant that packed stems may have, for a store that wishes for `wish` segments of `segments` (pure). */
static unsigned keep_room_of(unsigned grant,unsigned wish,unsigned segments){
    const unsigned least=wish>keep_least?wish:keep_least;
    return grant>=segments||grant<=least?0u:grant-least;
}
static unsigned keep_most(const struct xz_oc_flat *flat){return keep_room_of(xz_stem_pool_grant(flat->holder),flat->wish,flat->segments);}
static unsigned keep_blocks(const struct xz_oc_stream *s){
    unsigned n=0;
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++)n+=xz_oc_hold_have(&s->assets.role[r]);
    return n;
}
static void *keep_take(void *context){
    struct xz_oc_stream *s=context;const struct xz_oc_flat *flat=s->flat;
    if(!flat||flat->holder<0||keep_blocks(s)>=flat->lend)return NULL; /* the segments have made room for as many as that */
    s->keep_holder=flat->holder;
    return xz_stem_pool_take(flat->holder);
}
static void keep_give(void *context,void *memory){
    struct xz_oc_stream *s=context;
    xz_stem_pool_give(s->keep_holder,memory);
}
static void keep_end(struct xz_oc_stream *s){
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++){xz_oc_hold_over(&s->assets.role[r]);xz_oc_near_over(&s->assets.role[r]);}
    s->keep_roles=s->keep_old=0;s->keep_ms=0;s->near_most=0;
    if(s->flat)s->flat->lend=0;
}
/* Worker, each pass of the store and when it stands back: what the grant no longer has room for goes back now, the files of
   earlier mixes first and of each its far end. No stick. */
static void keep_trim(struct xz_oc_stream *s){
    struct xz_oc_flat *flat=s->flat;
    if(!flat||s->live)return;
    const unsigned most=keep_most(flat);unsigned have=keep_blocks(s);
    if(have>most){
        const struct xz_oc_room room={keep_take,keep_give,s};
        const int64_t at=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE)+flat->direct_shift;
        for(unsigned mine=0;mine<2&&have>most;mine++)for(unsigned r=0;r<XZ_OC_MAX_ROLES&&have>most;r++){
            struct xz_oc_file *f=&s->assets.role[r];const unsigned held=xz_oc_hold_have(f);
            if((s->keep_roles>>r&1u)!=mine||!held)continue;
            const unsigned cut=held<have-most?held:have-most;
            (void)xz_oc_hold(f,&room,at,held-cut,0);have-=cut;
        }
    }
    if(flat->lend>most)flat->lend=most;
}
/* The stems a mix is made from after a jump, as bits of singles: 0 when every stem is at 100 %. */
static unsigned keep_wanted(const struct xz_oc_flat *flat){
    return flat->need.minus?flat->need.minus:flat->need.sum!=flat->all?flat->need.sum:0u;
}
/* One step. Sets keep_rest when a piece was read. */
static void keep_ahead(struct xz_oc_stream *s){
    s->keep_rest=0;
    struct xz_oc_flat *flat=s->flat;
    if(!raw_set(s)||s->live||s->files_closed||!flat)return;
    /* Every stem at 100 %: what is held stays, the DJ may bring the mute back. */
    const unsigned wanted=keep_wanted(flat);
    if(wanted&&wanted!=s->keep_roles){
        s->keep_old=(s->keep_old|s->keep_roles)&~wanted;s->keep_roles=wanted;s->keep_said=s->keep_failed=0;s->keep_ms=0;
        const uint32_t since=worker_ms();s->keep_new_ms=since?since:1u;
    }
    if(!s->keep_roles)return;
    if(xz_oc_flat_complete(flat)){keep_end(s);return;} /* all of it is decoded already */
    const uint32_t now=worker_ms();
    /* A mix that has only just come may be gone again (mutes played in time with the music): for KEEP_SETTLE_MS nothing is read
       for it and nothing of the mixes before is given up. */
    const int settled=!s->keep_new_ms||(uint32_t)(now-s->keep_new_ms)>=KEEP_SETTLE_MS;
    if(!s->keep_ms||(uint32_t)(now-s->keep_ms)>=KEEP_LOOK_MS){
        s->keep_ms=now?now:1u;s->keep_is_off=keep_off();
        uint32_t have=0;for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++)have+=s->assets.role[r].near_count;
        s->near_most=xz_ram_available_now?keep_share(xz_ram_available_now(),(int)XZ_STEM_HOLDERS,have):0u;
    }
    if(s->keep_is_off){
        for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++){xz_oc_hold_over(&s->assets.role[r]);xz_oc_near_over(&s->assets.role[r]);}
        flat->lend=0;return;
    }
    const struct xz_oc_room room={keep_take,keep_give,s};
    const int64_t at=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE)+flat->direct_shift;
    const unsigned most=keep_most(flat);unsigned need=0,roles=0,share[XZ_OC_MAX_ROLES]={0};
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++)if(s->keep_roles>>r&1u){need+=xz_oc_hold_need(&s->assets.role[r]);roles++;}
    /* The files of earlier mixes keep what this one does not need. */
    unsigned old=settled?most>need?most-need:0:most,lend=0;
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++){
        struct xz_oc_file *f=&s->assets.role[r];const unsigned held=xz_oc_hold_have(f);
        if(s->keep_roles>>r&1u||!held)continue;
        const unsigned stay=held<old?held:old;
        if(stay<held)(void)xz_oc_hold(f,&room,at,stay,0);
        old-=stay;lend+=stay;
    }
    /* This mix's files share the rest evenly: a jump needs all of them at the same place. */
    unsigned left=most-lend<need?most-lend:need,whole=1,count=0;
    for(unsigned r=0,k=roles;r<XZ_OC_MAX_ROLES;r++){
        struct xz_oc_file *f=&s->assets.role[r];
        if(!(s->keep_roles>>r&1u))continue;
        const unsigned all=xz_oc_hold_need(f),part=(left+k-1u)/k;
        share[r]=all<part?all:part;left-=share[r];k--;
        (void)xz_oc_hold(f,&room,at,share[r],0); /* what is too much goes at once, and that needs no stick */
        whole&=xz_oc_hold_whole(f);count+=f->kept_count;
        lend+=xz_oc_hold_have(f);
    }
    const uint32_t out=__atomic_load_n(&any_out_ms,__ATOMIC_RELAXED);
    const int busy=s->keep_failed||!wanted||!settled||(out&&(uint32_t)(now-out)<KEEP_CALM_MS)||__atomic_load_n(&onair_critical,__ATOMIC_RELAXED)>0||xz_oc_stems_urgent()||
        (xz_ram_track_load_window&&xz_ram_track_load_window())||(xz_rec_behind&&xz_rec_behind());
    /* The segments make room for one extent more only when a piece is about to go into it. */
    flat->lend=lend+(!busy&&!whole&&lend<most?1u:0u);
    /* What memory has no room for: the kernel's cache. Files of other mixes leave it; what is too much goes without a read. */
    uint32_t cached=0;
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++){
        struct xz_oc_file *f=&s->assets.role[r];
        if(!(s->keep_roles>>r&1u)||xz_oc_hold_whole(f))xz_oc_near_over(f);
        else{(void)xz_oc_near(f,at,s->near_most/roles,0);cached+=f->near_count;}
    }
    if(busy||whole)goto said;
    const uint32_t after=__atomic_load_n(&keep_after,__ATOMIC_RELAXED);
    if((after&&(int32_t)(now-after)<0)||__atomic_exchange_n(&keep_reads,1,__ATOMIC_ACQUIRE))return;
    int did=0;doing_outer(s,DO_AHEAD);
    for(unsigned r=0;r<XZ_OC_MAX_ROLES&&did<=0;r++){
        struct xz_oc_file *f=&s->assets.role[r];
        if(!(s->keep_roles>>r&1u)||xz_oc_hold_whole(f))continue;
        did=xz_oc_hold(f,&room,at,share[r],1);
        if(did==3)did=0; /* no extent yet: the store gives one up on its next pass */
        if(did==4)break;
        if(did<0)break;
    }
    for(unsigned r=0;r<XZ_OC_MAX_ROLES&&!did;r++){
        struct xz_oc_file *f=&s->assets.role[r];
        if((s->keep_roles>>r&1u)&&!xz_oc_hold_whole(f))did=xz_oc_near(f,at,s->near_most/roles,1);
    }
    doing_outer(s,DO_LOOK);
    if(did==4){ /* asked of the stick: the worker looks again in a moment, and nothing else is asked meanwhile */
        if(!s->keep_asked_ms)s->keep_asked_ms=now?now:1u;
        __atomic_store_n(&keep_reads,0,__ATOMIC_RELEASE);return;
    }
    if(did==2){
        const uint32_t end=worker_ms(),took=end-(s->keep_asked_ms?s->keep_asked_ms:now);s->keep_asked_ms=0;
        __atomic_store_n(&keep_after,end+(took<1u?1u:took<2000u?took:2000u),__ATOMIC_RELAXED);
        s->keep_rest=1; /* and look again soon */
    }
    __atomic_store_n(&keep_reads,0,__ATOMIC_RELEASE);
    if(did<0)s->keep_failed=1; /* what is there stays, and no more is tried: the store's own read says what is wrong with the stick */
    if(did)return;
said:
    if(!s->keep_said&&(count||cached)&&!busy){
        s->keep_said=1;
        char line[240];snprintf(line,sizeof line,"STEMS ahead: %u KiB of the stems this mix needs are in memory, packed, %s; %u of the deck's %u extents hold them; %u KiB more are in the file cache",
                                (unsigned)(count*(XZ_OC_KEEP_PIECE>>10)),whole?"the whole track":"as much as there is room for",keep_blocks(s),xz_stem_pool_grant(flat->holder),
                                (unsigned)(cached*(XZ_OC_KEEP_PIECE>>10)));
        if(xz_log)xz_log(line);
    }
}
/* ---- a stick that goes (USB STOP or pulled) ---- */
/* Worker: an open stem file of this stream lies on prefix, a port or one stick (usb_stick.h). Files copied to RAM (ram/pin.c) no longer name the
   stick: their descriptors were replaced by the copies. */
static int files_on(const struct xz_oc_stream *s,const char *prefix){
    if(s->files_closed||!xz_usb_on_stick(s->source,prefix))return 0;
    if(s->live)return 0; /* nothing of a live stream is on a stick */
    if(s->foreign)return 1;
    int copied=raw_set(s)||s->assets.reference.ram.mapping!=NULL;
    for(unsigned r=0;r<stem_count(s);r++)copied&=s->assets.role[r].ram.mapping!=NULL;
    return !copied;
}
static void close_files(struct xz_oc_stream *s){
    keep_end(s);
    if(s->media){xz_stem_media_close(s->media);s->media=NULL;if(s->file_align==1)s->file_align=-1;}
    if(s->foreign)xz_foreign_release_audio(s->foreign);else xz_oc_assets_release_audio(&s->assets);
    s->files_closed=1;
}
/* Worker: the stems are over for this track. The audio thread sees the error and ramps to unity from the last
   sample it gave; the store's segments go back through the reader protocol (xz_oc_flat_drop), so a block still
   inside the store finishes with the extent it loaded. */
static void end_stems(struct xz_oc_stream *s){
    __atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);
    struct xz_oc_flat *flat=s->flat;
    if(flat){
        struct xz_stem_want none={XZ_STEM_IDLE,0,0,0,0};xz_stem_pool_want(flat->holder,&none);
        for(unsigned tries=0;tries<25;tries++){
            int left=0;
            for(uint32_t g=0;g<flat->segments;g++)if(!xz_oc_flat_drop(flat,g))left=1;
            if(!left)break;
        }
        __atomic_store_n(&s->flat_failed,1,__ATOMIC_RELAXED);
        __atomic_store_n(&s->store_held,__atomic_load_n(&flat->held,__ATOMIC_RELAXED),__ATOMIC_RELAXED);
        __atomic_store_n(&s->store_grant,0,__ATOMIC_RELAXED);__atomic_store_n(&s->store_class,XZ_STEM_IDLE,__ATOMIC_RELAXED);
        __atomic_store_n(&s->flat_built_now,__atomic_load_n(&flat->built,__ATOMIC_ACQUIRE),__ATOMIC_RELAXED);
    }
    close_files(s);s->flat_released=0;__atomic_store_n(&s->source_gone,2,__ATOMIC_RELAXED);
    ram_bytes_publish(s);
}
/* Worker: a store that holds the whole track built keeps it for the life of the stream. It asks the pool for exactly
   that, as a floor, with the earliest claim there is: no other deck's want can take it. */
static void keep_store(struct xz_oc_stream *s){
    struct xz_oc_flat *flat=s->flat;
    struct xz_stem_want fixed={XZ_STEM_ENGAGED,(uint16_t)flat->segments,(uint16_t)flat->segments,0,0};
    xz_stem_pool_want(flat->holder,&fixed);
    close_files(s);s->flat_released=1;__atomic_store_n(&s->source_gone,1,__ATOMIC_RELAXED);
    __atomic_store_n(&s->store_class,XZ_STEM_ENGAGED,__ATOMIC_RELAXED);
    __atomic_store_n(&s->state,XZ_OC_READY,__ATOMIC_RELEASE);
    ram_bytes_publish(s);
}
/* Worker, every pass while a kept store plays: nothing is built or slid. Should the pool grant less than the store
   holds (tracks first lowered the pool below it), the stems end: a segment given back could never be built again. */
static void keep_service(struct xz_oc_stream *s){
    struct xz_oc_flat *flat=s->flat;uint32_t now=worker_ms();
    if(!s->flat_service_ms||(uint32_t)(now-s->flat_service_ms)>=250u){xz_stem_pool_service();s->flat_service_ms=now?now:1u;}
    unsigned grant=xz_stem_pool_grant(flat->holder),held=__atomic_load_n(&flat->held,__ATOMIC_RELAXED);
    __atomic_store_n(&s->store_grant,grant,__ATOMIC_RELAXED);__atomic_store_n(&s->store_held,held,__ATOMIC_RELAXED);
    if(grant>=held)return;
    if(xz_log){
        char line[160];
        snprintf(line,sizeof line,"USB_RELEASE: stems: a store kept after its stick went is granted %u of its %u segments; the stems end for this track",grant,held);
        xz_log(line);
    }
    end_stems(s);
}
/* Worker: what this stream does about a stick that goes. */
static int let_go(struct xz_oc_stream *s,const char *prefix){
    if(xz_usb_on_stick(s->source,prefix)){
        xz_oc_source_check_stop(&s->assets); /* its file is on that stick, whatever the stems hold */
        if(s->media){xz_stem_media_close(s->media);s->media=NULL;}
        if(s->file_align==0||s->file_align==1)s->file_align=-1;
    }
    if(s->source_gone||!files_on(s,prefix)){
        snprintf(s->gone_why,sizeof s->gone_why,"%s",s->source_gone?"already let go":"no open stem file on it");
        return XZ_OC_GONE_NOTHING;
    }
    const struct xz_oc_flat *flat=s->flat;
    int error=__atomic_load_n(&s->state,__ATOMIC_ACQUIRE)==XZ_OC_ERROR;
    if(flat&&!s->flat_failed&&!s->foreign&&!error&&xz_oc_flat_complete(flat)){
        snprintf(s->gone_why,sizeof s->gone_why,"the store holds all %u chunks in %u segments",flat->chunks,flat->segments);
        keep_store(s);return XZ_OC_GONE_KEPT;
    }
    if(s->foreign)snprintf(s->gone_why,sizeof s->gone_why,"%s","foreign stems have no store");
    else if(error)snprintf(s->gone_why,sizeof s->gone_why,"%s","the stream had stopped on an error");
    else if(!flat||s->flat_failed)snprintf(s->gone_why,sizeof s->gone_why,"%s","no store: windows read the files");
    else snprintf(s->gone_why,sizeof s->gone_why,"the store held %u of %u chunks (%u of %u segments)",
                  __atomic_load_n(&flat->built,__ATOMIC_ACQUIRE),flat->chunks,(unsigned)__atomic_load_n(&flat->held,__ATOMIC_RELAXED),flat->segments);
    end_stems(s);return XZ_OC_GONE_ENDED;
}
/* Worker: one piece of the source's deferred hash (overcue.h xz_oc_open_with), when this stream has nothing to build
   and nobody waits for the stick. A file that is not the one the stems were made from ends them. */
static void source_check(struct xz_oc_stream *s){
    if(!s->assets.source_hash_pending||xz_oc_stems_urgent()||__atomic_load_n(&onair_short,__ATOMIC_RELAXED)>0||
       (xz_ram_track_load_busy&&xz_ram_track_load_busy()))return;
    doing_outer(s,DO_TRACK_HASH);int result=xz_oc_source_check(&s->assets,s->source);doing_outer(s,DO_LOOK);
    if(!result)return;
    if(xz_log)xz_log(result>0?"STEMS prepared: the track file is the one the stems were made from (SHA-256)":
        result==-1?"STEMS prepared: the track file is not the one the stems were made from (SHA-256); the stems end":
        "STEMS prepared: the track file could not be read to its end for its SHA-256; its audio had matched, the stems stay");
    if(result==-1)end_stems(s);
}
/* Worker: answers a stick request if one waits. 1 while the stream has let go (the rest of the worker then has
   nothing to do: a kept store is only watched, ended stems are over). */
static int gone_serve(struct xz_oc_stream *s){
    while(s->gone_seen!=__atomic_load_n(&s->gone_asked,__ATOMIC_ACQUIRE)){
        uint32_t want=s->gone_seen+1u;
        uint32_t idx=(want-1u)%8u;
        uint32_t ready=__atomic_load_n(&s->gone_q[idx].ready,__ATOMIC_ACQUIRE);
        if(ready<want)break;
        s->gone_seen=want;
        if(ready!=want)continue;
        int outcome=let_go(s,s->gone_q[idx].prefix);
        if(s->gone_q[idx].done)s->gone_q[idx].done(s->gone_q[idx].token,outcome,s->gone_why);
    }
    if(s->source_gone==1)keep_service(s);
    return s->source_gone!=0;
}
/* Coarse-to-fine NEON float correlation for align_estimate().
   reference[0] is deck frame capture->low - SEARCH; each run is compared at its own place.
   All inner dot products accumulate in 4-wide NEON float32 (with a clean scalar float32 fallback on
   non-NEON hosts), while reference window energies use a double prefix sum so the inner loop is pure
   multiply-accumulate across 4 consecutive stereo lags at a time. */
struct align_run { size_t ref_off, at, count; };
struct align_span { int lo, hi; };

static double align_energy_f32(const float *a,size_t n){
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    float32x4_t s0=vdupq_n_f32(0),s1=s0;
    size_t i=0;
    for(;i+8<=n;i+=8){
        float32x4_t v0=vld1q_f32(a+i),v1=vld1q_f32(a+i+4);
        s0=vmlaq_f32(s0,v0,v0);
        s1=vmlaq_f32(s1,v1,v1);
    }
    s0=vaddq_f32(s0,s1);
    for(;i+4<=n;i+=4){
        float32x4_t v0=vld1q_f32(a+i);
        s0=vmlaq_f32(s0,v0,v0);
    }
    double sum=(double)vgetq_lane_f32(s0,0)+(double)vgetq_lane_f32(s0,1)+
               (double)vgetq_lane_f32(s0,2)+(double)vgetq_lane_f32(s0,3);
    for(;i<n;i++)sum+=(double)a[i]*(double)a[i];
    return sum;
#else
    float s0=0,s1=0,s2=0,s3=0;
    size_t i=0;
    for(;i+4<=n;i+=4){
        s0+=a[i]*a[i];s1+=a[i+1]*a[i+1];s2+=a[i+2]*a[i+2];s3+=a[i+3]*a[i+3];
    }
    double sum=(double)s0+(double)s1+(double)s2+(double)s3;
    for(;i<n;i++)sum+=(double)a[i]*(double)a[i];
    return sum;
#endif
}
static double align_dot1_f32(const float *a,const float *b,size_t n){
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    float32x4_t s0=vdupq_n_f32(0),s1=s0;
    size_t i=0;
    for(;i+8<=n;i+=8){
        s0=vmlaq_f32(s0,vld1q_f32(a+i),vld1q_f32(b+i));
        s1=vmlaq_f32(s1,vld1q_f32(a+i+4),vld1q_f32(b+i+4));
    }
    s0=vaddq_f32(s0,s1);
    for(;i+4<=n;i+=4)s0=vmlaq_f32(s0,vld1q_f32(a+i),vld1q_f32(b+i));
    double sum=(double)vgetq_lane_f32(s0,0)+(double)vgetq_lane_f32(s0,1)+
               (double)vgetq_lane_f32(s0,2)+(double)vgetq_lane_f32(s0,3);
    for(;i<n;i++)sum+=(double)a[i]*(double)b[i];
    return sum;
#else
    float s0=0,s1=0,s2=0,s3=0;
    size_t i=0;
    for(;i+4<=n;i+=4){
        s0+=a[i]*b[i];s1+=a[i+1]*b[i+1];s2+=a[i+2]*b[i+2];s3+=a[i+3]*b[i+3];
    }
    double sum=(double)s0+(double)s1+(double)s2+(double)s3;
    for(;i<n;i++)sum+=(double)a[i]*(double)b[i];
    return sum;
#endif
}
/* Adds dot(a[0..n-1], r[2*j .. 2*j+n-1]) into acc[j] for j = 0..3 (four consecutive stereo lags).
   n is even (stereo frames * 2); r must be readable through r[n + 5]. */
static void align_dot4_f32(const float *a,const float *r,size_t n,double acc[4]){
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    size_t i=0;
    if(n>=4){
        float32x4_t s0=vdupq_n_f32(0),s1=s0,s2=s0,s3=s0;
        float32x4_t vr0=vld1q_f32(r),vr1=vld1q_f32(r+4);
        for(;i+8<=n;i+=4){
            float32x4_t va=vld1q_f32(a+i);
            float32x4_t vr2=vld1q_f32(r+i+8);
            s0=vmlaq_f32(s0,va,vr0);
            s1=vmlaq_f32(s1,va,vextq_f32(vr0,vr1,2));
            s2=vmlaq_f32(s2,va,vr1);
            s3=vmlaq_f32(s3,va,vextq_f32(vr1,vr2,2));
            vr0=vr1;vr1=vr2;
        }
        if(i+4<=n){
            float32x4_t va=vld1q_f32(a+i);
            float32x2_t d2=vld1_f32(r+i+8);
            s0=vmlaq_f32(s0,va,vr0);
            s1=vmlaq_f32(s1,va,vextq_f32(vr0,vr1,2));
            s2=vmlaq_f32(s2,va,vr1);
            s3=vmlaq_f32(s3,va,vcombine_f32(vget_high_f32(vr1),d2));
            i+=4;
        }
        acc[0]+=(double)vgetq_lane_f32(s0,0)+(double)vgetq_lane_f32(s0,1)+
                (double)vgetq_lane_f32(s0,2)+(double)vgetq_lane_f32(s0,3);
        acc[1]+=(double)vgetq_lane_f32(s1,0)+(double)vgetq_lane_f32(s1,1)+
                (double)vgetq_lane_f32(s1,2)+(double)vgetq_lane_f32(s1,3);
        acc[2]+=(double)vgetq_lane_f32(s2,0)+(double)vgetq_lane_f32(s2,1)+
                (double)vgetq_lane_f32(s2,2)+(double)vgetq_lane_f32(s2,3);
        acc[3]+=(double)vgetq_lane_f32(s3,0)+(double)vgetq_lane_f32(s3,1)+
                (double)vgetq_lane_f32(s3,2)+(double)vgetq_lane_f32(s3,3);
    }
    for(;i<n;i++){
        double av=a[i];
        acc[0]+=av*r[i];acc[1]+=av*r[i+2];acc[2]+=av*r[i+4];acc[3]+=av*r[i+6];
    }
#else
    float s0=0,s1=0,s2=0,s3=0;
    size_t i=0;
    for(;i+4<=n;i+=4){
        float a0=a[i],a1=a[i+1],a2=a[i+2],a3=a[i+3];
        const float *rp=r+i;
        s0+=a0*rp[0]+a1*rp[1]+a2*rp[2]+a3*rp[3];
        s1+=a0*rp[2]+a1*rp[3]+a2*rp[4]+a3*rp[5];
        s2+=a0*rp[4]+a1*rp[5]+a2*rp[6]+a3*rp[7];
        s3+=a0*rp[6]+a1*rp[7]+a2*rp[8]+a3*rp[9];
    }
    acc[0]+=s0;acc[1]+=s1;acc[2]+=s2;acc[3]+=s3;
    for(;i<n;i++){
        double av=a[i];
        acc[0]+=av*r[i];acc[1]+=av*r[i+2];acc[2]+=av*r[i+4];acc[3]+=av*r[i+6];
    }
#endif
}
/* Exact algebraic stats for linear fractional lag in [base, base + 1):
   b[i] = (1 - f)*r0[i] + f*r1[i], so cross(f) = (1-f)*C0 + f*C1 and
   prepared(f) = (1-f)^2*E0 + 2*(1-f)*f*R01 + f^2*E1. One pass serves all 15-16 fractional steps. */
static void align_frac_stats_f32(const struct deck_capture *capture,const float *reference,int base,double out[5]){
    double c0=0,c1=0,e0=0,e1=0,r01=0;
    for(unsigned k=0;k<capture->runs;k++){
        const struct capture_run *run=&capture->run[k];
        const float *a=capture->pcm+(size_t)run->at*2;
        const float *r=reference+(size_t)(run->position-capture->low+SEARCH+base)*2;
        size_t n=(size_t)run->count*2,i=0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        if(n>=4){
            float32x4_t sc0=vdupq_n_f32(0),sc1=sc0,se0=sc0,se1=sc0,sr01=sc0;
            float32x4_t v0=vld1q_f32(r);
            for(;i+8<=n;i+=4){
                float32x4_t va=vld1q_f32(a+i);
                float32x4_t vn=vld1q_f32(r+i+4);
                float32x4_t v1=vextq_f32(v0,vn,2);
                sc0=vmlaq_f32(sc0,va,v0);
                sc1=vmlaq_f32(sc1,va,v1);
                se0=vmlaq_f32(se0,v0,v0);
                se1=vmlaq_f32(se1,v1,v1);
                sr01=vmlaq_f32(sr01,v0,v1);
                v0=vn;
            }
            if(i+4<=n){
                float32x4_t va=vld1q_f32(a+i);
                float32x2_t d1=vld1_f32(r+i+4);
                float32x4_t v1=vcombine_f32(vget_high_f32(v0),d1);
                sc0=vmlaq_f32(sc0,va,v0);
                sc1=vmlaq_f32(sc1,va,v1);
                se0=vmlaq_f32(se0,v0,v0);
                se1=vmlaq_f32(se1,v1,v1);
                sr01=vmlaq_f32(sr01,v0,v1);
                i+=4;
            }
            c0+=(double)vgetq_lane_f32(sc0,0)+(double)vgetq_lane_f32(sc0,1)+
                (double)vgetq_lane_f32(sc0,2)+(double)vgetq_lane_f32(sc0,3);
            c1+=(double)vgetq_lane_f32(sc1,0)+(double)vgetq_lane_f32(sc1,1)+
                (double)vgetq_lane_f32(sc1,2)+(double)vgetq_lane_f32(sc1,3);
            e0+=(double)vgetq_lane_f32(se0,0)+(double)vgetq_lane_f32(se0,1)+
                (double)vgetq_lane_f32(se0,2)+(double)vgetq_lane_f32(se0,3);
            e1+=(double)vgetq_lane_f32(se1,0)+(double)vgetq_lane_f32(se1,1)+
                (double)vgetq_lane_f32(se1,2)+(double)vgetq_lane_f32(se1,3);
            r01+=(double)vgetq_lane_f32(sr01,0)+(double)vgetq_lane_f32(sr01,1)+
                 (double)vgetq_lane_f32(sr01,2)+(double)vgetq_lane_f32(sr01,3);
        }
#else
        float sc0=0,sc1=0,se0=0,se1=0,sr01=0;
        for(;i+4<=n;i+=4){
            for(size_t j=0;j<4;j++){
                float av=a[i+j],b0=r[i+j],b1=r[i+j+2];
                sc0+=av*b0;sc1+=av*b1;se0+=b0*b0;se1+=b1*b1;sr01+=b0*b1;
            }
        }
        c0+=sc0;c1+=sc1;e0+=se0;e1+=se1;r01+=sr01;
#endif
        for(;i<n;i++){
            double av=a[i],b0=r[i],b1=r[i+2];
            c0+=av*b0;c1+=av*b1;e0+=b0*b0;e1+=b1*b1;r01+=b0*b1;
        }
    }
    out[0]=c0;out[1]=c1;out[2]=e0;out[3]=e1;out[4]=r01;
}
static void align_peak_push(double *peaks,int *locs,unsigned count,int merge_radius,int lag,double score){
    if(!(score>-2.0))return;
    unsigned slot=0;
    for(unsigned i=0;i<count;i++){
        if(abs(locs[i]-lag)<=merge_radius){slot=i;break;}
        if(peaks[i]<peaks[slot])slot=i;
    }
    if(score>peaks[slot]){peaks[slot]=score;locs[slot]=lag;}
}
static double align_peaks_min(const double *peaks,unsigned count){
    double mn=peaks[0];
    for(unsigned i=1;i<count;i++)if(peaks[i]<mn)mn=peaks[i];
    return mn;
}
static void align_score_range(const float *cap_pcm,const struct align_run *runs,unsigned nruns,double cap_orig,
                              const float *ref_pcm,const double *ref_e,int search_origin,double min_energy,
                              int lag_lo,int lag_hi,double *peaks,int *locs,unsigned max_peaks,int merge_radius){
    if(!(cap_orig>=min_energy)||lag_lo>lag_hi)return;
    int lag=lag_lo;
    for(;lag+3<=lag_hi;lag+=4){
        double cross[4]={0,0,0,0},prep[4]={0,0,0,0};
        for(unsigned k=0;k<nruns;k++){
            size_t base=runs[k].ref_off+(size_t)(search_origin+lag),cnt=runs[k].count;
            align_dot4_f32(cap_pcm+runs[k].at*2,ref_pcm+base*2,cnt*2,cross);
            prep[0]+=ref_e[base+cnt]-ref_e[base];
            prep[1]+=ref_e[base+1+cnt]-ref_e[base+1];
            prep[2]+=ref_e[base+2+cnt]-ref_e[base+2];
            prep[3]+=ref_e[base+3+cnt]-ref_e[base+3];
        }
        for(int j=0;j<4;j++){
            double score=!(prep[j]>=min_energy)?0.0:cross[j]/sqrt(cap_orig*prep[j]);
            align_peak_push(peaks,locs,max_peaks,merge_radius,lag+j,score);
        }
    }
    for(;lag<=lag_hi;lag++){
        double cross=0,prep=0;
        for(unsigned k=0;k<nruns;k++){
            size_t base=runs[k].ref_off+(size_t)(search_origin+lag),cnt=runs[k].count;
            cross+=align_dot1_f32(cap_pcm+runs[k].at*2,ref_pcm+base*2,cnt*2);
            prep+=ref_e[base+cnt]-ref_e[base];
        }
        double score=!(prep>=min_energy)?0.0:cross/sqrt(cap_orig*prep);
        align_peak_push(peaks,locs,max_peaks,merge_radius,lag,score);
    }
}
/* Adds dot(a[0..n-1], rp[j][0..n-1]) into acc[j] and dot(a[0..n-1], rp[j][2..n+1]) into acc[j+4]
   for j = 0..3 (eight consecutive full-rate lags at stride 4). n is even; rp[j] readable through rp[j][n+1]. */
static void align_dot8_s4_f32(const float *a,const float *const rp[4],size_t n,double acc[8]){
    const float *r0=rp[0],*r1=rp[1],*r2=rp[2],*r3=rp[3];
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    size_t i=0;
    if(n>=4){
        float32x4_t s0=vdupq_n_f32(0),s1=s0,s2=s0,s3=s0,s4=s0,s5=s0,s6=s0,s7=s0;
        float32x4_t v0=vld1q_f32(r0),v1=vld1q_f32(r1),v2=vld1q_f32(r2),v3=vld1q_f32(r3);
        for(;i+8<=n;i+=4){
            float32x4_t va=vld1q_f32(a+i),vn;
            vn=vld1q_f32(r0+i+4);s0=vmlaq_f32(s0,va,v0);s4=vmlaq_f32(s4,va,vextq_f32(v0,vn,2));v0=vn;
            vn=vld1q_f32(r1+i+4);s1=vmlaq_f32(s1,va,v1);s5=vmlaq_f32(s5,va,vextq_f32(v1,vn,2));v1=vn;
            vn=vld1q_f32(r2+i+4);s2=vmlaq_f32(s2,va,v2);s6=vmlaq_f32(s6,va,vextq_f32(v2,vn,2));v2=vn;
            vn=vld1q_f32(r3+i+4);s3=vmlaq_f32(s3,va,v3);s7=vmlaq_f32(s7,va,vextq_f32(v3,vn,2));v3=vn;
        }
        if(i+4<=n){
            float32x4_t va=vld1q_f32(a+i),u;
            u=vcombine_f32(vget_high_f32(v0),vld1_f32(r0+i+4));s0=vmlaq_f32(s0,va,v0);s4=vmlaq_f32(s4,va,u);
            u=vcombine_f32(vget_high_f32(v1),vld1_f32(r1+i+4));s1=vmlaq_f32(s1,va,v1);s5=vmlaq_f32(s5,va,u);
            u=vcombine_f32(vget_high_f32(v2),vld1_f32(r2+i+4));s2=vmlaq_f32(s2,va,v2);s6=vmlaq_f32(s6,va,u);
            u=vcombine_f32(vget_high_f32(v3),vld1_f32(r3+i+4));s3=vmlaq_f32(s3,va,v3);s7=vmlaq_f32(s7,va,u);
            i+=4;
        }
        acc[0]+=(double)vgetq_lane_f32(s0,0)+(double)vgetq_lane_f32(s0,1)+(double)vgetq_lane_f32(s0,2)+(double)vgetq_lane_f32(s0,3);
        acc[1]+=(double)vgetq_lane_f32(s1,0)+(double)vgetq_lane_f32(s1,1)+(double)vgetq_lane_f32(s1,2)+(double)vgetq_lane_f32(s1,3);
        acc[2]+=(double)vgetq_lane_f32(s2,0)+(double)vgetq_lane_f32(s2,1)+(double)vgetq_lane_f32(s2,2)+(double)vgetq_lane_f32(s2,3);
        acc[3]+=(double)vgetq_lane_f32(s3,0)+(double)vgetq_lane_f32(s3,1)+(double)vgetq_lane_f32(s3,2)+(double)vgetq_lane_f32(s3,3);
        acc[4]+=(double)vgetq_lane_f32(s4,0)+(double)vgetq_lane_f32(s4,1)+(double)vgetq_lane_f32(s4,2)+(double)vgetq_lane_f32(s4,3);
        acc[5]+=(double)vgetq_lane_f32(s5,0)+(double)vgetq_lane_f32(s5,1)+(double)vgetq_lane_f32(s5,2)+(double)vgetq_lane_f32(s5,3);
        acc[6]+=(double)vgetq_lane_f32(s6,0)+(double)vgetq_lane_f32(s6,1)+(double)vgetq_lane_f32(s6,2)+(double)vgetq_lane_f32(s6,3);
        acc[7]+=(double)vgetq_lane_f32(s7,0)+(double)vgetq_lane_f32(s7,1)+(double)vgetq_lane_f32(s7,2)+(double)vgetq_lane_f32(s7,3);
    }
    for(;i<n;i++){
        double av=a[i];
        acc[0]+=av*r0[i];acc[1]+=av*r1[i];acc[2]+=av*r2[i];acc[3]+=av*r3[i];
        acc[4]+=av*r0[i+2];acc[5]+=av*r1[i+2];acc[6]+=av*r2[i+2];acc[7]+=av*r3[i+2];
    }
#else
    float s0=0,s1=0,s2=0,s3=0,s4=0,s5=0,s6=0,s7=0;
    size_t i=0;
    for(;i+4<=n;i+=4){
        float a0=a[i],a1=a[i+1],a2=a[i+2],a3=a[i+3];
        const float *p0=r0+i,*p1=r1+i,*p2=r2+i,*p3=r3+i;
        s0+=a0*p0[0]+a1*p0[1]+a2*p0[2]+a3*p0[3];
        s1+=a0*p1[0]+a1*p1[1]+a2*p1[2]+a3*p1[3];
        s2+=a0*p2[0]+a1*p2[1]+a2*p2[2]+a3*p2[3];
        s3+=a0*p3[0]+a1*p3[1]+a2*p3[2]+a3*p3[3];
        s4+=a0*p0[2]+a1*p0[3]+a2*p0[4]+a3*p0[5];
        s5+=a0*p1[2]+a1*p1[3]+a2*p1[4]+a3*p1[5];
        s6+=a0*p2[2]+a1*p2[3]+a2*p2[4]+a3*p2[5];
        s7+=a0*p3[2]+a1*p3[3]+a2*p3[4]+a3*p3[5];
    }
    acc[0]+=s0;acc[1]+=s1;acc[2]+=s2;acc[3]+=s3;
    acc[4]+=s4;acc[5]+=s5;acc[6]+=s6;acc[7]+=s7;
    for(;i<n;i++){
        double av=a[i];
        acc[0]+=av*r0[i];acc[1]+=av*r1[i];acc[2]+=av*r2[i];acc[3]+=av*r3[i];
        acc[4]+=av*r0[i+2];acc[5]+=av*r1[i+2];acc[6]+=av*r2[i+2];acc[7]+=av*r3[i+2];
    }
#endif
}
struct align_s4_plan { size_t off,at,cnt; const float *rp[4]; const double *de[4]; };
/* Exact 4-phase stride-4 NEON scan across [-SEARCH+1, SEARCH-1], evaluating the exact step=4 correlation
   objective without boxcar nulls, half-bin phase cancellation, or coarse peak-table overflow. */
static void align_score_s4(const struct deck_capture *capture,const float *reference,size_t native_count,
                           float *cap_s4,float *ref_p,double *ref_pe,double *peaks,int *locs){
    struct align_s4_plan plans[CAPTURE_RUNS];
    unsigned nruns=0;size_t s4_total=0;double s4_orig=0;
    for(unsigned k=0;k<capture->runs;k++){
        const struct capture_run *run=&capture->run[k];
        if(!run->count)continue;
        size_t cnt4=((size_t)run->count+3u)/4u;
        const float *src=capture->pcm+(size_t)run->at*2;
        float *dst=cap_s4+s4_total*2;
        for(size_t m=0;m<cnt4;m++){
            float l=src[m*8],r=src[m*8+1];
            dst[m*2]=l;dst[m*2+1]=r;
            s4_orig+=(double)l*(double)l+(double)r*(double)r;
        }
        plans[nruns]=(struct align_s4_plan){.off=(size_t)(run->position-capture->low),.at=s4_total,.cnt=cnt4};
        nruns++;s4_total+=cnt4;
    }
    if(!(s4_orig>=0.00001&&s4_orig<=1e30))return;
    size_t pstride=(native_count+3u)/4u+4u;
    for(unsigned p=0;p<4;p++){
        float *dst=ref_p+p*pstride*2;
        double *de=ref_pe+p*(pstride+1);
        de[0]=0.0;
        size_t m=0;
        for(size_t idx=p;idx<native_count;idx+=4,m++){
            float l=reference[idx*2],r=reference[idx*2+1];
            dst[m*2]=l;dst[m*2+1]=r;
            de[m+1]=de[m]+(double)l*(double)l+(double)r*(double)r;
        }
        for(;m<pstride;m++){dst[m*2]=0.0f;dst[m*2+1]=0.0f;de[m+1]=de[m];}
    }
    int lag=-SEARCH+1;
    for(unsigned k=0;k<nruns;k++){
        size_t b0=plans[k].off+(size_t)(SEARCH+lag);
        for(unsigned j=0;j<4;j++){
            size_t bj=b0+j,ph=bj&3u,q=bj>>2;
            plans[k].rp[j]=ref_p+(ph*pstride+q)*2;
            plans[k].de[j]=ref_pe+ph*(pstride+1)+q;
        }
    }
    double min_peak=align_peaks_min(peaks,16),thresh_factor=0.0;
    for(;lag+7<SEARCH;lag+=8){
        double cross[8]={0,0,0,0,0,0,0,0},prep[8]={0,0,0,0,0,0,0,0};
        for(unsigned k=0;k<nruns;k++){
            size_t cnt=plans[k].cnt;
            align_dot8_s4_f32(cap_s4+plans[k].at*2,plans[k].rp,cnt*2,cross);
            for(unsigned j=0;j<4;j++){
                const double *de=plans[k].de[j];
                prep[j]+=de[cnt]-de[0];
                prep[j+4]+=de[cnt+1]-de[1];
                plans[k].rp[j]+=4;
                plans[k].de[j]+=2;
            }
        }
        for(int j=0;j<8;j++){
            if(!(prep[j]>=0.00001)){
                if(0.0>min_peak){
                    align_peak_push(peaks,locs,16,3,lag+j,0.0);
                    min_peak=align_peaks_min(peaks,16);
                    thresh_factor=min_peak>0.0?(min_peak*min_peak*0.999998)*s4_orig:0.0;
                }
                continue;
            }
            if(min_peak>=0.0&&(cross[j]<=0.0||cross[j]*cross[j]<=thresh_factor*prep[j]))continue;
            double score=cross[j]/sqrt(s4_orig*prep[j]);
            if(score>min_peak){
                align_peak_push(peaks,locs,16,3,lag+j,score);
                min_peak=align_peaks_min(peaks,16);
                thresh_factor=min_peak>0.0?(min_peak*min_peak*0.999998)*s4_orig:0.0;
            }
        }
    }
    for(;lag<SEARCH;lag++){
        double cross=0,prep=0;
        for(unsigned k=0;k<nruns;k++){
            size_t bj=plans[k].off+(size_t)(SEARCH+lag),ph=bj&3u,q=bj>>2,cnt=plans[k].cnt;
            cross+=align_dot1_f32(cap_s4+plans[k].at*2,ref_p+(ph*pstride+q)*2,cnt*2);
            const double *de=ref_pe+ph*(pstride+1);
            prep+=de[q+cnt]-de[q];
        }
        double score=!(prep>=0.00001)?0.0:cross/sqrt(s4_orig*prep);
        align_peak_push(peaks,locs,16,3,lag,score);
    }
}
static unsigned align_build_spans(const int *locs,unsigned count,int scale_factor,int radius,
                                  int min_lag,int max_lag,struct align_span *spans){
    unsigned n=0;
    for(unsigned i=0;i<count;i++){
        if(locs[i]<=-SEARCH*2)continue;
        int center=locs[i]*scale_factor,lo=center-radius,hi=center+radius;
        if(lo<min_lag)lo=min_lag;
        if(hi>max_lag)hi=max_lag;
        if(lo<=hi)spans[n++]=(struct align_span){lo,hi};
    }
    for(unsigned i=1;i<n;i++){
        struct align_span key=spans[i];unsigned j=i;
        while(j>0&&spans[j-1].lo>key.lo){spans[j]=spans[j-1];j--;}
        spans[j]=key;
    }
    unsigned merged=0;
    for(unsigned i=0;i<n;i++){
        if(merged>0&&spans[i].lo<=spans[merged-1].hi+1){
            if(spans[i].hi>spans[merged-1].hi)spans[merged-1].hi=spans[i].hi;
        }else spans[merged++]=spans[i];
    }
    return merged;
}
static size_t align_decimate_ref(const float *ref,size_t ref_frames,unsigned factor,float *out,double *out_e){
    size_t count=ref_frames/factor;
    out_e[0]=0.0;
    for(size_t m=0;m<count;m++){
        const float *rp=ref+m*(size_t)factor*2;
        float sl=0,sr=0;
        for(unsigned j=0;j<factor;j++){sl+=rp[j*2];sr+=rp[j*2+1];}
        out[m*2]=sl;out[m*2+1]=sr;
        out_e[m+1]=out_e[m]+(double)sl*(double)sl+(double)sr*(double)sr;
    }
    return count;
}
static size_t align_decimate_cap(const struct deck_capture *capture,unsigned factor,float *cap_out,
                                 struct align_run *runs_out,unsigned *nruns_out,double *orig_out){
    unsigned nruns=0;size_t total=0;double orig=0;
    for(unsigned k=0;k<capture->runs;k++){
        const struct capture_run *run=&capture->run[k];
        size_t run_off=(size_t)(run->position-capture->low);
        size_t pad=(factor-(run_off%factor))%factor;
        if(run->count<=pad)continue;
        size_t cnt=(run->count-pad)/factor;
        if(!cnt)continue;
        const float *src=capture->pcm+((size_t)run->at+pad)*2;
        float *dst=cap_out+total*2;
        for(size_t m=0;m<cnt;m++){
            const float *sp=src+m*(size_t)factor*2;
            float sl=0,sr=0;
            for(unsigned j=0;j<factor;j++){sl+=sp[j*2];sr+=sp[j*2+1];}
            dst[m*2]=sl;dst[m*2+1]=sr;
            orig+=(double)sl*(double)sl+(double)sr*(double)sr;
        }
        runs_out[nruns++]=(struct align_run){(run_off+pad)/factor,total,cnt};
        total+=cnt;
    }
    *nruns_out=nruns;*orig_out=orig;
    return total;
}
/* Correlates capture against resampled reference[0..native_count-1] over lags (-reach, +reach).
   1 unique peak with *offset_out, *scale_out, *score_out; 0 weak/ambiguous (*score_out set); -1 out of memory. */
static int align_correlate_within(const struct deck_capture *capture,const float *reference,size_t native_count,
                                  int reach,double *offset_out,double *scale_out,double *score_out){
    if(reach<1)reach=1;
    if(reach>SEARCH)reach=SEARCH;
    if(!capture||!reference||!capture->runs||capture->runs>CAPTURE_RUNS||capture->high<=capture->low||
       capture->high-capture->low>(int64_t)CAPTURE_SPAN*4||
       native_count<(size_t)(capture->high-capture->low)+SEARCH*2+2){*score_out=0.0;return 0;}
    struct align_run full_runs[CAPTURE_RUNS];
    double full_orig=0;
    for(unsigned k=0;k<capture->runs;k++){
        const struct capture_run *run=&capture->run[k];
        if(run->at>CAPTURE||run->count>CAPTURE-run->at||run->position<capture->low||
           run->position+(int64_t)run->count>capture->high){*score_out=0.0;return 0;}
        full_runs[k]=(struct align_run){(size_t)(run->position-capture->low),(size_t)run->at,(size_t)run->count};
        full_orig+=align_energy_f32(capture->pcm+(size_t)run->at*2,(size_t)run->count*2);
    }
    if(!(full_orig>=0.00001&&full_orig<=1e30)){*score_out=0.0;return 0;}
    size_t pstride=(native_count+3u)/4u+4u,half_ref=native_count/2;
    size_t ref_c_frames=4*pstride>half_ref?4*pstride:half_ref;
    size_t ref_ce_len=4*(pstride+1)>half_ref+1?4*(pstride+1):half_ref+1;
    size_t cap_c_frames=CAPTURE/2+CAPTURE_RUNS;
    double *full_ref_e=malloc((native_count+1)*sizeof(double));
    float *ref_c=malloc((ref_c_frames?ref_c_frames:1)*2*sizeof(float));
    double *ref_c_e=malloc(ref_ce_len*sizeof(double));
    float *cap_c=malloc(cap_c_frames*2*sizeof(float));
    if(!full_ref_e||!ref_c||!ref_c_e||!cap_c){free(full_ref_e);free(ref_c);free(ref_c_e);free(cap_c);return -1;}
    float *clean_ref=NULL;
    full_ref_e[0]=0.0;
    for(size_t i=0;i<native_count;i++){
        double l=reference[i*2],r=reference[i*2+1];
        full_ref_e[i+1]=full_ref_e[i]+l*l+r*r;
    }
    if(!(full_ref_e[native_count]<=1e30)){
        clean_ref=malloc(native_count*2*sizeof(float));
        if(!clean_ref){free(full_ref_e);free(ref_c);free(ref_c_e);free(cap_c);return -1;}
        full_ref_e[0]=0.0;
        for(size_t i=0;i<native_count;i++){
            float lf=reference[i*2],rf=reference[i*2+1];
            if(!(lf>=-1e15f&&lf<=1e15f))lf=0.0f;
            if(!(rf>=-1e15f&&rf<=1e15f))rf=0.0f;
            clean_ref[i*2]=lf;clean_ref[i*2+1]=rf;
            full_ref_e[i+1]=full_ref_e[i]+(double)lf*(double)lf+(double)rf*(double)rf;
        }
        reference=clean_ref;
    }
    double full_ref_total=full_ref_e[native_count];
    if(!(full_ref_total>=0.00001)){
        free(clean_ref);free(full_ref_e);free(ref_c);free(ref_c_e);free(cap_c);
        *score_out=0.0;return 0;
    }
    double peaks[16];int locations[16];
    for(unsigned i=0;i<16;i++){peaks[i]=-2.0;locations[i]=-SEARCH*2;}
    if(reach<SEARCH){
        align_score_range(capture->pcm,full_runs,capture->runs,full_orig,reference,full_ref_e,SEARCH,0.00001,
                          -reach+1,reach-1,peaks,locations,16,3);
    }else{
    struct align_run cruns[CAPTURE_RUNS];unsigned cnruns=0;double corig=0;
    int used_coarse=0;
    size_t cframes=align_decimate_cap(capture,8,cap_c,cruns,&cnruns,&corig);
    /* Tier 1 soundness: >=0.62 boxcar-8 energy retention prevents half-bin phase cancellation (rejecting 2.5 kHz
       bandpass ~0.49 while admitting broadband stems ~0.69), and unsaturated peak tables (min_peak < 0.88 at D=8
       and D=2) guarantee no >=0.992 candidate was evicted by a periodic low-frequency carrier (>=0.94). */
    if(cframes>=128&&corig>=0.62*8.0*full_orig){
        size_t c8_ref=align_decimate_ref(reference,native_count,8,ref_c,ref_c_e);
        if(ref_c_e[c8_ref]>=0.62*8.0*full_ref_total){
            double c8_peaks[48];int c8_locs[48];
            for(unsigned i=0;i<48;i++){c8_peaks[i]=-2.0;c8_locs[i]=-SEARCH*2;}
            align_score_range(cap_c,cruns,cnruns,corig,ref_c,ref_c_e,SEARCH/8,1e-10,
                              -SEARCH/8,SEARCH/8,c8_peaks,c8_locs,48,1);
            if(align_peaks_min(c8_peaks,48)<0.88){
                struct align_span spans[48];
                unsigned nspans=align_build_spans(c8_locs,48,4,6,-SEARCH/2,SEARCH/2,spans);
                double c2_peaks[24];int c2_locs[24];
                for(unsigned i=0;i<24;i++){c2_peaks[i]=-2.0;c2_locs[i]=-SEARCH*2;}
                cframes=align_decimate_cap(capture,2,cap_c,cruns,&cnruns,&corig);
                align_decimate_ref(reference,native_count,2,ref_c,ref_c_e);
                for(unsigned s_i=0;s_i<nspans;s_i++)
                    align_score_range(cap_c,cruns,cnruns,corig,ref_c,ref_c_e,SEARCH/2,1e-10,
                                      spans[s_i].lo,spans[s_i].hi,c2_peaks,c2_locs,24,2);
                if(align_peaks_min(c2_peaks,24)<0.88){
                    nspans=align_build_spans(c2_locs,24,2,6,-SEARCH+1,SEARCH-1,spans);
                    for(unsigned s_i=0;s_i<nspans;s_i++)
                        align_score_range(capture->pcm,full_runs,capture->runs,full_orig,reference,full_ref_e,SEARCH,0.00001,
                                          spans[s_i].lo,spans[s_i].hi,peaks,locations,16,3);
                    used_coarse=1;
                }
            }
        }
    }
    if(!used_coarse){
        for(unsigned i=0;i<16;i++){peaks[i]=-1.0;locations[i]=-SEARCH*2;}
        align_score_s4(capture,reference,native_count,cap_c,ref_c,ref_c_e,peaks,locations);
    }
    }
    free(full_ref_e);free(ref_c);free(ref_c_e);free(cap_c);
    double best_score=-1,scale=1,offset=0,refined[16],positions[16];
    for(unsigned peak=0;peak<16;peak++){
        int loc=locations[peak];
        refined[peak]=-1;positions[peak]=loc;
        if(loc<=-SEARCH*2)continue;
        for(int half=0;half<2;half++){
            int base=half?loc:loc-1,p0=half?0:-15,p1=half?15:-1;
            if(base<-SEARCH||base>=SEARCH)continue;
            int any=0;
            for(int part=p0;part<=p1;part++){
                double cand=loc+part*0.05;
                if(cand>-SEARCH&&cand<SEARCH){any=1;break;}
            }
            if(!any)continue;
            double st[5];
            align_frac_stats_f32(capture,reference,base,st);
            for(int part=p0;part<=p1;part++){
                double candidate=loc+part*0.05;
                if(candidate<=-SEARCH||candidate>=SEARCH)continue;
                double f=candidate-base,u=1.0-f;
                double cross=u*st[0]+f*st[1];
                double prepared=u*u*st[2]+2.0*u*f*st[4]+f*f*st[3];
                double candidate_scale=1,score=0;
                if(prepared>=0.00001){candidate_scale=cross/prepared;score=cross/sqrt(full_orig*prepared);if(score>1.0)score=1.0;}
                if(score>refined[peak]){refined[peak]=score;positions[peak]=candidate;}
                if(score>best_score){best_score=score;offset=candidate;scale=candidate_scale;}
            }
        }
    }
    free(clean_ref);
    *score_out=best_score;
    if(!(best_score>=0.995)||!(scale>=0.1&&scale<=8.0))return 0;
    for(unsigned peak=0;peak<16;peak++)if(fabs(positions[peak]-offset)>4&&refined[peak]>best_score-0.003)return 0;
    *offset_out=offset;*scale_out=scale;
    return 1;
}
static int align_correlate(const struct deck_capture *capture,const float *reference,size_t native_count,
                           double *offset_out,double *scale_out,double *score_out){
    return align_correlate_within(capture,reference,native_count,SEARCH,offset_out,scale_out,score_out);
}
/* Different rates: compare only their common band. Linear interpolation of a 44.1 kHz reference has
   images and a different top octave from the native track. This symmetric, zero-phase FIR is applied to
   BOTH sides, on the worker. Each capture run loses its edges: a gap between runs is never filtered as
   audio. Equal-rate estimates never enter here. */
#define ALIGN_BAND_MAX_RADIUS 64u
static void align_band_filter(const float *in,float *out,size_t frames,unsigned radius,const float *kernel){
    memset(out,0,frames*2*sizeof(*out));
    size_t i=radius;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    for(;i+1+radius<frames;i+=2){
        float32x4_t sum=vmulq_n_f32(vld1q_f32(in+i*2),kernel[0]);
        for(unsigned k=1;k<=radius;k++)
            sum=vmlaq_n_f32(sum,vaddq_f32(vld1q_f32(in+(i-k)*2),vld1q_f32(in+(i+k)*2)),kernel[k]);
        vst1q_f32(out+i*2,sum);
    }
#endif
    for(;i+radius<frames;i++)for(unsigned c=0;c<2;c++){
        float sum=in[i*2+c]*kernel[0];
        for(unsigned k=1;k<=radius;k++)sum+=(in[(i-k)*2+c]+in[(i+k)*2+c])*kernel[k];
        out[i*2+c]=sum;
    }
}
static __attribute__((noinline)) int align_common_band(const struct deck_capture *capture,const float *reference,size_t frames,
                              uint32_t rate,int reach,double *offset,double *scale,double *score){
    const unsigned radius=(rate+1499u)/1500u;
    if(!radius||radius>ALIGN_BAND_MAX_RADIUS)return -1;
    float kernel[ALIGN_BAND_MAX_RADIUS+1];double norm=0,cut=8000.0/rate;
    for(unsigned k=0;k<=radius;k++){
        const double x=2.0*3.14159265358979323846*cut*k;
        kernel[k]=(float)((k?sin(x)/x:1.0)*(0.42+0.5*cos(3.14159265358979323846*k/radius)+
                      0.08*cos(2.0*3.14159265358979323846*k/radius)));
        norm+=(k?2:1)*kernel[k];
    }
    for(unsigned k=0;k<=radius;k++)kernel[k]=(float)(kernel[k]/norm);
    struct deck_capture filtered=*capture;
    for(unsigned r=0;r<capture->runs;r++){
        const struct capture_run *run=&capture->run[r];
        if(run->at>CAPTURE||run->count>CAPTURE-run->at||run->position<capture->low||
           run->position+(int64_t)run->count>capture->high){*score=0;return 0;}
        if(run->count<=2u*radius){filtered.run[r].count=0;continue;}
        align_band_filter(capture->pcm+run->at*2,filtered.pcm+run->at*2,run->count,radius,kernel);
        filtered.run[r].at+=radius;filtered.run[r].position+=radius;filtered.run[r].count-=2u*radius;
    }
    float *band=malloc(frames*2*sizeof(*band));if(!band)return -1;
    align_band_filter(reference,band,frames,radius,kernel);
    int got=align_correlate_within(&filtered,band,frames,reach,offset,scale,score);
    free(band);return got;
}
static __attribute__((noinline)) int align_common_estimate(struct xz_oc_stream *s,const struct deck_capture *capture,
                        float *raw,float *reference,size_t frames,int reach,double *offset_out,double *scale_out,double *score_out){
    free(raw);
    double offset=0,scale=1,score=-1;
    int got=align_common_band(capture,reference,frames,s->rate,reach,&offset,&scale,&score);
    free(reference);
    if(got<0)return -1;
    s->attempts++;
    {float best=(float)score;__atomic_store(&s->diag_best,&best,__ATOMIC_RELAXED);}
    if(!got){__atomic_add_fetch(&s->diag_weak,1,__ATOMIC_RELAXED);return 0;}
    *offset_out=offset;*scale_out=scale;*score_out=score;return 1;
}
/* One estimate of the offset from the deck frames captured (runs within [low, high)): 1 with *offset_out, *scale_out
   and *score_out; 0 not usable (no single clear peak), or with *missing set: the full mix there is not in yet (a live
   stream); -1 out of memory or unreadable. */
static int align_estimate_within(struct xz_oc_stream *s,const struct deck_capture *capture,int reach,double *offset_out,
                          double *scale_out,double *score_out,int *missing){
    *missing=0;
    if(!s||!s->rate||!capture||!capture->runs||capture->runs>CAPTURE_RUNS||capture->high<=capture->low||
       capture->high-capture->low>(int64_t)CAPTURE_SPAN*4)return -1;
    const uint32_t source_rate=stem_rate(s); /* immutable for the life of this stream */
    int64_t position=capture->low;
    size_t native_count=(size_t)(capture->high-capture->low)+SEARCH*2+2;
    double first=(double)(position-SEARCH)*source_rate/s->rate;
    int64_t raw_first=(int64_t)floor(first);
    size_t raw_count=(size_t)ceil((double)native_count*source_rate/s->rate)+3;
    float *raw=malloc(raw_count*2*sizeof(float));float *reference=malloc(native_count*2*sizeof(float));
    if(!raw||!reference){free(raw);free(reference);return -1;}
    /* A search near the expected place reads what it looks at, and leaves the rest silent. */
    size_t from=0,count=raw_count;
    if(reach<SEARCH&&source_rate==s->rate){from=(size_t)(SEARCH-reach-4);count=raw_count-2*from;memset(raw,0,raw_count*2*sizeof(float));}
    int read=prepared_read(s,0,raw_first+(int64_t)from,count,raw+from*2);
    __atomic_add_fetch(&s->diag_estimates,1,__ATOMIC_RELAXED);
    if(read==XZ_OC_DAMAGED){free(raw);free(reference);*score_out=0;return 0;} /* no estimate at this place; another will do */
    if(read){free(raw);free(reference);if(read>0){*missing=1;__atomic_add_fetch(&s->diag_missing,1,__ATOMIC_RELAXED);}return read<0?-1:0;} /* a live full mix that is not there yet: try again later */
    if(source_rate==s->rate&&first==(double)raw_first){
        size_t copy=native_count<raw_count-1?native_count:raw_count-1;
        memcpy(reference,raw,copy*2*sizeof(float));
        if(copy<native_count)memset(reference+copy*2,0,(native_count-copy)*2*sizeof(float));
    }else{
        double ratio=(double)source_rate/s->rate;
        for(size_t i=0;i<native_count;i++){
            double at=first+(double)i*ratio-(double)raw_first;
            if(at<0||at>=(double)(raw_count-1)){reference[i*2]=0;reference[i*2+1]=0;}
            else{
                size_t idx=(size_t)at;double fraction=at-(double)idx,inv=1.0-fraction;
                reference[i*2]=(float)(inv*raw[idx*2]+fraction*raw[(idx+1)*2]);
                reference[i*2+1]=(float)(inv*raw[idx*2+1]+fraction*raw[(idx+1)*2+1]);
            }
        }
        return align_common_estimate(s,capture,raw,reference,native_count,reach,offset_out,scale_out,score_out);
    }
    free(raw);
    double offset=0,scale=1,best_score=-1;
    int got=reach>=SEARCH?align_correlate(capture,reference,native_count,&offset,&scale,&best_score)
                         :align_correlate_within(capture,reference,native_count,reach,&offset,&scale,&best_score);
    free(reference);
    if(got<0)return -1;
    s->attempts++;
    {float best_f=(float)best_score;__atomic_store(&s->diag_best,&best_f,__ATOMIC_RELAXED);}
    if(!got){__atomic_add_fetch(&s->diag_weak,1,__ATOMIC_RELAXED);return 0;}
    *offset_out=offset;*scale_out=scale;*score_out=best_score;
    return 1;
}
static int align_estimate(struct xz_oc_stream *s,const struct deck_capture *capture,double *offset_out,
                          double *scale_out,double *score_out,int *missing){
    return align_estimate_within(s,capture,SEARCH,offset_out,scale_out,score_out,missing);
}
/* The capture is the track file's own decode. For a lossless track the prepared set was made from these very samples,
   so it starts at the same place (file_shift: where the deck counts that place). That one place is checked (a search a
   hundredth as long); anything else gets the full search. So does an AAC track's set as long as the track itself: the
   desktop app decodes M4A with this decoder and keeps the encoder's delay. A set made from a trimmed decode is shorter
   by at least that delay (1024 frames in ffmpeg's files, 2112 in Apple's) and gets the full search. Without this a
   track that repeats within the search (a loop, a held tone) has several equal peaks and is never lined up. */
#define FILE_REACH 64
static int whole_length(const struct xz_oc_stream *s){
    int64_t stems=(int64_t)stem_frames(s)*s->rate,track=(int64_t)xz_stem_media_frames(s->media)*stem_rate(s);
    int64_t apart=stems>track?stems-track:track-stems;
    return apart<=4*(int64_t)(stem_rate(s)>s->rate?stem_rate(s):s->rate); /* resampling rounds a length up, twice at most */
}
static int file_estimate(struct xz_oc_stream *s,const struct deck_capture *capture,double *offset_out,
                          double *scale_out,double *score_out,int *missing){
    if(!s->live&&!s->file_shift&&(xz_stem_media_lossless(s->media)||(xz_stem_media_aac(s->media)&&whole_length(s)))){
        int got=align_estimate_within(s,capture,FILE_REACH,offset_out,scale_out,score_out,missing);
        if(got<0||*missing)return got;
        if(got&&fabs(*offset_out)<=1){
            /* Low-bitrate AAC holds bands of noise the decoder makes up, other noise after a seek than when the set was
               made. That blurs the match by a fraction of a frame; the place itself is known. */
            if(xz_stem_media_aac(s->media)&&fabs(*offset_out)<=0.5)*offset_out=0;
            return got;
        }
    }
    return align_estimate(s,capture,offset_out,scale_out,score_out,missing);
}
/* Two estimates at places at least 512 frames apart that agree (within 1.25 frames and 8 % of level): aligned, at
   their mean. 1 aligned now; 0 not yet. */
static int confirm(struct xz_oc_stream *s,double offset,double scale,double best_score,int64_t position){
    int conf=__atomic_load_n(&s->confirmations,__ATOMIC_RELAXED);
    float sc=(float)best_score;
    if(!conf||fabs(s->offset-offset)>1.25||fabs(s->scale-scale)>s->scale*0.08){
        __atomic_store_n(&s->confirmations,1,__ATOMIC_RELAXED);
        s->offset=offset;s->scale=scale;s->previous_position=position;
        __atomic_store(&s->score,&sc,__ATOMIC_RELAXED);
        return 0;
    }
    if(llabs(position-s->previous_position)<512)return 0;
    s->offset=(s->offset+offset)*0.5;s->scale=(s->scale+scale)*0.5;
    __atomic_store(&s->score,&sc,__ATOMIC_RELAXED);
    __atomic_store_n(&s->confirmations,conf+1,__ATOMIC_RELAXED);
    publish_alignment(s);
    return 1;
}
static int align(struct xz_oc_stream *s){
    double offset=0,scale=1,best_score=0;int missing;
    int got=align_estimate(s,&s->capture,&offset,&scale,&best_score,&missing);
    if(got<=0)return got;
    return confirm(s,offset,scale,best_score,s->capture.low);
}
/* ---- a live stream on a deck that does not play: line up from the track file ----
   The stream lines the stems up with what the deck plays by correlating the deck's audio with the full mix. A deck
   cued and paused plays nothing, so before 2026-11-27 nothing was lined up, and nothing built, until PLAY (unit,
   r145: both decks cued 200 s with every page in, store empty; then usable only at the track's end). The track file
   itself is what the deck plays: decoded here as the stock player decodes it (stem_media.c: an MP3 tag's delay never
   trimmed; an info frame the stock reader decodes as 1152 frames of silence shows in its length, file_shift), at
   places from the deck's position on, it gives the same two agreeing estimates. Once the deck plays, its own audio checks the result: an offset off
   by more than a quarter frame, seen twice, is replaced by the playing deck's and the store is built again. */
#define FILE_PLACES 10u
static const unsigned file_seconds[FILE_PLACES]={0,1,3,6,10,15,20,30,45,60};
static void file_say(struct xz_oc_stream *s,const char *what){
    if(!xz_log)return;
    char line[240];snprintf(line,sizeof line,"STEMS %s: %s",s->live?"live":s->owned?"deck 3/4":"prepared",what);xz_log(line);
}
static void file_close(struct xz_oc_stream *s){if(s->media){xz_stem_media_close(s->media);s->media=NULL;}}
/* Worker, a live stream not aligned yet: one place tried. 1 aligned from the file; 0 not (yet); -1 unreadable. */
static int file_align_step(struct xz_oc_stream *s){
    if(s->file_align<0||s->file_align==2)return 0;
    uint32_t now=worker_ms();
    if(s->file_align==1&&(uint32_t)(now-s->file_at_ms)<50u)return 0;
    if(xz_ram_track_load_window?xz_ram_track_load_window():(xz_ram_track_load_busy&&xz_ram_track_load_busy()))return 0; /* a track loading has the stick first, not a paused RAM copier */
    s->file_at_ms=now?now:1u;
    char line[200];
    if(!s->media){
        if(!s->source[0]){s->file_align=-1;return 0;}
        s->media=xz_stem_media_open(s->source,s->owned?s->owned_media:XZ_STEM_MEDIA_UNTRIMMED_ALL);
        if(!s->media||xz_stem_media_rate(s->media)!=s->rate){
            snprintf(line,sizeof line,"the track file cannot line the stems up (%s); the deck's own audio will, once it plays",
                     s->media?"its rate is not the deck's":"not readable");
            file_say(s,line);file_close(s);s->file_align=-1;return 0;
        }
        s->lossless=xz_stem_media_lossless(s->media);
        int64_t desired=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
        s->file_base=desired>0?desired:0;s->file_align=1;s->file_try=0;
        /* The stock reader's track can be longer or shorter than this decode by a few frames at its start: an MP3's
           Xing/LAME info frame is decoded by the stock player as 1152 frames of silence and skipped by dr_mp3 (unit,
           r146, track with a LAME tag: deck 12290688 frames, file 12289536, offsets 29.400 and 1181.400). The
           difference is taken at the start; the playing deck's check catches it if it lay at the end. */
        uint64_t file_frames=xz_stem_media_frames(s->media);
        uint64_t deck_frames=__atomic_load_n(&s->deck_frames,__ATOMIC_RELAXED);
        int64_t difference=deck_frames?(int64_t)deck_frames-(int64_t)file_frames:0;
        s->file_shift=difference>=-8192&&difference<=8192?difference:0;
        snprintf(line,sizeof line,"lining up from the track file from deck frame %lld (file %llu frames, deck %llu: read %lld frames later)",
                 (long long)s->file_base,(unsigned long long)file_frames,(unsigned long long)deck_frames,(long long)s->file_shift);
        file_say(s,line);
    }
    if(s->file_try>=FILE_PLACES){
        file_say(s,"no place in the track file gave a clear match; the deck's own audio will line it up once it plays");
        file_close(s);s->file_align=-1;return 0;
    }
    int expected=0; /* the audio thread captures only from state 0: holding 1 keeps it out while s->capture is used */
    if(!__atomic_compare_exchange_n(&s->capture_state,&expected,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return 0;
    int64_t at=s->file_base+(int64_t)file_seconds[s->file_try]*s->rate;
    int result=0;
    /* Past the end (a track of a second, or a deck that stands near the end): spread over the track instead. Two places
       are needed, and decks 3/4 have no other way to line up. */
    const uint64_t length=xz_stem_media_frames(s->media);
    if((uint64_t)at+CAPTURE>=length&&length>CAPTURE)at=(int64_t)(s->file_try*(length-CAPTURE)/FILE_PLACES);
    if((uint64_t)at+CAPTURE>=length)s->file_try++;
    else if(xz_stem_media_read(s->media,at-s->file_shift,CAPTURE,s->capture.pcm)){
        file_say(s,"the track file stopped reading; the deck's own audio will line it up once it plays");
        file_close(s);s->file_align=-1;
    }else{
        double offset=0,scale=1,score=0;int missing=0;
        capture_whole(&s->capture,at,CAPTURE);
        int got=file_estimate(s,&s->capture,&offset,&scale,&score,&missing);
        if(got<0)result=-1;
        else if(!got&&missing){} /* that part of the full mix is not in yet: the same place again later */
        else{
            s->file_try++;
            if(got&&confirm(s,offset,scale,score,at)){
                s->file_align=2;__atomic_store_n(&s->aligned_from,XZ_OC_ALIGNED_FILE,__ATOMIC_RELAXED);result=1;
                {float sc;__atomic_load(&s->score,&sc,__ATOMIC_RELAXED);
                 snprintf(line,sizeof line,"lined up from the track file: offset %.3f deck frames, level %.3f, score %.4f",s->offset,s->scale,sc);}
                file_say(s,line);file_close(s);
            }
        }
    }
    __atomic_store_n(&s->capture.count,0,__ATOMIC_RELAXED);
    __atomic_store_n(&s->capture_state,result>0?3:0,__ATOMIC_RELEASE);
    /* An owned stream needs no check by the playing deck: the file it lined up from is what the deck reads. */
    if(result>0&&!s->owned){__atomic_store_n(&s->verify_state,0,__ATOMIC_RELEASE);__atomic_store_n(&s->verify_wanted,1,__ATOMIC_RELEASE);}
    return result;
}
/* Worker: the store is given up for a new alignment. Its segments go back through the reader protocol; the object
   stays until close, since the audio thread may still hold its address. */
static void flat_retire(struct xz_oc_stream *s){
    struct xz_oc_flat *flat=s->flat;
    if(!flat)return;
    keep_end(s); /* its extents go back before the store leaves the pool */
    __atomic_store_n(&s->minus_ok,0,__ATOMIC_RELEASE);
    __atomic_store_n(&s->flat,NULL,__ATOMIC_SEQ_CST);
    struct xz_stem_want none={XZ_STEM_IDLE,0,0,0,0};xz_stem_pool_want(flat->holder,&none);
    int left=0;
    for(unsigned tries=0;tries<25;tries++){
        left=0;
        for(uint32_t g=0;g<flat->segments;g++)if(!xz_oc_flat_drop(flat,g))left=1;
        if(!left)break;
    }
    if(!left&&flat->holder>=0){xz_stem_pool_leave(flat->holder);flat->holder=-1;}
    if(s->retired){xz_oc_flat_destroy(flat);} /* never reached: a track is lined up again at most once */
    else s->retired=flat;
    s->flat_released=0;s->flat_retry_ms=0;
    __atomic_store_n(&s->flat_chunks_now,0,__ATOMIC_RELAXED);__atomic_store_n(&s->flat_built_now,0,__ATOMIC_RELAXED);
    __atomic_store_n(&s->flat_took_ms,0,__ATOMIC_RELAXED);
    ram_bytes_publish(s);
}
/* Worker: the playing deck checks a file's alignment. 1 the stems must be lined up again (the store was given up
   and the playing deck's capture takes over); 0 otherwise. */
static int file_check_now(struct xz_oc_stream *s);
static int file_check(struct xz_oc_stream *s){
    if(!__atomic_load_n(&s->verify_wanted,__ATOMIC_ACQUIRE)||__atomic_load_n(&s->verify_state,__ATOMIC_ACQUIRE)!=2)return 0;
    doing_outer(s,DO_CHECK);const int again=file_check_now(s);doing_outer(s,DO_LOOK);
    return again;
}
static int file_check_now(struct xz_oc_stream *s){
    double offset=0,scale=1,score=0;int missing=0,got=0;
    s->checking=1;
    /* Where the stems start with the track, that place is looked at first: a hundredth of the search. */
    if(fabs(s->offset)<=FILE_REACH/2){
        got=align_estimate_within(s,&s->verify,FILE_REACH,&offset,&scale,&score,&missing);
        if(got>0&&fabs(offset-s->offset)>0.25)got=0;
    }
    if(!got&&!missing)got=align_estimate(s,&s->verify,&offset,&scale,&score,&missing);
    s->checking=0;
    if(missing&&!s->live)return 0; /* given up for the deck's stems: the same capture again, when check_waits says so */
    char line[200];int again=0;
    if(got>0){
        double diff=offset-s->offset;
        if(fabs(diff)<=0.25){
            __atomic_store_n(&s->aligned_from,XZ_OC_ALIGNED_FILE_CHECKED,__ATOMIC_RELAXED);__atomic_store_n(&s->checked_milli,(int32_t)lround(offset*1000),__ATOMIC_RELAXED);
            snprintf(line,sizeof line,"the playing deck confirms the track file's alignment: %.3f deck frames (file %.3f, difference %.3f)",offset,s->offset,diff);
            file_say(s,line);__atomic_store_n(&s->verify_wanted,0,__ATOMIC_RELEASE);
        }else if(s->verify_differed&&fabs(offset-s->verify_other)<=1.25){
            snprintf(line,sizeof line,"the playing deck finds %.3f deck frames, not the track file's %.3f: lined up again from the deck",offset,s->offset);
            file_say(s,line);
            __atomic_store_n(&s->verify_wanted,0,__ATOMIC_RELEASE);
            __atomic_store_n(&s->checked_milli,(int32_t)lround(offset*1000),__ATOMIC_RELAXED);__atomic_store_n(&s->aligned_from,XZ_OC_ALIGNED_FILE_CORRECTED,__ATOMIC_RELAXED);
            flat_retire(s);
            __atomic_store_n(&s->confirmations,0,__ATOMIC_RELAXED);s->file_align=-1;
            __atomic_store_n(&s->capture.count,0,__ATOMIC_RELAXED);
            __atomic_store_n(&s->capture_state,0,__ATOMIC_RELEASE); /* the audio thread captures; align() takes over */
            again=1;
        }else{s->verify_differed=1;s->verify_other=offset;}
    }
    if(!again&&++s->verify_tries>=40&&__atomic_load_n(&s->verify_wanted,__ATOMIC_ACQUIRE)){
        file_say(s,"the playing deck gave no clear check of the track file's alignment in 40 tries; kept");
        __atomic_store_n(&s->verify_wanted,0,__ATOMIC_RELEASE);
    }
    __atomic_store_n(&s->verify.count,0,__ATOMIC_RELAXED);__atomic_store_n(&s->verify_state,0,__ATOMIC_RELEASE);
    return again;
}
/* Worker, prepared stream: 1 while the playing deck's check (file_check) should wait for the store. Its estimate
   holds this worker for about a second, and just after PLAY the store is only a second or so ahead: the playhead
   caught up with the build in that second (unit, r205: lead 0.95 s -> 0.09 s, then 7,820-10,700 one-frame blocks
   without stems). The alignment it checks is already in use, so it waits until the store is 3 s ahead or up to
   the track's end, at most 8 s from when its capture was full; and as long as it takes while less than a second is
   built: on a busy player the check held the worker of a deck without stems for seconds. No store: no wait. */
static int check_waits(struct xz_oc_stream *s){
    if(!__atomic_load_n(&s->verify_wanted,__ATOMIC_ACQUIRE)||__atomic_load_n(&s->verify_state,__ATOMIC_ACQUIRE)!=2){
        s->check_wait_ms=0;return 0;
    }
    uint32_t now=worker_ms();
    const struct xz_oc_flat *flat=!s->flat_failed&&!s->flat_released&&!s->flat_yielding?s->flat:NULL;
    if(!flat)return 0;
    /* Not in the seconds after a jump: the deck may well jump again. */
    if(s->jump_ms&&(uint32_t)(now-s->jump_ms)<3000u)return 1;
    if(!s->check_wait_ms)s->check_wait_ms=now?now:1u;
    const int long_enough=(uint32_t)(now-s->check_wait_ms)>=8000u;
    int64_t desired=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
    if(desired<0)return 0;
    int reverse=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
    uint64_t lead=0,behind=0;xz_oc_flat_reach(flat,desired,reverse,&lead,&behind);
    int to_end=lead&&(reverse?(uint64_t)desired<=lead:(uint64_t)desired+lead>=flat->frames);
    return !to_end&&lead<(uint64_t)s->rate*(long_enough?1u:3u);
}
/* ---- how the worker waits ----
   It used to look every millisecond while its store was not whole (a track longer than its grant, or a stick in use:
   for the whole track), about 820 times a second for each deck on the two worker cores, and find nothing to do.
   Now what it acts on wakes it (stream->wake), and the rest, which moves on by itself (the playhead towards the
   store's edge, the pool's grant, the stick coming free), is looked at in steps that double up to IDLE_MS. The store
   is built seconds ahead of the playhead, so 20 ms are nothing to it.
   The ticket is taken before a pass looks at anything: a wake during the pass ends the rest at once. */
#define IDLE_MS 20u
struct worker_pace { uint32_t ticket; unsigned idle_ms; };
/* The pass did something, or waits for a known time: at most ms, and the next idle rest starts short again. */
static void worker_rest(struct xz_oc_stream *s,struct worker_pace *pace,unsigned ms){
    pace->idle_ms=0;
    doing_outer(s,DO_SLEEP);
    xz_wake_wait(&s->wake,pace->ticket,ms);
    doing_outer(s,DO_LOOK);
}
/* The pass found nothing to do. */
static void worker_idle(struct xz_oc_stream *s,struct worker_pace *pace,unsigned most){
    pace->idle_ms=!pace->idle_ms?1u:pace->idle_ms*2u<most?pace->idle_ms*2u:most;
    doing_outer(s,DO_SLEEP);
    xz_wake_wait(&s->wake,pace->ticket,pace->idle_ms);
    doing_outer(s,DO_LOOK);
    if(xz_wake_ticket(&s->wake)!=pace->ticket)pace->idle_ms=0;
}
/* A place this far from the last one is a jump: what the worker built may not be there. */
static int pos_jumped(int64_t from,int64_t to){return (uint64_t)(to>from?to-from:from-to)>=(uint64_t)JUMP_FRAMES;}
/* Worker: where it is (xz_oc_stream_diag). 1 the stick went, 2 live, 3 store first waits for the USB, 4 lining up,
   5 waits for its RAM copy, 6 not lined up and nothing captured to try, 7 lined up. A stream that is still not
   lined up says where it waits in the log every 15 s, so a deck whose stems never come is never silent. */
extern uint32_t xz_oc_usb_waiting;
static void diag_phase(struct xz_oc_stream *s,int phase){
    if(__atomic_load_n(&s->diag_phase,__ATOMIC_RELAXED)==phase)return;
    uint32_t now=worker_ms();__atomic_store_n(&s->diag_since_ms,now?now:1u,__ATOMIC_RELAXED);__atomic_store_n(&s->diag_phase,phase,__ATOMIC_RELAXED);
}
static void diag_say(struct xz_oc_stream *s,int aligned){
    uint32_t now=worker_ms(),since=__atomic_load_n(&s->diag_since_ms,__ATOMIC_RELAXED);
    if(aligned||!xz_log||!since||(uint32_t)(now-since)<10000u||(s->diag_said_ms&&(uint32_t)(now-s->diag_said_ms)<15000u))return;
    s->diag_said_ms=now?now:1u;
    char seen[160];size_t used=0;seen[0]=0;
    uint32_t newest=__atomic_load_n(&s->seen_count,__ATOMIC_ACQUIRE);
    for(uint32_t k=newest>6u?newest-6u:0u;k<newest&&used<sizeof seen;k++){
        int64_t sp=__atomic_load_n(&s->seen_position[k%8u],__ATOMIC_RELAXED);
        uint32_t sf=__atomic_load_n(&s->seen_frames[k%8u],__ATOMIC_RELAXED);
        int n=snprintf(seen+used,sizeof seen-used," %lld+%u",(long long)sp,(unsigned)sf);
        if(n<0)break;used+=(size_t)n;
    }
    float best_f;__atomic_load(&s->diag_best,&best_f,__ATOMIC_RELAXED);
    int64_t cap_low=__atomic_load_n(&s->capture.low,__ATOMIC_RELAXED),cap_high=__atomic_load_n(&s->capture.high,__ATOMIC_RELAXED);
    char line[480];snprintf(line,sizeof line,"STEMS wait: phase %d for %u s; capture %d (%u frames in %u runs over %lld), last blocks%s; estimates %u (no full mix %u, no clear peak %u, best %.4f), "
        "confirmations %d, store_first %d ram_only %d pinned %d pin_tried %d live %d gone %d, USB waiters %u, USB busy %d",
        __atomic_load_n(&s->diag_phase,__ATOMIC_RELAXED),(unsigned)((uint32_t)(now-since)/1000u),__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE),
        (unsigned)__atomic_load_n(&s->capture.count,__ATOMIC_RELAXED),__atomic_load_n(&s->capture.runs,__ATOMIC_RELAXED),(long long)(cap_high-cap_low),seen,
        __atomic_load_n(&s->diag_estimates,__ATOMIC_RELAXED),__atomic_load_n(&s->diag_missing,__ATOMIC_RELAXED),
        __atomic_load_n(&s->diag_weak,__ATOMIC_RELAXED),(double)best_f,__atomic_load_n(&s->confirmations,__ATOMIC_RELAXED),
        __atomic_load_n(&s->store_first,__ATOMIC_RELAXED),s->ram_only,__atomic_load_n(&s->pinned,__ATOMIC_RELAXED),
        __atomic_load_n(&s->pin_tried,__ATOMIC_RELAXED),s->live,
        __atomic_load_n(&s->source_gone,__ATOMIC_RELAXED),__atomic_load_n(&xz_oc_usb_waiting,__ATOMIC_RELAXED),xz_ram_track_load_busy?xz_ram_track_load_busy():-1);
    xz_log(line);
}
static void *stream_worker(void *context){
    struct xz_oc_stream *s=context;int aligned=0;struct worker_pace pace={0,0};
    if(xz_oc_worker_schedule()){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);return NULL;}
    for(;;){
        pace.ticket=xz_wake_ticket(&s->wake);
        if(!__atomic_load_n(&s->running,__ATOMIC_ACQUIRE))break;
        diag_say(s,aligned);
        need_take(s);
        if(gone_serve(s)){
            if(s->onair_flag){__atomic_sub_fetch(&onair_short,1,__ATOMIC_RELAXED);s->onair_flag=0;}
            if(s->critical_flag){__atomic_sub_fetch(&onair_critical,1,__ATOMIC_RELAXED);s->critical_flag=0;}
            if(s->hurried){s->hurried=0;xz_oc_worker_hurry(0);}
            if(s->out_flag){__atomic_sub_fetch(&onair_out,1,__ATOMIC_RELAXED);s->out_flag=0;}
            turn_give(&s->turn);
            if(s->urgent_flag){__atomic_sub_fetch(&stems_urgent,1,__ATOMIC_RELAXED);s->urgent_flag=0;}
            diag_phase(s,1);worker_rest(s,&pace,s->source_gone==1?IDLE_MS:250u);continue;
        }
        if(s->live){
            diag_phase(s,aligned?7:2);
            /* Store only. Alignment waits for the full-mix pages around the captured audio; then the store is fed
               page by page. Nothing here touches a window or a stick. */
            if(!aligned&&__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)==2){
                doing_outer(s,DO_ALIGN);int result=align(s);doing_outer(s,DO_LOOK);
                if(result<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
                if(result>0){
                    aligned=1;__atomic_store_n(&s->capture_state,3,__ATOMIC_RELEASE);
                    if(s->aligned_from!=XZ_OC_ALIGNED_FILE_CORRECTED)__atomic_store_n(&s->aligned_from,XZ_OC_ALIGNED_PLAYING,__ATOMIC_RELAXED);
                    file_close(s);if(s->file_align>=0&&s->file_align!=2)s->file_align=-1;
                }
                else { __atomic_store_n(&s->capture.count,0,__ATOMIC_RELAXED); __atomic_store_n(&s->capture_state,0,__ATOMIC_RELEASE); }
            }
            /* Not playing (or not yet lined up while it plays): the track file lines it up. */
            if(!aligned){
                doing_outer(s,DO_ALIGN);int result=file_align_step(s);doing_outer(s,DO_LOOK);
                if(result<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
                if(result>0)aligned=1;
            }else if(file_check(s))aligned=0;
            s->flat_stepped=0;
            if(aligned&&!s->yield_next&&flat_service(s)<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
            if(s->flat_failed){
                /* The source is over, or no store can describe this track: the stems end for it. */
                __atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;
            }
            const struct xz_oc_flat *flat=aligned?s->flat:NULL;
            int64_t desired=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
            if(s->live_source->report){
                uint32_t page=UINT32_MAX;
                if(aligned){
                    double at=((double)desired+s->offset)*stem_rate(s)/s->rate;
                    page=at<=0?0:(uint32_t)((uint64_t)at*4/XZ_OC_PAGE);
                    if(page>=s->assets.role[0].page_count)page=s->assets.role[0].page_count-1;
                }
                s->live_source->report(s->live_context,page,flat?flat->chunks:0,flat?__atomic_load_n(&flat->built,__ATOMIC_ACQUIRE):0);
            }
            int covered=flat&&(s->flat_released||xz_oc_flat_covers_toward(flat,desired,(size_t)s->rate*XZ_OC_LIVE_LEAD_S,
                                                                             __atomic_load_n(&s->reverse,__ATOMIC_RELAXED),&flat->need));
            if(s->live_source->coverage)s->live_source->coverage(s->live_context,aligned&&covered);
            {
                /* Short decks first: counted while not covered; a deck covered XZ_OC_LIVE_YIELD_LEAD_MS ahead builds
                   nothing while another live deck is short (its lead falls as it plays, so it builds again in time). */
                int short_now=!covered&&!s->flat_failed;
                if(short_now!=s->short_flag){__atomic_add_fetch(&live_short,short_now?1:-1,__ATOMIC_RELAXED);s->short_flag=short_now;}
                uint64_t lead=0,behind=0;int reverse=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
                if(flat&&covered&&!s->flat_released)xz_oc_flat_reach(flat,desired,reverse,&lead,&behind);
                if(s->live_source->hold){
                    /* The live stems service decides which deck builds (live_priority.h: the deck playing on air
                       first). Lead in milliseconds, or "to the end" when the gapless part reaches the track's end. */
                    uint32_t lead_ms=0;
                    if(flat&&covered&&!s->flat_released){
                        int to_end=desired>=0&&lead&&(reverse?(uint64_t)desired<=lead:(uint64_t)desired+lead>=flat->frames);
                        uint64_t ms=lead*1000u/s->rate;
                        lead_ms=to_end?UINT32_MAX:ms>=UINT32_MAX?UINT32_MAX-1u:(uint32_t)ms;
                    }
                    s->yield_next=s->live_source->hold(s->live_context,lead_ms,aligned&&flat&&!s->flat_released)!=0;
                }else
                    s->yield_next=flat&&covered&&!s->flat_released&&lead*1000u>=(uint64_t)s->rate*XZ_OC_LIVE_YIELD_LEAD_MS&&
                                  __atomic_load_n(&live_short,__ATOMIC_RELAXED)>0;
            }
            if(s->live_source->state){
                /* What the unit still does for this deck, for the progress line (live_progress.h). */
                uint32_t now=worker_ms();
                if(desired!=s->moved_at){s->moved_at=desired;s->moved_ms=now?now:1u;}
                int moving=s->moved_ms&&(uint32_t)(now-s->moved_ms)<500u;
                uint32_t need=0;
                if(flat&&!covered){
                    int64_t ahead=desired+(int64_t)s->rate*XZ_OC_LIVE_LEAD_S;
                    uint64_t first=desired>0?(uint64_t)desired/XZ_OC_FLAT_CHUNK:0,last=ahead>0?(uint64_t)ahead/XZ_OC_FLAT_CHUNK:0;
                    if(last>=flat->chunks)last=flat->chunks?flat->chunks-1:0;
                    for(uint64_t c=first;c<=last&&c<flat->chunks;c++)need+=!xz_oc_flat_done(flat,(uint32_t)c);
                    if(!need)need=1; /* not covered yet: at least the pass that says so */
                }
                s->live_source->state(s->live_context,aligned,moving,!aligned&&(moving||s->file_align==0||s->file_align==1),need);
            }
            if(!aligned)__atomic_store_n(&s->state,XZ_OC_ALIGNING,__ATOMIC_RELEASE);
            else __atomic_store_n(&s->state,covered||!__atomic_load_n(&s->request_masks,__ATOMIC_ACQUIRE)?XZ_OC_READY:XZ_OC_BUFFERING,__ATOMIC_RELEASE);
            /* A pass that built a chunk goes straight on; one that found nothing to build waits for pages. */
            worker_rest(s,&pace,s->flat_stepped&&!s->flat_released&&!s->yield_next?1u:IDLE_MS);continue;
        }
        int store_first=s->store_first&&!s->flat_failed&&!s->foreign;
        /* On air and short: the deck plays (its position moved in the last half second) and its store holds less
           than XZ_OC_ONAIR_FLOOR_S ahead, short of the track's end. */
        int on_air_short=0,on_air_critical=0,on_air_out=0,second_ahead=0,turn_waits=0,lead_now=0,page_ahead=0;
        {
            int64_t desired=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);uint32_t now=worker_ms();
            if(desired!=s->moved_at){
                if(s->moved_ms&&pos_jumped(s->moved_at,desired))s->jump_ms=now?now:1u;
                s->moved_at=desired;s->moved_ms=now?now:1u;
            }
            const struct xz_oc_flat *flat=aligned&&!s->flat_failed&&!s->flat_released?s->flat:NULL;
            if(flat&&desired>=0&&s->moved_ms&&(uint32_t)(now-s->moved_ms)<500u){
                int reverse=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
                uint64_t lead=0,behind=0;xz_oc_flat_reach(flat,desired,reverse,&lead,&behind);
                int to_end=lead&&(reverse?(uint64_t)desired<=lead:(uint64_t)desired+lead>=flat->frames);
                /* What it lacks of the floor lies in a part it has no room for: it builds nothing towards it, and nobody
                   has to stand back. */
                const int full=lead&&!to_end&&xz_oc_flat_no_room(flat,reverse?desired-(int64_t)lead-1:desired+(int64_t)lead,xz_oc_flat_grant(flat));
                on_air_short=!to_end&&!full&&lead<(uint64_t)s->rate*XZ_OC_ONAIR_FLOOR_S;
                on_air_critical=!to_end&&lead<(uint64_t)s->rate*XZ_OC_ONAIR_CRITICAL_S;
                on_air_out=!lead&&(uint64_t)desired<flat->frames;
                second_ahead=lead>=s->rate;lead_now=lead>0;
                /* With one stem to decode, each deck without stems gets that one before any gets its second page. */
                const uint64_t cost=s->step_ms[0]>s->step_ms[1]?s->step_ms[0]:s->step_ms[1]; /* its next page has to come in time */
                page_ahead=second_ahead||(flat->need.minus&&lead*1000u>=(uint64_t)s->rate*(250u+2u*cost));
            }else if(aligned&&store_first&&!s->flat&&desired>=0&&s->moved_ms&&(uint32_t)(now-s->moved_ms)<500u)
                /* Playing and lined up, but without a store yet: the shortest of all. Counted as not short it stood
                   back, and so never made its store, until the other playing deck was 12 s ahead. */
                on_air_short=on_air_critical=1;
            if(on_air_short!=s->onair_flag){__atomic_add_fetch(&onair_short,on_air_short?1:-1,__ATOMIC_RELAXED);s->onair_flag=on_air_short;}
            if(!on_air_out){s->out_ms=0;wait_end(s,now);s->doing.worst=DO_LOOK;s->doing.worst_ms=s->doing.worst_cpu_ms=0;}
            else if(!s->out_ms){s->out_ms=now?now:1u;__atomic_store_n(&any_out_ms,s->out_ms,__ATOMIC_RELAXED);wait_begin(s,s->out_ms);}
            else if((uint32_t)(now-s->out_ms)>=XZ_OC_ONAIR_OUT_MS)on_air_out=0;
            if(on_air_out!=s->out_flag){__atomic_add_fetch(&onair_out,on_air_out?1:-1,__ATOMIC_RELAXED);s->out_flag=on_air_out;}
            /* Kept until a second is built. Only a deck with nothing at its playhead waits for one: with half a second left
               the wait would make the hole. It counts until three seconds are built, and is not begun again on the way. */
            if(!on_air_critical)s->turn_ms=0;
            if(!on_air_critical||page_ahead)turn_give(&s->turn);
            else if(!turn_take(&s->turn)&&!lead_now){
                if(!s->turn_ms)s->turn_ms=now?now:1u;
                turn_waits=(uint32_t)(now-s->turn_ms)<XZ_OC_ONAIR_OUT_MS;
            }
            if(on_air_critical&&flat&&!s->foreign&&!turn_waits)ask_ahead(s,flat,desired,__atomic_load_n(&s->reverse,__ATOMIC_RELAXED),!lead_now);
            else if(s->critical_flag)for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++)xz_oc_ask_over(&s->assets.role[r]);
            if(on_air_critical!=s->hurried){s->hurried=on_air_critical;xz_oc_worker_hurry(on_air_critical);}
            if(on_air_critical!=s->critical_flag){__atomic_add_fetch(&onair_critical,on_air_critical?1:-1,__ATOMIC_RELAXED);s->critical_flag=on_air_critical;}
        }
        int cue_short=0;
        if(store_first&&!s->flat_failed&&!s->flat_released&&
           !(xz_ram_track_load_window&&xz_ram_track_load_window())){
            if(!aligned){
                cue_short=__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)==2||
                          (!s->foreign&&__atomic_load_n(&s->file_ready,__ATOMIC_ACQUIRE)&&s->file_align>=0&&s->file_align<2);
            }else{
                const struct xz_oc_flat *cf=s->flat;
                int64_t cd=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
                if(!cf)cue_short=1;
                else if(cd>=0){
                    int rev=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
                    uint64_t lead=0,behind=0;xz_oc_flat_reach(cf,cd,rev,&lead,&behind);
                    int to_end=lead&&(rev?(uint64_t)cd<=lead:(uint64_t)cd+lead>=cf->frames);
                    cue_short=!to_end&&lead<(uint64_t)s->rate*2u;
                }
            }
        }
        int urgent=0;
        if(store_first&&!s->pinned&&!s->flat_failed&&!s->flat_released&&!s->flat_yielding&&
           !(xz_ram_track_load_window&&xz_ram_track_load_window())){
            const struct xz_oc_flat *uf=s->flat;
            unsigned ugrant=uf?xz_oc_flat_grant(uf):0;
            int ugranted=!uf||ugrant>=XZ_OC_FLAT_MIN_GRANT||ugrant>=uf->segments;
            if(ugranted){
                if(cue_short)urgent=1;
                else if(on_air_short&&uf){
                    int64_t ud=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
                    if(ud>=0){
                        int rev=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
                        uint64_t lead=0,behind=0;xz_oc_flat_reach(uf,ud,rev,&lead,&behind);
                        int to_end=lead&&(rev?(uint64_t)ud<=lead:(uint64_t)ud+lead>=uf->frames);
                        urgent=!to_end&&lead<(uint64_t)s->rate*3u;
                    }
                }
            }
        }
        if(urgent!=s->urgent_flag){__atomic_add_fetch(&stems_urgent,urgent?1:-1,__ATOMIC_RELAXED);s->urgent_flag=urgent;}
        /* Store first reads the stem files on the stick. A loading track, and the RAM copy of a playing
           track's own file, have the stick first (ram/budget.h); outside a track-load window, an unaligned
           stream able to align or an aligned deck still priming the first 2 s at its cue point goes on building. */
        if(store_first&&!s->pinned&&!s->flat_released&&!on_air_short&&!cue_short&&xz_ram_track_load_busy&&xz_ram_track_load_busy()){
            shed(s,aligned);
            diag_phase(s,3);worker_rest(s,&pace,IDLE_MS);continue;
        }
        /* Alignment reads the prepared full mix: with stems from a RAM copy, not before the copy is in RAM. */
        if(!aligned&&!(s->ram_only&&!s->pinned&&!store_first)&&__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)==2){
            diag_phase(s,4);
            doing_outer(s,DO_ALIGN);int result=align(s);doing_outer(s,DO_LOOK);
            if(result<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
            if(result>0){
                aligned=1;__atomic_store_n(&s->capture_state,3,__ATOMIC_RELEASE);
                if(s->aligned_from!=XZ_OC_ALIGNED_FILE_CORRECTED)__atomic_store_n(&s->aligned_from,XZ_OC_ALIGNED_PLAYING,__ATOMIC_RELAXED);
                file_close(s);if(s->file_align==0||s->file_align==1)s->file_align=-1;
            }
            else { __atomic_store_n(&s->capture.count,0,__ATOMIC_RELAXED); __atomic_store_n(&s->capture_state,0,__ATOMIC_RELEASE); }
        }
        /* Not playing (or not lined up yet while it plays): the track file lines it up, as for a live stream, so
           levels set before PLAY apply from its first block; the playing deck's audio then checks it (file_check).
           Before 2026-12-04 a cued prepared deck played its full mix until ~0.4-5 s of its audio had lined it up. */
        if(!aligned&&!s->foreign&&!(s->ram_only&&!s->pinned&&!store_first)&&__atomic_load_n(&s->file_ready,__ATOMIC_ACQUIRE)){
            if(s->file_align==0||s->file_align==1)diag_phase(s,4);
            doing_outer(s,DO_ALIGN);int result=file_align_step(s);doing_outer(s,DO_LOOK);
            if(result<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
            if(result>0)aligned=1;
        }else if(aligned&&!check_waits(s)&&file_check(s))aligned=0;
        if(!store_first&&!s->foreign&&!s->pinned&&!s->flat_released&&xz_oc_assets_pin_supported()&&(s->ram_only||!s->pin_tried)){
            /* The track comes first: the copy of this deck's stem files to RAM starts here, on the stream's own
               worker, after the track load's quiet window and when no other deck is copying. Until it is done
               nothing of this deck's stems is read from the USB and the stock audio is left alone. A refusal
               by the RAM ledger is asked again every five seconds. */
            uint32_t now=worker_ms();
            int due=!s->pin_tried||(uint32_t)(now-s->pin_retry_ms)>=5000u;
            if(due&&!(xz_ram_track_load_busy&&xz_ram_track_load_busy())&&!pthread_mutex_trylock(&pin_turn)){
                __atomic_store_n(&s->pin_tried,1,__ATOMIC_RELAXED);s->pin_retry_ms=now?now:1u;
                int pinned=xz_oc_assets_pin_polled(&s->assets,pin_poll,s);
                pthread_mutex_unlock(&pin_turn);
                if(pinned<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
                if(pinned>0){__atomic_store_n(&s->pinned,1,__ATOMIC_RELAXED);ram_bytes_publish(s);}
            }
            __atomic_store_n(&s->waiting_ram,s->ram_only&&!s->pinned&&s->pin_tried,__ATOMIC_RELAXED);
            if(s->ram_only&&!s->pinned){diag_phase(s,5);worker_rest(s,&pace,50u);continue;}
        }
        /* Paused, or further ahead: the store stands back while another prepared deck is on air and short (at the cue
           point, for its first two seconds: only while that deck is nearly out). On air, the deck that is worse off goes
           first: after a jump of several decks at once each built its next seconds in turn with those that had none. */
        int stand_back=!on_air_short?__atomic_load_n(cue_short?&onair_critical:&onair_short,__ATOMIC_RELAXED)>0:
            (!on_air_critical&&__atomic_load_n(&onair_critical,__ATOMIC_RELAXED)>0)||
            (page_ahead&&__atomic_load_n(&onair_out,__ATOMIC_RELAXED)>0)||turn_waits;
        if(stand_back)shed(s,aligned);
        if(aligned&&!stand_back&&flat_service(s)<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
        const struct xz_oc_flat *flat=aligned&&!s->flat_failed&&!s->flat_yielding?s->flat:NULL;
        unsigned flat_grant=flat?xz_oc_flat_grant(flat):0;
        int flat_granted=flat&&(s->flat_released||flat_grant>=XZ_OC_FLAT_MIN_GRANT||flat_grant>=flat->segments);
        if(s->store_coming!=flat_granted)__atomic_store_n(&s->store_coming,flat_granted,__ATOMIC_RELEASE);
        int64_t flat_desired=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
        if(flat&&(s->flat_released||flat_granted||stand_back||
                  xz_oc_flat_covers_toward(flat,flat_desired,s->rate*2u,__atomic_load_n(&s->reverse,__ATOMIC_RELAXED),&flat->need))){
            /* When the store has pool capacity (or is standing back for another on-air deck), keep
               service moving instead of stalling flat_service behind 2 s throwaway window decodes. */
            unsigned req=__atomic_load_n(&s->request_masks,__ATOMIC_ACQUIRE);
            int ready=s->flat_released||!req||(flat_desired>=0&&xz_oc_flat_covers_for(flat,flat_desired,1,&flat->need));
            __atomic_store_n(&s->state,ready?XZ_OC_READY:XZ_OC_BUFFERING,__ATOMIC_RELEASE);
            if(!stand_back&&!s->flat_stepped)source_check(s);
            if(!stand_back)keep_ahead(s);else s->keep_rest=0;
            /* A pass that built a chunk goes straight on, unless it stands back. */
            if(s->flat_released||stand_back)worker_rest(s,&pace,IDLE_MS);
            else if(s->flat_stepped||s->keep_rest)worker_rest(s,&pace,1u);
            else worker_idle(s,&pace,IDLE_MS);
            continue;
        }
        if(s->owned){
            /* No windows: without a store the deck plays its full mix. A store that can never be built ends the stems, and so
               does a track file that gave no place to line up: nothing else will, and the deck said "loading" for ever. */
            if(s->flat_failed||(!aligned&&s->file_align<0)){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
            if(aligned)__atomic_store_n(&s->state,__atomic_load_n(&s->request_masks,__ATOMIC_ACQUIRE)?XZ_OC_BUFFERING:XZ_OC_READY,__ATOMIC_RELEASE);
            diag_phase(s,aligned?7:6);
            worker_idle(s,&pace,aligned?IDLE_MS:IDLE_MS/2u);continue; /* file_align_step tries a place every 50 ms */
        }
        int busy=0; /* windows were asked for: one may still be on loan to the audio thread */
        if(aligned){
            unsigned masks=__atomic_load_n(&s->request_masks,__ATOMIC_ACQUIRE);
            if(!masks){__atomic_store_n(&s->state,XZ_OC_READY,__ATOMIC_RELEASE);source_check(s);worker_idle(s,&pace,IDLE_MS);continue;}
            int64_t desired=__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE);
            int reverse=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
            int64_t at=(int64_t)floor(((double)desired+s->offset)*stem_rate(s)/s->rate);
            int current=__atomic_load_n(&s->published,__ATOMIC_SEQ_CST);
            int32_t loop=__atomic_load_n(&s->loop_start,__ATOMIC_ACQUIRE);
            int64_t loop_at=(int64_t)floor(((double)loop+s->offset)*stem_rate(s)/s->rate)-9600;
            int loop_current=__atomic_load_n(&s->loop_published,__ATOMIC_SEQ_CST);
            struct window *pinned=&s->window[loop_current<0?2:loop_current];
            /* A covering loop refill also supplies current playback. Attempt it first,
             * but a borrowed loop slot must still allow the free current slot. */
            int loop_needs=loop>=0&&(!pinned->valid||pinned->first!=loop_at||pinned->masks!=masks);
            int loop_refill_covers=loop>=0&&(reverse?at-HEADROOM>=loop_at&&at<loop_at+WINDOW:
                at>=loop_at&&at+HEADROOM<loop_at+WINDOW);
            if(loop_needs&&loop_refill_covers){
                int ok=fill_loop_slot(s,loop_current,loop_at,masks);
                if(ok<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
                if(ok>0)pinned=&s->window[loop_current==2?3:2];
            }
            int loop_covered=pinned->valid&&pinned->masks==masks&&ahead(pinned,at,reverse);
            const struct window *now=current<0?NULL:&s->window[current];
            int refill=!loop_covered&&(!now||now->masks!=masks||(reverse?
                at>now->first+WINDOW-4800||at<now->first+WINDOW*2/3:
                (now->first>0&&at<now->first+4800)||at>now->first+WINDOW/3));
            if(refill){
                int candidate=current==0?1:0;
                int ok=fill_slot(s,candidate,reverse?at+9600-WINDOW:at-9600,masks);
                if(ok<0){__atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;}
                if(ok)__atomic_store_n(&s->published,candidate,__ATOMIC_SEQ_CST);
            }
            /* Unrelated loop preparation must not block current coverage publication. */
            if(loop_needs&&!loop_refill_covers&&fill_loop_slot(s,loop_current,loop_at,masks)<0){
                __atomic_store_n(&s->state,XZ_OC_ERROR,__ATOMIC_RELEASE);break;
            }
            int64_t latest=(int64_t)floor(((double)__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE)+s->offset)*stem_rate(s)/s->rate);
            int ready=0;
            for(unsigned i=0;i<4;i++){
                struct window *w=&s->window[i];
                ready|=w->valid&&w->masks==masks&&ahead(w,latest,reverse);
            }
            __atomic_store_n(&s->state,ready?XZ_OC_READY:XZ_OC_BUFFERING,__ATOMIC_RELEASE);
            if(ready&&!refill)source_check(s);
            busy=refill||loop_needs||!ready;
        }
        diag_phase(s,aligned?7:6);
        if(busy)worker_rest(s,&pace,5u);else worker_idle(s,&pace,aligned?IDLE_MS:IDLE_MS/2u);
    }
    if(s->short_flag){__atomic_sub_fetch(&live_short,1,__ATOMIC_RELAXED);s->short_flag=0;}
    if(s->onair_flag){__atomic_sub_fetch(&onair_short,1,__ATOMIC_RELAXED);s->onair_flag=0;}
    if(s->critical_flag){__atomic_sub_fetch(&onair_critical,1,__ATOMIC_RELAXED);s->critical_flag=0;}
    if(s->hurried){s->hurried=0;xz_oc_worker_hurry(0);}
    if(s->out_flag){__atomic_sub_fetch(&onair_out,1,__ATOMIC_RELAXED);s->out_flag=0;}
    turn_give(&s->turn);keep_end(s);
    if(s->urgent_flag){__atomic_sub_fetch(&stems_urgent,1,__ATOMIC_RELAXED);s->urgent_flag=0;}
    /* Stopped on an error: a stick that goes is still answered, by closing the files, until the stream closes. */
    for(;;){
        pace.ticket=xz_wake_ticket(&s->wake);
        if(!__atomic_load_n(&s->running,__ATOMIC_ACQUIRE))break;
        gone_serve(s);worker_rest(s,&pace,250u);
    }
    return NULL;
}
enum open_failure { OPEN_PERMANENT, OPEN_RESOURCE };
/* owned_media below 0: an ordinary stream. */
static struct xz_oc_stream *stream_open_kind(const char *path,uint32_t rate,int owned_media,uint64_t deck_frames,char *error,size_t capacity,enum open_failure *failure,int (*cancelled)(void *),void *context){
    *failure=OPEN_PERMANENT;
    if(rate<32000||rate>96000){snprintf(error,capacity,"Unsupported XZ reader rate");return NULL;}
    struct xz_oc_stream *s=calloc(1,sizeof(*s));if(!s){int saved=errno;if(saved==ENOMEM)*failure=OPEN_RESOURCE;snprintf(error,capacity,"STEM STREAM ALLOCATION FAILED: bytes=%zu errno=%d",sizeof(*s),saved);return NULL;}prefault_stream(s);s->rate=rate;s->published=-1;s->loop_published=-1;s->loop_start=-1;s->last_position=-1;s->state=XZ_OC_ALIGNING;
    snprintf(s->source,sizeof s->source,"%s",path);
    const struct xz_oc_open_options options={cancelled,context,1,0};
    if(xz_oc_open_with(path,&s->assets,error,capacity,&options)){
        char declared[4096];
        if(cancelled&&cancelled(context)){free(s);return NULL;}
        if(owned_media>=0||!xz_oc_bundle_with(path,declared,sizeof(declared),&options)||(cancelled&&cancelled(context))){free(s);return NULL;}
        s->foreign=xz_foreign_open_with(path,error,capacity,&options);if(!s->foreign){free(s);return NULL;}
    }
    s->role_count=s->foreign?xz_foreign_stem_count(s->foreign):xz_oc_roles(&s->assets);
    s->source_rate=s->foreign?xz_foreign_rate(s->foreign):s->assets.sample_rate;
    const char *policy=getenv("XZ_MODS_STEMS_FLAT");
    s->flat_policy=!s->foreign&&!(policy&&policy[0]=='0'&&!policy[1]);
    const char *usb=getenv("XZ_MODS_STEMS_USB");
    s->ram_only=!s->foreign&&xz_oc_assets_pin_supported()&&!(usb&&usb[0]=='1'&&!usb[1]);
    /* Store first (see stream_worker): two compressed copies and two stores do not fit the mods' address zone. */
    const char *copy=getenv("XZ_MODS_STEMS_COPY");
    s->store_first=s->flat_policy&&s->ram_only&&!(copy&&copy[0]=='1'&&!copy[1]);
    if(owned_media>=0){
        s->owned=1;s->owned_media=owned_media;s->deck_frames=deck_frames;s->file_ready=1;
        s->flat_policy=1;s->store_first=1; /* store only: never a RAM copy of the files, never a window */
    }
    /* No copy here: opening must not hold the preparation worker, and the track that is loading has the USB. */
    ram_bytes_publish(s);
    for(unsigned r=0;r<4;r++){float one=1;memcpy(&s->previous_levels[r],&one,4);}
    /* Window buffers (11.7 MiB per 3-stem deck) are lazily allocated on the worker thread in ensure_windows()
       only when a window refill is actually needed (foreign stems, flat store disabled/failed/yielding). */
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++){s->assets.role[r].poll=page_poll;s->assets.role[r].poll_context=s;s->assets.role[r].note=doing_page;s->assets.role[r].note_context=s;}
    s->assets.reference.note=doing_page;s->assets.reference.note_context=s;
#if defined(__linux__)
    /* One window for all its files, in the mods' own zone: only this stream's worker asks through it. */
    s->probe=xz_lowzone_mmap(XZ_OC_PROBE_BYTES,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
    if(s->probe==MAP_FAILED)s->probe=NULL;
#if defined(__arm__)
    if(s->probe&&!xz_lowzone_contains(s->probe)){munmap(s->probe,XZ_OC_PROBE_BYTES);s->probe=NULL;} /* not among the player's own mappings */
#endif
    for(unsigned r=0;r<XZ_OC_MAX_ROLES;r++){s->assets.role[r].probe=s->probe;s->assets.role[r].later=&s->later;}
    s->assets.reference.probe=s->probe;s->assets.reference.later=&s->later;
#endif
    s->running=1;
    int thread_error=stem_worker_create(&s->worker,stream_worker,s);
    if(thread_error){if(thread_error==EAGAIN||thread_error==ENOMEM)*failure=OPEN_RESOURCE;snprintf(error,capacity,"STEM WORKER CREATE FAILED: rc=%d",thread_error);s->running=0;xz_oc_stream_close(s);return NULL;}
    return s;
}
static struct xz_oc_stream *stream_open_once(const char *path,uint32_t rate,char *error,size_t capacity,enum open_failure *failure,int (*cancelled)(void *),void *context){
    return stream_open_kind(path,rate,-1,0,error,capacity,failure,cancelled,context);
}
struct xz_oc_stream *xz_oc_stream_open_owned(const char *path,uint32_t rate,uint64_t deck_frames,int media,char *error,size_t capacity,
                                              int (*cancelled)(void *),void *context){
    enum open_failure failure;
    if(media<0||!deck_frames){snprintf(error,capacity,"Unsupported deck reader");return NULL;}
    return stream_open_kind(path,rate,media,deck_frames,error,capacity,&failure,cancelled,context);
}
struct xz_oc_stream *xz_oc_stream_open(const char *path,uint32_t rate,char *error,size_t capacity){
    enum open_failure failure;return stream_open_once(path,rate,error,capacity,&failure,NULL,NULL);
}
/* Preparation worker only: bounded recovery of specifically identified resource
 * failures. File/identity/codec errors never enter this path. */
struct xz_oc_stream *xz_oc_stream_open_retry(const char *path,uint32_t rate,char *error,size_t capacity,int (*cancelled)(void *),void *context,struct xz_oc_open_diagnostics *diagnostics){
    memset(diagnostics,0,sizeof(*diagnostics));
    const unsigned backoff_ms[2]={50,150};
    for(unsigned attempt=0;attempt<3;attempt++){
        if(cancelled(context))return NULL;
        enum open_failure failure;
        struct xz_oc_stream *s=stream_open_once(path,rate,error,capacity,&failure,cancelled,context);
        if(cancelled(context)){xz_oc_stream_close(s);return NULL;}
        if(s||failure!=OPEN_RESOURCE)return s;
        snprintf(diagnostics->failure[diagnostics->failures++],sizeof(diagnostics->failure[0]),"%s",error);
        if(attempt==2){
            char detail[160];snprintf(detail,sizeof(detail),"%s",error);
            snprintf(error,capacity,"%s (3 attempts)",detail);return NULL;
        }
        for(unsigned waited=0;waited<backoff_ms[attempt];waited+=10){
            if(cancelled(context))return NULL;
            struct timespec remaining={0,10000000};
            while(nanosleep(&remaining,&remaining)&&errno==EINTR){if(cancelled(context))return NULL;}
        }
    }
    return NULL;
}
/* The four files of a live bundle: tables and decode buffers as open_pgz makes them for a stick's files, no FILE.
   No page is fetched here. -1 when the description does not hold; nothing is left allocated then. */
static int live_assets_open(struct xz_oc_assets *a,const struct xz_oc_live *l){
    memset(a,0,sizeof(*a));
    if(!l->source->page||!l->source->have||(l->codec!=1&&l->codec!=3&&l->codec!=4)||!l->frames||
       l->frames>(uint64_t)XZ_OC_MAX_PAGES*(XZ_OC_PAGE/4u)||l->page_count!=(l->frames*4+XZ_OC_PAGE-1)/XZ_OC_PAGE)return -1;
    a->frames=l->frames;a->sample_rate=l->codec==4?44100u:XZ_OC_RATE;
    struct xz_oc_file *members[4]={&a->role[0],&a->role[1],&a->role[2],&a->reference};
    int ok=1;
    for(unsigned i=0;i<4;i++){
        struct xz_oc_file *f=members[i];
        for(unsigned k=0;k<XZ_OC_PAGE_SLOTS;k++)f->cached_page[k]=UINT32_MAX;
        f->live=l->source;f->live_context=l->context;f->live_role=i;
        f->codec=l->codec;f->sample_rate=a->sample_rate;f->page_count=l->page_count;f->bytes=l->frames*4;
        f->pages=calloc(f->page_count,sizeof(*f->pages));f->raw=malloc(XZ_OC_PAGE*XZ_OC_PAGE_SLOTS);f->compressed=malloc(XZ_OC_COMPRESSED_MAX);
        f->arena=f->codec>=3?malloc(XZ_OC_DECODER_AREA):NULL;
        ok&=f->pages&&f->raw&&f->compressed&&(f->codec<3||f->arena);
        if(i<3)a->gain[i]=1;
    }
    if(ok)return 0;
    for(unsigned i=0;i<4;i++){free(members[i]->pages);free(members[i]->raw);free(members[i]->compressed);free(members[i]->arena);}
    memset(a,0,sizeof(*a));return -1;
}
struct xz_oc_stream *xz_oc_stream_open_live(const struct xz_oc_live *live,uint32_t rate,const char *source,char *error,size_t capacity){
    struct xz_oc_stream *s=NULL;
    if(!live||!live->source||rate<32000||rate>96000)snprintf(error,capacity,"Unsupported XZ reader rate");
    else if(!(s=calloc(1,sizeof(*s))))snprintf(error,capacity,"STEM STREAM ALLOCATION FAILED: bytes=%zu errno=%d",sizeof(*s),errno);
    else if(live_assets_open(&s->assets,live)){snprintf(error,capacity,"Live stems description is not usable");free(s);s=NULL;}
    if(!s){if(live&&live->source&&live->source->release)live->source->release(live->context);return NULL;}
    prefault_stream(s);
    s->rate=rate;s->published=-1;s->loop_published=-1;s->loop_start=-1;s->last_position=-1;s->state=XZ_OC_ALIGNING;
    snprintf(s->source,sizeof s->source,"%s",source?source:"");
    s->live=1;s->live_source=live->source;s->live_context=live->context;s->deck_frames=live->deck_frames;
    s->role_count=3;s->source_rate=s->assets.sample_rate;
    s->flat_policy=1;s->store_first=1; /* store only: never a RAM copy, never a window */
    ram_bytes_publish(s);
    for(unsigned r=0;r<4;r++){float one=1;memcpy(&s->previous_levels[r],&one,4);}
    s->running=1;
    int thread_error=stem_worker_create(&s->worker,stream_worker,s);
    if(thread_error){snprintf(error,capacity,"STEM WORKER CREATE FAILED: rc=%d",thread_error);s->running=0;xz_oc_stream_close(s);return NULL;}
    return s;
}
void xz_oc_stream_close(struct xz_oc_stream *s){
    if(!s)return;if(s->running){__atomic_store_n(&s->running,0,__ATOMIC_RELEASE);xz_wake_set(&s->wake);pthread_join(s->worker,NULL);}
    while(s->gone_seen!=__atomic_load_n(&s->gone_asked,__ATOMIC_ACQUIRE)){
        uint32_t want=++s->gone_seen,idx=(want-1u)%8u;
        if(__atomic_load_n(&s->gone_q[idx].ready,__ATOMIC_ACQUIRE)==want&&s->gone_q[idx].done)
            s->gone_q[idx].done(s->gone_q[idx].token,XZ_OC_GONE_CLOSED,"its track was unloaded");
    }
    if(!s->live&&!s->owned){
#if defined(__arm__) && defined(__linux__)
    xz_lowzone_release(s->window_block,s->window_block_bytes); /* in short pieces: see ram/lowzone.h */
#else
    for(unsigned i=0;i<4;i++)for(unsigned r=0;r<stem_count(s)-1;r++)xz_lowzone_free(s->window[i].pcm[r],WINDOW*2*sizeof(float));
#endif
    }
    keep_end(s);
    xz_oc_flat_destroy(s->flat);xz_oc_flat_destroy(s->retired);file_close(s);
    xz_oc_close(&s->assets);xz_foreign_close(s->foreign);
#if defined(__linux__)
    if(s->probe)munmap(s->probe,XZ_OC_PROBE_BYTES);
#endif
    if(s->live&&s->live_source->release)s->live_source->release(s->live_context);
    free(s);
}
void xz_oc_stream_source_gone(struct xz_oc_stream *s,const char *prefix,xz_oc_gone_done done,uint32_t token){
    if(!s)return;
    uint32_t ticket=__atomic_fetch_add(&s->gone_asked,1,__ATOMIC_RELAXED)+1u;
    uint32_t idx=(ticket-1u)%8u;
    snprintf(s->gone_q[idx].prefix,sizeof s->gone_q[idx].prefix,"%s",prefix?prefix:"");
    s->gone_q[idx].done=done;
    s->gone_q[idx].token=token;
    __atomic_store_n(&s->gone_q[idx].ready,ticket,__ATOMIC_RELEASE);
    xz_wake_set(&s->wake);
}
size_t xz_oc_stream_ram_bytes(const struct xz_oc_stream *s){return s?__atomic_load_n(&s->ram_bytes,__ATOMIC_ACQUIRE):0;}
size_t xz_oc_stream_window_bytes(const struct xz_oc_stream *s){return s?__atomic_load_n(&s->window_bytes,__ATOMIC_ACQUIRE):0;}
void xz_oc_stream_loop_start(struct xz_oc_stream *s,int32_t position){
    /* Asked for every block; written only when it is news. */
    if(s&&__atomic_load_n(&s->loop_start,__ATOMIC_RELAXED)!=position&&__atomic_exchange_n(&s->loop_start,position,__ATOMIC_ACQ_REL)!=position)xz_wake_set(&s->wake);
}
void xz_oc_stream_engaged(struct xz_oc_stream *s,int on){
    if(!s)return;
    if(on){if(!__atomic_exchange_n(&s->engaged,1,__ATOMIC_ACQ_REL))xz_wake_set(&s->wake);return;}
    /* Only the step back to unity starts the decay: repeated unity levels do not push it on. */
    if(__atomic_exchange_n(&s->engaged,0,__ATOMIC_ACQ_REL)){uint32_t now=worker_ms();__atomic_store_n(&s->released_ms,now?now:1u,__ATOMIC_RELEASE);}
}
void xz_oc_stream_anchors(struct xz_oc_stream *s,const int32_t *frames,unsigned count){
    if(!s||(count&&!frames))return;
    if(count>XZ_OC_FLAT_ANCHORS-1)count=XZ_OC_FLAT_ANCHORS-1;
    int news=__atomic_exchange_n(&s->anchor_count,0,__ATOMIC_ACQ_REL)!=count;
    for(unsigned i=0;i<count;i++)news|=__atomic_exchange_n(&s->anchor[i],frames[i],__ATOMIC_RELAXED)!=frames[i];
    __atomic_store_n(&s->anchor_count,count,__ATOMIC_RELEASE);
    if(news)xz_wake_set(&s->wake);
}
static struct window *find_window(struct xz_oc_stream *s,const struct xz_oc_plan *plan,double at,double span,int headroom){
    int reverse=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
    int current=__atomic_load_n(&s->published,__ATOMIC_SEQ_CST);
    int loop=__atomic_load_n(&s->loop_published,__ATOMIC_SEQ_CST);
    int order[4]={current<0?0:current,loop<0?2:loop,loop==2?3:2,current==0?1:0};
    for(unsigned i=0;i<4;i++){
        struct window *w=&s->window[order[i]];
        if(!window_acquire(w))continue;
        double first=at-w->first,last=first+span;
        if(w->valid&&window_has(w,plan)&&first>=0&&last<WINDOW-1&&(!headroom||(reverse?first>=HEADROOM:WINDOW-last>=HEADROOM)))return w;
        window_release(w);
    }
    return NULL;
}
static struct flat_render flat_plan(const struct xz_oc_stream *s,const struct xz_oc_plan *p){
    struct flat_render out={.source=p->source};
    double scale=stream_scale(s);
    for(unsigned r=0;r<3;r++)if(p->mask[r]){
        unsigned single=p->mask[r]==1?0:p->mask[r]==2?1:p->mask[r]==4?2:3;
        out.single[out.count]=(size_t)single*XZ_OC_FLAT_SINGLE;
        out.gain[out.count++]=(float)(scale*p->gain[r]/xz_oc_mix_gain(&s->assets,p->mask[r])/32768.0);
    }
    return out;
}
static inline float flat_sample(const struct flat_render *p,const int16_t *base,size_t at,float native){
    float result=native*p->source;
    for(unsigned r=0;r<p->count;r++)result+=(float)base[p->single[r]+at]*p->gain[r];
    return result;
}
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
/* Four frames a pass: native x source + stem x gain for up to three stems, held to full scale; what flat_sample gives,
   in the same order of operations. Returns the frames done, a multiple of four; the caller mixes the rest. */
static size_t flat_mix_neon(const struct flat_render *p,const int16_t *base,size_t at,float *pcm,size_t frames){
    const float32x4_t top=vdupq_n_f32(1),bottom=vdupq_n_f32(-1);
    size_t i=0;
    for(;i+4<=frames;i+=4){
        float32x4_t low=vmulq_n_f32(vld1q_f32(pcm+i*2),p->source),high=vmulq_n_f32(vld1q_f32(pcm+i*2+4),p->source);
        for(unsigned r=0;r<p->count;r++){
            int16x8_t stem=vld1q_s16(base+p->single[r]+at+i*2);
            float32x4_t gain=vdupq_n_f32(p->gain[r]);
            low=vmlaq_f32(low,vcvtq_f32_s32(vmovl_s16(vget_low_s16(stem))),gain);
            high=vmlaq_f32(high,vcvtq_f32_s32(vmovl_s16(vget_high_s16(stem))),gain);
        }
        vst1q_f32(pcm+i*2,vmaxq_f32(vminq_f32(low,top),bottom));
        vst1q_f32(pcm+i*2+4,vmaxq_f32(vminq_f32(high,top),bottom));
    }
    return i;
}
#endif
/* The full pass has mixed the block that ends at frame `last` at these levels: what the next blocks of its chunk need. */
static void mix_keep(struct xz_oc_stream *s,const struct xz_oc_flat *flat,int64_t last,enum mix_kind kind,const float applied[4],const struct flat_render *render,const int16_t *base,
                     const struct xz_oc_need *need,unsigned sum){
    struct mix_fast *f=&s->fast;
    f->kind=MIX_FULL;f->need=*need;f->sum=(uint8_t)sum;f->minus_ok=__atomic_load_n(&s->minus_ok,__ATOMIC_RELAXED);
    if((kind!=MIX_TRACK&&(s->live||s->foreign))||last<0||last>INT32_MAX||(flat&&(uint64_t)last>=flat->frames))return;
    const uint32_t c=(uint32_t)last/XZ_OC_FLAT_CHUNK;
    f->low=c*XZ_OC_FLAT_CHUNK;f->count=XZ_OC_FLAT_CHUNK;
    if(flat&&flat->frames-f->low<f->count)f->count=(uint32_t)(flat->frames-f->low);
    memcpy(f->level,applied,sizeof f->level);
    f->flat=flat;f->built=base!=NULL;f->base=base;f->said=last;f->render=*render;
    if(flat){
        f->slot=(int16_t *const *)&flat->seg[c/flat->per_segment];f->ready=&flat->ready[c];
        f->extent=base?base-(size_t)(c%flat->per_segment)*flat->lanes*XZ_OC_FLAT_SINGLE:NULL;
    }
    f->kind=kind;
}
/* The deck's own audio, for lining the stems up with it: kept until there is enough of it. 1: there is, the worker looks. */
static __attribute__((noinline)) int deck_heard(struct xz_oc_stream *s,const float *pcm,size_t frames,int64_t position){
    int expected=0,full=0;
    if(!s->owned&&!__atomic_load_n(&s->capture_state,__ATOMIC_RELAXED)&&
       __atomic_compare_exchange_n(&s->capture_state,&expected,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){
        capture_add(&s->capture,pcm,frames,position);
        const int enough=__atomic_load_n(&s->capture.count,__ATOMIC_RELAXED)>=1024;full|=enough;
        __atomic_store_n(&s->capture_state,enough?2:0,__ATOMIC_RELEASE);
    }
    /* Stems lined up from the track file: the deck's own audio, once it plays, checks them (file_check). The same
       copy as the capture above, into its own buffer, only until the check is done. */
    if(__atomic_load_n(&s->verify_wanted,__ATOMIC_ACQUIRE)&&!__atomic_load_n(&s->verify_state,__ATOMIC_RELAXED)){
        int idle=0;
        if(__atomic_compare_exchange_n(&s->verify_state,&idle,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){
            capture_add(&s->verify,pcm,frames,position);
            const int enough=__atomic_load_n(&s->verify.count,__ATOMIC_RELAXED)>=CAPTURE;full|=enough;
            __atomic_store_n(&s->verify_state,enough?2:0,__ATOMIC_RELEASE);
        }
    }
    return full;
}
/* What a full pass does with a block of the same kind, and nothing else. -1: the full pass is needed; also for the first
 * block after a pause, which takes its mark away. */
int xz_oc_stream_mix_again(struct xz_oc_stream *s,float *pcm,size_t frames,int64_t position,const float levels[4]){
    struct mix_fast *f=&s->fast;
    uint32_t asked[4];memcpy(asked,levels,sizeof asked);
    const uint32_t other=(asked[0]^f->level[0])|(asked[1]^f->level[1])|(asked[2]^f->level[2])|(asked[3]^f->level[3]);
    struct xz_oc_flat *flat=__atomic_load_n(&s->flat,__ATOMIC_SEQ_CST); /* once: the worker may take it away at any moment */
    if(f->kind==MIX_FULL||position<f->low||position-f->low+(int64_t)frames>f->count||
       ((other|(uint32_t)__atomic_load_n(&s->pause_seen,__ATOMIC_RELAXED))&&(other||!__atomic_load_n(&s->deck_paused,__ATOMIC_ACQUIRE)))||
       flat!=f->flat)return -1;
    const int64_t step=position-s->last_position;
    if(f->kind==MIX_STORE){
        /* The reader protocol of overcue_flat.h: count in, then look whether the chunk is still where it was. */
        xz_oc_flat_enter(flat);
        const int16_t *extent=__atomic_load_n(f->slot,__ATOMIC_SEQ_CST);const unsigned ready=__atomic_load_n(f->ready,__ATOMIC_ACQUIRE);
        if(extent!=f->extent||!xz_oc_flat_plays(ready,&f->need)||(f->sum&&(ready&f->sum)==f->sum)){xz_oc_flat_leave(flat);return -1;}
    }else{
        if(flat&&(__atomic_load_n(f->slot,__ATOMIC_ACQUIRE)&&xz_oc_flat_plays(__atomic_load_n(f->ready,__ATOMIC_ACQUIRE),&f->need))!=f->built)return -1;
        if(f->kind==MIX_HELD){
            if((__atomic_load_n(&s->minus_ok,__ATOMIC_RELAXED)^f->minus_ok)|__atomic_load_n(&s->deck_paused,__ATOMIC_ACQUIRE)|__atomic_load_n(&s->waiting_ram,__ATOMIC_RELAXED)||
               __atomic_load_n(&s->state,__ATOMIC_RELAXED)!=XZ_OC_BUFFERING||
               /* A window may come to hold the part at any moment: with any about, the full pass looks each time. */
               __atomic_load_n(&s->published,__ATOMIC_ACQUIRE)>=0||__atomic_load_n(&s->loop_published,__ATOMIC_ACQUIRE)>=0)return -1;
            uint32_t dist=(uint32_t)(step<0?-step:step),held=s->starve_frames+(dist&&dist<frames?dist:(uint32_t)frames);
            if(held>=f->held_most)return -1;
            s->starve_frames=held;
            __atomic_store_n(&s->misses,s->misses+1u,__ATOMIC_RELAXED);
            __atomic_store_n(&s->starve_last_frames,held,__ATOMIC_RELAXED);
            if(held>s->starve_max_frames)__atomic_store_n(&s->starve_max_frames,held,__ATOMIC_RELAXED);
        }
    }
    if((((uint32_t)__atomic_load_n(&s->capture_state,__ATOMIC_RELAXED)^3u)|(uint32_t)__atomic_load_n(&s->verify_wanted,__ATOMIC_RELAXED))&&
       deck_heard(s,pcm,frames,position))xz_wake_set(&s->wake);
    int run=s->direction_run;
    run=step<0?(run<0?run-1:-1):step>0?(run>0?run+1:1):0;
    s->direction_run=run;s->last_position=position;
    if(run<=-DIRECTION_BLOCKS||run>=DIRECTION_BLOCKS){const int reverse=run<0;if(s->reverse!=reverse)__atomic_store_n(&s->reverse,reverse,__ATOMIC_RELAXED);}
    if(position-f->said>=(int64_t)MIX_NEWS_FRAMES||f->said-position>=(int64_t)MIX_NEWS_FRAMES){
        f->said=position;__atomic_store_n(&s->desired,position,__ATOMIC_RELEASE);
        const uint32_t sc=s->seen_count,k=sc%8u;
        __atomic_store_n(&s->seen_position[k],position,__ATOMIC_RELAXED);__atomic_store_n(&s->seen_frames[k],(uint32_t)frames,__ATOMIC_RELAXED);
        __atomic_store_n(&s->seen_count,sc+1u,__ATOMIC_RELEASE);
    }
    int mixed=0;
    if(f->kind!=MIX_TRACK&&!(f->kind==MIX_HELD&&f->render.source==1)){
        const size_t at=(size_t)(position-f->low)*2;size_t i=0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        if(f->kind==MIX_STORE&&frames>=4)i=flat_mix_neon(&f->render,f->base,at,pcm,frames)*2;
#endif
        for(;i<frames*2;i++){
            float value=f->kind==MIX_STORE?flat_sample(&f->render,f->base,at+i,pcm[i]):pcm[i]*f->render.source;
            pcm[i]=value>1?1:value< -1?-1:value;
        }
        __atomic_store_n(&s->blocks,s->blocks+1u,__ATOMIC_RELAXED);
        mixed=(int)frames;
    }
    if(f->kind==MIX_STORE)xz_oc_flat_leave(flat);
    memcpy(s->last_output,pcm+(frames-1)*2,sizeof(s->last_output));s->last_output_valid=1;
    return mixed;
}
/* Audio thread. Every frame of the block is built: mix by deck frame, no window and no wait. The block is walked in
   runs that end at chunk edges, each read through the base its chunk had when the block entered the store. */
static size_t flat_mix(struct xz_oc_stream *s,const struct xz_oc_flat *flat,const int16_t *const *bases,float *pcm,size_t frames,int64_t position,
                       struct xz_oc_plan requested,struct xz_oc_plan old,const float previous[4],const float applied[4],uint32_t *out,
                       const struct xz_oc_need *need,unsigned sum,const float share[2]){
    int was_starved=__atomic_load_n(&s->starved,__ATOMIC_RELAXED);
    if(was_starved)old=(struct xz_oc_plan){.source=was_starved==XZ_OC_STARVE_UNITY?1:s->held_source};
    int changed=was_starved!=0;__atomic_store_n(&s->starved,0,__ATOMIC_RELAXED);
    for(unsigned r=0;r<stem_count(s);r++){changed|=previous[r]!=applied[r];uint32_t bits;memcpy(&bits,applied+r,4);__atomic_store_n(&s->previous_levels[r],bits,__ATOMIC_RELAXED);}
    if(out){out[1]=plan_masks(&requested);out[2]=plan_masks(&old);out[3]|=16u;memcpy(out+8,&requested.source,4);memcpy(out+9,requested.gain,8);memcpy(out+11,&old.source,4);out[15]=(uint32_t)was_starved;}
    const int64_t last=position+(int64_t)frames-1;
    const int16_t *last_base=(uint64_t)last<flat->frames?bases[(uint64_t)last/XZ_OC_FLAT_CHUNK-(uint64_t)position/XZ_OC_FLAT_CHUNK]:NULL;
    if(requested.source==1&&!plan_masks(&requested)&&!changed){
        const struct flat_render track={.source=1};
        if(last_base)mix_keep(s,flat,last,MIX_TRACK,applied,&track,last_base,need,0);
        memcpy(s->last_output,pcm+(frames-1)*2,sizeof(s->last_output));s->last_output_valid=1;return 0;
    }
    struct flat_render now=flat_plan(s,&requested),before=flat_plan(s,&old);
    size_t ramp=frames<STARVE_RAMP_FRAMES?frames:STARVE_RAMP_FRAMES;
    /* Frames past the end of the prepared audio carry the native share only, as the windows do: that of the quietest stem,
       share[0], whatever the mix is made from. */
    const float before_end=was_starved?old.source:share[1];
    uint64_t first=(uint64_t)position,inside=first>=flat->frames?0:flat->frames-first;
    static const int16_t silence[2];
    for(size_t i=0;i<frames;){
      uint64_t frame=first+i;
      size_t run=XZ_OC_FLAT_CHUNK-(size_t)(frame%XZ_OC_FLAT_CHUNK);if(run>frames-i)run=frames-i;
      const int16_t *base=i<inside?bases[frame/XZ_OC_FLAT_CHUNK-first/XZ_OC_FLAT_CHUNK]:NULL;
      size_t end=i+run;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
      /* The levels' fade, a trace and the track's end take the loop below; the rest of the block is this. */
      if(base&&!out&&(!changed||i>=ramp)){
        size_t held=end>inside?(size_t)inside-i:end-i;
        i+=flat_mix_neon(&now,base,(size_t)((first+i)%XZ_OC_FLAT_CHUNK)*2,pcm+i*2,held);
      }
#endif
      for(;i<end;i++){
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
       if(changed&&i==ramp&&base&&!out&&end<=inside){ /* the fade ended inside this run */
        size_t done=flat_mix_neon(&now,base,(size_t)((first+i)%XZ_OC_FLAT_CHUNK)*2,pcm+i*2,end-i);
        i+=done;if(i>=end)break;
       }
#endif
       for(unsigned c=0;c<2;c++){
        float native=pcm[i*2+c],value,from;
        if(i<inside){size_t at=(size_t)((first+i)%XZ_OC_FLAT_CHUNK)*2+c;value=flat_sample(&now,base,at,native);from=changed&&i<ramp?flat_sample(&before,base,at,native):0;}
        else{value=native*share[0]+(float)silence[c];from=native*before_end;}
        if(changed&&i<ramp){float f=(float)(i+1)/(float)ramp;value=from*(1-f)+value*f;}
        if(out){float peak;memcpy(&peak,out+14,4);if(fabsf(value)>peak){peak=fabsf(value);memcpy(out+14,&peak,4);}out[12]+=value>1||value< -1;out[13]+=!isfinite(value);}
        pcm[i*2+c]=value>1?1:value< -1?-1:value;
       }
      }
    }
    memcpy(s->last_output,pcm+(frames-1)*2,sizeof(s->last_output));s->last_output_valid=1;
    __atomic_fetch_add(&s->blocks,1,__ATOMIC_RELAXED);
    if(last_base&&(plan_masks(&requested)||requested.source!=1))mix_keep(s,flat,last,MIX_STORE,applied,&now,last_base,need,sum);
    return frames;
}
void xz_oc_stream_track_frames(struct xz_oc_stream *s,uint64_t deck_frames){
    if(!s||s->live||!deck_frames||__atomic_load_n(&s->file_ready,__ATOMIC_ACQUIRE))return;
    __atomic_store_n(&s->deck_frames,deck_frames,__ATOMIC_RELAXED);
    __atomic_store_n(&s->file_ready,1,__ATOMIC_RELEASE);
    xz_wake_set(&s->wake);
}
void xz_oc_stream_converted(struct xz_oc_stream *s){if(s)__atomic_store_n(&s->converted,1,__ATOMIC_RELEASE);}
/* Audio thread: the levels last heard are off unity, so stems lined up with this track are in use. */
static int levels_in_force(const struct xz_oc_stream *s){
    const float one=1;uint32_t unity;memcpy(&unity,&one,4);
    for(unsigned r=0;r<stem_count(s);r++)if(__atomic_load_n(&s->previous_levels[r],__ATOMIC_RELAXED)!=unity)return 1;
    return 0;
}
/* Audio thread: `position` follows a jump. The wrap of the loop the deck plays is not one. */
static int jumped(const struct xz_oc_stream *s,int64_t position,size_t frames){
    if(s->last_position<0)return 0;
    int64_t step=position-s->last_position,loop=__atomic_load_n(&s->loop_start,__ATOMIC_RELAXED);
    if(step<JUMP_FRAMES&&step>-JUMP_FRAMES)return 0;
    return !(loop>=0&&step<0&&position>=loop&&position<loop+(int64_t)frames+1024);
}
size_t xz_oc_stream_unproven(struct xz_oc_stream *s,float *pcm,size_t frames,int64_t position,const float levels[4]){
    struct xz_oc_plan plan;
    if(!s||!pcm||!frames||s->live||s->owned||__atomic_load_n(&s->state,__ATOMIC_ACQUIRE)==XZ_OC_ERROR||
       __atomic_load_n(&s->starved,__ATOMIC_RELAXED)==XZ_OC_STARVE_UNITY||stream_plan(s,levels,&plan)||!plan_masks(&plan))return 0;
    int aligned=__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)==3;
    int from_pause=__atomic_load_n(&s->deck_paused,__ATOMIC_ACQUIRE)||__atomic_load_n(&s->pause_seen,__ATOMIC_ACQUIRE);
    if(!levels_in_force(s)&&!(aligned&&(s->last_position<0||from_pause||jumped(s,position,frames))))return 0;
    float share=plan.source<1?plan.source:1;
    for(size_t i=0;i<frames*2;i++)pcm[i]*=share;
    memcpy(s->last_output,pcm+(frames-1)*2,sizeof(s->last_output));s->last_output_valid=1;
    return frames;
}
size_t xz_oc_stream_mix4_trace(struct xz_oc_stream *s,float *pcm,size_t frames,int64_t position,const float levels[4],uint32_t out[16]){
    if(out){memset(out,0,64);out[4]=UINT32_MAX;}
    if(!s||!pcm||!frames||frames>65536||position<0)return 0;
    if(!out){int mixed=xz_oc_stream_mix_again(s,pcm,frames,position,levels);if(mixed>=0)return (size_t)mixed;}
    s->fast.kind=MIX_FULL;
    struct xz_oc_plan requested;
    if(stream_plan(s,levels,&requested))return 0;
    int64_t prev_pos=s->last_position;
    int64_t step=prev_pos>=0?position-prev_pos:0;
    uint64_t dist=step<0?(uint64_t)(-step):(uint64_t)step;
    int playing_step=prev_pos>=0&&dist>0&&dist<(uint64_t)JUMP_FRAMES;
    int jump=!s->live&&jumped(s,position,frames);
    int news=prev_pos<0||dist>=(uint64_t)JUMP_FRAMES; /* for the worker: one wake at most, when all of it is written */
    if(s->last_position>=0){
        int backward=step<0&&step>-JUMP_FRAMES,forward=step>0&&step<JUMP_FRAMES;
        int run=s->direction_run;
        run=backward?(run<0?run-1:-1):forward?(run>0?run+1:1):0;
        s->direction_run=run;
        if(run<=-DIRECTION_BLOCKS)__atomic_store_n(&s->reverse,1,__ATOMIC_RELAXED);
        if(run>=DIRECTION_BLOCKS)__atomic_store_n(&s->reverse,0,__ATOMIC_RELAXED);
    }
    s->last_position=position;
    if(out)out[0]=plan_masks(&requested);
    /* What a mix at these levels needs of the store: told to the worker, which builds that first. */
    struct xz_oc_plan less={0};const int minus_ok=__atomic_load_n(&s->minus_ok,__ATOMIC_ACQUIRE);
    const struct xz_oc_need need=least_plan(levels,stem_count(s),1,&less);
    const uint32_t need_word=(uint32_t)need.sum|(uint32_t)need.minus<<8|(uint32_t)need.below<<16;
    if(s->need_word!=need_word){__atomic_store_n(&s->need_word,need_word,__ATOMIC_RELEASE);news=1;}
    /* A live stream's levels wait for the store whenever they are off unity, also when no single is needed for
       them (all stems at one level): until the part has arrived the deck plays the full mix. Bit 12 says so. */
    int live_wanted=s->live&&(plan_masks(&requested)||requested.source!=1);
    unsigned asked=plan_masks(&requested)|(live_wanted?1u<<12:0u);
    news|=__atomic_exchange_n(&s->request_masks,asked,__ATOMIC_ACQ_REL)!=asked;
    __atomic_store_n(&s->desired,position,__ATOMIC_RELEASE);
    {uint32_t sc=__atomic_load_n(&s->seen_count,__ATOMIC_RELAXED),k=sc%8u;
     __atomic_store_n(&s->seen_position[k],position,__ATOMIC_RELAXED);
     __atomic_store_n(&s->seen_frames[k],(uint32_t)frames,__ATOMIC_RELAXED);
     __atomic_store_n(&s->seen_count,sc+1u,__ATOMIC_RELEASE);}
    if(deck_heard(s,pcm,frames,position)|news)xz_wake_set(&s->wake);
    int aligned=__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)==3;
    /* Not lined up yet: the deck plays as stock. Lined up before (file_check begins again) with a mute in force: the
       mute is held below, as on a part that is not decoded. */
    if(!aligned&&(plan_masks(&requested)||live_wanted)&&(s->live||s->owned||!levels_in_force(s))){if(out)out[3]=1;return 0;}
    /* The first block after a pause takes the mark away, whatever it is made of: a mute pressed later is not one that was
       pressed while the deck stood. */
    const int paused_now=__atomic_load_n(&s->deck_paused,__ATOMIC_ACQUIRE);
    const int resumed_pause=!paused_now&&__atomic_load_n(&s->pause_seen,__ATOMIC_ACQUIRE)&&__atomic_exchange_n(&s->pause_seen,0,__ATOMIC_ACQ_REL);
    float previous[4]={1,1,1,1},applied[4]={1,1,1,1};
    for(unsigned r=0;r<stem_count(s);r++){uint32_t bits=__atomic_load_n(&s->previous_levels[r],__ATOMIC_RELAXED);memcpy(previous+r,&bits,4);applied[r]=levels[r];}
    struct xz_oc_plan old; stream_plan(s,previous,&old);
    double at=aligned?((double)position+stream_offset(s))*stem_rate(s)/s->rate:0;
    double span=(double)(frames-1)*stem_rate(s)/s->rate;
    struct xz_oc_flat *flat=aligned?__atomic_load_n(&s->flat,__ATOMIC_SEQ_CST):NULL;
    const int16_t *bases[XZ_OC_FLAT_BLOCK_CHUNKS];
    /* The worker may give a segment back at any moment: stay inside the store until the block's last sample is
       read, and read only through the bases taken here (overcue_flat.h, reader protocol). */
    if(flat)xz_oc_flat_enter(flat);
    /* Move to the store when a second ahead is built, stay while this block is: no flapping at the edge of
       a store that is still being built. */
    int reversed=__atomic_load_n(&s->reverse,__ATOMIC_RELAXED);
    /* The sum of the stems that are heard, or the track less the others where those are not decoded yet: the same samples for
       a lossless track. One of the two for the whole block. */
    const struct xz_oc_need sum_only={need.sum,0,0},less_only={0,minus_ok?need.minus:0,need.below};
    struct xz_oc_need used=sum_only,either={need.sum,less_only.minus,need.below};
    int held=flat&&xz_oc_flat_bases_for(flat,position,frames,bases,&sum_only);
    if(flat&&!held&&less_only.minus&&xz_oc_flat_bases_for(flat,position,frames,bases,&less_only)){held=1;used=less_only;}
    int use_flat=held&&(s->flat_active||
        xz_oc_flat_covers_toward(flat,reversed?position+(int64_t)frames-1:position,(size_t)s->rate*(s->live?XZ_OC_LIVE_LEAD_S:1u),reversed,&either));
    int switching=plan_masks(&requested)!=plan_masks(&old);
    /* A live stream has no windows: what the store does not hold is played as the full mix, at once. */
    struct window *w=NULL;
    if(!use_flat&&!s->live&&aligned){
        if(!s->owned)w=find_window(s,&requested,at,span,switching&&!jump);
        /* Short of a second ahead, a prepared stream's store still mixes a block it holds when no window does,
           rather than the full mix: just after a cue the windows are not decoded yet (unit, r204: PLAY a second
           after a seek, 30,283 one-frame blocks without stems while the store held them). A live stream keeps
           its lead rule: its stems must not come and go at the edge of what has arrived. */
        if(!w&&held)use_flat=1;
    }
    s->flat_active=use_flat;
    if(use_flat){
        const float share[2]={requested.source,old.source};
        if(memcmp(previous,applied,sizeof previous)&&plan_masks(&old)){
            /* The fade begins at the mix before, made from what is there of it; else at the share every stem had. */
            struct xz_oc_plan was={0};const struct xz_oc_need n=least_plan(previous,stem_count(s),minus_ok,&was),a={n.sum,0,0},b={0,n.minus,n.below};
            const int16_t *there[XZ_OC_FLAT_BLOCK_CHUNKS];
            if(!xz_oc_flat_bases_for(flat,position,frames,there,&a))
                old=n.minus&&xz_oc_flat_bases_for(flat,position,frames,there,&b)?was:(struct xz_oc_plan){.source=old.source};
        }
        if(used.minus)requested=less;
        size_t mixed=flat_mix(s,flat,bases,pcm,frames,position,requested,old,previous,applied,out,&used,used.minus?need.sum:0,share);
        xz_oc_flat_leave(flat);return mixed;
    }
    if(flat)xz_oc_flat_leave(flat);
    int error=__atomic_load_n(&s->state,__ATOMIC_ACQUIRE)==XZ_OC_ERROR;
    if(error&&w){window_release(w);w=NULL;}
    if(paused_now||resumed_pause){s->last_output[0]=s->last_output[1]=0.0f;s->last_output_valid=0;}
    int paused_hold=!error&&paused_now&&!playing_step;
    int first_aligned=prev_pos<0&&aligned;
    int starved=0,fallback=0;
    if((plan_masks(&requested)||live_wanted)&&!w){
        fallback=1;
        if(!paused_hold)__atomic_fetch_add(&s->misses,1,__ATOMIC_RELAXED);
        if(!error&&aligned)__atomic_store_n(&s->state,XZ_OC_BUFFERING,__ATOMIC_RELEASE);
        if(!error&&!s->live&&!s->owned&&aligned)w=find_window(s,&old,at,span,0);
        /* A selection not heard yet waits with the mix before it. Not so after a jump to a part that does not hold
           that mix, before the first proven block of an aligned deck, across a paused level change, nor while a mute
           is held: the levels asked for are in force at once. */
        int commit=!error&&!s->live&&
            (jump||first_aligned||paused_hold||resumed_pause||!aligned||
             __atomic_load_n(&s->starved,__ATOMIC_RELAXED)==XZ_OC_STARVE_HELD)&&
            !(w&&plan_masks(&old));
        if(commit){if(w)window_release(w);w=NULL;old=requested;}
        else{requested=old;memcpy(applied,previous,sizeof(applied));}
        if(out)out[3]|=2;
        if((plan_masks(&old)||s->live)&&!w){
            if(paused_hold)requested=(struct xz_oc_plan){.source=old.source};
            else starved=1;
        }
    }
    int was_starved=__atomic_load_n(&s->starved,__ATOMIC_RELAXED);
    float previous_source=was_starved==XZ_OC_STARVE_UNITY?1:s->held_source;
    if(starved){
        if(!was_starved){
            s->starve_frames=0;
            __atomic_fetch_add(&s->starve_runs,1,__ATOMIC_RELAXED);
        }
        if(!was_starved||(was_starved==XZ_OC_STARVE_HELD&&!s->live))s->held_source=old.source;
        uint32_t advance=(prev_pos>=0&&dist>0&&dist<frames)?(uint32_t)dist:(uint32_t)frames;
        s->starve_frames=advance>UINT32_MAX-s->starve_frames?UINT32_MAX:s->starve_frames+advance;
        int bounded=(s->owned&&!__atomic_load_n(&s->store_coming,__ATOMIC_ACQUIRE))||was_starved==XZ_OC_STARVE_UNITY||__atomic_load_n(&s->waiting_ram,__ATOMIC_RELAXED);
        starved=error||s->live||(bounded&&(uint64_t)s->starve_frames*1000>=(uint64_t)s->rate*STARVE_UNITY_AFTER_MS)?
            XZ_OC_STARVE_UNITY:XZ_OC_STARVE_HELD;
        requested=(struct xz_oc_plan){.source=starved==XZ_OC_STARVE_UNITY?1:s->held_source};
        __atomic_store_n(&s->starve_fallback,starved,__ATOMIC_RELAXED);
        __atomic_store_n(&s->starve_last_frames,s->starve_frames,__ATOMIC_RELAXED);
        if(s->starve_frames>__atomic_load_n(&s->starve_max_frames,__ATOMIC_RELAXED))
            __atomic_store_n(&s->starve_max_frames,s->starve_frames,__ATOMIC_RELAXED);
    }
    if(was_starved)old=(struct xz_oc_plan){.source=previous_source};
    else if(!window_has(w,&old))old=(struct xz_oc_plan){.source=old.source};
    if(out){
        out[1]=plan_masks(&requested);out[2]=plan_masks(&old);out[3]|=(starved?4u:0u)|(error?8u:0u);
        out[4]=w?(uint32_t)(w-s->window):UINT32_MAX;out[5]=w?w->masks:0;
        if(w)memcpy(out+6,&w->first,8);
        memcpy(out+8,&requested.source,4);memcpy(out+9,requested.gain,8);memcpy(out+11,&old.source,4);out[15]=(uint32_t)was_starved;
    }
    if(starved&&!error&&aligned&&!s->live){
        const struct flat_render share={.source=requested.source};const int64_t last=position+(int64_t)frames-1;
        mix_keep(s,flat,last,MIX_HELD,applied,&share,NULL,&either,0);
        if(flat&&s->fast.kind&&xz_oc_flat_covers_for(flat,last,1,&either))s->fast.kind=MIX_FULL; /* built meanwhile: the full pass looks */
        s->fast.held_most=starved==XZ_OC_STARVE_HELD&&s->owned?(uint32_t)(((uint64_t)s->rate*STARVE_UNITY_AFTER_MS+999u)/1000u):UINT32_MAX;
    }
    int changed=was_starved!=starved;__atomic_store_n(&s->starved,starved,__ATOMIC_RELAXED);
    for(unsigned r=0;r<stem_count(s);r++){changed|=previous[r]!=applied[r];uint32_t bits;memcpy(&bits,applied+r,4);__atomic_store_n(&s->previous_levels[r],bits,__ATOMIC_RELAXED);}
    if(requested.source==1&&!plan_masks(&requested)&&!changed){
        memcpy(s->last_output,pcm+(frames-1)*2,sizeof(s->last_output));s->last_output_valid=1;
        /* Every stem at 100 % and no store for it yet: a deck just loaded, which may stand like this for minutes. Its blocks
           are the track's, so the next ones need no more than the ones out of the store do. */
        if(!starved&&!fallback){
            const struct flat_render track={.source=1};const int64_t last=position+(int64_t)frames-1;
            mix_keep(s,flat,last,MIX_TRACK,applied,&track,held&&(uint64_t)last<flat->frames?
                     bases[(uint64_t)last/XZ_OC_FLAT_CHUNK-(uint64_t)position/XZ_OC_FLAT_CHUNK]:NULL,&either,0);
        }
        if(w)window_release(w);return 0;
    }
    double first=w?at-w->first:0;
    struct render_plan render=render_plan(s,w,&requested),previous_render=render_plan(s,w,&old);
    int cache=0;uint32_t unlocked=0;
    if(!changed&&!starved&&!was_starved&&!fallback&&w)
        cache=__atomic_compare_exchange_n(&s->mix_cache_busy,&unlocked,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED);
    if(cache){
        uint32_t bits[4];memcpy(bits,applied,sizeof(bits));
        if(!s->mix_cache_epoch||memcmp(bits,s->mix_cache_levels,sizeof(bits))){
            if(!++s->mix_cache_epoch){memset(s->mix_cache,0,sizeof(s->mix_cache));s->mix_cache_epoch=1;}
            memcpy(s->mix_cache_levels,bits,sizeof(bits));
        }
    }
    size_t ramp=frames<STARVE_RAMP_FRAMES?frames:STARVE_RAMP_FRAMES;
    /* Decay only the last selected output sample into the held coefficient.
     * No old timeline buffer or uncovered native mix is replayed on a seek. */
    int entering=starved&&!was_starved&&s->last_output_valid;
    for(size_t i=0;i<frames;i++){
      int64_t absolute=position+(int64_t)i;
      struct mix_frame *entry=cache?&s->mix_cache[(uint64_t)absolute&(MIX_CACHE_FRAMES-1u)]:NULL;
      int hit=entry&&entry->epoch==s->mix_cache_epoch&&entry->position==absolute&&entry->window_first==w->first&&
          !memcmp(entry->native,pcm+i*2,2*sizeof(float));
      double at=hit?0:first+((double)i*stem_rate(s))/s->rate;
      float original[2],raw[2],mixed[2];memcpy(original,pcm+i*2,sizeof(original));
      for(unsigned c=0;c<2;c++){
        float native=pcm[i*2+c];
        float value=hit?entry->raw[c]:planned_sample(w,&render,at,(int)c,native);
        if(!hit&&changed&&i<ramp){float f=(float)(i+1)/(float)ramp;float from=entering?s->last_output[c]:planned_sample(w,&previous_render,at,(int)c,native);value=from*(1-f)+value*f;}
        if(out){float peak;memcpy(&peak,out+14,4);if(fabsf(value)>peak){peak=fabsf(value);memcpy(out+14,&peak,4);}out[12]+=value>1||value< -1;out[13]+=!isfinite(value);}
        raw[c]=value;mixed[c]=hit?entry->mixed[c]:(value>1?1:value< -1?-1:value);pcm[i*2+c]=mixed[c];
      }
      if(entry&&!hit){entry->position=absolute;entry->window_first=w->first;entry->epoch=s->mix_cache_epoch;memcpy(entry->native,original,sizeof(original));memcpy(entry->raw,raw,sizeof(raw));memcpy(entry->mixed,mixed,sizeof(mixed));}
    }
    memcpy(s->last_output,pcm+(frames-1)*2,sizeof(s->last_output));s->last_output_valid=1;
    if(cache)__atomic_store_n(&s->mix_cache_busy,0,__ATOMIC_RELEASE);
    __atomic_fetch_add(&s->blocks,1,__ATOMIC_RELAXED);
    if(w)window_release(w);return frames;
}

void xz_oc_stream_diag(struct xz_oc_stream *s,int32_t out[12]){
    memset(out,0,12*sizeof(int32_t));if(!s)return;
    uint32_t since=__atomic_load_n(&s->diag_since_ms,__ATOMIC_RELAXED);
    float best_f;__atomic_load(&s->diag_best,&best_f,__ATOMIC_RELAXED);
    out[0]=__atomic_load_n(&s->diag_phase,__ATOMIC_RELAXED);out[1]=since?(int32_t)(worker_ms()-since):0;
    out[2]=__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE);out[3]=(int32_t)__atomic_load_n(&s->capture.count,__ATOMIC_RELAXED);
    out[4]=(int32_t)__atomic_load_n(&s->diag_estimates,__ATOMIC_RELAXED);out[5]=__atomic_load_n(&s->confirmations,__ATOMIC_RELAXED);
    out[6]=(int32_t)__atomic_load_n(&s->diag_missing,__ATOMIC_RELAXED);out[7]=(int32_t)__atomic_load_n(&s->diag_weak,__ATOMIC_RELAXED);
    out[8]=(int32_t)lroundf(best_f*1000000.0f);
    out[9]=(__atomic_load_n(&s->store_first,__ATOMIC_RELAXED)?1:0)|(s->ram_only?2:0)|
           (__atomic_load_n(&s->pinned,__ATOMIC_RELAXED)?4:0)|(__atomic_load_n(&s->pin_tried,__ATOMIC_RELAXED)?8:0)|
           (s->live?16:0)|(__atomic_load_n(&s->source_gone,__ATOMIC_RELAXED)?32:0)|
           (s->foreign?64:0)|(__atomic_load_n(&s->flat_failed,__ATOMIC_RELAXED)?128:0)|
           (__atomic_load_n(&s->engaged,__ATOMIC_RELAXED)?256:0);
    out[10]=(int32_t)__atomic_load_n(&xz_oc_usb_waiting,__ATOMIC_RELAXED);
    out[11]=xz_ram_track_load_busy?xz_ram_track_load_busy():-1;
}
void xz_oc_stream_status(struct xz_oc_stream *s,struct xz_oc_status *out){
    memset(out,0,sizeof(*out));if(!s){out->state=XZ_OC_ERROR;return;}
    out->state=__atomic_load_n(&s->state,__ATOMIC_ACQUIRE);
    if(__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)==3){
        float sc;__atomic_load(&s->score,&sc,__ATOMIC_RELAXED);
        out->lag=(int)lround(stream_offset(s));out->correlation=sc;
    }
    out->starve_fallback=__atomic_load_n(&s->starve_fallback,__ATOMIC_RELAXED);
    out->starvation=__atomic_load_n(&s->starved,__ATOMIC_RELAXED);
    out->starve_runs=__atomic_load_n(&s->starve_runs,__ATOMIC_RELAXED);
    out->starve_last_frames=__atomic_load_n(&s->starve_last_frames,__ATOMIC_RELAXED);
    out->starve_max_frames=__atomic_load_n(&s->starve_max_frames,__ATOMIC_RELAXED);
    if(s->rate){out->starve_last_ms=(uint32_t)((uint64_t)out->starve_last_frames*1000/s->rate);
        out->starve_max_ms=(uint32_t)((uint64_t)out->starve_max_frames*1000/s->rate);}
    out->blocks=__atomic_load_n(&s->blocks,__ATOMIC_RELAXED);out->misses=__atomic_load_n(&s->misses,__ATOMIC_RELAXED);
    out->waiting_ram=__atomic_load_n(&s->waiting_ram,__ATOMIC_RELAXED);
    out->flat_chunks=__atomic_load_n(&s->flat_chunks_now,__ATOMIC_RELAXED);out->flat_built=__atomic_load_n(&s->flat_built_now,__ATOMIC_RELAXED);
    out->flat_ms=__atomic_load_n(&s->flat_took_ms,__ATOMIC_RELAXED);
    out->store_held=__atomic_load_n(&s->store_held,__ATOMIC_RELAXED);out->store_grant=__atomic_load_n(&s->store_grant,__ATOMIC_RELAXED);
    out->store_need=__atomic_load_n(&s->store_need,__ATOMIC_RELAXED);out->store_class=__atomic_load_n(&s->store_class,__ATOMIC_RELAXED);
    out->store_lead_ms=__atomic_load_n(&s->store_lead_ms,__ATOMIC_RELAXED);out->store_behind_ms=__atomic_load_n(&s->store_behind_ms,__ATOMIC_RELAXED);
    out->stems_whole=__atomic_load_n(&s->stems_whole,__ATOMIC_RELAXED);
    xz_oc_stream_diag(s,out->diag);
    if(__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)==3){
        out->aligned_from=__atomic_load_n(&s->aligned_from,__ATOMIC_RELAXED);out->aligned_offset=(float)stream_offset(s);
        out->checked_offset=(float)__atomic_load_n(&s->checked_milli,__ATOMIC_RELAXED)/1000.0f;
    }
}
int xz_oc_stream_neutral(const struct xz_oc_stream *s){
    if(!s||(!s->owned&&__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)!=3)||
       __atomic_load_n(&s->verify_wanted,__ATOMIC_ACQUIRE)||
       __atomic_load_n(&s->request_masks,__ATOMIC_ACQUIRE)||
       __atomic_load_n(&s->starved,__ATOMIC_RELAXED))return 0;
    for(unsigned r=0;r<stem_count(s);r++)if(__atomic_load_n(&s->previous_levels[r],__ATOMIC_RELAXED)!=UINT32_C(0x3f800000))return 0;
    return 1;
}
void xz_oc_stream_position(struct xz_oc_stream *s,int32_t position){
    if(s&&position>=0&&pos_jumped(__atomic_exchange_n(&s->desired,(int64_t)position,__ATOMIC_ACQ_REL),position))xz_wake_set(&s->wake);
}
void xz_oc_stream_paused(struct xz_oc_stream *s,int paused){
    if(!s)return;
    __atomic_store_n(&s->deck_paused,paused?1:0,__ATOMIC_RELEASE);
    if(paused)__atomic_store_n(&s->pause_seen,1,__ATOMIC_RELEASE);
}
void xz_oc_stream_unmixed(struct xz_oc_stream *s,int32_t position){
    if(!s||!s->owned||position<0)return;
    s->last_position=position;s->direction_run=0;
    if(!__atomic_load_n(&s->deck_paused,__ATOMIC_ACQUIRE))__atomic_store_n(&s->pause_seen,0,__ATOMIC_RELEASE);
}
size_t xz_oc_stream_mix_trace(struct xz_oc_stream *s,float *pcm,size_t frames,int64_t position,const float levels[3],uint32_t out[16]){
    if(!levels)return 0;float four[4]={levels[0],levels[1],levels[2],1};
    return xz_oc_stream_mix4_trace(s,pcm,frames,position,four,out);
}
size_t xz_oc_stream_mix(struct xz_oc_stream *s,float *pcm,size_t frames,int64_t position,const float levels[3]){
    return xz_oc_stream_mix_trace(s,pcm,frames,position,levels,NULL);
}
void xz_oc_stream_trace_state(struct xz_oc_stream *s,uint32_t out[10]){
    memset(out,0,40);if(!s)return;
    out[0]=__atomic_load_n(&s->request_masks,__ATOMIC_ACQUIRE);
    out[1]=__atomic_load_n(&s->misses,__ATOMIC_RELAXED);
    out[2]=(uint32_t)__atomic_load_n(&s->state,__ATOMIC_ACQUIRE)|((uint32_t)__atomic_load_n(&s->starved,__ATOMIC_RELAXED)<<16);
    int slot=__atomic_load_n(&s->published,__ATOMIC_SEQ_CST);out[3]=(uint32_t)slot;
    if(__atomic_load_n(&s->capture_state,__ATOMIC_ACQUIRE)==3){
        double scale=stream_scale(s),offset=stream_offset(s);
        memcpy(out+4,&scale,8);memcpy(out+6,&offset,8);
    }
    if(slot>=0&&slot<4){struct window *w=&s->window[slot];if(window_acquire(w)){memcpy(out+8,&w->first,8);window_release(w);}}
}
int xz_oc_stream_has_wave(const struct xz_oc_stream *s,unsigned role){return s&&!s->foreign&&role<3&&s->assets.wave_count[role]>0;}
void xz_oc_stream_wave(struct xz_oc_stream *s,unsigned role,unsigned char *bins,size_t count,float *progress){
    if(!s||s->foreign||role>=3||!bins||!count)return;uint32_t n=s->assets.wave_count[role];
    memset(bins,0,count);if(!n)return;
    for(size_t i=0;i<count;i++){
        size_t first=(uint64_t)i*n/count,last=(uint64_t)(i+1)*n/count;if(last<=first)last=first+1;
        for(size_t j=first;j<last&&j<n;j++)if(s->assets.wave[role][j]>bins[i])bins[i]=s->assets.wave[role][j];
    }
    if(progress){double at=(double)__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE)*stem_rate(s)/s->rate/stem_frames(s);*progress=(float)(at<0?0:at>1?1:at);}
}

/* ---- the stem waveform's reader (stem_wave.h): a worker copies built store audio, never the audio thread ---- */
int64_t xz_oc_stream_playhead(const struct xz_oc_stream *s){
    return s?__atomic_load_n(&s->desired,__ATOMIC_ACQUIRE):0;
}
int xz_oc_stream_store_info(struct xz_oc_stream *s,uint32_t *rate,uint64_t *frames,int *live){
    const struct xz_oc_flat *flat=s?__atomic_load_n(&s->flat,__ATOMIC_SEQ_CST):NULL;
    if(!flat||s->foreign)return -1;
    *rate=flat->deck_rate;*frames=flat->frames;*live=s->live;return 0;
}
int xz_oc_stream_store_copy(struct xz_oc_stream *s,unsigned single,int64_t first,size_t frames,int16_t *stereo){
    struct xz_oc_flat *flat=s?__atomic_load_n(&s->flat,__ATOMIC_SEQ_CST):NULL;
    if(!flat||s->foreign||single>=flat->singles)return -1;
    int64_t from=first<0?0:first,to=first+(int64_t)frames;
    if((uint64_t)to>flat->frames)to=(int64_t)flat->frames;
    if(from<to&&!xz_oc_flat_covers(flat,from,(size_t)(to-from)))return 0;
    memset(stereo,0,frames*2*sizeof *stereo);
    xz_oc_flat_enter(flat);
    int ok=1;
    for(int64_t f=from;f<to&&ok;){
        uint64_t c=(uint64_t)f/XZ_OC_FLAT_CHUNK,in=(uint64_t)f%XZ_OC_FLAT_CHUNK;
        size_t n=(size_t)(XZ_OC_FLAT_CHUNK-in);if((int64_t)n>to-f)n=(size_t)(to-f);
        const int16_t *base=xz_oc_flat_chunk(flat,c);
        if(!base){ok=0;break;} /* a segment went back to the pool between the look and the copy */
        memcpy(stereo+(size_t)(f-first)*2,base+(size_t)single*XZ_OC_FLAT_SINGLE+in*2,n*2*sizeof *stereo);
        f+=(int64_t)n;
    }
    xz_oc_flat_leave(flat);
    return ok;
}
