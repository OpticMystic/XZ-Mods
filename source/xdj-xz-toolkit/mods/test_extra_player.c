// SPDX-License-Identifier: GPL-2.0-only
/* DECK 3 / DECK 4 players against a fake transport and synthetic analysis files.
   Usage: test-extra-player FIXTURE_DIR (holding 44100.wav and 48000.wav, 2 s stereo sine each). */
#define _GNU_SOURCE
#ifdef NDEBUG
#error "Extra player acceptance requires active assertions"
#endif
#include "extra_player.h"
#include "anlz_extra.h"
#include "ui/layered_wave_source.h"
#include "sync_native.h"
#ifdef __linux__
#include "clock_compat.h"
#endif
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __linux__
#include <sys/syscall.h>
#include <unistd.h>
#endif

static struct xz_xp_players *create_with_test_grid(const struct xz_xp_env *env){
 struct xz_xp_players *result=xz_xp_create(env);
 xz_xp_set_quantize_grid(result,1,1);return result;
}
#define xz_xp_create create_with_test_grid

/* ---- fake transport: queues per deck, generations applied like the USB worker applies them ---- */
#define FAKE_BLOCKS 32
struct block { uint32_t generation, frames; uint64_t after; };
static struct {
 pthread_mutex_t lock;
 uint32_t link, queue_generation[2];
 xz_usb_position position;
 struct block queue[2][FAKE_BLOCKS]; unsigned read[2], write[2];
 unsigned submits[2], flushes[2], stale;
 uint64_t last_after[2]; uint32_t last_frames[2];
 double credit[2];
 double wire[2];
 uint64_t activate_at[2];
 float peak[2];
 int capture[2]; uint32_t captured_frames[2]; float captured[2][XZ_USB_BLOCK_FRAMES*2];
} f;
/* ui/layered_wave_source.c links the stem loader; the players read no stems. */
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *source, char *folder, size_t capacity, const struct xz_oc_open_options *options) { (void)options; (void)source; (void)folder; (void)capacity; return -1; }
static uint32_t now_ms(void);
static uint32_t clock_ms = 1000;
static int threaded_clock;
static int hold_flush;
static unsigned position_interval,position_calls[2];
static int position_blocked,position_noise,stepping_side;
static unsigned wire_horizon;
/* Where a new generation starts on the wire, past the published submitted count. The unit's pump starts it at
   its next turn after the flush; sync_landing_delay (extra_player.c) aims a jump at the publication's age plus
   one turn, 1.5 ms. This fake publishes with age 0, so a suite that sets 66 here lands jumps where the unit
   does. 0, the default, starts the new generation at the published count. */
static unsigned pump_turn_frames;
static unsigned entered_worker[2];
static pthread_t owner_thread;
static void worker_enter_test(int deck) {
 assert(!pthread_equal(pthread_self(), owner_thread));
 __atomic_fetch_add(&entered_worker[deck], 1, __ATOMIC_RELAXED);
}

static uint32_t fake_link(void *ctx) { (void)ctx; return __atomic_load_n(&f.link, __ATOMIC_ACQUIRE); }
static xz_usb_result fake_submit_locked(void *ctx, int d, uint32_t generation, const float *pcm, uint32_t frames, uint64_t after) {
 (void)ctx;
 xz_usb_result r = XZ_USB_OK;
 assert(frames >= 1 && frames <= XZ_USB_BLOCK_FRAMES);
 if (!f.link) r = XZ_USB_STOPPED;
 else if (generation != f.queue_generation[d]) { r = XZ_USB_STALE; f.stale++; }
 else if (f.write[d] - f.read[d] >= FAKE_BLOCKS) r = XZ_USB_AGAIN;
 else {
  for (uint32_t i = 0; i < frames * 2; ++i) {
   assert(isfinite(pcm[i]) && fabsf(pcm[i]) <= 1.0f);
   if (fabsf(pcm[i]) > f.peak[d]) f.peak[d] = fabsf(pcm[i]);
  }
  f.queue[d][f.write[d]++ % FAKE_BLOCKS] = (struct block){generation, frames, after};
  if(f.capture[d]){
   memcpy(f.captured[d],pcm,frames*2*sizeof(float));f.captured_frames[d]=frames;f.capture[d]=0;
  }
  f.submits[d]++; f.last_after[d] = after; f.last_frames[d] = frames;
 }
 return r;
}
static xz_usb_result fake_submit(void *ctx, uint32_t epoch, int d, uint32_t generation, const float *pcm, uint32_t frames, uint64_t after) {
 pthread_mutex_lock(&f.lock);
 xz_usb_result result = epoch && epoch == f.link ? fake_submit_locked(ctx,d,generation,pcm,frames,after) : XZ_USB_STOPPED;
 pthread_mutex_unlock(&f.lock);return result;
}
static xz_usb_result fake_transition(void *ctx,uint32_t epoch,int d,uint32_t expected,const float *pcm,uint32_t frames,uint64_t after,uint32_t *generation) {
 pthread_mutex_lock(&f.lock);
 xz_usb_result result = !epoch || epoch != f.link ? XZ_USB_STOPPED : expected != f.queue_generation[d] ? XZ_USB_STALE
  : f.write[d]-f.read[d]>=FAKE_BLOCKS ? XZ_USB_AGAIN : XZ_USB_OK;
 if(result==XZ_USB_OK) {
  uint32_t next=expected+1;f.queue_generation[d]=next;
  f.activate_at[d]=(uint64_t)f.wire[d]+wire_horizon+pump_turn_frames;
  result=fake_submit_locked(ctx,d,next,pcm,frames,after);assert(result==XZ_USB_OK);
  f.flushes[d]++;*generation=next;
 }
 pthread_mutex_unlock(&f.lock);return result;
}
static xz_usb_result fake_flush(void *ctx, uint32_t epoch, int d, uint32_t *generation) {
 if (hold_flush) return XZ_USB_BUSY;
 (void)ctx;
 pthread_mutex_lock(&f.lock);
 if (!epoch || epoch != f.link) { pthread_mutex_unlock(&f.lock); return XZ_USB_STOPPED; }
 *generation = ++f.queue_generation[d]; f.flushes[d]++;
 f.activate_at[d]=(uint64_t)f.wire[d]+wire_horizon+pump_turn_frames;
 pthread_mutex_unlock(&f.lock);
 return XZ_USB_OK;
}
static xz_usb_result fake_position(void *ctx, uint32_t epoch, xz_usb_position *out) {
 (void)ctx;
 pthread_mutex_lock(&f.lock);
 if (!epoch || epoch != f.link) { pthread_mutex_unlock(&f.lock); return XZ_USB_STOPPED; }
 unsigned call=++position_calls[stepping_side];
 if(position_blocked||(position_interval&&call%position_interval)){pthread_mutex_unlock(&f.lock);return XZ_USB_BUSY;}
 *out = f.position;out->wire_observed_at_us=(uint64_t)now_ms()*1000u; out->state = XZ_USB_RUNNING;out->requested_generation[0]=f.queue_generation[0];out->requested_generation[1]=f.queue_generation[1];
 out->wire_submitted_frames=(uint64_t)f.wire[stepping_side]+wire_horizon;
 if(position_noise)for(int i=0;i<2;i++)if(out->deck[i].source_after_completed>1)
  out->deck[i].source_after_completed+=(i+(int)call)&1?1:UINT64_MAX;
 pthread_mutex_unlock(&f.lock);
 return XZ_USB_OK;
}
/* USB time passing: whole blocks of the applied generation complete, older ones are discarded. */
static void consume_chunk(int d,double frames,int apply){
 xz_usb_deck_position *p = &f.position.deck[d];
 if (apply&&p->applied_generation != f.queue_generation[d]) {
  memset(p, 0, sizeof *p); p->applied_generation = f.queue_generation[d];
  f.credit[d]=0; /* old partial wire PCM ends at every committed generation boundary */
 }
 f.credit[d] += frames;
 f.wire[d]+=frames;f.position.wire_completed_frames=(uint64_t)f.wire[d];
 while (f.read[d] != f.write[d]) {
  struct block *b = &f.queue[d][f.read[d] % FAKE_BLOCKS];
  if (b->generation < p->applied_generation) { f.read[d]++; continue; }
  if (b->generation > p->applied_generation || f.credit[d] < b->frames) break;
  f.credit[d] -= b->frames; f.read[d]++;
  p->staged_frames += b->frames; p->completed_frames += b->frames;
  p->source_after_staged = p->source_after_completed = b->after; p->source_valid = 3;
  p->source_staged_output_frames=p->source_completed_output_frames=p->completed_frames;
  p->source_staged_wire_frame=p->source_completed_wire_frame=(uint64_t)(f.wire[d]-f.credit[d]+.00001);
 }
 if (f.read[d] == f.write[d]) {p->underrun_frames+=(uint64_t)f.credit[d];f.credit[d] = 0;}
}
static void consume(int d,double frames){
 pthread_mutex_lock(&f.lock);
 while(frames>.000001){
  int pending=f.position.deck[d].applied_generation!=f.queue_generation[d];
  double until=(double)f.activate_at[d]-f.wire[d];
  double part=pending&&(wire_horizon+pump_turn_frames)&&until>0&&until<frames?until:frames;
  int apply=!pending||!(wire_horizon+pump_turn_frames)||until<=0;
  consume_chunk(d,part,apply);frames-=part;
 }
 pthread_mutex_unlock(&f.lock);
}
static void fake_route(uint32_t link) {
 pthread_mutex_lock(&f.lock);
 f.link = link;
 for (int d = 0; d < 2; ++d) {
  f.queue_generation[d] = XZ_USB_INITIAL_GENERATION; f.read[d] = f.write[d] = 0; f.credit[d] = f.wire[d] = 0;f.activate_at[d]=0;
  memset(&f.position.deck[d], 0, sizeof f.position.deck[d]); f.position.deck[d].applied_generation = XZ_USB_INITIAL_GENERATION;
 }
 pthread_mutex_unlock(&f.lock);
}

static uint32_t reconnect_on_render;
void xz_xp_test_render_hook(void) {
 if (reconnect_on_render) {
  uint32_t epoch = reconnect_on_render; reconnect_on_render = 0;
  fake_route(epoch);
 }
}

static uint32_t real_ms(void) {
 struct timespec t;
#ifdef __linux__
 assert(!xz_clock_gettime_compat(CLOCK_MONOTONIC,&t));
#else
 timespec_get(&t, TIME_UTC);
#endif
 return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static uint32_t now_ms(void) { return threaded_clock ? real_ms() : clock_ms; }

/* ---- tracks and analysis ---- */
static char fixtures[380], anlz_dir[400];
static int32_t master;
static int32_t master_bpm(void) { return master; }
static int resolve(int source, uint32_t id, struct xz_extra_track *out) {
 memset(out, 0, sizeof *out);
 out->source = source; out->track_id = id;
 switch (id) {
 case 1:
  snprintf(out->path, sizeof out->path, "%s/44100.wav", fixtures);
  snprintf(out->anlz_dir, sizeof out->anlz_dir, "%s", anlz_dir);
  snprintf(out->title, sizeof out->title, "Track A"); snprintf(out->artist, sizeof out->artist, "Artist A");
  snprintf(out->key, sizeof out->key, "Fm"); out->track_bpm_x100 = 12000;
  out->autoload_hot_cues = 1; /* flagged in rekordbox: its hot cues load under the stock default (p.55) */
  return 0;
 case 2:
  snprintf(out->path, sizeof out->path, "%s/48000.wav", fixtures);
  snprintf(out->title, sizeof out->title, "Track B");
  return 0;
 case 3:
  snprintf(out->path, sizeof out->path, "%s/missing.wav", fixtures);
  snprintf(out->title, sizeof out->title, "Missing");
  return 0;
 case 4:
  snprintf(out->path, sizeof out->path, "%s/44100.aiff", fixtures);
  snprintf(out->title, sizeof out->title, "AIFF");
  out->track_bpm_x100 = 12000;
  return 0;
 case 5: case 6: case 7: case 8: {
  static const char *const names[] = {"aac", "alac", "he-aac", "protected"};
  snprintf(out->path, sizeof out->path, "%s/%s.m4a", fixtures, names[id - 5]);
  snprintf(out->title, sizeof out->title, "M4A");
  return 0; }
 default: return -1;
 }
}

struct buf { uint8_t b[65536]; uint32_t n; };
static void u8(struct buf *b, uint8_t v) { b->b[b->n++] = v; }
static void u16(struct buf *b, uint32_t v) { u8(b, (uint8_t)(v >> 8)); u8(b, (uint8_t)v); }
static void u32(struct buf *b, uint32_t v) { u16(b, v >> 16); u16(b, v & 0xffff); }
static void set32(struct buf *b, uint32_t at, uint32_t v) { b->b[at] = (uint8_t)(v >> 24); b->b[at+1] = (uint8_t)(v >> 16); b->b[at+2] = (uint8_t)(v >> 8); b->b[at+3] = (uint8_t)v; }
static uint32_t open_section(struct buf *b, const char tag[4], uint32_t head) {
 uint32_t at = b->n;
 memcpy(b->b + b->n, tag, 4); b->n += 4; u32(b, head); u32(b, 0);
 return at;
}
static void close_section(struct buf *b, uint32_t at) { set32(b, at + 8, b->n - at); }
static void pad_to(struct buf *b, uint32_t at) { while (b->n < at) u8(b, 0); }
static void file_start(struct buf *b) { b->n = 0; memcpy(b->b, "PMAI", 4); b->n = 4; u32(b, 28); u32(b, 0); pad_to(b, 28); }
static void file_end(struct buf *b) { set32(b, 8, b->n); }
static void pcpt(struct buf *b, uint32_t hot, uint8_t type, uint32_t ms) {
 uint32_t e = open_section(b, "PCPT", 28);
 u32(b, hot); u32(b, 1); u32(b, 0x10000); u16(b, 0xffff); u16(b, 0xffff);
 u8(b, type); u8(b, 0); u16(b, 1000); u32(b, ms); u32(b, 0xffffffffu); pad_to(b, e + 56);
 close_section(b, e);
}
static void pcob(struct buf *b, uint32_t list, uint32_t hot, uint8_t type, uint32_t ms) {
 uint32_t s = open_section(b, "PCOB", 24);
 u32(b, list); u16(b, 0); u16(b, 1); u32(b, 0xffffffffu);
 pcpt(b, hot, type, ms);
 close_section(b, s);
}
static void pcp2(struct buf *b, uint32_t hot, uint8_t type, uint32_t ms, uint32_t rgb) {
 uint32_t e = open_section(b, "PCP2", 16);
 u32(b, hot); u8(b, type); u8(b, 0); u16(b, 0); u32(b, ms); u32(b, 0xffffffffu);
 u8(b, 0); pad_to(b, e + 40);
 u32(b, 4); u16(b, 'A'); u16(b, 0);
 u8(b, rgb ? 1 : 0); u8(b, (uint8_t)(rgb >> 16)); u8(b, (uint8_t)(rgb >> 8)); u8(b, (uint8_t)rgb);
 pad_to(b, b->n + 4);
 close_section(b, e);
}
/* The same with a name of its own, text in ASCII. */
static void pcp2_named(struct buf *b, uint32_t hot, uint8_t type, uint32_t ms, uint32_t clen, const char *text) {
 uint32_t e = open_section(b, "PCP2", 16);
 u32(b, hot); u8(b, type); u8(b, 0); u16(b, 0); u32(b, ms); u32(b, 0xffffffffu);
 u8(b, 0); pad_to(b, e + 40);
 u32(b, clen); for (const char *c = text; *c; c++) u16(b, (uint16_t)(uint8_t)*c);
 u16(b, 0); pad_to(b, b->n + 4);
 close_section(b, e);
}
static void write_file(const char *name, const struct buf *b) {
 char path[1100]; snprintf(path, sizeof path, "%s/%s", anlz_dir, name);
 FILE *out = fopen(path, "wb"); assert(out);
 assert(fwrite(b->b, 1, b->n, out) == b->n); fclose(out);
}
static struct buf dat, ext, two;
static uint8_t columns[300 * 3];
static void build_analysis(void) {
 file_start(&dat);
 uint32_t s = open_section(&dat, "PQTZ", 24);
 u32(&dat, 0); u32(&dat, 0x80000); u32(&dat, 4);
 for (uint32_t i = 0; i < 4; ++i) { u16(&dat, i + 1); u16(&dat, 12000); u32(&dat, 100 + i * 500); }
 close_section(&dat, s);
 pcob(&dat, 1, 2, 1, 1200);
 pcob(&dat, 0, 0, 1, 500);
 file_end(&dat);
 file_start(&ext);
 s = open_section(&ext, "PCO2", 20);
 u32(&ext, 1); u16(&ext, 2); u16(&ext, 0);
 pcp2(&ext, 1, 1, 300, 0x305aff);
 pcp2(&ext, 8, 2, 1500, 0xff8000);
 close_section(&ext, s);
 file_end(&ext);
 file_start(&two);
 s = open_section(&two, "PWV7", 24);
 u32(&two, 3); u32(&two, 300); u32(&two, 0);
 for (unsigned i = 0; i < 300; ++i) {
  columns[i*3] = (uint8_t)(i % 200); columns[i*3+1] = (uint8_t)(i % 7 * 9); columns[i*3+2] = (uint8_t)(255 - i % 50);
  /* PWV7 disk bytes and runtime columns are both low, mid, high. */
  u8(&two, columns[i*3]); u8(&two, columns[i*3+1]); u8(&two, columns[i*3+2]);
 }
 close_section(&two, s);
 file_end(&two);
 write_file("ANLZ0000.DAT", &dat); write_file("ANLZ0000.EXT", &ext); write_file("ANLZ0000.2EX", &two);
}

static void test_parsers(void) {
 struct xz_extra_cue hot[XZ_EXTRA_HOT_CUES];
 assert(xz_anlz_hot_cues(dat.b, dat.n, hot) == 1);
 assert(hot[1].set && hot[1].ms == 1200 && hot[1].rgb == XZ_ANLZ_CUE_RGB && !hot[0].set);
 assert(xz_anlz_hot_cues(ext.b, ext.n, hot) == 2);
 assert(hot[0].set && hot[0].ms == 300 && hot[0].rgb == 0x305aff && hot[7].set && hot[7].ms == 1500 && !hot[1].set);
 assert(xz_anlz_hot_cues(two.b, two.n, hot) == -1);
 /* Uncoloured rekordbox cues light green; uncoloured loops orange (manual p.54). */
 static struct buf plain; file_start(&plain);
 uint32_t list = open_section(&plain, "PCO2", 20);
 u32(&plain, 1); u16(&plain, 2); u16(&plain, 0);
 pcp2(&plain, 3, 1, 700, 0); pcp2(&plain, 4, 2, 900, 0);
 close_section(&plain, list); file_end(&plain);
 assert(xz_anlz_hot_cues(plain.b, plain.n, hot) == 2);
 assert(hot[2].rgb == XZ_ANLZ_CUE_RGB && hot[3].rgb == XZ_ANLZ_LOOP_RGB);
 /* Names (shell_analysis.h): by pad, from the hot cue list only; the DAT and a file without the list have none. */
 struct xz_shell_hot_name names[XZ_SHELL_HOT_CUES];
 assert(xz_shana_hot_names_buf(ext.b, ext.n, names) == 2 && names[0].ms == 300 && !strcmp(names[0].text, "A") &&
        names[7].ms == 1500 && !strcmp(names[7].text, "A") && !names[1].text[0]);
 assert(xz_shana_hot_names_buf(dat.b, dat.n, names) == -1 && !names[0].text[0] && xz_shana_hot_names_buf(two.b, two.n, names) == -1);
 static struct buf named; file_start(&named);
 uint32_t mem = open_section(&named, "PCO2", 20);
 u32(&named, 0); u16(&named, 1); u16(&named, 0);
 pcp2_named(&named, 0, 1, 900, 12, "Mem 1"); close_section(&named, mem);
 mem = open_section(&named, "PCO2", 20);
 u32(&named, 1); u16(&named, 5); u16(&named, 0);
 pcp2_named(&named, 2, 1, 700, 14, "VOCAL "); pcp2_named(&named, 3, 2, 800, 14, "DROP 2");
 pcp2_named(&named, 2, 1, 750, 14, "SECOND");      /* a pad's first entry counts, as its cue does */
 pcp2_named(&named, 9, 1, 760, 14, "NO PAD"); pcp2_named(&named, 4, 7, 770, 14, "NOTYPE");
 pcp2_named(&named, 5, 1, 780, 0, ""); pcp2_named(&named, 6, 1, 790, 60000, "LENGTH");
 close_section(&named, mem); file_end(&named);
 assert(xz_shana_hot_names_buf(named.b, named.n, names) == 2);
 assert(names[1].ms == 700 && !strcmp(names[1].text, "VOCAL ") && !strcmp(names[2].text, "DROP 2") && !names[3].text[0] &&
        names[4].ms == 780 && !names[4].text[0] && !names[5].text[0]);
 for (uint32_t cut = 0; cut <= named.n; ++cut) {   /* every cut of the file, in a block of its own for ASan */
  uint8_t *part = malloc(cut ? cut : 1); assert(part); memcpy(part, named.b, cut);
  int got = xz_shana_hot_names_buf(part, cut, names); assert(got >= -1 && got <= 2); free(part);
 }
 for (uint32_t at = 0; at + 4 <= named.n; at += 2) {   /* and every size and count broken */
  struct buf wild = named; set32(&wild, at, 0xffffffffu); (void)xz_shana_hot_names_buf(wild.b, wild.n, names);
  set32(&wild, at, 0); (void)xz_shana_hot_names_buf(wild.b, wild.n, names);
 }
 assert(xz_shana_hot_names_buf(NULL, 100, names) == -1 && xz_shana_hot_names_buf(named.b, named.n, NULL) == -1);
 struct xz_extra_beat *grid; uint32_t count; int32_t bpm;
 assert(!xz_anlz_beat_grid(dat.b, dat.n, &grid, &count, &bpm));
 assert(count == 4 && bpm == 12000 && grid[0].ms == 100 && grid[0].beat_in_bar == 1 && grid[3].ms == 1600 && grid[3].beat_in_bar == 4);
 free(grid);
 assert(xz_anlz_beat_grid(ext.b, ext.n, &grid, &count, &bpm) == -1 && !grid);
 for (uint32_t cut = 0; cut < dat.n; cut += 7) {
  (void)xz_anlz_hot_cues(dat.b, cut, hot);
  if (!xz_anlz_beat_grid(dat.b, cut, &grid, &count, &bpm)) free(grid);
 }
 struct buf broken = dat;
 set32(&broken, 28 + 20, 100000000u);
 assert(xz_anlz_beat_grid(broken.b, broken.n, &grid, &count, &bpm) == -1);
}

/* ---- driving the players ---- */
static struct xz_xp_players *p;
static struct xz_extra_decks view;
static void step(void) { stepping_side=0;xz_xp_step(p, 0);stepping_side=1;xz_xp_step(p, 1);xz_xp_read(p, &view); }
static void advance(uint32_t ms) {
 for (uint32_t t = 0; t < ms; t += 10) {
  clock_ms += 10;
  consume(0, 441); consume(1, 441);
  step();
 }
}
static struct xz_xp_debug debug(int d) { struct xz_xp_debug out; xz_xp_debug(p, d, &out); return out; }
static struct xz_extra_deck_event event(int d, enum xz_extra_input kind, int pressed) {
 struct xz_extra_deck_event e; memset(&e, 0, sizeof e);
 e.deck = d; e.kind = kind; e.pressed = pressed;
 return e;
}
static int input(struct xz_extra_deck_event e) { return xz_xp_input(p, &e); }
static void press(int d, enum xz_extra_input kind) { assert(input(event(d, kind, 1))); assert(input(event(d, kind, 0))); step(); }
static void hold(int d, enum xz_extra_input kind, int down) { assert(input(event(d, kind, down))); step(); }
/* LOAD is one-shot: producers send it once, pressed or not, and never a release. */
static void load(int d, uint32_t id) {
 struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_LOAD, (int)(id & 1));
 e.load.source = 1; e.load.track_id = id;
 assert(input(e)); step();
}
static void seek(int d, int32_t ms) { struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_SEEK, 1); e.seek_ms = ms; assert(input(e)); step(); }
/* The stock side-ring bend (firmware 1.26, extra_player.h) of a platter speed in normal speeds. */
static double stock_bend(double v) {
 double over = fabs(v) - .5, b = over > 0 ? .12 * over : 0;
 if (b > .42) b = .42;
 return v < 0 ? -b : b;
}
static void jog(int d, int32_t delta) { struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_JOG_TURN, 1); e.jog.delta = delta; assert(input(e)); }
static void tempo(int d, int32_t at) { struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_TEMPO, 1); e.tempo_position = at; assert(input(e)); step(); }
static uint64_t ms_frames(int d, int32_t ms) { return (uint64_t)ms * debug(d).source_rate / 1000u; }
static int32_t to_ms_test(int d, uint64_t frames) { return (int32_t)(frames * 1000u / debug(d).source_rate); }
static uint64_t completed_tag(int d) { pthread_mutex_lock(&f.lock); uint64_t t = f.position.deck[d].source_after_completed; pthread_mutex_unlock(&f.lock); return t; }
static unsigned flushes(int d) { return f.flushes[d]; }
/* After a jump: exactly one new generation, and every later block carries it. */
static void expect_jump(int d, unsigned before) {
 assert(flushes(d) == before + 1);
 assert(debug(d).generation == f.queue_generation[d]);
}
static void expect_notice(const char *text, uint32_t *seq) {
 xz_xp_read(p, &view);
 assert(view.notice_seq != *seq && !strcmp(view.notice, text));
 *seq = view.notice_seq;
}

static void test_players(void) {
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, NULL,0,0};
 p = xz_xp_create(&env); assert(p);
 uint32_t seq = 0;
 fake_route(0);
 assert(!input(event(0, XZ_EXTRA_IN_PLAY, 1)));
 struct xz_extra_deck_event l = event(0, XZ_EXTRA_IN_LOAD, 1); l.load.source = 1; l.load.track_id = 1;
 assert(!input(l));
 fake_route(1); step();
 assert(!input(event(0, XZ_EXTRA_IN_PLAY, 1)));   /* empty deck */

 /* load -> CUED at the first memory cue, analysis published */
 load(0, 1);
 struct xz_extra_deck *a = &view.deck[0];
 assert(debug(0).state == XZ_XP_CUED && debug(0).source_rate == 44100);
 assert(debug(0).position == ms_frames(0, 500) && debug(0).cue == ms_frames(0, 500));
 assert(a->loaded && !a->playing && !strcmp(a->title, "Track A") && !strcmp(a->artist, "Artist A") && !strcmp(a->key, "Fm"));
 assert(a->source == 1 && a->track_id == 1 && !a->cue_play && a->total_ms == 2000 && a->cue_ms == 500 && a->elapsed_ms == 500 && a->elapsed_at_ms == clock_ms);
 assert(a->track_bpm_x100 == 12000 && a->bpm_x100 == 12000 && a->tempo_x100 == 0 && a->master == 0 && !a->loop.active);
 assert(a->hot_cue[0].set && a->hot_cue[0].ms == 300 && a->hot_cue[0].rgb == 0x305aff && a->hot_cue[7].set && a->hot_cue[7].ms == 1500);
 assert(!a->hot_cue[1].set);
 assert(!strcmp(a->hot_comment[0], "A") && !strcmp(a->hot_comment[7], "A") && !a->hot_comment[1][0]);
 {
  struct xz_extra_decks held={0};struct xz_extra_analysis_hold hold={0};assert(xz_xp_read_held(p,&held,&hold));
  const struct xz_extra_deck *h=&held.deck[0];
  assert(h->grid_count==4&&h->grid[2].ms==1100&&h->grid[2].beat_in_bar==3);
  assert(h->wave.count==300&&h->wave.span_ms==2000&&!memcmp(h->wave.columns,columns,sizeof columns));
  xz_xp_release_analysis(&held,&hold);
 }
 assert(!a->grid&&!a->wave.columns);
 assert(a->wave.normalization == xz_wave_normalization(columns, 300, 0) && a->wave.normalization > 0);
 for (int k = 0; k < XZ_EXTRA_FIELD_COUNT; ++k) assert(a->known & XZ_EXTRA_KNOWN(k));
 assert(f.submits[0] == 0);

 /* PLAY plays, PLAY pauses where the audio was heard, not at the render head */
 unsigned before = flushes(0);
 press(0, XZ_EXTRA_IN_PLAY);
 assert(debug(0).state == XZ_XP_PLAYING && view.deck[0].playing && f.submits[0] > 0);
 assert(f.peak[0] > 0.4f && f.peak[0] < 0.6f);   /* unity gain on a 0.5 sine */
 advance(200);
 uint64_t heard = completed_tag(0);
 assert(heard > ms_frames(0, 650) && heard < ms_frames(0, 720));
 assert(view.deck[0].elapsed_ms == (int32_t)(heard * 1000 / 44100) && view.deck[0].elapsed_at_ms <= clock_ms);
 assert(debug(0).position > heard);
 /* The fake wire consumed 200 ms after the 500 ms cue, including its partial block. */
 heard=ms_frames(0,700);
 press(0, XZ_EXTRA_IN_PLAY);
 assert(debug(0).state == XZ_XP_CUED && debug(0).position == heard && !view.deck[0].playing);
 expect_jump(0, before);
 unsigned submits = f.submits[0];
 advance(50);
 assert(f.submits[0] == submits);

 /* CUE paused away from the cue sets the cue there and stays paused */
 before = flushes(0);
 hold(0, XZ_EXTRA_IN_CUE, 1);
 assert(debug(0).state == XZ_XP_CUED && debug(0).cue == heard && f.submits[0] == submits);
 hold(0, XZ_EXTRA_IN_CUE, 0);
 assert(debug(0).state == XZ_XP_CUED && flushes(0) == before);
 /* CUE held at the cue plays; release returns to the cue and pauses */
 hold(0, XZ_EXTRA_IN_CUE, 1);
 assert(debug(0).state == XZ_XP_SAMPLING && view.deck[0].playing && view.deck[0].cue_play && f.submits[0] > submits);
 advance(100);
 assert(completed_tag(0) > heard);
 before = flushes(0);
 hold(0, XZ_EXTRA_IN_CUE, 0);
 assert(debug(0).state == XZ_XP_CUED && debug(0).position == heard);
 expect_jump(0, before);
 /* PLAY during the sampler keeps playing after CUE is released */
 hold(0, XZ_EXTRA_IN_CUE, 1);
 press(0, XZ_EXTRA_IN_PLAY);
 hold(0, XZ_EXTRA_IN_CUE, 0);
 assert(debug(0).state == XZ_XP_PLAYING && !view.deck[0].cue_play);
 advance(100);
 /* CUE while playing: back to the cue, paused */
 before = flushes(0);
 hold(0, XZ_EXTRA_IN_CUE, 1);
 assert(debug(0).state == XZ_XP_CUED && debug(0).position == heard);
 expect_jump(0, before);
 hold(0, XZ_EXTRA_IN_CUE, 0);
 assert(debug(0).state == XZ_XP_CUED);

 /* hot cues: an empty pad stores the position, a stored pad jumps and plays, SHIFT clears */
 press(0, XZ_EXTRA_IN_PLAY);
 advance(100);
 /* From the independently timed 700 ms cue: 100 ms at unity reaches 800 ms. */
 heard = ms_frames(0,800);
 struct xz_extra_deck_event pad = event(0, XZ_EXTRA_IN_HOT_CUE, 1); pad.hot_cue = 1;
 before = flushes(0);
 assert(input(pad)); step();
 assert(view.deck[0].hot_cue[1].set && view.deck[0].hot_cue[1].ms == (int32_t)(heard * 1000 / 44100));
 assert(!view.deck[0].hot_comment[1][0]);   /* a cue the DJ just set has no name */
 assert(flushes(0) == before && debug(0).state == XZ_XP_PLAYING);
 press(0, XZ_EXTRA_IN_PLAY);
 pad.hot_cue = 0; before = flushes(0);
 assert(input(pad)); step();
 assert(debug(0).state == XZ_XP_PLAYING && debug(0).position > ms_frames(0, 300));
 expect_jump(0, before);
 advance(30);
 assert(view.deck[0].elapsed_ms >= 300 && view.deck[0].elapsed_ms < 340);
 pad.hot_cue = 1; before = flushes(0);
 assert(input(pad)); step();
 expect_jump(0, before);
 pad.shift = 1; pad.hot_cue = 7;
 assert(input(pad)); step();
 assert(!view.deck[0].hot_cue[7].set && view.deck[0].hot_cue[0].set);

 /* tempo: +-10 % at the fader ends, the consumed source rate follows */
 tempo(0, XZ_EXTRA_TEMPO_SPAN);
 assert(view.deck[0].tempo_x100 == 1000 && view.deck[0].bpm_x100 == 13200);
 advance(100);
 uint64_t a0 = f.last_after[0]; advance(100); uint64_t a1 = f.last_after[0];
 unsigned n0 = f.submits[0];
 advance(100);
 double per_block = (double)(f.last_after[0] - a1) / (f.submits[0] - n0);
 assert(a1 > a0 && fabs(per_block - 256 * 1.1) < 1.0);
 tempo(0, -XZ_EXTRA_TEMPO_SPAN / 2);
 assert(view.deck[0].tempo_x100 == -500 && view.deck[0].bpm_x100 == 11400);
 tempo(0, 0);

 /* playing jog: the stock bend of the platter speed the ticks give, gone 150 ms after the last */
 jog(0, 25); step();
 assert(fabs(debug(0).speed - (1.0 + stock_bend(25 * XZ_XP_BEND_SPEED_PER_TICK))) < 1e-6);
 assert(debug(0).speed > 1.0);
 clock_ms += 75;
 assert(fabs(debug(0).speed - (1.0 + stock_bend(12.5 * XZ_XP_BEND_SPEED_PER_TICK))) < 1e-3);
 clock_ms += 75;
 assert(debug(0).speed == 1.0);
 jog(0, 10000); step();
 assert(fabs(debug(0).speed - (1.0 + XZ_XP_BEND_MAX)) < 1e-6);
 clock_ms += XZ_XP_BEND_DECAY_MS; step();
 assert(debug(0).speed == 1.0);
 /* paused jog searches: one turn moves XZ_XP_SEARCH_MS_PER_REV; ticks in one pass flush once */
 press(0, XZ_EXTRA_IN_PLAY);
 seek(0, 100);
 uint64_t at = debug(0).position;
 before = flushes(0);
 jog(0, XZ_XP_JOG_TICKS_PER_REV / 2); jog(0, XZ_XP_JOG_TICKS_PER_REV / 2); step();
 uint64_t per_rev = (uint64_t)44100 * XZ_XP_SEARCH_MS_PER_REV / 1000;
 assert(debug(0).position == at + per_rev && debug(0).state == XZ_XP_CUED);
 expect_jump(0, before);
 jog(0, -100000); step();
 assert(debug(0).position == 0);
 jog(0, 100000); step();
 assert(debug(0).state == XZ_XP_ENDED && debug(0).position == 88200);
 jog(0, -XZ_XP_JOG_TICKS_PER_REV); step();
 assert(debug(0).state == XZ_XP_CUED);

 /* SYNC and MASTER TEMPO */
 master = 0;
 assert(input(event(0, XZ_EXTRA_IN_SYNC, 1))); step();
 assert(view.deck[0].sync.requested&&!view.deck[0].sync.locked&&view.deck[0].sync.reason==XZ_EXTRA_SYNC_WAIT_MASTER);
 assert(view.deck[0].tempo_x100 == 0);
 {
  /* A remote SYNC names the state it wants: repeating it changes nothing, the button still toggles. */
  struct xz_extra_deck_event set = event(0, XZ_EXTRA_IN_SYNC, 1);
  set.hot_cue = XZ_EXTRA_SYNC_SET_ON;
  assert(input(set)); step(); assert(view.deck[0].sync.requested);
  set.hot_cue = XZ_EXTRA_SYNC_SET_OFF;
  assert(input(set)); step(); assert(!view.deck[0].sync.requested);
  assert(input(set)); step(); assert(!view.deck[0].sync.requested);
  set.hot_cue = XZ_EXTRA_SYNC_SET_ON;
  assert(input(set)); step(); assert(input(set)); step();
  assert(view.deck[0].sync.requested&&view.deck[0].sync.reason==XZ_EXTRA_SYNC_WAIT_MASTER);
 }
 master = 12600;
 assert(input(event(0, XZ_EXTRA_IN_SYNC, 1))); step(); /* off, then a new release action enables */
 assert(input(event(0, XZ_EXTRA_IN_SYNC, 1))); step();
 assert(view.deck[0].tempo_x100 == 500 && view.deck[0].bpm_x100 == 12600);
 master = 15000;
 assert(input(event(0, XZ_EXTRA_IN_SYNC, 1))); step();
 assert(input(event(0, XZ_EXTRA_IN_SYNC, 1))); step();
 /* The fader range cannot reject a valid matched rate. Legacy BPM has no phase proof. */
 assert(view.deck[0].sync.reason!=XZ_EXTRA_SYNC_OUT_OF_RANGE&&!view.deck[0].sync.locked);
 assert(view.deck[0].tempo_x100==2500&&view.deck[0].bpm_x100==15000&&view.deck[0].tempo_range==10);
 master=25000;
 assert(input(event(0,XZ_EXTRA_IN_SYNC,1)));step();
 assert(input(event(0,XZ_EXTRA_IN_SYNC,1)));step();
 assert(view.deck[0].sync.reason==XZ_EXTRA_SYNC_OUT_OF_RANGE&&!view.deck[0].sync.locked);
 assert(view.deck[0].tempo_x100==2500);
 assert(input(event(0, XZ_EXTRA_IN_MASTER_TEMPO, 1))); step();
 assert(view.deck[0].master_tempo);
 assert(input(event(0, XZ_EXTRA_IN_MASTER_TEMPO, 1))); step();
 assert(!view.deck[0].master_tempo);
 press(0,XZ_EXTRA_IN_SYNC); /* Restore manual control for the following independent seek checks. */
 tempo(0, 0);

 /* SEEK keeps the play state */
 press(0, XZ_EXTRA_IN_PLAY);
 before = flushes(0);
 seek(0, 1000);
 assert(debug(0).state == XZ_XP_PLAYING && debug(0).position > ms_frames(0, 1000));
 expect_jump(0, before);
 advance(20);
 assert(view.deck[0].elapsed_ms >= 1000 && view.deck[0].elapsed_ms < 1030);

 /* EOF: ENDED, silent, at the end */
 seek(0, 1800);
 for (int i = 0; i < 100 && debug(0).state != XZ_XP_ENDED; ++i) advance(10);
 assert(debug(0).state == XZ_XP_ENDED && debug(0).position == 88200 && completed_tag(0) == 88200);
 assert(!view.deck[0].playing && view.deck[0].elapsed_ms == 2000);
 submits = f.submits[0];
 advance(100);
 assert(f.submits[0] == submits);
 press(0, XZ_EXTRA_IN_CUE);
 assert(debug(0).state == XZ_XP_CUED && debug(0).position == debug(0).cue);

 /* the 48 kHz track on DECK 4 resamples at the source rate times tempo */
 load(1, 2);
 assert(debug(1).state == XZ_XP_CUED && debug(1).source_rate == 48000 && debug(1).position == 0);
 assert(!(view.deck[1].known & XZ_EXTRA_KNOWN(XZ_EXTRA_F_WAVE)) && !(view.deck[1].known & XZ_EXTRA_KNOWN(XZ_EXTRA_F_BPM)));
 assert(view.deck[1].known & XZ_EXTRA_KNOWN(XZ_EXTRA_F_HOT_CUES));
 for (int i = 0; i < XZ_EXTRA_HOT_CUES; ++i) assert(!view.deck[1].hot_cue[i].set && !view.deck[1].hot_cue[i].rgb);
 assert(view.deck[1].total_ms == 2000);
 press(1, XZ_EXTRA_IN_PLAY);
 advance(50); a1 = f.last_after[1]; n0 = f.submits[1]; advance(50);
 per_block = (double)(f.last_after[1] - a1) / (f.submits[1] - n0);
 assert(fabs(per_block - 256 * 48000.0 / 44100.0) < 1.0);

 /* A held frame keeps its arrays across LOAD, including beyond the old grace. */
 press(0, XZ_EXTRA_IN_PLAY);
 advance(30);
 struct xz_extra_decks held={0};struct xz_extra_analysis_hold hold={0};assert(xz_xp_read_held(p,&held,&hold));
 const struct xz_extra_column *old_columns=held.deck[0].wave.columns;
 const struct xz_extra_beat *old_grid=held.deck[0].grid;
 before = flushes(0);
 load(0, 2);
 uint32_t loaded_at = clock_ms;
 assert(debug(0).state == XZ_XP_CUED && !strcmp(view.deck[0].title, "Track B") && view.deck[0].wave.count == 0 && !view.deck[0].grid);
 assert(flushes(0) >= before + 1 && debug(0).generation == f.queue_generation[0] && debug(0).retired == 1);
 assert(!view.deck[0].hot_cue[0].set);
 clock_ms = loaded_at + XZ_XP_RETIRE_MS - 1; step();
 assert(debug(0).retired == 1 && !memcmp(old_columns, columns, sizeof columns) && old_grid[3].ms == 1600);
 clock_ms = loaded_at + XZ_XP_RETIRE_MS; step();
 assert(debug(0).retired==1&&!memcmp(old_columns,columns,sizeof columns)&&old_grid[3].ms==1600);
 xz_xp_release_analysis(&held,&hold);step();
 assert(debug(0).retired == 0);

 /* resolver failure keeps the deck; an unreadable file is an ERROR the deck refuses play in */
 press(0, XZ_EXTRA_IN_PLAY);
 load(0, 99);
 expect_notice("TRACK NOT FOUND", &seq);
 assert(debug(0).state == XZ_XP_PLAYING && !strcmp(view.deck[0].title, "Track B"));
 load(0, 3);
 expect_notice("TRACK CANNOT BE READ", &seq);
 /* Only the deck modes (VINYL, MASTER TEMPO, QUANTIZE, TIME MODE) stay known without a track. */
 assert(debug(0).state == XZ_XP_ERROR && !view.deck[0].loaded &&
        view.deck[0].known == (XZ_EXTRA_KNOWN(XZ_EXTRA_F_VINYL) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_MASTER_TEMPO) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_QUANTIZE) |
                               XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIME_MODE)));
 assert(!input(event(0, XZ_EXTRA_IN_PLAY, 1)));
 load(0, 1);
 assert(debug(0).state == XZ_XP_CUED);

 /* route down: input refused, a playing deck pauses; a new route restarts the generations */
 press(0, XZ_EXTRA_IN_PLAY);
 advance(50);
 /* Fresh 500 ms memory cue plus 50 ms consumed wire time. */
 heard = ms_frames(0,550);
 fake_route(0);
 assert(!input(event(0, XZ_EXTRA_IN_PLAY, 1)) && !input(event(1, XZ_EXTRA_IN_CUE, 1)));
 step();
 assert(debug(0).state == XZ_XP_CUED && debug(0).position == heard && debug(1).state == XZ_XP_CUED);
 fake_route(2); step();
 assert(debug(0).generation == XZ_USB_INITIAL_GENERATION);
 press(0, XZ_EXTRA_IN_PLAY);
 advance(30);
 assert(debug(0).state == XZ_XP_PLAYING && completed_tag(0) > heard);

 /* a full queue refuses instead of blocking */
 int refused = 0;
 for (int i = 0; i < XZ_XP_QUEUE + 4; ++i) refused |= !input(event(0, XZ_EXTRA_IN_SYNC, 0));
 assert(refused);
 step();
 assert(f.stale == 0);
 xz_xp_destroy(p); p = NULL;
}

static void test_loop_and_range(void) {
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, NULL,0,0};
 p = xz_xp_create(&env); assert(p);
 fake_route(7); step(); load(0, 1); load(1, 2);
 seek(0, 500); hold(0, XZ_EXTRA_IN_LOOP_IN, 1); hold(0, XZ_EXTRA_IN_LOOP_IN, 0);
 seek(0, 1000); hold(0, XZ_EXTRA_IN_LOOP_OUT, 1);
 assert(debug(0).loop_active && debug(0).loop_in == ms_frames(0, 500) && debug(0).loop_out == ms_frames(0, 1000));
 hold(1, XZ_EXTRA_IN_PLAY, 1);
 unsigned generation = debug(0).generation;
 for (int i = 0; i < 50; ++i) {
  advance(100);
  assert(debug(0).state == XZ_XP_PLAYING && debug(0).generation == generation);
  assert(debug(0).position >= debug(0).loop_in && debug(0).position < debug(0).loop_out);
  assert(view.deck[0].loop.active && view.deck[0].loop.in_ms == 500 && view.deck[0].loop.out_ms == 1000);
 }
 assert(debug(1).state == XZ_XP_ENDED);
 hold(0, XZ_EXTRA_IN_LOOP_HALF, 1);
 assert(debug(0).loop_out - debug(0).loop_in == ms_frames(0, 250));
 hold(0, XZ_EXTRA_IN_LOOP_DOUBLE, 1);
 assert(debug(0).loop_out - debug(0).loop_in == ms_frames(0, 500));
 hold(0, XZ_EXTRA_IN_LOOP_IN, 1);
 assert(debug(0).loop_edit == 1);
 hold(0, XZ_EXTRA_IN_LOOP_IN, 0);
 jog(0, -100000); step();
 assert(debug(0).loop_in == ms_frames(0, 100)); /* IN adjustment is bounded to 30 CD frames. */
 advance(10001);
 assert(!debug(0).loop_edit);
 hold(0, XZ_EXTRA_IN_RELOOP, 1); assert(!debug(0).loop_active);
 advance(2200); assert(debug(0).state == XZ_XP_ENDED);
 hold(0, XZ_EXTRA_IN_RELOOP, 1); assert(debug(0).loop_active && debug(0).state == XZ_XP_PLAYING);
 hold(0, XZ_EXTRA_IN_CUE, 1); assert(!debug(0).loop_active && debug(0).state == XZ_XP_CUED);
 seek(0, 0); hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_LOOP_IN, 1);
 struct xz_extra_deck_event held = event(0, XZ_EXTRA_IN_LOOP_IN, 1); held.held = 1;
 assert(input(held)); step(); assert(!debug(0).loop_active);
 advance(990); assert(!debug(0).loop_active);
 advance(10);
 assert(debug(0).loop_active && debug(0).loop_in == 0 && debug(0).loop_out == ms_frames(0, 2000));
 generation = debug(0).generation;
 assert(input(held)); step(); assert(debug(0).generation == generation);
 hold(0, XZ_EXTRA_IN_LOOP_IN, 0);
 advance(4100); assert(debug(0).loop_active && debug(0).state == XZ_XP_PLAYING);
 hold(0, XZ_EXTRA_IN_MASTER_TEMPO, 1); tempo(0, XZ_EXTRA_TEMPO_SPAN);
 advance(3100); assert(debug(0).loop_active && debug(0).state == XZ_XP_PLAYING && view.deck[0].master_tempo);
 hold(0, XZ_EXTRA_IN_MASTER_TEMPO, 1);
 load(0, 1); assert(!debug(0).loop_active);
 hold(0, XZ_EXTRA_IN_RELOOP, 1); assert(!debug(0).loop_active);
 tempo(0, XZ_EXTRA_TEMPO_SPAN);
 const int ranges[] = {16, 100, 6, 10};
 for (unsigned i = 0; i < sizeof ranges / sizeof *ranges; ++i) {
  hold(0, XZ_EXTRA_IN_TEMPO_RANGE, 1);
  assert(view.deck[0].tempo_range == ranges[i] && view.deck[0].tempo_x100 == ranges[i] * 100);
  hold(0, XZ_EXTRA_IN_TEMPO_RANGE, 0);
 }
 hold(0, XZ_EXTRA_IN_TEMPO_RESET, 1); tempo(0, -XZ_EXTRA_TEMPO_SPAN / 2);
 assert(view.deck[0].tempo_x100 == 0 && debug(0).tempo_reset);
 hold(0, XZ_EXTRA_IN_TEMPO_RESET, 1);
 assert(view.deck[0].tempo_x100 == -500 && !debug(0).tempo_reset);
 hold(0, XZ_EXTRA_IN_TEMPO_RANGE, 1); hold(0, XZ_EXTRA_IN_TEMPO_RANGE, 1);
 tempo(0, -XZ_EXTRA_TEMPO_SPAN);
 assert(debug(0).tempo_range == 100 && debug(0).speed == 0.0);
 unsigned submits = f.submits[0];
 hold(0, XZ_EXTRA_IN_PLAY, 1); advance(200);
 assert(f.submits[0] == submits && debug(0).state == XZ_XP_PLAYING);
 tempo(0, XZ_EXTRA_TEMPO_SPAN); advance(1000);
 assert(debug(0).state == XZ_XP_ENDED);
 xz_xp_destroy(p); p = NULL;
 puts("PASS loop IN/OUT, bounded adjust, hold auto-loop, reloop, half/double, continuous wraps, per-deck isolation, tempo ranges/reset/WIDE zero");
}

/* Pad modes, DIRECTION REV, SLIP and VINYL SPEED ADJUST (manual pp.42-62). Track 1 has a 120 BPM grid
   (beats at 100, 600, 1100, 1600 ms) and hot cues A = 300 ms, H = 1500 ms. */
static void mode(int d, int m, int shift) {
 /* Select a mode. A second HOT CUE press is the separate CALL gesture. */
 if(!shift&&m==XZ_EXTRA_PAD_HOT_CUE&&view.deck[d].pad_mode==XZ_EXTRA_PAD_HOT_CUE)return;
 struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_PAD_MODE, 1); e.hot_cue = m; e.shift = shift;
 assert(input(e)); e.pressed = 0; assert(input(e)); step();
}
static void pad_key(int d, int index, int down) {
 struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_HOT_CUE, down); e.hot_cue = index;
 assert(input(e)); step();
}
static int near_frames(uint64_t a, uint64_t b, uint64_t slack) { return a > b ? a - b <= slack : b - a <= slack; }
static void test_controls(void) {
 wire_horizon = 0; position_interval = position_noise = position_blocked = 0; threaded_clock = 0;
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, NULL,0,0};
 p = xz_xp_create(&env); assert(p);
 fake_route(9); step();
 /* Settings work before a track is loaded. */
 assert(view.deck[0].pad_mode == XZ_EXTRA_PAD_HOT_CUE && view.deck[0].active_pad == -1);
 mode(0, XZ_EXTRA_PAD_BEAT_LOOP, 0); assert(view.deck[0].pad_mode == XZ_EXTRA_PAD_BEAT_LOOP);
 mode(0, XZ_EXTRA_PAD_BEAT_JUMP, 1); assert(view.deck[0].pad_mode == XZ_EXTRA_PAD_BEAT_JUMP);
 mode(0, XZ_EXTRA_PAD_HOT_CUE, 1); assert(view.deck[0].pad_mode == XZ_EXTRA_PAD_NONE);
 load(0, 1); load(1, 2);
 assert(view.deck[0].pad_mode == XZ_EXTRA_PAD_NONE && view.deck[0].active_pad == -1);
 seek(0, 1000); pad_key(0, 0, 1); pad_key(0, 0, 0);
 assert(debug(0).position == ms_frames(0, 1000) && !debug(0).loop_active); /* CALL: pads inert */

 /* BEAT LOOP: 1 beat from the press, its pad exits, another pad resizes from the same IN. */
 mode(0, XZ_EXTRA_PAD_BEAT_LOOP, 0);
 seek(0, 700); hold(0, XZ_EXTRA_IN_PLAY, 1); advance(100);
 pad_key(0, 2, 1); pad_key(0, 2, 0);
 uint64_t in = debug(0).loop_in;
 assert(debug(0).loop_active && view.deck[0].active_pad == 2 && near_frames(in, ms_frames(0, 800), ms_frames(0, 60)));
 assert(debug(0).loop_out - in == ms_frames(0, 500));
 for (int i = 0; i < 15; ++i) {
  advance(100);
  assert(debug(0).state == XZ_XP_PLAYING && debug(0).position >= in && debug(0).position < debug(0).loop_out);
 }
 assert(view.deck[0].loop.active && view.deck[0].loop.stored);
 pad_key(0, 0, 1); pad_key(0, 0, 0);
 assert(debug(0).loop_in == in && near_frames(debug(0).loop_out - in, ms_frames(0, 125), 1) && view.deck[0].active_pad == 0);
 pad_key(0, 0, 1); pad_key(0, 0, 0);
 assert(!debug(0).loop_active && view.deck[0].active_pad == -1 && debug(0).state == XZ_XP_PLAYING);
 hold(0, XZ_EXTRA_IN_PLAY, 1);

 /* SHIFT+BEAT JUMP selects the second page on software decks too. */
 mode(0, XZ_EXTRA_PAD_BEAT_LOOP, 0);
 mode(0, XZ_EXTRA_PAD_BEAT_JUMP, 1);
 assert(view.deck[0].pad_mode==XZ_EXTRA_PAD_BEAT_JUMP);
 mode(0, XZ_EXTRA_PAD_BEAT_JUMP, 0);
 /* BEAT JUMP: A/B are -/+1 beat, C/D 2, E/F 4, G/H 8; a set loop moves with the jump. */
 mode(0, XZ_EXTRA_PAD_BEAT_JUMP, 0); seek(0, 1000);
 pad_key(0, 1, 1); pad_key(0, 1, 0); assert(debug(0).position == ms_frames(0, 1500));
 pad_key(0, 0, 1); pad_key(0, 0, 0); assert(debug(0).position == ms_frames(0, 1000));
 pad_key(0, 2, 1); pad_key(0, 2, 0); assert(debug(0).position == 0);
 pad_key(0, 7, 1); pad_key(0, 7, 0); assert(debug(0).position == 0); /* refuse, never shorten */
 mode(0, XZ_EXTRA_PAD_BEAT_LOOP, 0); seek(0, 600); pad_key(0, 2, 1); pad_key(0, 2, 0);
 in = debug(0).loop_in;
 mode(0, XZ_EXTRA_PAD_BEAT_JUMP, 0); pad_key(0, 1, 1); pad_key(0, 1, 0);
 assert(debug(0).loop_active && debug(0).loop_in == in + ms_frames(0, 500) && debug(0).loop_out == in + ms_frames(0, 1000));
 assert(debug(0).position >= debug(0).loop_in && debug(0).position < debug(0).loop_out);
 pad_key(0, 7, 1); pad_key(0, 7, 0); assert(debug(0).loop_in == in + ms_frames(0, 500)); /* past the end: refused */
 hold(0, XZ_EXTRA_IN_RELOOP, 1); assert(!debug(0).loop_active);
 /* Private bench events (bench_keys.h): the BEAT JUMP / BEAT LOOP pad actions without the pad mode, which stays. */
 mode(0, XZ_EXTRA_PAD_HOT_CUE, 0); seek(0, 1000);
 { struct xz_extra_deck_event b = event(0, XZ_EXTRA_IN_BEAT_JUMP, 1); b.beats = 1; assert(input(b)); step(); }
 assert(debug(0).position == ms_frames(0, 1500) && view.deck[0].pad_mode == XZ_EXTRA_PAD_HOT_CUE);
 { struct xz_extra_deck_event b = event(0, XZ_EXTRA_IN_BEAT_JUMP, 1); b.beats = -2; assert(input(b)); step(); }
 assert(debug(0).position == ms_frames(0, 500));
 { struct xz_extra_deck_event b = event(0, XZ_EXTRA_IN_BEAT_JUMP, 1); b.beats = -4; assert(input(b)); step(); }
 assert(debug(0).position == ms_frames(0, 500)); /* before the start: refused */
 { struct xz_extra_deck_event b = event(0, XZ_EXTRA_IN_BEAT_JUMP, 0); b.beats = 4; assert(input(b)); step(); }
 assert(debug(0).position == ms_frames(0, 500)); /* an up does nothing and is owed nothing */
 seek(0, 600);
 { struct xz_extra_deck_event b = event(0, XZ_EXTRA_IN_BEAT_LOOP, 1); b.hot_cue = 1; assert(input(b)); step(); }
 assert(debug(0).loop_active && debug(0).loop_out - debug(0).loop_in == ms_frames(0, 250));
 assert(view.deck[0].active_pad == 1 && view.deck[0].pad_mode == XZ_EXTRA_PAD_HOT_CUE);
 hold(0, XZ_EXTRA_IN_RELOOP, 1); assert(!debug(0).loop_active);

 /* SLIP LOOP: held pad loops, its release continues from the background position. */
 mode(0, XZ_EXTRA_PAD_SLIP_LOOP, 0); seek(0, 300); hold(0, XZ_EXTRA_IN_PLAY, 1); advance(100);
 pad_key(0, 4, 1);
 in = debug(0).loop_in;
 assert(debug(0).loop_active && debug(0).loop_out - in == ms_frames(0, 500) && view.deck[0].slip_active);
 advance(800);
 assert(debug(0).position >= in && debug(0).position < debug(0).loop_out);
 {/* the background, for the jog display: 800 ms on, past the loop's end */
  int32_t from=(int32_t)(in*1000/ms_frames(0,1000));
  assert(view.deck[0].slip_ms > from + 700 && view.deck[0].slip_ms < from + 1000 && view.deck[0].slip_ms > view.deck[0].loop.out_ms);
  /* Stamped when it was true, so a frame drawn later moves the ghost on by the time between. */
  assert(view.deck[0].slip_at_ms && clock_ms - view.deck[0].slip_at_ms <= 50u);}
 pad_key(0, 4, 0);
 assert(!debug(0).loop_active && !view.deck[0].slip_active && view.deck[0].active_pad == -1);
 assert(debug(0).position > in + ms_frames(0, 700) && debug(0).position < in + ms_frames(0, 1000));
 hold(0, XZ_EXTRA_IN_PLAY, 1);

 /* SLIP + hot cue: plays from the cue while held, then returns to the background position. */
 mode(0, XZ_EXTRA_PAD_HOT_CUE, 0); hold(0, XZ_EXTRA_IN_SLIP, 1); hold(0, XZ_EXTRA_IN_SLIP, 0);
 assert(view.deck[0].slip && !view.deck[0].slip_active);
 seek(0, 800); hold(0, XZ_EXTRA_IN_PLAY, 1); advance(50);
 pad_key(0, 0, 1);
 assert(debug(0).position >= ms_frames(0, 300) && debug(0).position < ms_frames(0, 400) && view.deck[0].slip_active);
 advance(200); pad_key(0, 0, 0);
 assert(!view.deck[0].slip_active && debug(0).position > ms_frames(0, 1000) && debug(0).position < ms_frames(0, 1200));

 /* SLIP + REV: reverse while held, then the background position. */
 seek(0, 500); advance(50);
 uint64_t before = debug(0).position;
 hold(0, XZ_EXTRA_IN_REVERSE, 1);
 assert(view.deck[0].reverse && view.deck[0].slip_active);
 advance(300);
 assert(completed_tag(0) < before + ms_frames(0, 100));
 hold(0, XZ_EXTRA_IN_REVERSE, 0);
 assert(!view.deck[0].reverse && !view.deck[0].slip_active && debug(0).position > ms_frames(0, 750));
 hold(0, XZ_EXTRA_IN_SLIP, 1); hold(0, XZ_EXTRA_IN_SLIP, 0); assert(!view.deck[0].slip);

 /* DIRECTION REV: plays toward the start at the same rate, stops there, toggles off. */
 seek(0, 1500); advance(20);
 hold(0, XZ_EXTRA_IN_REVERSE, 1); hold(0, XZ_EXTRA_IN_REVERSE, 0);
 assert(view.deck[0].reverse && debug(0).state == XZ_XP_PLAYING);
 f.capture[0] = 1; advance(300);
 uint64_t heard = completed_tag(0);
 assert(heard < ms_frames(0, 1500) && heard > ms_frames(0, 1100));
 assert(f.captured_frames[0] >= 32);
 /* A reversed sine is again a sine, so the heard tags above prove direction; the block itself must be
    one clean backward read with no seam. */
 double best_back = 1e9;
 for (uint64_t start = ms_frames(0, 1000); start <= ms_frames(0, 1600); ++start) {
  double back = 0;
  for (unsigned n = 0; n < f.captured_frames[0]; ++n)
   back = fmax(back, fabs(f.captured[0][n * 2] - .5 * sin(6.283185307179586 * 440 * (double)(start - n) / 44100.0)));
  best_back = fmin(best_back, back);
 }
 assert(best_back < .001);
 advance(1800);
 assert(debug(0).state == XZ_XP_CUED && debug(0).position == 0 && view.deck[0].reverse);
 hold(0, XZ_EXTRA_IN_REVERSE, 1); hold(0, XZ_EXTRA_IN_REVERSE, 0); assert(!view.deck[0].reverse);

 /* VINYL: PLAY/PAUSE brakes and starts at the VINYL SPEED ADJUST rate (p.45). */
 hold(0, XZ_EXTRA_IN_VINYL, 1); hold(0, XZ_EXTRA_IN_VINYL, 0); assert(view.deck[0].vinyl);
 seek(0, 200); hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0); advance(400);
 hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0);
 assert(debug(0).state == XZ_XP_PLAYING && view.deck[0].playing);
 advance(200); assert(debug(0).state == XZ_XP_PLAYING);
 advance(200); assert(debug(0).state == XZ_XP_CUED);
 /* Pressed again mid-brake, playback speeds back up instead of stopping. */
 hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0); advance(400);
 hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0); advance(100);
 hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0); advance(600);
 assert(debug(0).state == XZ_XP_PLAYING);
 /* Knob: fully clockwise is slow, fully counterclockwise fast. */
 struct xz_extra_deck_event knob = event(0, XZ_EXTRA_IN_VINYL_SPEED, 0);
 knob.tempo_position = XZ_EXTRA_TEMPO_SPAN; assert(input(knob)); step();
 seek(0, 200); assert(debug(0).state == XZ_XP_PLAYING);
 hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0); advance(1000);
 assert(debug(0).state == XZ_XP_PLAYING);
 hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0); advance(100); /* speed back up */
 knob.tempo_position = -XZ_EXTRA_TEMPO_SPAN; assert(input(knob)); step();
 seek(0, 200); assert(debug(0).state == XZ_XP_PLAYING);
 hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0);
 assert(debug(0).state == XZ_XP_CUED);
 /* Normal (CDJ) mode pauses at once. */
 hold(0, XZ_EXTRA_IN_VINYL, 1); hold(0, XZ_EXTRA_IN_VINYL, 0);
 hold(0, XZ_EXTRA_IN_PLAY, 1); hold(0, XZ_EXTRA_IN_PLAY, 0); advance(100);
 hold(0, XZ_EXTRA_IN_PLAY, 1); assert(debug(0).state == XZ_XP_CUED);

 /* Published lamp inputs. */
 hold(0, XZ_EXTRA_IN_TEMPO_RESET, 1); assert(view.deck[0].tempo_reset);
 hold(0, XZ_EXTRA_IN_TEMPO_RESET, 1); assert(!view.deck[0].tempo_reset);
 seek(0, 500); hold(0, XZ_EXTRA_IN_PLAY, 1); advance(50);
 hold(0, XZ_EXTRA_IN_LOOP_IN, 1); hold(0, XZ_EXTRA_IN_LOOP_IN, 0); advance(300);
 hold(0, XZ_EXTRA_IN_LOOP_OUT, 1); hold(0, XZ_EXTRA_IN_LOOP_OUT, 0);
 hold(0, XZ_EXTRA_IN_LOOP_OUT, 1); hold(0, XZ_EXTRA_IN_LOOP_OUT, 0);
 assert(view.deck[0].loop.active && view.deck[0].loop.edit == 2);
 assert(view.deck[1].pad_mode == XZ_EXTRA_PAD_HOT_CUE && !view.deck[1].reverse && !view.deck[1].slip);
 assert(f.stale == 0);
 xz_xp_destroy(p); p = NULL;
 puts("PASS pad modes (CALL, BEAT LOOP exit/resize, BEAT JUMP and loop move, SLIP LOOP), SLIP hot cue and reverse, "
      "DIRECTION REV to the start, VINYL brake/start ramps and knob range, lamp inputs");
}


static void test_coast_control_interactions(void) {
 wire_horizon=0;position_interval=position_noise=position_blocked=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 for(int d=0;d<2;d++)for(int playing=0;playing<2;playing++){
  p=xz_xp_create(&env);assert(p);fake_route(17);step();load(d,d?2:1);seek(d,500);
  if(playing)press(d,XZ_EXTRA_IN_PLAY);
  press(d,XZ_EXTRA_IN_VINYL);hold(d,XZ_EXTRA_IN_JOG_TOUCH,1);
  struct xz_extra_deck_event e=event(d,XZ_EXTRA_IN_JOG_TURN,1);
  e.jog.speed_known=1;assert(input(e));step();
  e.jog.delta=1;e.jog.speed_known=0;assert(input(e));step();
  hold(d,XZ_EXTRA_IN_JOG_TOUCH,0);
  assert(debug(d).state==XZ_XP_SCRATCHING); /* newer motion supersedes the old stop */
  press(d,XZ_EXTRA_IN_PLAY);
  assert(debug(d).state==(playing?XZ_XP_CUED:XZ_XP_PLAYING)); /* coast cancel has priority over braking */
  xz_xp_destroy(p);p=NULL;
 }
 for(int d=0;d<2;d++)for(int playing=0;playing<2;playing++)for(int end=1;end<=2;end++){
  p=xz_xp_create(&env);assert(p);fake_route(19);step();load(d,d?2:1);seek(d,500);
  if(playing)press(d,XZ_EXTRA_IN_PLAY);
  press(d,XZ_EXTRA_IN_LOOP_IN);seek(d,800);press(d,XZ_EXTRA_IN_LOOP_OUT);
  press(d,end==1?XZ_EXTRA_IN_LOOP_IN:XZ_EXTRA_IN_LOOP_OUT);
  struct xz_xp_debug prior=debug(d);assert(prior.loop_active&&prior.loop_edit==end);
  struct xz_extra_deck_event e=event(d,XZ_EXTRA_IN_JOG_TURN,1);e.jog.speed_known=1;
  for(int i=0;i<11;i++){
   assert(input(e));step();
   assert(debug(d).generation==prior.generation);
   assert(debug(d).loop_in==prior.loop_in&&debug(d).loop_out==prior.loop_out);
   advance(1000);
  }
  assert(!debug(d).loop_edit); /* idle packets cannot renew the ten-second adjustment deadline */
  xz_xp_destroy(p);p=NULL;
 }
 puts("PASS coast/control interactions: stale stop then unknown-speed motion, PLAY cancellation, idle loop audio and timeout");
}

static void test_vinyl(void) {
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, NULL,0,0};
 p=xz_xp_create(&env);assert(p);
 fake_route(8);step();load(0,4);load(1,2);
 assert(debug(0).source_rate==44100&&view.deck[0].total_ms==2000);
 seek(0,500);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,1);assert(debug(0).state==XZ_XP_CUED); /* CDJ mode ignores touch. */
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,0);
 tempo(0,XZ_EXTRA_TEMPO_SPAN);hold(0,XZ_EXTRA_IN_MASTER_TEMPO,1);
 f.capture[0]=1;hold(0,XZ_EXTRA_IN_PLAY,1);
 assert(f.captured_frames[0]>=32);
 for(unsigned n=0;n<32;n++)for(unsigned ch=0;ch<2;ch++)
  assert(fabs(f.captured[0][n*2+ch]-.5*sin(6.283185307179586*440*(ms_frames(0,500)+n)/44100.0))<.001);
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_MASTER_TEMPO,1);tempo(0,0);seek(0,500);
 hold(0,XZ_EXTRA_IN_VINYL,1);assert(view.deck[0].vinyl);
 /* Measure raw instant platter hold/scratch PCM exactness with knob at 0 ms first, then restore center for brake check. */
 {struct xz_extra_deck_event k=event(0,XZ_EXTRA_IN_VINYL_SPEED,0);k.tempo_position=-XZ_EXTRA_TEMPO_SPAN;assert(input(k));step();}
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(1,XZ_EXTRA_IN_PLAY,1);advance(200);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,1);
 assert(debug(0).state==XZ_XP_SCRATCHING&&!view.deck[0].playing);
 uint64_t at=debug(0).position;
 unsigned submits=f.submits[0],generation=debug(0).generation;
 advance(500);
 assert(f.submits[0]==submits&&debug(0).position==at&&view.deck[1].playing);
 f.capture[0]=1;jog(0,8);step();advance(80);
 assert(f.captured_frames[0]>=32);
 for(unsigned n=0;n<32;n++)
  assert(fabs(f.captured[0][n*2]-.5*sin(6.283185307179586*440*(at+2.5*n)/44100.0))<.001);
 assert(debug(0).position>at&&debug(0).position==debug(0).scratch_target);
 assert(debug(0).generation==generation);
 at=debug(0).position;
 jog(0,8);step();advance(100);assert(debug(0).position>at&&debug(0).generation==generation);
 at=debug(0).position;
 f.capture[0]=1;jog(0,-4);step();advance(100);
 assert(f.captured_frames[0]>=32);
 /* Two completed 16 ms strokes leave 0.8 output-sample time before reversal.
    Four counts move 20 ms of source over the new 16 ms audible onset. */
 const double reverse_step=20./16.;
 const double previous_output=2.*16.*44100./1000.;
 const double carry=ceil(previous_output)-previous_output;
 for(unsigned n=0;n<32;n++)
  assert(fabs(f.captured[0][n*2]-.5*sin(6.283185307179586*440*(at-reverse_step*(n+carry))/44100.0))<.001);
 assert(debug(0).position<at&&debug(0).generation==generation); /* Continuous turn, no dropped generation. */
 at=debug(0).position;submits=f.submits[0];advance(100);
 assert(debug(0).position==at&&f.submits[0]==submits);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,0);advance(100);
 assert(debug(0).state==XZ_XP_PLAYING&&debug(0).position>at&&view.deck[0].playing);
 {struct xz_extra_deck_event k=event(0,XZ_EXTRA_IN_VINYL_SPEED,0);k.tempo_position=0;assert(input(k));step();}
 hold(0,XZ_EXTRA_IN_PLAY,1);
 assert(debug(0).state==XZ_XP_PLAYING);advance(400);assert(debug(0).state==XZ_XP_CUED);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,1);at=debug(0).position;
 jog(0,6);step();advance(100);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,0);
 assert(debug(0).state==XZ_XP_CUED&&debug(0).position>at);
 seek(0,2000);assert(debug(0).state==XZ_XP_ENDED);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,1);jog(0,-20);step();advance(200);
 assert(debug(0).position<ms_frames(0,2000));
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,0);assert(debug(0).state==XZ_XP_CUED);
 hold(0,XZ_EXTRA_IN_PLAY,1);advance(20);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,1);hold(0,XZ_EXTRA_IN_VINYL,1);
 assert(debug(0).state==XZ_XP_PLAYING&&!view.deck[0].vinyl);
 assert(f.stale==0);
 xz_xp_destroy(p);p=NULL;
 puts("PASS AIFF through player, vinyl hold/silence, forward/reverse scratch, reversal flush, paused/play resume, end clamp and native-side independence");
}

/* Two consumers snapshot while loads alternate: every snapshot is one load's data, never torn, and
   arrays stay readable for the frame that holds them. */
static int stop_readers;
static unsigned long snapshots, with_wave, with_b;
static void *reader(void *arg) {
 (void)arg;
 struct xz_extra_decks s;
 unsigned long n = 0, wave = 0, b = 0;
 while (!__atomic_load_n(&stop_readers, __ATOMIC_ACQUIRE)) {
  struct xz_extra_analysis_hold hold={0};assert(xz_xp_read_held(p,&s,&hold));
  for (int d = 0; d < 2; ++d) {
   const struct xz_extra_deck *k = &s.deck[d];
   if (k->wave.count) {
    assert(!strcmp(k->title, "Track A") && k->wave.count == 300 && k->grid_count == 4);
    assert(!memcmp(k->wave.columns, columns, sizeof columns) && k->grid[3].ms == 1600);
    wave++;
   } else if (k->loaded && k->total_ms) { assert(!strcmp(k->title, "Track B") && !k->grid); b++; }
   if (k->known & XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL)) assert(k->elapsed_ms >= 0 && k->elapsed_ms <= k->total_ms);
  }
  xz_xp_release_analysis(&s,&hold);n++;
 }
 __atomic_add_fetch(&snapshots, n, __ATOMIC_RELAXED);
 __atomic_add_fetch(&with_wave, wave, __ATOMIC_RELAXED);
 __atomic_add_fetch(&with_b, b, __ATOMIC_RELAXED);
 return NULL;
}
static int stop_usb;
static void *usb(void *arg) {
 (void)arg;
 while (!__atomic_load_n(&stop_usb, __ATOMIC_ACQUIRE)) {
  consume(0, 88.2); consume(1, 88.2);
  struct timespec t = {0, 2000000}; nanosleep(&t, NULL);
 }
 return NULL;
}
static unsigned ordinary_resolves, checked_resolves;
static uint32_t reconnect_in_resolver;
static int ordinary_counted(int source,uint32_t id,struct xz_extra_track *out) {
 ordinary_resolves++;return resolve(source,id,out);
}
static int checked_counted(int source,uint32_t id,uint64_t generation,struct xz_extra_track *out) {
 checked_resolves++;
 if(reconnect_in_resolver){uint32_t epoch=reconnect_in_resolver;reconnect_in_resolver=0;fake_route(epoch);}
 return generation==42?resolve(source,id,out):-1;
}
static void test_checked_resolver(void) {
 for(int missing=0;missing<2;missing++) {
  ordinary_resolves=checked_resolves=0;fake_route(300+missing);
  struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,ordinary_counted,master_bpm,NULL,missing?NULL:checked_counted,0,0};
  p=xz_xp_create(&env);assert(p);step();load(0,1);press(0,XZ_EXTRA_IN_PLAY);
  assert(ordinary_resolves==1&&debug(0).source_rate==44100&&debug(0).state==XZ_XP_PLAYING);
  struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_LOAD,1);e.load.source=1;e.load.track_id=2;e.load.media_generation=41;
  e.load.route_epoch=999;assert(input(e));step();
  assert(ordinary_resolves==1&&!checked_resolves&&debug(0).source_rate==44100&&debug(0).state==XZ_XP_PLAYING);
  e.load.route_epoch=0;assert(input(e));step();
  assert(ordinary_resolves==1&&checked_resolves==(unsigned)!missing);
  assert(debug(0).source_rate==44100&&debug(0).state==XZ_XP_PLAYING);
  if(!missing) {
   e.load.media_generation=42;assert(input(e));step();
   assert(checked_resolves==2&&ordinary_resolves==1&&debug(0).source_rate==48000);
  }
  e.load.media_generation=0;e.load.track_id=1;assert(input(e));step();
  assert(ordinary_resolves==2&&checked_resolves==(missing?0u:2u)&&debug(0).source_rate==44100);
  xz_xp_destroy(p);p=NULL;
 }
 /* A valid resolution from a replaced route cannot retire the current track. */
 ordinary_resolves=checked_resolves=0;fake_route(400);
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,ordinary_counted,master_bpm,NULL,checked_counted,0,0};
 p=xz_xp_create(&env);assert(p);step();load(0,1);press(0,XZ_EXTRA_IN_PLAY);
 unsigned flushes=f.flushes[0];
 struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_LOAD,1);e.load.source=1;e.load.track_id=2;e.load.media_generation=42;e.load.route_epoch=400;
 reconnect_in_resolver=401;assert(input(e));step();
 assert(!reconnect_in_resolver&&checked_resolves==1&&ordinary_resolves==1);
 assert(debug(0).state==XZ_XP_PLAYING&&debug(0).source_rate==44100&&f.flushes[0]==flushes);
 xz_xp_destroy(p);p=NULL;
 puts("PASS checked resolver exact dispatch, no unchecked fallback, missing callback refusal, playing track preserved, legacy zero-token path");
}

static int sync_resolve(int source,uint32_t id,struct xz_extra_track *out){
 int rc=resolve(source,id,out);if(!rc&&id==2){snprintf(out->anlz_dir,sizeof out->anlz_dir,"%s",anlz_dir);out->track_bpm_x100=12000;}return rc;
}
static int wide_sync_resolve(int source,uint32_t id,struct xz_extra_track *out){
 int rc=resolve(source,id,out);if(!rc)out->track_bpm_x100=25000;return rc;
}
static void sync_loop_track(int deck,uint32_t id,int32_t at){
 load(deck,id);seek(deck,0);press(deck,XZ_EXTRA_IN_LOOP_IN);seek(deck,2000);press(deck,XZ_EXTRA_IN_LOOP_OUT);seek(deck,at);
}
/* Independent fixture oracle: each WAV grid has beats at 100+500*n milliseconds. */
static double actual_sync_error(int master_deck,int slave_deck){
 const xz_usb_deck_position *m=&f.position.deck[master_deck],*s=&f.position.deck[slave_deck];
 double phase_m=((double)m->source_after_completed/debug(master_deck).source_rate-.1)*2;
 double phase_s=((double)s->source_after_completed/debug(slave_deck).source_rate-.1)*2;
 double rate=1.+view.deck[master_deck].tempo_x100/10000.;
 phase_m+=((double)s->source_completed_wire_frame-(double)m->source_completed_wire_frame)/XZ_USB_RATE*rate*2;
 double error=fmod(phase_s-phase_m+.5,1.);if(error<0)error+=1.;error-=.5;
 return error/(2*rate);
}
static FILE *sync_trace_file;
static void sync_trace(const char *stage,int master_deck,int slave){
 if(!sync_trace_file)return;
 const xz_usb_deck_position *m=&f.position.deck[master_deck],*s=&f.position.deck[slave];
 fprintf(sync_trace_file,"{\"stage\":\"%s\",\"clock_ms\":%u,\"master\":%d,\"master_source\":%llu,\"slave_source\":%llu,\"master_wire\":%llu,\"slave_wire\":%llu,\"error_us\":%.3f,\"locked\":%d,\"reason\":%d,\"trim_ppm\":%d,\"committed_horizon_frames\":%u}\n",
  stage,clock_ms,master_deck,(unsigned long long)m->source_after_completed,(unsigned long long)s->source_after_completed,
  (unsigned long long)m->source_completed_wire_frame,(unsigned long long)s->source_completed_wire_frame,
  actual_sync_error(master_deck,slave)*1000000,view.deck[slave].sync.locked,view.deck[slave].sync.reason,view.deck[slave].sync.correction_ppm,wire_horizon);
}
static struct xz_sync_native_snapshot cached_native;
static unsigned native_cache_copies;
static int copy_native(struct xz_sync_native_snapshot *out){__atomic_fetch_add(&native_cache_copies,1,__ATOMIC_RELAXED);*out=cached_native;return out->available;}
static void test_native_sync_cache(void){
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,sync_resolve,master_bpm,NULL,NULL,0,1};
 p=xz_xp_create(&env);assert(p);xz_xp_set_native_sync_clock(p,copy_native);fake_route(990);step();load(0,1);press(0,XZ_EXTRA_IN_PLAY);
 memset(&cached_native,0,sizeof cached_native);native_cache_copies=0;advance(20);assert(!xz_xp_needs_native_sync(p)&&!native_cache_copies);
 press(0,XZ_EXTRA_IN_SYNC);assert(xz_xp_needs_native_sync(p)&&view.deck[0].sync.reason==XZ_EXTRA_SYNC_WAIT_MASTER);
 clock_ms++; /* the publisher observes a fresh sample after demand starts */
 cached_native=(struct xz_sync_native_snapshot){.available=1,.native_deck=0,.source_revision=10,.track_identity=0x1234,
  .bpm=126,.speed=1.05f,.playing=1,.captured_ms=clock_ms};
 advance(60);assert(view.deck[0].tempo_x100==500&&view.deck[0].sync.requested&&!view.deck[0].sync.locked);
 assert(view.deck[0].sync.master_deck==0&&view.deck[0].sync.reason==XZ_EXTRA_SYNC_NATIVE_PHASE_UNAVAILABLE);
 assert(view.deck[0].sync.master_scope==XZ_EXTRA_MASTER_SCOPE_NATIVE);
 assert(abs(view.deck[0].timeline.rate_ppm-1050000)<5000);
 cached_native.bpm=132;cached_native.captured_ms=clock_ms;cached_native.source_revision=11;cached_native.track_identity=0x5678;cached_native.native_deck=1;
 advance(60);assert(view.deck[0].tempo_x100==1000&&view.deck[0].sync.master_deck==1&&!view.deck[0].sync.locked);
 advance(200);assert(view.deck[0].sync.reason==XZ_EXTRA_SYNC_NATIVE_PHASE_UNAVAILABLE&&view.deck[0].sync.requested);
 assert(view.deck[0].sync.tempo_matched&&view.deck[0].tempo_x100==1000);
 cached_native.captured_ms=clock_ms+1;step();assert(view.deck[0].sync.reason==XZ_EXTRA_SYNC_WAIT_MASTER);
 press(0,XZ_EXTRA_IN_SYNC);unsigned before=native_cache_copies;advance(50);assert(!xz_xp_needs_native_sync(p)&&native_cache_copies==before);
 press(0,XZ_EXTRA_IN_MASTER);press(0,XZ_EXTRA_IN_SYNC);assert(view.deck[0].master&&view.deck[0].sync.requested);
 uint32_t flush_before=f.flushes[0];clock_ms++;cached_native.captured_ms=clock_ms;
 assert(xz_xp_use_native_master(p));xz_xp_read(p,&view);
 assert(!view.deck[0].master&&!view.deck[1].master&&!view.deck[0].sync.locked&&view.deck[0].sync.master_deck==-1);
 assert(!view.deck[0].sync.tempo_matched&&view.deck[0].sync.source==XZ_EXTRA_SYNC_SOURCE_CLOCK_LOST);
 uint32_t native_revision=view.snapshot_revision;assert(!xz_xp_use_native_master(p)&&xz_xp_revision(p)==native_revision);
 step();assert(view.deck[0].sync.requested&&view.deck[0].sync.master_deck==1&&view.deck[0].sync.master_scope==XZ_EXTRA_MASTER_SCOPE_NATIVE);
 assert(!view.deck[0].sync.locked&&f.flushes[0]==flush_before&&xz_xp_needs_native_sync(p));
 press(0,XZ_EXTRA_IN_SYNC);press(0,XZ_EXTRA_IN_PLAY);
 uint32_t quiet=xz_xp_revision(p);assert(view.deck[0].wave.count);advance(500);assert(xz_xp_revision(p)==quiet);
 xz_xp_destroy(p);p=NULL;
 puts("PASS demand-only cached native BPM following, identity/load revision, pending/stale/future rejection and truthful phase-unavailable");
}
/* Issue #5: SYNC to a stock deck plays the stock deck's exact effective tempo. A stock deck showing
   "128.0" can really play 127.97 BPM; matching a value rounded to 0.1 BPM (234 ppm off) or to 0.01 BPM
   (up to 39 ppm) would drift by 14 or 2.3 ms a minute. Measured on the audio the transport took
   (source frames per output frame over 30 s of a 40 s track, no grid: the track's 128.00 BPM), with
   tempo-only follow so no phase trim can hide an error. */
static char long_wav[440];
static int long_resolve(int source,uint32_t id,struct xz_extra_track *out){
 memset(out,0,sizeof *out);out->source=source;out->track_id=id;
 snprintf(out->path,sizeof out->path,"%s",long_wav);snprintf(out->title,sizeof out->title,"Long");
 out->track_bpm_x100=12800;return 0;
}
static void test_native_sync_rate_exact(void){
 snprintf(long_wav,sizeof long_wav,"%s/long-44100.wav",fixtures);
 FILE *w=fopen(long_wav,"wb");assert(w);
 const uint32_t rate=44100,frames=rate*40,bytes=frames*4;
 unsigned char h[44]={'R','I','F','F'};uint32_t v=36+bytes;uint16_t s;
 memcpy(h+4,&v,4);memcpy(h+8,"WAVEfmt ",8);v=16;memcpy(h+16,&v,4);s=1;memcpy(h+20,&s,2);s=2;memcpy(h+22,&s,2);
 memcpy(h+24,&rate,4);v=rate*4;memcpy(h+28,&v,4);s=4;memcpy(h+32,&s,2);s=16;memcpy(h+34,&s,2);
 memcpy(h+36,"data",4);memcpy(h+40,&bytes,4);assert(fwrite(h,1,44,w)==44);
 static int16_t silence[2*4410];
 for(uint32_t at=0;at<frames;at+=4410)assert(fwrite(silence,4,4410,w)==4410);
 fclose(w);
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,long_resolve,master_bpm,NULL,NULL,0,1};
 static const float effective[]={127.97f,128.04f,132.4836f};
 for(unsigned k=0;k<sizeof effective/sizeof effective[0];k++){
  p=xz_xp_create(&env);assert(p);xz_xp_set_native_sync_clock(p,copy_native);fake_route(980+k);step();load(0,1);press(0,XZ_EXTRA_IN_PLAY);
  advance(20);press(0,XZ_EXTRA_IN_SYNC);clock_ms++;
  cached_native=(struct xz_sync_native_snapshot){.available=1,.native_deck=0,.source_revision=20+k,.track_identity=0x4321,
   .bpm=effective[k],.nominal_bpm=128,.speed=effective[k]/128.f,.playing=1,.captured_ms=clock_ms};
  for(unsigned i=0;i<20;i++){advance(10);cached_native.captured_ms=clock_ms;}
  assert(view.deck[0].sync.tempo_matched&&view.deck[0].sync.reason==XZ_EXTRA_SYNC_NATIVE_PHASE_UNAVAILABLE);
  double want=(double)effective[k]/128.;
  const xz_usb_deck_position *q=&f.position.deck[0];
  uint64_t source0=q->source_after_completed,out0=q->source_completed_output_frames;
  for(unsigned i=0;i<3000;i++){advance(10);cached_native.captured_ms=clock_ms;}
  assert(debug(0).state==XZ_XP_PLAYING);
  double got=(double)(q->source_after_completed-source0)/(double)(q->source_completed_output_frames-out0);
  double ppm=(got/want-1.)*1e6;
  printf("  native %.4f BPM over a 128.00 BPM track: rendered rate %.7f, wanted %.7f (%+.2f ppm)\n",effective[k],got,want,ppm);
  assert(fabs(ppm)<2.);
  /* What the deck shows: the stock deck's tempo to 0.01 BPM. */
  assert(abs(view.deck[0].bpm_x100-(int32_t)lround(effective[k]*100.))<=1);
  xz_xp_destroy(p);p=NULL;
 }
 puts("PASS SYNC to a native master renders its exact effective tempo (within 2 ppm), not a rounded BPM");
}
static struct {
 int active,native_deck,playing,manual;
 uint32_t source_revision,track_identity,uncertainty_us,obs_age_us;
 int32_t output_latency_us;
 double bpm,anchor_phase;
 uint64_t anchor_us;
} sim_native;
static double sim_native_phase_at_us(uint64_t t_us){
 double dt=((int64_t)t_us-(int64_t)sim_native.anchor_us)/1000000.;
 double p=fmod(sim_native.anchor_phase+dt*(sim_native.bpm/60.),4.);
 return p<0?p+4.:p;
}
static void sim_native_set_bpm(double next_bpm){
 uint64_t now_u=(uint64_t)clock_ms*1000u;
 sim_native.anchor_phase=sim_native_phase_at_us(now_u);
 sim_native.anchor_us=now_u;
 sim_native.bpm=next_bpm;
}
static int copy_sim_native(struct xz_sync_native_snapshot *out){
 if(!sim_native.active){memset(out,0,sizeof *out);return 0;}
 uint64_t cap_us=(uint64_t)clock_ms*1000u-sim_native.obs_age_us;
 *out=(struct xz_sync_native_snapshot){
  .available=1,.phase_available=1,.reason=XZ_SYNC_NATIVE_OK,
  .native_deck=sim_native.native_deck,.master_id=sim_native.native_deck,
  .track_identity=sim_native.track_identity,.source_revision=sim_native.source_revision,
  .captured_us=cap_us,.captured_ms=(uint32_t)(cap_us/1000u),
  .uncertainty_us=sim_native.uncertainty_us,.output_latency_us=sim_native.output_latency_us,
  .bpm=(float)sim_native.bpm,.nominal_bpm=120.f,
  .bar_phase=(float)sim_native_phase_at_us(cap_us),
  .position_frames=(uint32_t)llround(sim_native_phase_at_us(cap_us)*22050.),
  .speed=(float)(sim_native.bpm/120.),
  .playing=sim_native.playing,.manual=sim_native.manual
 };
 return 1;
}
static double actual_native_sync_error(int slave_deck){
 const xz_usb_deck_position *s=&f.position.deck[slave_deck];
 double phase_s=fmod(((double)s->source_after_completed/debug(slave_deck).source_rate-.1)*2.,1.);
 if(phase_s<0)phase_s+=1.;
 double block_age_us=(f.wire[slave_deck]-(double)s->source_completed_wire_frame)*1000000./XZ_USB_RATE;
 uint64_t audible_us=(uint64_t)llround((double)clock_ms*1000.-block_age_us-(double)sim_native.output_latency_us);
 double phase_m=fmod(sim_native_phase_at_us(audible_us),1.);
 if(phase_m<0)phase_m+=1.;
 double err=fmod(phase_s-phase_m+.5,1.);if(err<0)err+=1.;err-=.5;
 return err/(sim_native.bpm/60.);
}
static void test_native_phase_sync(void){
 wire_horizon=882;
 for(int slave=0;slave<2;slave++)for(int source=1;source<=2;source++){
  struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,sync_resolve,master_bpm,NULL,NULL,0,1};
  p=xz_xp_create(&env);assert(p);xz_xp_set_native_sync_clock(p,copy_sim_native);fake_route(997);step();
  sync_loop_track(slave,(uint32_t)source,350);
  sim_native.active=1;sim_native.native_deck=slave;sim_native.playing=1;sim_native.manual=0;
  sim_native.source_revision=21;sim_native.track_identity=0x32000;
  sim_native.uncertainty_us=120;sim_native.obs_age_us=12350;sim_native.output_latency_us=4500;
  sim_native.bpm=126.;sim_native.anchor_us=(uint64_t)clock_ms*1000u;sim_native.anchor_phase=.25;
  advance(40);
  /* Before SYNC, waveform timeline tracks actual unsynced audio and shows real drift. */
  assert(fabs(actual_native_sync_error(slave))>.05);
  unsigned flush_before_sync=f.flushes[slave];
  press(slave,XZ_EXTRA_IN_SYNC);
  /* With no prior phase proof, two coherent observations qualify the first transition.
     A re-engage can reuse that proof while its source and timing remain valid. */
  assert(f.flushes[slave]==flush_before_sync&&!view.deck[slave].sync.locked);
  step();assert(f.flushes[slave]==flush_before_sync&&!view.deck[slave].sync.locked);
  advance(50);assert(f.flushes[slave]==flush_before_sync+1);
  for(unsigned elapsed=0;elapsed<2000;elapsed+=10)advance(10);
  assert(view.deck[slave].sync.locked&&view.deck[slave].sync.reason==XZ_EXTRA_SYNC_LOCKED);
  assert(view.deck[slave].sync.master_scope==XZ_EXTRA_MASTER_SCOPE_NATIVE&&view.deck[slave].sync.master_deck==slave);
  assert(fabs(actual_native_sync_error(slave))<=.001);
  /* Sparse noisy completion observations preserve <= 1 ms native phase lock. */
  position_interval=3;position_noise=1;double noisy=0;
  for(unsigned elapsed=0;elapsed<2000;elapsed+=10){
   advance(10);double e=fabs(actual_native_sync_error(slave));if(e>noisy)noisy=e;
  }
  position_interval=position_noise=0;advance(300);
  assert(noisy<=.001&&view.deck[slave].sync.locked);
  /* Native tempo step from 126 to 132 BPM recovers <= 1 ms phase lock. */
  sim_native_set_bpm(132.);
  for(unsigned elapsed=0;elapsed<1000;elapsed+=10)advance(10);
  assert(view.deck[slave].tempo_x100==1000&&view.deck[slave].sync.locked&&fabs(actual_native_sync_error(slave))<=.001);
  /* Manual jog bend on follower drops lock and the waveform shows real audio drift. S4 (stock-sync-spec.md):
     the nudge is then kept as a beat offset. SYNC stays on and locks to the new alignment (sync.offset, the
     SYNC lamp flashes); the trim holds it instead of closing it. This used to re-lock at zero error. */
  jog(slave,40);step();assert(view.deck[slave].sync.requested&&!view.deck[slave].sync.locked&&view.deck[slave].sync.reason==XZ_EXTRA_SYNC_MANUAL);
  advance(120);
  assert(view.deck[slave].timeline.source_frame==completed_tag(slave)&&fabs(actual_native_sync_error(slave))>.001);
  for(unsigned elapsed=0;elapsed<3000;elapsed+=10)advance(10);
  double kept=actual_native_sync_error(slave);
  assert(view.deck[slave].sync.locked&&view.deck[slave].sync.offset&&fabs(kept)>.002);
  for(unsigned elapsed=0;elapsed<1000;elapsed+=10)advance(10);
  assert(view.deck[slave].sync.locked&&fabs(actual_native_sync_error(slave)-kept)<=.001);
  /* Native manual override (a nudge on the master) suspends lock; S8: when released the follower keeps
     the alignment the nudge left (here the master's beat did not move, so the kept offset stays). */
  sim_native.manual=1;step();assert(!view.deck[slave].sync.locked&&view.deck[slave].sync.reason==XZ_EXTRA_SYNC_MANUAL);
  sim_native.manual=0;for(unsigned elapsed=0;elapsed<500;elapsed+=10)advance(10);
  assert(view.deck[slave].sync.locked&&fabs(actual_native_sync_error(slave)-kept)<=.001);
  /* Native phase discontinuity (seek): the lock drops without being faked, SYNC stays on and, with
     QUANTIZE on, the follower snaps to the new beat by itself (one jump, no second SYNC press). */
  unsigned flushes_before=f.flushes[slave];
  sim_native.anchor_phase=fmod(sim_native.anchor_phase+.45,4.);
  advance(30);
  assert(view.deck[slave].sync.requested&&!view.deck[slave].sync.locked);
  for(unsigned elapsed=0;elapsed<2000;elapsed+=10)advance(10);
  assert(view.deck[slave].sync.requested&&view.deck[slave].sync.locked&&fabs(actual_native_sync_error(slave))<=.001);
  assert(f.flushes[slave]==flushes_before+1&&!view.deck[slave].sync.offset); /* the snap ends the kept offset */
  xz_xp_destroy(p);p=NULL;
 }
 wire_horizon=0;
 puts("PASS native-to-extra beat phase acquisition, horizon/age/latency compensation, tempo steps, manual recovery and discontinuity hold");
}
static void test_sync_missing_sources(void){
 for(int missing_master=0;missing_master<2;missing_master++){
  struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,sync_resolve,master_bpm,NULL,NULL,0,1};
  p=xz_xp_create(&env);assert(p);fake_route(992);step();sync_loop_track(0,missing_master?4:1,100);sync_loop_track(1,missing_master?1:4,350);
  press(0,XZ_EXTRA_IN_MASTER);advance(40);unsigned flush_before=f.flushes[1];press(1,XZ_EXTRA_IN_SYNC);advance(100);
  assert(view.deck[1].sync.requested&&!view.deck[1].sync.locked&&view.deck[1].sync.reason==XZ_EXTRA_SYNC_NO_GRID&&f.flushes[1]==flush_before);
  xz_xp_destroy(p);p=NULL;
 }
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,1};
 p=xz_xp_create(&env);assert(p);xz_xp_set_native_sync_clock(p,copy_native);fake_route(993);step();load(0,2);press(0,XZ_EXTRA_IN_PLAY);
 cached_native=(struct xz_sync_native_snapshot){.available=1,.native_deck=0,.source_revision=12,.track_identity=0x99,.bpm=126,.captured_ms=clock_ms};
 press(0,XZ_EXTRA_IN_SYNC);clock_ms++;cached_native.captured_ms=clock_ms;advance(30);assert(view.deck[0].sync.reason==XZ_EXTRA_SYNC_NO_SOURCE_BPM&&!view.deck[0].sync.locked&&!view.deck[0].tempo_x100);
 xz_xp_destroy(p);p=NULL;puts("PASS missing master/slave grid and native-tempo source BPM refuse phase/audio coercion");
 env.resolve=wide_sync_resolve;p=xz_xp_create(&env);assert(p);xz_xp_set_native_sync_clock(p,copy_native);fake_route(995);step();load(0,4);
 press(0,XZ_EXTRA_IN_TEMPO_RANGE);press(0,XZ_EXTRA_IN_TEMPO_RANGE);assert(view.deck[0].tempo_range==100);press(0,XZ_EXTRA_IN_PLAY);
 cached_native=(struct xz_sync_native_snapshot){.available=1,.native_deck=0,.source_revision=13,.track_identity=0x100,.bpm=500,.captured_ms=clock_ms};
 press(0,XZ_EXTRA_IN_SYNC);clock_ms++;cached_native.captured_ms=clock_ms;advance(60);assert(view.deck[0].tempo_x100==10000&&abs(view.deck[0].timeline.rate_ppm-2000000)<5000);
 cached_native.bpm=501;cached_native.captured_ms=clock_ms;step();
 assert(view.deck[0].sync.reason==XZ_EXTRA_SYNC_OUT_OF_RANGE&&view.deck[0].tempo_x100==10000&&!view.deck[0].sync.locked);
 xz_xp_destroy(p);p=NULL;puts("PASS 250-to-500 BPM WIDE native tempo ratio and explicit 501 BPM out-of-range refusal");
}
static void test_sync_nonzero_loop(void){
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,sync_resolve,master_bpm,NULL,NULL,0,1};
 p=xz_xp_create(&env);assert(p);fake_route(996);step();sync_loop_track(0,1,300);
 /* With QUANTIZE on, LOOP IN at 500 ms and OUT at 1000 ms land on the beats at 600 and 1100 ms. */
 load(1,2);seek(1,500);press(1,XZ_EXTRA_IN_LOOP_IN);seek(1,1000);press(1,XZ_EXTRA_IN_LOOP_OUT);
 assert(debug(1).loop_in==ms_frames(1,600)&&debug(1).loop_out==ms_frames(1,1100));
 press(0,XZ_EXTRA_IN_MASTER);advance(40);press(1,XZ_EXTRA_IN_SYNC);
 for(unsigned elapsed=0;elapsed<2000;elapsed+=10){
  advance(10);assert(debug(1).position>=ms_frames(1,600)&&debug(1).position<ms_frames(1,1100));
 }
 assert(view.deck[1].sync.locked&&fabs(actual_sync_error(0,1))<=.001);
 xz_xp_destroy(p);p=NULL;puts("PASS initial phase acquire wraps within a nonzero integer-beat loop, never outside its PCM region");
}
static void test_sync_concurrent_groups(void){
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,sync_resolve,master_bpm,NULL,NULL,0,1};
 p=xz_xp_create(&env);assert(p);xz_xp_set_native_sync_clock(p,copy_native);fake_route(994);step();
 sync_loop_track(0,1,100);sync_loop_track(1,2,350);advance(40);memset(&cached_native,0,sizeof cached_native);
 threaded_clock=1;assert(!xz_xp_start(p));__atomic_store_n(&stop_usb,0,__ATOMIC_RELEASE);pthread_t wire;assert(!pthread_create(&wire,NULL,usb,NULL));
 unsigned changed=0;
 for(int round=0;round<32;round++){
  int selected=round&1;struct xz_extra_deck_event e=event(selected,XZ_EXTRA_IN_MASTER,1);assert(input(e));
  int applied=0;
  for(int tries=0;tries<100;tries++){
   xz_xp_read(p,&view);if(view.deck[selected].master){applied=1;break;}
   struct timespec pause={0,1000000};nanosleep(&pause,NULL);
  }
  assert(applied&&!view.deck[1-selected].master);
  struct xz_extra_deck_event request=event(1-selected,XZ_EXTRA_IN_SYNC,1);assert(input(request));
  assert(xz_xp_use_native_master(p));changed++;
  assert(!xz_xp_use_native_master(p));
  for(int reads=0;reads<20;reads++){
   struct xz_extra_decks snapshot={0};xz_xp_read(p,&snapshot);
   assert(!snapshot.deck[0].master&&!snapshot.deck[1].master);
   assert(!snapshot.deck[0].sync.locked&&!snapshot.deck[1].sync.locked);
  }
 }
 __atomic_store_n(&stop_usb,1,__ATOMIC_RELEASE);assert(!pthread_join(wire,NULL));xz_xp_stop(p);threaded_clock=0;
 xz_xp_destroy(p);p=NULL;assert(changed==32);
 puts("PASS two production workers and USB thread: 32 explicit master handoffs/native returns, coherent unlocked snapshots, idempotence");
}
static void test_sync_coordinator(void){
 wire_horizon=882; /* 20 ms old PCM is already committed to the wire before a new generation applies. */
 char trace_path[512];snprintf(trace_path,sizeof trace_path,"%s/sync-phase-trace.jsonl",fixtures);sync_trace_file=fopen(trace_path,"w");assert(sync_trace_file);
 for(int master_deck=0;master_deck<2;master_deck++)for(int source=1;source<=2;source++){
  int slave=1-master_deck;
  struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,sync_resolve,master_bpm,NULL,NULL,0,1};
  p=xz_xp_create(&env);assert(p);fake_route(1000);step();
  sync_loop_track(master_deck,(uint32_t)source,100);sync_loop_track(slave,(uint32_t)(3-source),350);
  press(master_deck,XZ_EXTRA_IN_MASTER);advance(40);assert(view.deck[master_deck].master&&!view.deck[slave].master);
  xz_usb_position horizon;assert(fake_position(NULL,fake_link(NULL),&horizon)==XZ_USB_OK);
  assert(horizon.wire_submitted_frames==(uint64_t)f.wire[stepping_side]+wire_horizon);
  assert(!xz_xp_needs_native_sync(p));press(slave,XZ_EXTRA_IN_SYNC);
  assert(view.deck[slave].sync.requested&&!xz_xp_needs_native_sync(p));
  assert(view.deck[master_deck].master_scope==XZ_EXTRA_MASTER_SCOPE_SOFTWARE);
  for(unsigned elapsed=0;elapsed<2000;elapsed+=10){advance(10);sync_trace("acquire",master_deck,slave);}
  fprintf(stderr,"SYNC acquire master=%d rate=%d reason=%d locked=%d error_us=%d trim=%d actual_ms=%g\n",master_deck,source,view.deck[slave].sync.reason,view.deck[slave].sync.locked,view.deck[slave].sync.phase_error_us,view.deck[slave].sync.correction_ppm,actual_sync_error(master_deck,slave)*1000);
  assert(view.deck[slave].sync.locked&&fabs(actual_sync_error(master_deck,slave))<=.001);
  double maximum=0;unsigned duration=master_deck==0&&source==1?180000:10000;
  for(unsigned elapsed=0;elapsed<duration;elapsed+=10){advance(10);double error=fabs(actual_sync_error(master_deck,slave));if(error>maximum)maximum=error;assert(view.deck[slave].sync.requested&&view.deck[slave].sync.locked);if(!(elapsed%1000))sync_trace("steady",master_deck,slave);}
  assert(maximum<=.001);
  uint64_t underrun_m=f.position.deck[master_deck].underrun_frames,underrun_s=f.position.deck[slave].underrun_frames;
  position_interval=3;position_noise=1;double noisy=0;
  for(unsigned elapsed=0;elapsed<2000;elapsed+=10){advance(10);double error=fabs(actual_sync_error(master_deck,slave));if(error>noisy)noisy=error;sync_trace("sparse_noise",master_deck,slave);}
  position_interval=position_noise=0;advance(300);
  fprintf(stderr,"SYNC sparse noisy master=%d source=%d max_ms=%g locked=%d reason=%d underrun_delta=%llu/%llu reads=%u/%u\n",master_deck,source,noisy*1000,view.deck[slave].sync.locked,view.deck[slave].sync.reason,(unsigned long long)(f.position.deck[master_deck].underrun_frames-underrun_m),(unsigned long long)(f.position.deck[slave].underrun_frames-underrun_s),position_calls[0],position_calls[1]);
  assert(noisy<=.001&&view.deck[slave].sync.locked);
  position_interval=3;position_noise=1;tempo(master_deck,XZ_EXTRA_TEMPO_SPAN);double transient=0;
  for(unsigned elapsed=0;elapsed<1000;elapsed+=10){advance(10);double error=fabs(actual_sync_error(master_deck,slave));if(error>transient)transient=error;sync_trace("tempo_step_delayed",master_deck,slave);}
  position_interval=position_noise=0;
  fprintf(stderr,"SYNC step master=%d rate=%d max_ms=%g final_ms=%g locked=%d reason=%d trim=%d\n",master_deck,source,transient*1000,actual_sync_error(master_deck,slave)*1000,view.deck[slave].sync.locked,view.deck[slave].sync.reason,view.deck[slave].sync.correction_ppm);
  assert(transient<=.010&&fabs(actual_sync_error(master_deck,slave))<=.001&&view.deck[slave].sync.locked);
  printf("{\"case\":\"common_wire_sync\",\"master\":%d,\"source_rate\":%u,\"seconds\":%u,\"max_steady_us\":%.2f,\"sparse_noise_us\":%.2f,\"step_peak_us\":%.2f,\"committed_horizon_frames\":%u}\n",master_deck,debug(master_deck).source_rate,duration/1000,maximum*1000000,noisy*1000000,transient*1000000,wire_horizon);
  /* A jump on the master breaks the lock without faking one; SYNC stays on and the follower finds the
     beat again by itself (stock: no second SYNC press). */
  seek(master_deck,750);advance(50);assert(view.deck[slave].sync.requested&&!view.deck[slave].sync.locked);
  advance(2000);assert(view.deck[slave].sync.requested&&view.deck[slave].sync.locked);
  jog(slave,40);step();assert(view.deck[slave].sync.requested&&!view.deck[slave].sync.locked);
  for(unsigned elapsed=0;elapsed<2000;elapsed+=10){advance(10);sync_trace("manual_bend_recovery",master_deck,slave);}
  fprintf(stderr,"manual recovery locked=%d reason=%d error_us=%g underrun=%llu/%llu\n",view.deck[slave].sync.locked,view.deck[slave].sync.reason,actual_sync_error(master_deck,slave)*1000000,(unsigned long long)f.position.deck[master_deck].underrun_frames,(unsigned long long)f.position.deck[slave].underrun_frames);
  /* S4 (stock-sync-spec.md): a side nudge on the follower is kept as a beat offset (sync.offset, the SYNC lamp
     flashes) instead of being closed; SYNC stays on and locks to the new alignment. A nudge too small to leave
     an offset re-locks on the beat. Either way the alignment then holds. */
  double kept=view.deck[slave].sync.offset?actual_sync_error(master_deck,slave):0;
  assert(view.deck[slave].sync.requested&&view.deck[slave].sync.locked&&fabs(actual_sync_error(master_deck,slave)-kept)<=.001);
  press(slave,XZ_EXTRA_IN_VINYL);hold(slave,XZ_EXTRA_IN_JOG_TOUCH,1);jog(slave,-4);step();advance(30);
  assert(view.deck[slave].sync.requested&&!view.deck[slave].sync.locked);
  hold(slave,XZ_EXTRA_IN_JOG_TOUCH,0);advance(8000);
  assert(view.deck[slave].sync.requested&&view.deck[slave].sync.locked&&fabs(actual_sync_error(master_deck,slave))<=.001);
  press(slave,XZ_EXTRA_IN_LOOP_OUT);jog(slave,-1);step();advance(30);
  assert(view.deck[slave].sync.requested&&!view.deck[slave].sync.locked&&view.deck[slave].sync.reason==XZ_EXTRA_SYNC_LOOP_UNALIGNED);
  jog(slave,1);step();press(slave,XZ_EXTRA_IN_LOOP_OUT);advance(8000);
  fprintf(stderr,"SYNC loop restore reason=%d actual_ms=%g\n",view.deck[slave].sync.reason,actual_sync_error(master_deck,slave)*1000);
  assert(view.deck[slave].sync.locked&&fabs(actual_sync_error(master_deck,slave))<=.001);
  position_blocked=1;advance(200);assert(view.deck[slave].sync.requested&&!view.deck[slave].sync.locked);
  position_blocked=0;advance(100);assert(view.deck[slave].sync.requested);
  if(view.deck[slave].sync.locked)assert(fabs(actual_sync_error(master_deck,slave))<=.001);
  advance(2000);assert(view.deck[slave].sync.requested&&view.deck[slave].sync.locked); /* recovers without a press */
  press(slave,XZ_EXTRA_IN_MASTER);press(master_deck,XZ_EXTRA_IN_SYNC);advance(2000);
  fprintf(stderr,"handoff req=%d locked=%d reason=%d actual_us=%g underrun=%llu/%llu\n",view.deck[master_deck].sync.requested,view.deck[master_deck].sync.locked,view.deck[master_deck].sync.reason,actual_sync_error(slave,master_deck)*1000000,(unsigned long long)f.position.deck[0].underrun_frames,(unsigned long long)f.position.deck[1].underrun_frames);
  assert(view.deck[slave].master&&!view.deck[master_deck].master&&view.deck[master_deck].sync.locked);
  assert(view.deck[slave].sync.requested&&view.deck[slave].sync.reason==XZ_EXTRA_SYNC_MASTER_CLOCK);
  press(slave,XZ_EXTRA_IN_TEMPO_RESET);assert(view.deck[slave].sync.requested);
  press(slave,XZ_EXTRA_IN_TEMPO_RESET);assert(view.deck[slave].sync.requested);
  assert(fabs(actual_sync_error(slave,master_deck))<=.001);
  /* A new master load cannot silently reuse the preceding track's phase identity. */
  unsigned retained=f.flushes[master_deck];load(slave,1);press(slave,XZ_EXTRA_IN_PLAY);advance(50);
  assert(view.deck[master_deck].sync.requested&&!view.deck[master_deck].sync.locked&&f.flushes[master_deck]==retained);
  advance(2500);assert(debug(slave).state==XZ_XP_ENDED&&!view.deck[master_deck].sync.locked);
  /* The master reached its end: master moves to the deck still playing (stock handoff). */
  assert(view.deck[master_deck].master&&!view.deck[slave].master&&view.deck[master_deck].sync.reason==XZ_EXTRA_SYNC_MASTER_CLOCK);
  press(master_deck,XZ_EXTRA_IN_TEMPO_RESET);assert(view.deck[master_deck].sync.requested);
  press(master_deck,XZ_EXTRA_IN_SYNC);assert(!view.deck[master_deck].sync.requested);
  fake_route(1001);step();assert(!view.deck[slave].sync.locked);
  xz_xp_destroy(p);p=NULL;
 }
 wire_horizon=0;
 fclose(sync_trace_file);sync_trace_file=NULL;
 puts("PASS actual PCM common-wire persistent SYNC, explicit masters, both source rates, tempo steps, cue hold, manual jog and reset");
}
/* Stock SYNC model (owner 2026-10-22): start in VINYL with QUANTIZE on; a synced deck follows the master
   until SYNC is pressed off, through pauses and jumps, with its tempo fader locked; QUANTIZE (every deck)
   or SHIFT + QUANTIZE (this deck) decides whether SYNC snaps to the beat; the master hands off on stop. */
static void quantize_key(int d,int shift){
 struct xz_extra_deck_event e=event(d,XZ_EXTRA_IN_QUANTIZE,1);e.shift=shift;assert(input(e));step();step();
}
static void test_stock_sync(void){
 wire_horizon=0;position_interval=position_noise=position_blocked=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,sync_resolve,master_bpm,NULL,NULL,1,1};
 p=xz_xp_create(&env);assert(p);fake_route(1300);step();
 assert(view.deck[0].vinyl&&view.deck[1].vinyl&&view.deck[0].quantize&&view.deck[1].quantize);
 sync_loop_track(0,1,100);sync_loop_track(1,2,350);
 press(0,XZ_EXTRA_IN_MASTER);advance(40);press(1,XZ_EXTRA_IN_SYNC);
 for(int i=0;i<200;i++)advance(10);
 assert(view.deck[0].master&&view.deck[1].sync.locked&&fabs(actual_sync_error(0,1))<=.001);

 /* The follower's tempo fader is locked to the master; the master's fader moves both. */
 int32_t followed=view.deck[1].tempo_x100;
 tempo(1,XZ_EXTRA_TEMPO_SPAN);
 assert(view.deck[1].tempo_x100==followed&&view.deck[1].sync.requested);
 tempo(0,XZ_EXTRA_TEMPO_SPAN/2);
 for(int i=0;i<300;i++)advance(10);
 assert(view.deck[0].tempo_x100==500&&view.deck[1].tempo_x100==500&&view.deck[1].sync.locked&&fabs(actual_sync_error(0,1))<=.001);

 /* Pause and play the follower: SYNC is still on and it snaps back to the beat by itself. PLAY in VINYL
    mode starts at full speed at once; PAUSE brakes first. */
 hold(1,XZ_EXTRA_IN_PLAY,1);hold(1,XZ_EXTRA_IN_PLAY,0);
 assert(debug(1).state==XZ_XP_PLAYING);
 advance(600);assert(debug(1).state==XZ_XP_CUED&&view.deck[1].sync.requested);
 advance(700);
 hold(1,XZ_EXTRA_IN_PLAY,1);hold(1,XZ_EXTRA_IN_PLAY,0);
 uint64_t from=completed_tag(1);advance(100);
 assert(completed_tag(1)-from>=ms_frames(1,60));     /* no start ramp: full speed within the first blocks */
 for(int i=0;i<200;i++)advance(10);
 assert(view.deck[1].sync.requested&&view.deck[1].sync.locked&&fabs(actual_sync_error(0,1))<=.001);

 /* SHIFT + QUANTIZE: this deck only. Its SYNC then follows the tempo and leaves the beat alone. */
 quantize_key(1,1);
 assert(!view.deck[1].quantize&&view.deck[0].quantize);
 for(int i=0;i<20;i++)advance(10);
 assert(view.deck[1].sync.requested&&view.deck[1].sync.reason==XZ_EXTRA_SYNC_TEMPO_FOLLOW&&view.deck[1].tempo_x100==500);
 unsigned jumps=f.flushes[1];
 struct xz_extra_deck_event bump=event(1,XZ_EXTRA_IN_SEEK,1);bump.seek_ms=730;assert(input(bump));step();
 for(int i=0;i<100;i++)advance(10);
 assert(f.flushes[1]==jumps+1&&view.deck[1].sync.reason==XZ_EXTRA_SYNC_TEMPO_FOLLOW); /* no snap with QUANTIZE off */
 /* QUANTIZE without SHIFT sets every deck from the pressed deck's state. */
 quantize_key(0,0);
 assert(!view.deck[0].quantize&&!view.deck[1].quantize);
 quantize_key(1,0);
 assert(view.deck[0].quantize&&view.deck[1].quantize);
 for(int i=0;i<200;i++)advance(10);
 assert(view.deck[1].sync.locked&&fabs(actual_sync_error(0,1))<=.001);   /* QUANTIZE back on: snapped */

 /* The master stops: the deck still playing becomes master. */
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);
 advance(600);
 assert(debug(0).state==XZ_XP_CUED&&view.deck[1].master&&!view.deck[0].master);
 assert(view.deck[1].sync.reason==XZ_EXTRA_SYNC_MASTER_CLOCK);
 /* The old master plays again with SYNC on: it now follows the new master. */
 press(0,XZ_EXTRA_IN_SYNC);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);
 for(int i=0;i<300;i++)advance(10);
 assert(view.deck[1].master&&view.deck[0].sync.locked&&fabs(actual_sync_error(1,0))<=.001);
 assert(f.stale==0);
 xz_xp_destroy(p);p=NULL;
 puts("PASS stock SYNC: VINYL/QUANTIZE start, locked follower fader, master tempo follow, pause/play re-snap without a press, "
      "instant start, SHIFT/global QUANTIZE, tempo-only follow, master handoff on stop");
}

/* Master across native and software decks: a stopped native master hands master to the next playing deck
   (DECK 3 before DECK 4) after XZ_XP_MASTER_HANDOFF_MS; a stopped software master hands it back to a
   playing native master. Synced decks follow whichever deck is master without another press. */
static struct xz_sync_native_snapshot live_native_state;
static int live_native(struct xz_sync_native_snapshot *out){*out=live_native_state;out->captured_ms=clock_ms;return out->available;}
static void test_native_master_handoff(void){
 wire_horizon=0;position_interval=position_noise=position_blocked=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,sync_resolve,master_bpm,NULL,NULL,0,1};
 p=xz_xp_create(&env);assert(p);xz_xp_set_native_sync_clock(p,live_native);fake_route(1400);step();
 live_native_state=(struct xz_sync_native_snapshot){.available=1,.native_deck=0,.master_id=0,.source_revision=10,
  .track_identity=0x42,.bpm=120,.nominal_bpm=120,.speed=1,.playing=1};
 sync_loop_track(0,1,100);sync_loop_track(1,2,350);
 press(1,XZ_EXTRA_IN_SYNC);advance(200);
 assert(view.deck[1].sync.master_scope==XZ_EXTRA_MASTER_SCOPE_NATIVE&&!view.deck[0].master&&!view.deck[1].master);
 /* Native master stops: the firmware gets XZ_XP_MASTER_HANDOFF_MS to hand off between its own decks. */
 live_native_state.playing=0;advance(200);
 assert(!view.deck[0].master&&!view.deck[1].master);
 advance(200);
 assert(view.deck[0].master&&!view.deck[1].master&&view.deck[1].sync.requested);
 for(int i=0;i<300;i++)advance(10);
 assert(view.deck[1].sync.master_deck==XZ_EXTRA_FIRST_DECK&&view.deck[1].sync.locked&&fabs(actual_sync_error(0,1))<=.001);
 /* The native deck plays again: master stays with DECK 3 while it plays. */
 live_native_state.playing=1;advance(500);
 assert(view.deck[0].master);
 /* DECK 3 stops: the next playing deck after it, DECK 4, becomes master. When DECK 4 stops too, master
    returns to the playing native master and DECK 4 keeps SYNC on, following it. */
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(50);
 assert(debug(0).state==XZ_XP_CUED&&!view.deck[0].master&&view.deck[1].master);
 hold(1,XZ_EXTRA_IN_PLAY,1);hold(1,XZ_EXTRA_IN_PLAY,0);advance(50);
 assert(debug(1).state==XZ_XP_CUED&&!view.deck[0].master&&!view.deck[1].master);
 assert(view.deck[1].sync.requested&&view.deck[1].sync.master_scope==XZ_EXTRA_MASTER_SCOPE_NATIVE);
 /* An external (LINK) master is never taken over. */
 live_native_state.reason=XZ_SYNC_NATIVE_EXTERNAL_MASTER;live_native_state.playing=0;
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(1000);
 assert(!view.deck[0].master&&!view.deck[1].master);
 xz_xp_destroy(p);p=NULL;
 puts("PASS master handoff: native stop to DECK 3 after the firmware's window, stays while playing, DECK 3 to DECK 4 to native on stop, never from LINK");
}

/* Stock parity batch A (stock-audit.md #1, #6-#8, #14, #18). Track 1's grid has beats at 100 + 500 n ms. */
static void test_quantize_parity(void){
 wire_horizon=0;position_interval=position_noise=position_blocked=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,1};
 p=xz_xp_create(&env);assert(p);fake_route(1500);step();load(0,1);load(1,2);
 assert(view.deck[0].quantize);
 /* Cue set while paused lands on the nearest beat. */
 seek(0,820);press(0,XZ_EXTRA_IN_CUE);
 assert(debug(0).cue==ms_frames(0,600)&&debug(0).position==ms_frames(0,600));
 seek(0,880);press(0,XZ_EXTRA_IN_CUE);assert(debug(0).cue==ms_frames(0,1100));
 /* Hot cue set on the beat; played mid-beat during playback it keeps the beat position. */
 seek(0,1240);pad_key(0,2,1);pad_key(0,2,0);
 assert(view.deck[0].hot_cue[2].set&&view.deck[0].hot_cue[2].ms==1100);
 seek(0,700);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(130);
 uint64_t at=completed_tag(0);
 unsigned jumps=f.flushes[0];pad_key(0,2,1);pad_key(0,2,0);
 assert(f.flushes[0]==jumps+1);
 uint64_t into=(at-ms_frames(0,100))%ms_frames(0,500);
 advance(30);
 uint64_t landed=completed_tag(0);
 assert(landed>=ms_frames(0,1100)+into&&landed<ms_frames(0,1100)+into+ms_frames(0,80));
 /* LOOP IN (real-time cue) and the 4-beat hold start on the beat; the hold keeps playing, no jump back. */
 seek(0,250);advance(20);hold(0,XZ_EXTRA_IN_LOOP_IN,1);
 assert(debug(0).loop_in==ms_frames(0,100)&&debug(0).cue==ms_frames(0,100));
 hold(0,XZ_EXTRA_IN_LOOP_IN,0);
 hold(0,XZ_EXTRA_IN_CUE,1);hold(0,XZ_EXTRA_IN_CUE,0);
 seek(0,700);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(20);
 struct xz_extra_deck_event held=event(0,XZ_EXTRA_IN_LOOP_IN,1);
 assert(input(held));step();jumps=f.flushes[0];held.held=1;advance(1000);assert(input(held));step();
 /* The press at ~720 ms set IN on the beat at 600 ms; the hold makes it a 4-beat loop from there. */
 assert(debug(0).loop_active&&debug(0).loop_in==ms_frames(0,600)&&debug(0).loop_out==ms_frames(0,2000));
 /* decks34 A1: still inside the four beats a second later, so no jump back to IN (p.49). */
 assert(f.flushes[0]==jumps&&completed_tag(0)>ms_frames(0,1600));
 hold(0,XZ_EXTRA_IN_LOOP_IN,0);hold(0,XZ_EXTRA_IN_RELOOP,1);hold(0,XZ_EXTRA_IN_RELOOP,0);
 /* LOOP OUT without LOOP IN uses the current cue point as IN (p.47). */
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);
 seek(0,600);press(0,XZ_EXTRA_IN_CUE);assert(debug(0).cue==ms_frames(0,600));
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(20);seek(0,1580);
 hold(0,XZ_EXTRA_IN_LOOP_OUT,1);hold(0,XZ_EXTRA_IN_LOOP_OUT,0);
 assert(debug(0).loop_active&&debug(0).loop_in==ms_frames(0,600)&&debug(0).loop_out==ms_frames(0,1600));
 /* decks34 A2: OUT snapped ahead to 1600 ms, so the deck plays on to it and only then wraps (p.47, p.116). */
 xz_xp_read(p,&view);assert(view.deck[0].elapsed_ms>=1570);
 advance(10);assert(view.deck[0].elapsed_ms>=1580);advance(50);assert(view.deck[0].elapsed_ms<700);
 hold(0,XZ_EXTRA_IN_RELOOP,1);hold(0,XZ_EXTRA_IN_RELOOP,0);
 /* Beat loop pad starts on the beat at or before the press. */
 mode(0,XZ_EXTRA_PAD_BEAT_LOOP,0);seek(0,1320);advance(20);pad_key(0,2,1);pad_key(0,2,0);
 assert(debug(0).loop_active&&debug(0).loop_in==ms_frames(0,1100)&&debug(0).loop_out==ms_frames(0,1600));
 pad_key(0,2,1);pad_key(0,2,0);mode(0,XZ_EXTRA_PAD_HOT_CUE,0);
 /* Slip hot cue: returns to the background by itself after 4 beats (p.59). */
 hold(0,XZ_EXTRA_IN_SLIP,1);hold(0,XZ_EXTRA_IN_SLIP,0);
 seek(0,200);advance(20);pad_key(0,2,1);
 assert(view.deck[0].slip_active);
 advance(2100);
 assert(!view.deck[0].slip_active);
 pad_key(0,2,0);
 /* Loading a track turns SLIP off (p.60). */
 assert(view.deck[0].slip);load(0,1);assert(!view.deck[0].slip);
 /* Slip pause (pp.58-59): VINYL + SLIP, pause keeps the background running; PLAY resumes from it. */
 hold(0,XZ_EXTRA_IN_VINYL,1);hold(0,XZ_EXTRA_IN_VINYL,0);hold(0,XZ_EXTRA_IN_SLIP,1);hold(0,XZ_EXTRA_IN_SLIP,0);
 seek(0,200);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(100);
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(500);
 assert(debug(0).state==XZ_XP_CUED&&view.deck[0].slip_active);
 uint64_t paused=debug(0).position;advance(300);
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);
 assert(debug(0).state==XZ_XP_PLAYING&&!view.deck[0].slip_active&&debug(0).position>paused+ms_frames(0,500));
 /* Tempo moves in the stock steps, truncated toward zero: 0.02 % at +-6, 0.05 % at +-10/16, 0.5 % at WIDE. */
 tempo(1,1234);assert(view.deck[1].tempo_x100%5==0);                       /* +-10 */
 hold(1,XZ_EXTRA_IN_TEMPO_RANGE,1);hold(1,XZ_EXTRA_IN_TEMPO_RANGE,0);      /* +-16 */
 hold(1,XZ_EXTRA_IN_TEMPO_RANGE,1);hold(1,XZ_EXTRA_IN_TEMPO_RANGE,0);      /* WIDE */
 tempo(1,1234);assert(view.deck[1].tempo_x100%50==0&&view.deck[1].tempo_x100==1200);
 hold(1,XZ_EXTRA_IN_TEMPO_RANGE,1);hold(1,XZ_EXTRA_IN_TEMPO_RANGE,0);      /* +-6 */
 tempo(1,1234);assert(view.deck[1].tempo_x100%2==0&&view.deck[1].tempo_x100==74);
 tempo(1,-1234);assert(view.deck[1].tempo_x100==-74);
 assert(f.stale==0);
 xz_xp_destroy(p);p=NULL;
 puts("PASS stock parity A: quantized cue/hot cue/loop/beat loop points, beat-keeping hot cue, LOOP OUT from cue, "
      "slip hot cue 4-beat return, SLIP off on load, slip pause, stock tempo steps");
}

/* Leaving a loop while nothing rendered has gone round it plays on without a jump: no flush, and the audio after the
   exit is the track's own continuation past OUT, with and without Master Tempo. With a wrap still queued the exit
   jumps to the landing as before. (Unit, r213: the landing jump put the audio 0-13.5 ms ahead at every exit.) */
static void loop_exit_case(int master_tempo){
 wire_horizon=0;position_interval=position_noise=position_blocked=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(1600);step();load(0,1);load(1,2);
 if(master_tempo){tempo(0,6000);press(0,XZ_EXTRA_IN_MASTER_TEMPO);}
 seek(0,300);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(20);
 hold(0,XZ_EXTRA_IN_LOOP_IN,1);hold(0,XZ_EXTRA_IN_LOOP_IN,0);advance(400);
 hold(0,XZ_EXTRA_IN_LOOP_OUT,1);hold(0,XZ_EXTRA_IN_LOOP_OUT,0);
 uint64_t in=debug(0).loop_in,out=debug(0).loop_out,length=out-in;assert(debug(0).loop_active&&length>ms_frames(0,200));
 /* Into the next pass, the render position in the loop's first half: nothing queued has gone round. */
 advance(100);
 int i=0;
 for(;i<300;i++){uint64_t at=debug(0).position,heard=completed_tag(0);
  if(at>in+length/4&&at<in+length/2&&heard>in&&heard<at)break;advance(10);}
 assert(i<300);
 unsigned jumps=flushes(0);uint32_t generation=debug(0).generation;
 press(0,XZ_EXTRA_IN_RELOOP);
 assert(!debug(0).loop_active&&flushes(0)==jumps&&debug(0).generation==generation);
 /* The audio goes on past OUT, every block where the one before it ended. */
 uint64_t last=completed_tag(0);int passed=0;
 for(int k=0;k<100;k++){advance(10);uint64_t now_at=completed_tag(0);
  assert(now_at>=last&&now_at<=last+ms_frames(0,40));last=now_at;if(now_at>out+ms_frames(0,50)){passed=1;break;}}
 assert(passed&&flushes(0)==jumps);
 /* A wrap still in the queue: the render position has gone round, the pump has not. The exit jumps. */
 press(0,XZ_EXTRA_IN_RELOOP);assert(debug(0).loop_active);
 for(i=0;i<400;i++){uint64_t at=debug(0).position,heard=completed_tag(0);
  if(heard>at&&heard<out&&at>=in)break;advance(10);step();step();}
 assert(i<400);
 jumps=flushes(0);press(0,XZ_EXTRA_IN_RELOOP);step();
 assert(!debug(0).loop_active&&flushes(0)>jumps);
 assert(f.stale==0);
 xz_xp_destroy(p);p=NULL;
}
static void test_loop_exit_exact(void){
 loop_exit_case(0);loop_exit_case(1);
 puts("PASS loop exit: no jump when nothing queued went round the loop (Master Tempo off and on), the jump with a wrap queued");
}

/* Stock parity batch B (stock-audit.md #3-#5, #10, #12, #13, #20). Track 1 has one memory cue at 500 ms. */
static void test_stock_parity_b(void){
 wire_horizon=0;position_interval=position_noise=position_blocked=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(1600);step();load(0,1);load(1,2);
 /* CUE/LOOP CALL outside a loop calls the stored points and pauses there (p.51). */
 seek(0,1200);hold(0,XZ_EXTRA_IN_LOOP_HALF,1);hold(0,XZ_EXTRA_IN_LOOP_HALF,0);
 assert(debug(0).state==XZ_XP_CUED&&debug(0).position==ms_frames(0,500)&&debug(0).cue==ms_frames(0,500));
 hold(0,XZ_EXTRA_IN_LOOP_HALF,1);hold(0,XZ_EXTRA_IN_LOOP_HALF,0);assert(debug(0).position==ms_frames(0,500)); /* none earlier */
 seek(0,0);hold(0,XZ_EXTRA_IN_LOOP_DOUBLE,1);hold(0,XZ_EXTRA_IN_LOOP_DOUBLE,0);assert(debug(0).position==ms_frames(0,500));
 /* Loop hot cue: a pad set during loop playback stores the loop; calling it loops; edits follow (p.53). */
 seek(0,300);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(20);
 hold(0,XZ_EXTRA_IN_LOOP_IN,1);hold(0,XZ_EXTRA_IN_LOOP_IN,0);advance(400);
 hold(0,XZ_EXTRA_IN_LOOP_OUT,1);hold(0,XZ_EXTRA_IN_LOOP_OUT,0);
 uint64_t in=debug(0).loop_in,out=debug(0).loop_out;assert(debug(0).loop_active&&out>in);
 pad_key(0,4,1);pad_key(0,4,0);
 assert(view.deck[0].hot_cue[4].set&&view.deck[0].hot_cue[4].end_ms>view.deck[0].hot_cue[4].ms);
 hold(0,XZ_EXTRA_IN_RELOOP,1);hold(0,XZ_EXTRA_IN_RELOOP,0);assert(!debug(0).loop_active);
 seek(0,1500);advance(20);pad_key(0,4,1);pad_key(0,4,0);
 assert(debug(0).loop_active&&debug(0).loop_in==in&&debug(0).loop_out==out&&debug(0).state==XZ_XP_PLAYING);
 hold(0,XZ_EXTRA_IN_LOOP_HALF,1);hold(0,XZ_EXTRA_IN_LOOP_HALF,0);
 assert(view.deck[0].hot_cue[4].end_ms==to_ms_test(0,in+(out-in)/2));
 hold(0,XZ_EXTRA_IN_RELOOP,1);hold(0,XZ_EXTRA_IN_RELOOP,0);
 /* SEARCH: paused, half a frame per press; playing, held, scans forward or back at XZ_XP_SCAN_RATE. */
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);seek(0,1000);
 struct xz_extra_deck_event search=event(0,XZ_EXTRA_IN_SEARCH,1);
 assert(input(search));step();assert(debug(0).position==ms_frames(0,1000)+44100/150);
 search.pressed=0;assert(input(search));step();
 search.hot_cue=1;search.pressed=1;assert(input(search));step();search.pressed=0;assert(input(search));step();
 assert(debug(0).position==ms_frames(0,1000));
 seek(0,400);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(40);
 search.hot_cue=0;search.pressed=1;assert(input(search));step();
 uint64_t from=completed_tag(0);advance(200);
 assert(completed_tag(0)>from+ms_frames(0,500));                 /* ~4x for 200 ms */
 assert(view.deck[0].scan_x10==40);                              /* for the jog display's needle */
 search.pressed=0;assert(input(search));step();assert(!view.deck[0].scan_x10);
 from=completed_tag(0);advance(200);
 assert(completed_tag(0)<from+ms_frames(0,300)&&completed_tag(0)>from+ms_frames(0,100)); /* back to 1x */
 search.hot_cue=1;search.pressed=1;assert(input(search));step();
 from=completed_tag(0);advance(100);assert(completed_tag(0)<from);  /* scanning back */
 search.pressed=0;assert(input(search));step();assert(!view.deck[0].reverse);
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);
 /* TIME MODE: every deck, SHIFT this deck only. AUTO CUE likewise; off, a load lands at 0 and keeps playing. */
 struct xz_extra_deck_event time=event(0,XZ_EXTRA_IN_TIME_MODE,1);
 assert(input(time));step();step();assert(view.deck[0].remain&&view.deck[1].remain);
 time.shift=1;assert(input(time));step();step();assert(!view.deck[0].remain&&view.deck[1].remain);
 struct xz_extra_deck_event autocue=event(0,XZ_EXTRA_IN_AUTO_CUE,1);autocue.shift=1;
 assert(view.deck[0].auto_cue);assert(input(autocue));step();assert(!view.deck[0].auto_cue&&view.deck[1].auto_cue);
 seek(0,800);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(20);load(0,1);
 assert(debug(0).cue==0&&debug(0).state==XZ_XP_PLAYING);
 assert(input(autocue));step();assert(view.deck[0].auto_cue);
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);load(0,1);
 assert(debug(0).cue==ms_frames(0,500)&&debug(0).state==XZ_XP_CUED);
 /* TRACK SEARCH back: the point the track cued to at load, play state kept (p.40). */
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);seek(0,1400);advance(20);

 struct xz_extra_deck_event back=event(0,XZ_EXTRA_IN_TRACK_PREV,1);assert(input(back));step();
 assert(debug(0).state==XZ_XP_PLAYING&&debug(0).cue==ms_frames(0,500));
 advance(20);assert(completed_tag(0)>=ms_frames(0,500)&&completed_tag(0)<ms_frames(0,700));
 assert(f.stale==0);
 xz_xp_destroy(p);p=NULL;
 puts("PASS stock parity B: memory CALL, loop hot cue store/call/edit, SEARCH step/scan, TIME MODE and AUTO CUE "
      "(every deck / SHIFT), AUTO CUE off load, TRACK SEARCH back to the load cue");
}

static void test_completed_timeline(void){
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 for(int side=0;side<2;side++){
  p=xz_xp_create(&env);assert(p);fake_route(900);step();load(side,4);seek(side,700);
  assert((view.deck[side].known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE))&&!view.deck[side].timeline.moving);
  uint32_t idle_revision=xz_xp_revision(p);advance(50);assert(xz_xp_revision(p)==idle_revision&&view.snapshot_revision==idle_revision);
  press(side,XZ_EXTRA_IN_PLAY);advance(30);
  assert(view.deck[side].known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE));
  assert(abs(view.deck[side].timeline.rate_ppm-1000000)<5000);
  uint32_t revision=view.deck[side].timeline.revision;
  jog(side,20);step();advance(70);
  assert(view.deck[side].timeline.rate_ppm>1005000);
  hold(side,XZ_EXTRA_IN_PLAY,1);seek(side,700);hold(side,XZ_EXTRA_IN_VINYL,1);
  hold(side,XZ_EXTRA_IN_JOG_TOUCH,1);jog(side,-8);step();clock_ms++;step();
  advance(6);
  assert(view.deck[side].timeline.moving&&view.deck[side].timeline.rate_ppm<0);
  assert(debug(side).position==debug(side).scratch_target); /* render complete, queued PCM still moving */
  uint32_t queued_revision=xz_xp_revision(p);advance(6);assert(xz_xp_revision(p)!=queued_revision);
  assert(view.deck[side].timeline.revision!=revision);
  advance(100);assert(!view.deck[side].timeline.moving);
  hold(side,XZ_EXTRA_IN_JOG_TOUCH,0);assert(!view.deck[side].timeline.moving);
  uint32_t before=view.deck[side].timeline.revision;seek(side,400);
  assert(view.deck[side].timeline.revision!=before&&view.deck[side].timeline.source_frame==ms_frames(side,400));
  fake_route(901);step();assert(view.deck[side].timeline.route_epoch==901&&!view.deck[side].timeline.moving);
  hold(side,XZ_EXTRA_IN_VINYL,1);seek(side,400);press(side,XZ_EXTRA_IN_PLAY);advance(20);
  assert(view.deck[side].known&XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE));
  uint32_t observed=view.deck[side].timeline.at_ms,clock_before=clock_ms;
  clock_ms=observed-1;step();assert(!(view.deck[side].timeline.flags&XZ_EXTRA_TIMELINE_RATE));
  clock_ms=observed+151;step();assert(!(view.deck[side].timeline.flags&XZ_EXTRA_TIMELINE_RATE));
  clock_ms=clock_before;
  uint64_t verified=view.deck[side].timeline.source_frame;
  f.position.deck[side].completed_frames+=256;f.position.deck[side].source_completed_output_frames=f.position.deck[side].completed_frames;f.position.deck[side].source_after_completed=UINT64_C(10000000);step();
  assert(!(view.deck[side].timeline.flags&XZ_EXTRA_TIMELINE_RATE)&&view.deck[side].timeline.source_frame==verified);
  xz_xp_destroy(p);p=NULL;
  p=xz_xp_create(&env);assert(p);fake_route(910);step();load(side,4);seek(side,500);
  press(side,XZ_EXTRA_IN_LOOP_IN);seek(side,1000);press(side,XZ_EXTRA_IN_LOOP_OUT);
  uint32_t wrap_revision=view.deck[side].timeline.revision;advance(600);
  assert(view.deck[side].timeline.revision!=wrap_revision);
  assert(view.deck[side].timeline.flags&XZ_EXTRA_TIMELINE_RATE);
  assert(abs(view.deck[side].timeline.rate_ppm-1000000)<5000);
  assert(view.deck[side].timeline.source_frame>=ms_frames(side,500)&&view.deck[side].timeline.source_frame<ms_frames(side,1000));
  /* The same end tag after many output frames admits multiple windings: hold slope unknown. */
  f.position.deck[side].completed_frames+=30000;f.position.deck[side].source_completed_output_frames=f.position.deck[side].completed_frames;step();
  assert(!(view.deck[side].timeline.flags&XZ_EXTRA_TIMELINE_RATE));
  assert(view.deck[side].timeline.flags&XZ_EXTRA_TIMELINE_ANCHOR);
  assert(view.deck[side].timeline.flags&XZ_EXTRA_TIMELINE_MOTION);
  assert(view.deck[side].timeline.flags&XZ_EXTRA_TIMELINE_SINK_FRAME);
  xz_xp_destroy(p);p=NULL;
 }
 puts("PASS completed PCM timeline signed bend/scratch, queued motion, pauses, discontinuity and route anchors");
}
static int order_stale;
/* Super Fast Search (manual p.41): SEARCH held + jog scans in the jog's direction at a speed that follows the
   turn, between the SEARCH scan rate and the platter-top maximum; a still jog returns to normal playback while
   SEARCH stays held; releasing SEARCH ends it. */
/* The fixture tracks last two seconds: at_ms >= 0 seeks there before each pass so a long turn never reaches the end. */
static void turn_for(int d,int32_t ticks,unsigned passes,int32_t at_ms){for(unsigned i=0;i<passes;i++){if(at_ms>=0)seek(d,at_ms);jog(d,ticks);advance(10);}}
static void test_super_fast_search(void){
 wire_horizon=0;position_interval=position_noise=position_blocked=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(1700);step();load(0,1);
 seek(0,200);hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(20);
 /* Without SEARCH the jog still bends (p.44). */
 jog(0,30);step();assert(debug(0).speed>1.0&&debug(0).speed<1.0+XZ_XP_BEND_MAX+1e-9);
 advance(XZ_XP_BEND_DECAY_MS+10);assert(debug(0).speed==1.0);
 struct xz_extra_deck_event s=event(0,XZ_EXTRA_IN_SEARCH,1);
 assert(input(s));step();assert(debug(0).speed==XZ_XP_SCAN_RATE);
 /* A slow turn (under half a turn a second) keeps the scan rate. */
 turn_for(0,1,40,200);assert(debug(0).speed==XZ_XP_SCAN_RATE);
 /* About 0.83 turns a second: about 6.7x. */
 turn_for(0,3,40,200);
 double medium=3.0*1000.0/(10.0*XZ_XP_JOG_TICKS_PER_REV)*XZ_XP_FAST_SEARCH_RATE_PER_REV_S;
 assert(fabs(debug(0).speed-medium)<0.2*medium);
 /* A fast turn is held at the platter-top maximum. */
 turn_for(0,XZ_XP_JOG_TICKS_PER_REV/10,10,200);assert(debug(0).speed==XZ_XP_SCRATCH_RATE_MAX);
 uint64_t from=completed_tag(0);turn_for(0,XZ_XP_JOG_TICKS_PER_REV/10,5,-1);
 assert(completed_tag(0)>from+ms_frames(0,200));            /* well over 4x for 50 ms */
 /* With the packet's speed value the speed is stock's measured one (1.0 -> about 30x): 8x rendered, the rest leapt. */
 {
  seek(0,0);advance(20);
  uint64_t at0=debug(0).position;
  for(int i=0;i<4;i++){struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_JOG_TURN,1);e.jog.delta=8;e.jog.speed=1.0f;e.jog.speed_known=1;
   assert(input(e));advance(10);}
  double want=(XZ_XP_FAST_SEARCH_STOCK_BASE+XZ_XP_FAST_SEARCH_STOCK_PER_SPEED)*40.0;  /* ms of track in 40 ms */
  double got=(double)(debug(0).position-at0)*1000.0/(double)ms_frames(0,1000);
  fprintf(stderr,"STOCK FAST SEARCH: %.0f ms of track in 40 ms (stock curve %.0f), speed %.1f\n",got,want,debug(0).speed);
  seek(0,200);advance(XZ_XP_FAST_SEARCH_QUIET_MS+20);
  if(debug(0).state!=XZ_XP_PLAYING){hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);advance(20);}
  assert(debug(0).state==XZ_XP_PLAYING);
  assert(got>0.5*want&&got<1.5*want&&"STOCK_FAST_SEARCH_SPEED");
 }
 /* The jog turned back scans backwards, although SEARCH forward is held. */
 turn_for(0,-XZ_XP_JOG_TICKS_PER_REV/10,10,1500);
 from=completed_tag(0);turn_for(0,-XZ_XP_JOG_TICKS_PER_REV/10,5,-1);assert(completed_tag(0)<from);
 assert(!view.deck[0].reverse);
 /* The jog stops: normal playback resumes with SEARCH still held (p.41). */
 advance(XZ_XP_FAST_SEARCH_QUIET_MS+20);assert(debug(0).speed==1.0&&debug(0).state==XZ_XP_PLAYING);
 from=completed_tag(0);advance(100);assert(completed_tag(0)>from&&completed_tag(0)<from+ms_frames(0,150));
 /* Turned again: fast again; SEARCH released: normal playback. */
 turn_for(0,XZ_XP_JOG_TICKS_PER_REV/10,10,200);assert(debug(0).speed==XZ_XP_SCRATCH_RATE_MAX);
 s.pressed=0;assert(input(s));step();assert(debug(0).speed==1.0);
 from=completed_tag(0);advance(100);assert(completed_tag(0)>from&&completed_tag(0)<from+ms_frames(0,150));
 /* SEARCH back held and released during a forward Super Fast Search ends it on the last release only. */
 s.pressed=1;s.hot_cue=0;assert(input(s));step();
 struct xz_extra_deck_event b=event(0,XZ_EXTRA_IN_SEARCH,1);b.hot_cue=1;assert(input(b));step();
 turn_for(0,XZ_XP_JOG_TICKS_PER_REV/10,10,200);
 b.pressed=0;assert(input(b));step();assert(debug(0).speed==XZ_XP_SCRATCH_RATE_MAX);
 s.pressed=0;assert(input(s));step();assert(debug(0).speed==1.0);
 /* Paused, SEARCH held: the jog still moves the position by frames (p.44), no scan. */
 hold(0,XZ_EXTRA_IN_PLAY,1);hold(0,XZ_EXTRA_IN_PLAY,0);seek(0,100);
 s.pressed=1;assert(input(s));step();uint64_t at=debug(0).position;
 jog(0,XZ_XP_JOG_TICKS_PER_REV/2);jog(0,XZ_XP_JOG_TICKS_PER_REV/2);step();
 assert(debug(0).state==XZ_XP_CUED&&debug(0).position==at+(uint64_t)44100*XZ_XP_SEARCH_MS_PER_REV/1000);
 s.pressed=0;assert(input(s));step();
 xz_xp_destroy(p);p=NULL;
 puts("PASS Super Fast Search: SEARCH held + jog scans by the jog's direction and speed, rests to normal play, ends on release");
}
static int order_resolve(int source,uint32_t id,uint64_t generation,struct xz_extra_track *out){
 return order_stale?-1:checked_counted(source,id,generation,out);
}
/* Super Fast Track Search (manual p.41): TRACK SEARCH held + jog moves through the saved order's tracks, one
   per XZ_XP_TRACK_SEARCH_STEP_TICKS, and loads only the track the jog stops on (or the one reached when
   TRACK SEARCH is released). */
static void test_super_fast_track_search(void){
 uint32_t ids[]={1,2,4,1,2};uint8_t kinds[]={1,1,1,1,1};
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,order_resolve,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(520);step();
 struct xz_extra_order *order=xz_extra_order_create(1,42,ids,kinds,5,1);assert(order);
 struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_LOAD,1);e.load.source=1;e.load.track_id=1;
 e.load.media_generation=42;e.load.route_epoch=520;e.load.order=order;e.load.order_index=0;
 assert(input(e));xz_extra_order_release(order);step();assert(!strcmp(view.deck[0].title,"Track A"));
 struct xz_extra_deck_event next=event(0,XZ_EXTRA_IN_TRACK_NEXT,1);
 assert(input(next));step();assert(!strcmp(view.deck[0].title,"Track B")); /* the press itself: next track */
 unsigned flushes_before=f.flushes[0];
 jog(0,XZ_XP_TRACK_SEARCH_STEP_TICKS/2);step();assert(!strcmp(view.deck[0].title,"Track B"));
 jog(0,XZ_XP_TRACK_SEARCH_STEP_TICKS-XZ_XP_TRACK_SEARCH_STEP_TICKS/2);step();
 assert(!strcmp(view.deck[0].title,"Track B")&&!strcmp(view.notice,"TRACK 3 OF 5")); /* stepped, not loaded */
 assert(f.flushes[0]==flushes_before&&debug(0).state==XZ_XP_CUED);
 advance(XZ_XP_TRACK_SEARCH_SETTLE_MS+20);assert(!strcmp(view.deck[0].title,"AIFF")); /* the jog rested */
 /* Still held: two steps back, then release loads the track reached at once. */
 jog(0,-2*(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS);step();
 assert(!strcmp(view.deck[0].title,"AIFF")&&!strcmp(view.notice,"TRACK 1 OF 5"));
 next.pressed=0;assert(input(next));step();assert(!strcmp(view.deck[0].title,"Track A"));
 /* Released: the jog is an ordinary paused jog again (p.44). */
 uint64_t at=debug(0).position;jog(0,XZ_XP_JOG_TICKS_PER_REV);step();
 assert(!strcmp(view.deck[0].title,"Track A")&&debug(0).position>at);
 /* The list's ends: a step past them changes nothing. */
 next.pressed=1;assert(input(next));step();assert(!strcmp(view.deck[0].title,"Track B"));
 jog(0,-10*(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS);step();assert(!strcmp(view.notice,"TRACK 1 OF 5"));
 jog(0,-(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS);step();assert(!strcmp(view.notice,"START OF TRACK LIST"));
 jog(0,(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS);step();assert(!strcmp(view.notice,"TRACK 2 OF 5"));
 /* Back on the loaded row: nothing to load. */
 next.pressed=0;assert(input(next));step();assert(!strcmp(view.deck[0].title,"Track B"));
 advance(XZ_XP_TRACK_SEARCH_SETTLE_MS+20);assert(!strcmp(view.deck[0].title,"Track B"));
 xz_xp_destroy(p);p=NULL;assert(!xz_extra_order_live());
 /* VINYL mode (the hardware default) + playing + LOAD LOCK + top-platter spin: platter touch during TRACK SEARCH
    never enters XZ_XP_SCRATCHING (stock Player::touchJog 0x6bef0), and TRACK SEARCH ignores LOAD LOCK (stock 0x4b1). */
 struct xz_xp_env vinyl_env=env;vinyl_env.start_in_vinyl=1;
 p=xz_xp_create(&vinyl_env);assert(p);fake_route(522);step();xz_xp_set_load_lock(p,1);
 order=xz_extra_order_create(1,42,ids,kinds,5,1);assert(order);
 e.load.route_epoch=522;e.load.order=order;e.load.order_index=0;e.load.track_id=1;
 assert(input(e));xz_extra_order_release(order);step();
 press(0,XZ_EXTRA_IN_AUTO_CUE); /* AUTO CUE off: a playing deck continues playing the new track */
 press(0,XZ_EXTRA_IN_PLAY);assert(debug(0).state==XZ_XP_PLAYING);
 struct xz_extra_deck_event prev=event(0,XZ_EXTRA_IN_TRACK_PREV,1);
 assert(input(prev));step();
 struct xz_extra_deck_event touch=event(0,XZ_EXTRA_IN_JOG_TOUCH,1);
 assert(input(touch));step();assert(debug(0).state==XZ_XP_PLAYING); /* platter touch during TRACK SEARCH does not scratch */
 jog(0,2*(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS);step();
 assert(!strcmp(view.notice,"TRACK 3 OF 5"));
 touch.pressed=0;assert(input(touch));prev.pressed=0;assert(input(prev));step();
 assert(!strcmp(view.deck[0].title,"AIFF")&&debug(0).state==XZ_XP_PLAYING);
 /* Platter touched BEFORE TRACK SEARCH is pressed: pressing TRACK SEARCH releases scratch and jog steps tracks. */
 touch.pressed=1;assert(input(touch));step();assert(debug(0).state==XZ_XP_SCRATCHING);
 prev.pressed=1;assert(input(prev));step();assert(debug(0).state==XZ_XP_PLAYING);
 jog(0,-(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS);step();assert(!strcmp(view.notice,"TRACK 2 OF 5"));
 prev.pressed=0;assert(input(prev));touch.pressed=0;assert(input(touch));step();
 assert(!strcmp(view.deck[0].title,"Track B")&&debug(0).state==XZ_XP_PLAYING);
 xz_xp_destroy(p);p=NULL;assert(!xz_extra_order_live());
 /* No saved order: held + jog says so and moves nothing. */
 p=xz_xp_create(&env);assert(p);fake_route(521);step();load(0,1);
 next.pressed=1;assert(input(next));step();
 jog(0,XZ_XP_TRACK_SEARCH_STEP_TICKS);step();assert(!strcmp(view.notice,"NO SAVED TRACK ORDER / NEXT UNAVAILABLE"));
 assert(!strcmp(view.deck[0].title,"Track A"));
 next.pressed=0;assert(input(next));step();
 xz_xp_destroy(p);p=NULL;
 puts("PASS Super Fast Track Search: TRACK SEARCH held + jog steps the saved order and loads where the jog stops");
}
/* HOT CUE AUTO LOAD (manual p.55) as decks 1/2 follow it. The fixture's track 1 has rekordbox hot cues at pads A
   and H. Flagged in rekordbox, its cues load under rekordbox SETTING (the stock default, also before any value is
   published) except by track search; unflagged, only ON loads them; OFF loads none. HOT CUE CALL still reaches
   the stored cues when the pads load empty. */
static int flag_track_1=1;
static int autoload_resolve(int source,uint32_t id,uint64_t generation,struct xz_extra_track *out){
 int rc=order_resolve(source,id,generation,out);if(!rc&&id==1)out->autoload_hot_cues=flag_track_1;return rc;
}
static void test_hot_cue_auto_load(void){
 uint32_t ids[]={2,1};uint8_t kinds[]={1,1};
 for(int mode=-1;mode<=XZ_XP_HOT_CUE_AUTO_LOAD_LIBRARY;mode++)for(int flagged=0;flagged<2;flagged++)for(int search=0;search<2;search++){
  struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,autoload_resolve,0,0};
  p=xz_xp_create(&env);assert(p);fake_route(540);step();
  if(mode>=0)xz_xp_set_hot_cue_auto_load(p,mode);
  flag_track_1=flagged;
  struct xz_extra_order *order=xz_extra_order_create(1,42,ids,kinds,2,1);assert(order);
  struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_LOAD,1);e.load.source=1;e.load.media_generation=42;e.load.route_epoch=540;
  e.load.order=order;e.load.order_index=search?0:1;e.load.track_id=search?2:1;
  assert(input(e));xz_extra_order_release(order);step();
  if(search)press(0,XZ_EXTRA_IN_TRACK_NEXT); /* track 1 arrives by TRACK SEARCH */
  assert(!strcmp(view.deck[0].title,"Track A"));
  int effective=mode<0?XZ_XP_HOT_CUE_AUTO_LOAD_LIBRARY:mode;
  int up=effective==XZ_XP_HOT_CUE_AUTO_LOAD_ON||(effective==XZ_XP_HOT_CUE_AUTO_LOAD_LIBRARY&&flagged&&!search);
  assert(view.deck[0].hot_cue[0].set==up&&view.deck[0].hot_cue[7].set==up);
  if(!up){
   /* HOT CUE CALL (p.54): the stored cues are there to call up; pad A chosen, H left out. */
   assert(view.deck[0].pad_mode==XZ_EXTRA_PAD_HOT_CUE);
   struct xz_extra_deck_event mode_key=event(0,XZ_EXTRA_IN_PAD_MODE,1);mode_key.hot_cue=XZ_EXTRA_PAD_HOT_CUE;
   assert(input(mode_key));mode_key.pressed=0;assert(input(mode_key));step();
   assert(view.deck[0].pad_mode==XZ_EXTRA_PAD_CALL);
   struct xz_extra_deck_event pad=event(0,XZ_EXTRA_IN_HOT_CUE,1);pad.hot_cue=0;assert(input(pad));pad.pressed=0;assert(input(pad));step();
   mode_key.pressed=1;assert(input(mode_key));mode_key.pressed=0;assert(input(mode_key));step();
   assert(view.deck[0].pad_mode==XZ_EXTRA_PAD_HOT_CUE);
   assert(view.deck[0].hot_cue[0].set&&view.deck[0].hot_cue[0].ms==300&&!view.deck[0].hot_cue[7].set);
  }
  xz_xp_destroy(p);p=NULL;assert(!xz_extra_order_live());
 }
 flag_track_1=1;
 puts("PASS HOT CUE AUTO LOAD: OFF, ON and rekordbox SETTING (default) by track flag and track search; CALL reaches stored cues");
}
/* AUTO PLAY MODE (manual pp.40, 120): on, a track played to its end loads the next track of the browsed order
   and plays it from its start; off, or after the last track, the deck stays at the end. */
static void test_auto_play(void){
 uint32_t ids[]={1,2};uint8_t kinds[]={1,1};
 for(int on=0;on<2;on++){
  struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,order_resolve,0,0};
  p=xz_xp_create(&env);assert(p);fake_route(530+on);step();xz_xp_set_auto_play(p,on);
  struct xz_extra_order *order=xz_extra_order_create(1,42,ids,kinds,2,1);assert(order);
  struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_LOAD,1);e.load.source=1;e.load.track_id=1;
  e.load.media_generation=42;e.load.route_epoch=530+on;e.load.order=order;e.load.order_index=0;
  assert(input(e));xz_extra_order_release(order);step();assert(!strcmp(view.deck[0].title,"Track A"));
  press(0,XZ_EXTRA_IN_PLAY);
  for(int t=0;t<400&&debug(0).state==XZ_XP_PLAYING&&!strcmp(view.deck[0].title,"Track A");t++)advance(10);
  advance(30);
  if(!on){assert(!strcmp(view.deck[0].title,"Track A")&&debug(0).state==XZ_XP_ENDED);}
  else{
   assert(!strcmp(view.deck[0].title,"Track B")&&debug(0).state==XZ_XP_PLAYING&&debug(0).cue==0);
   uint64_t at=debug(0).position;advance(100);assert(debug(0).position>at);
   /* The last track of the order ends and stays ended. */
   for(int t=0;t<400&&debug(0).state==XZ_XP_PLAYING;t++)advance(10);
   advance(30);assert(!strcmp(view.deck[0].title,"Track B")&&debug(0).state==XZ_XP_ENDED);
   /* A paused jog to the end is not a track played to its end. */
   e.load.route_epoch=530+on;order=xz_extra_order_create(1,42,ids,kinds,2,1);assert(order);e.load.order=order;
   assert(input(e));xz_extra_order_release(order);step();assert(!strcmp(view.deck[0].title,"Track A"));
   jog(0,1000000);step();assert(debug(0).state==XZ_XP_ENDED);advance(50);assert(!strcmp(view.deck[0].title,"Track A"));
  }
  xz_xp_destroy(p);p=NULL;assert(!xz_extra_order_live());
 }
 puts("PASS AUTO PLAY MODE: next track of the browsed order plays from its start; off, last track or a jog to the end stays");
}
static void test_ordered_next(void){
 uint32_t ids[]={1,2,2,3};uint8_t kinds[]={1,1,1,1};
 for(int side=0;side<2;side++)for(int playing=0;playing<2;playing++){
  struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,order_resolve,0,0};
  p=xz_xp_create(&env);assert(p);fake_route(500);step();
  struct xz_extra_order *order=xz_extra_order_create(1,42,ids,kinds,4,1);assert(order);
  struct xz_extra_deck_event e=event(side,XZ_EXTRA_IN_LOAD,1);e.load.source=1;e.load.track_id=1;
  e.load.media_generation=42;e.load.route_epoch=500;e.load.order=order;e.load.order_index=0;
  assert(input(e));xz_extra_order_release(order);step();
  assert(xz_extra_order_live()==1);
  if(playing){struct xz_extra_deck_event ac=event(side,XZ_EXTRA_IN_AUTO_CUE,1);ac.shift=1;assert(input(ac));step();press(side,XZ_EXTRA_IN_PLAY);}
  f.capture[side]=1;f.captured_frames[side]=0;
  press(side,XZ_EXTRA_IN_TRACK_NEXT);
  assert(debug(side).source_rate==48000&&!strcmp(view.deck[side].title,"Track B"));
  assert(debug(side).state==(playing?XZ_XP_PLAYING:XZ_XP_CUED));
  if(playing){assert(f.captured_frames[side]>=32);for(int n=0;n<32;n++)assert(fabs(f.captured[side][n*2]-.5*sin(6.283185307179586*440*n/44100.0))<.001);}
  unsigned keep_flush=f.flushes[side];order_stale=1;
  press(side,XZ_EXTRA_IN_TRACK_NEXT);order_stale=0;
  assert(!strcmp(view.deck[side].title,"Track B")&&f.flushes[side]==keep_flush);
  /* Duplicate ID is a separate occurrence: NEXT must still be track 2. */
  unsigned duplicate_before=f.flushes[side];
  press(side,XZ_EXTRA_IN_TRACK_NEXT);assert(!strcmp(view.deck[side].title,"Track B")&&f.flushes[side]>duplicate_before);
  unsigned flush_before=f.flushes[side];uint64_t at=debug(side).position;
  press(side,XZ_EXTRA_IN_TRACK_NEXT); /* missing.wav: preserve current audio */
  assert(!strcmp(view.deck[side].title,"Track B")&&debug(side).position==at&&f.flushes[side]==flush_before);
  order_stale=1;press(side,XZ_EXTRA_IN_TRACK_NEXT);order_stale=0;
  assert(!strcmp(view.deck[side].title,"Track B")&&f.flushes[side]==flush_before);
  fake_route(501);step();press(side,XZ_EXTRA_IN_TRACK_NEXT);assert(!strcmp(view.deck[side].title,"Track B"));
  xz_xp_destroy(p);p=NULL;assert(!xz_extra_order_live());
 }
 /* End of list, missing context, rejected queue and shutdown ownership. */
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,order_resolve,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(510);step();load(0,1);press(0,XZ_EXTRA_IN_PLAY);
 unsigned before=f.flushes[0];press(0,XZ_EXTRA_IN_TRACK_NEXT);assert(f.flushes[0]==before&&debug(0).state==XZ_XP_PLAYING);
 struct xz_extra_order *o=xz_extra_order_create(1,42,ids,kinds,1,1);assert(o);
 struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_LOAD,1);e.load.source=1;e.load.track_id=1;e.load.media_generation=42;e.load.route_epoch=510;e.load.order=o;
 assert(input(e));step();xz_extra_order_release(o);before=f.flushes[0];press(0,XZ_EXTRA_IN_TRACK_NEXT);assert(f.flushes[0]==before);
 /* Queued loads hold their references until the queue is drained or destroyed. */
 o=xz_extra_order_create(1,42,ids,kinds,4,1);assert(o);e.load.order=o;
 for(unsigned q=0;q<XZ_XP_QUEUE;q++)assert(input(e));
 assert(!input(e));xz_extra_order_release(o);assert(xz_extra_order_live()==2);
 xz_xp_destroy(p);p=NULL;assert(!xz_extra_order_live());
 struct xz_extra_order *slots[XZ_EXTRA_ORDER_SLOTS];
 for(unsigned i=0;i<XZ_EXTRA_ORDER_SLOTS;i++){slots[i]=xz_extra_order_create(1,42,ids,kinds,4,1);assert(slots[i]);}
 assert(!xz_extra_order_create(1,42,ids,kinds,4,1));
 assert(!xz_extra_order_create(1,42,ids,kinds,XZ_EXTRA_ORDER_ROWS+1,1));
 for(unsigned i=0;i<XZ_EXTRA_ORDER_SLOTS;i++)xz_extra_order_release(slots[i]);assert(!xz_extra_order_live());
 puts("PASS ordered NEXT duplicate occurrence, both decks/states, unreadable/stale/route refusal and reference cleanup");
}

#ifdef XZ_XP_TEST_RENDER_HOOK
static void test_reconnect_during_render(void) {
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, NULL,0,0};
 for (int mode = 0; mode < 2; ++mode) {
  fake_route(100 + mode * 2);
  p = xz_xp_create(&env); assert(p); step();
  if (mode == 0) {
   hold_flush = 1; load(0, 1); hold_flush = 0;
   assert(input(event(0, XZ_EXTRA_IN_PLAY, 1)));
  } else {
   load(0, 1); press(0, XZ_EXTRA_IN_PLAY);
   /* Reconnect handling resumes paused at generation 1; PLAY needs no jump. */
   fake_route(200); step(); press(0, XZ_EXTRA_IN_PLAY);
  }
  unsigned before = f.submits[0], flushes = f.flushes[0];
  reconnect_on_render = 101 + mode * 2;
  if (mode == 0) step(); /* first transition after an initially busy flush */
  else { consume(0, 10000); step(); } /* ordinary render/submit */
  assert(!reconnect_on_render);
  assert(f.submits[0] == before && f.flushes[0] == flushes);
  assert(f.write[0] == 0 && f.queue_generation[0] == XZ_USB_INITIAL_GENERATION);
  step(); assert(debug(0).state == XZ_XP_CUED);
  assert(f.submits[0] == before && f.write[0] == 0);
  xz_xp_destroy(p); p = NULL;
 }
 puts("PASS reconnect during transition and ordinary render rejects old-route PCM");
}
#endif

static void test_threads(void) {
 owner_thread = pthread_self();
 threaded_clock = 1;
 __atomic_store_n(&stop_usb,0,__ATOMIC_RELEASE);
 memset(&f.submits, 0, sizeof f.submits);
 fake_route(3);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, NULL,0,0};
 env.worker_enter = worker_enter_test;
 p = xz_xp_create(&env); assert(p);
 xz_xp_step(p, 0); assert(!entered_worker[0] && !entered_worker[1]);
 assert(!xz_xp_start(p));
 pthread_t readers[2], u;
 for (int i = 0; i < 2; ++i) assert(!pthread_create(&readers[i], NULL, reader, NULL));
 assert(!pthread_create(&u, NULL, usb, NULL));
 struct xz_extra_deck_event e = event(0, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = 1;
 for (int i = 0; i < 24; ++i) {
  for (int d = 0; d < 2; ++d) {
   e.deck = d; e.load.track_id = (uint32_t)(1 + (i + d) % 2);
   while (!xz_xp_input(p, &e)) { struct timespec t = {0, 1000000}; nanosleep(&t, NULL); }
   struct xz_extra_deck_event play = event(d, XZ_EXTRA_IN_PLAY, 1);
   (void)xz_xp_input(p, &play);
   struct xz_extra_deck_event mt = event(d, XZ_EXTRA_IN_MASTER_TEMPO, 1);
   (void)xz_xp_input(p, &mt);
   struct xz_extra_deck_event pitch = event(d, XZ_EXTRA_IN_TEMPO, 1);
   pitch.tempo_position = (i & 1) ? 5000 : -5000;
   (void)xz_xp_input(p, &pitch);
   struct xz_extra_decks keys={0};xz_xp_read(p,&keys);
   struct xz_extra_deck_event key=event(d,XZ_EXTRA_IN_KEY,1);
   key.key=(struct xz_key_command){.kind=(i&1)?XZ_KEY_RESET:XZ_KEY_STEP,.step=1,.source_owner=keys.deck[d].key_state.owner};
   (void)xz_xp_input(p,&key);
  }
  struct timespec t = {0, 40000000}; nanosleep(&t, NULL);
 }
 struct timespec settle = {0, 300000000}; nanosleep(&settle, NULL);
 /* PLAY toggles and is ignored while a load is still reading, so whether a deck ends the sequence above playing
    depends on when each load finishes against the presses. On a slow host (qemu-arm on a CI runner) a deck often never
    plays at all: 0.7.0's code left one deck without a submit in 8 of 30 runs there, stale 0 in every run. Start each
    deck that has not submitted and is not playing, and give both up to 20 s to submit; every stale submit counts. */
 for (int w = 0; w < 100; ++w) {
  pthread_mutex_lock(&f.lock); unsigned submitted[2] = {f.submits[0], f.submits[1]}; pthread_mutex_unlock(&f.lock);
  if (submitted[0] && submitted[1]) break;
  struct xz_extra_decks now_decks = {0}; xz_xp_read(p, &now_decks);
  for (int d = 0; d < 2; ++d) if (!submitted[d] && !now_decks.deck[d].playing) {
   struct xz_extra_deck_event play = event(d, XZ_EXTRA_IN_PLAY, 1), release = event(d, XZ_EXTRA_IN_PLAY, 0);
   (void)xz_xp_input(p, &play); (void)xz_xp_input(p, &release);
  }
  struct timespec t = {0, 200000000}; nanosleep(&t, NULL);
 }
 __atomic_store_n(&stop_readers, 1, __ATOMIC_RELEASE);
 for (int i = 0; i < 2; ++i) pthread_join(readers[i], NULL);
 __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE);
 pthread_join(u, NULL);
 xz_xp_stop(p);
 assert(entered_worker[0] == 1 && entered_worker[1] == 1);
 assert(snapshots > 1000 && with_wave > 100 && with_b > 100 && f.submits[0] > 0 && f.submits[1] > 0 && f.stale == 0);
 struct xz_xp_debug d0, d1; xz_xp_debug(p, 0, &d0); xz_xp_debug(p, 1, &d1);
 assert(d0.state != XZ_XP_EMPTY && d0.state != XZ_XP_ERROR && d1.state != XZ_XP_EMPTY && d1.state != XZ_XP_ERROR);
 xz_xp_destroy(p); p = NULL;
}

#include "test_extra_player_recovery.h"
#include "test_extra_player_release.h"
#include "test_extra_player_trajectory.h"
#include "test_extra_player_held_controls.h"

#include "test_extra_player_completed_rate.h"
static void test_mods_jump(void){
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(9911);step();load(0,1);load(1,1);
 struct xz_performance_settings settings={.revision=7,.jump=xz_jump_defaults()};
 settings.jump.sizes[0]=1;settings.jump.sizes[4]=0;
 xz_xp_set_performance_settings(p,&settings);
 for(int deck=0;deck<2;deck++){
  struct xz_jump_snapshot snapshot;
  mode(deck,XZ_EXTRA_PAD_BEAT_JUMP,0);seek(deck,200);
  struct xz_extra_deck_event key=event(deck,XZ_EXTRA_IN_HOT_CUE,1);key.hot_cue=1;
  assert(input(key)); /* Captures +2, even if the settings change before the worker runs. */
  settings.jump.sizes[0]=0;settings.revision++;xz_xp_set_performance_settings(p,&settings);step();
  key.pressed=0;assert(input(key));step();assert(debug(deck).position==ms_frames(deck,1200));
  mode(deck,XZ_EXTRA_PAD_BEAT_JUMP,1);assert(view.deck[deck].pad_mode==XZ_EXTRA_PAD_BEAT_JUMP);
  assert(xz_xp_jump_snapshot(p,deck,&snapshot)&&snapshot.page==1&&snapshot.signed_beats[1]==1&&snapshot.signed_beats[7]==128);
  seek(deck,200);pad_key(deck,1,1);pad_key(deck,1,0);assert(debug(deck).position==ms_frames(deck,700));
  key.pressed=1;key.shift=1;assert(input(key));step();key.pressed=0;assert(input(key));step();
  assert(debug(deck).position==ms_frames(deck,700)); /* SHIFT pad is consumed without a jump. */
  mode(deck,XZ_EXTRA_PAD_BEAT_JUMP,0);settings.jump.enabled=0;settings.jump.sizes[0]=9;settings.revision++;
  xz_xp_set_performance_settings(p,&settings);
  assert(xz_xp_jump_snapshot(p,deck,&snapshot)&&snapshot.page==0&&snapshot.signed_beats[1]==1);
  seek(deck,770);pad_key(deck,1,1);pad_key(deck,1,0);assert(debug(deck).position==ms_frames(deck,1270));
  seek(deck,1700);pad_key(deck,7,1);pad_key(deck,7,0);
  assert(debug(deck).position==ms_frames(deck,1700)&&!strcmp(view.notice,"JUMP UNAVAILABLE: AFTER TRACK END"));
  seek(deck,200);pad_key(deck,0,1);pad_key(deck,0,0);
  assert(debug(deck).position==ms_frames(deck,200)&&!strcmp(view.notice,"JUMP UNAVAILABLE: BEFORE TRACK START"));
  settings.jump.enabled=1;settings.jump.sizes[0]=1;settings.revision++;xz_xp_set_performance_settings(p,&settings);
 }
 xz_xp_destroy(p);p=NULL;
 /* Variable intervals: 100,400,900,1600. 250ms is halfway through interval 0. */
 struct buf variable;file_start(&variable);uint32_t section=open_section(&variable,"PQTZ",24);
 u32(&variable,0);u32(&variable,0x80000);u32(&variable,4);
 int points[]={100,400,900,1600};for(int i=0;i<4;i++){u16(&variable,i+1);u16(&variable,12000);u32(&variable,(unsigned)points[i]);}
 close_section(&variable,section);file_end(&variable);write_file("ANLZ0000.DAT",&variable);
 p=xz_xp_create(&env);assert(p);fake_route(9912);step();load(0,1);mode(0,XZ_EXTRA_PAD_BEAT_JUMP,0);
 seek(0,250);pad_key(0,1,1);pad_key(0,1,0);assert(debug(0).position==ms_frames(0,650));
 pad_key(0,1,1);pad_key(0,1,0);assert(debug(0).position==ms_frames(0,1250));
 pad_key(0,0,1);pad_key(0,0,0);assert(debug(0).position==ms_frames(0,650));
 seek(0,50);pad_key(0,1,1);pad_key(0,1,0);assert(debug(0).position==ms_frames(0,350));
 seek(0,1700);pad_key(0,0,1);pad_key(0,0,0);assert(debug(0).position==ms_frames(0,1000));
 xz_xp_destroy(p);p=NULL;write_file("ANLZ0000.DAT",&dat);
 /* No grid: use BPM only; without BPM refuse instead of inventing 120 BPM. */
 p=xz_xp_create(&env);assert(p);fake_route(9913);step();load(0,4);load(1,2);
 mode(0,XZ_EXTRA_PAD_BEAT_JUMP,0);seek(0,300);pad_key(0,1,1);pad_key(0,1,0);assert(debug(0).position==ms_frames(0,800));
 mode(1,XZ_EXTRA_PAD_BEAT_JUMP,0);seek(1,300);pad_key(1,1,1);pad_key(1,1,0);
 assert(debug(1).position==ms_frames(1,800)); /* Undetected BPM uses the stock 120 BPM fallback. */
 xz_xp_destroy(p);p=NULL;
 puts("PASS MODS jump: both software decks, revision capture, pages, stock defaults, SHIFT, refusal, variable grid phase and edge extrapolation, BPM-only fallback");
}

static void test_mods_sync_gesture(void){
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(9914);step();load(0,1);load(1,1);
 for(int deck=0;deck<2;deck++){
  struct xz_extra_deck_event e=event(deck,XZ_EXTRA_IN_SYNC,1);e.shift=1;
  assert(!view.deck[deck].sync.requested);assert(input(e));step();
  assert(!view.deck[deck].sync.requested&&!strcmp(view.notice,"SET UP KEYS / KEY TARGET NOT CAPTURED"));
  e.shift=0;assert(input(e));step();assert(view.deck[deck].sync.requested);
  e.shift=1;assert(input(e));step();assert(view.deck[deck].sync.requested);
  e.shift=0;assert(input(e));step();assert(!view.deck[deck].sync.requested);
 }
 xz_xp_destroy(p);p=NULL;puts("PASS MODS SHIFT+SYNC leaves tempo sync unchanged on both software decks; plain SYNC toggles");
}

static void test_mods_cue(void){
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(9915);step();load(0,1);load(1,1);
 struct xz_performance_settings settings={.revision=21,.jump=xz_jump_defaults(),.gate=1,.smart=1};
 xz_xp_set_performance_settings(p,&settings);
 for(int deck=0;deck<2;deck++){
  mode(deck,XZ_EXTRA_PAD_HOT_CUE,1);mode(deck,XZ_EXTRA_PAD_BEAT_LOOP,0);mode(deck,XZ_EXTRA_PAD_HOT_CUE,0);
  pad_key(deck,0,1);assert(debug(deck).state==XZ_XP_PLAYING&&debug(deck).cue==ms_frames(deck,300));
  advance(30);pad_key(deck,0,0);
  assert(debug(deck).state==XZ_XP_CUED&&debug(deck).position==ms_frames(deck,300));
  pad_key(deck,0,1);pad_key(deck,7,1);pad_key(deck,0,0);assert(debug(deck).state==XZ_XP_PLAYING);
  pad_key(deck,7,0);assert(debug(deck).state==XZ_XP_CUED&&debug(deck).position==ms_frames(deck,1500));
  pad_key(deck,0,1);hold(deck,XZ_EXTRA_IN_PLAY,1);assert(debug(deck).state==XZ_XP_PLAYING);
  pad_key(deck,0,0);assert(debug(deck).state==XZ_XP_PLAYING);hold(deck,XZ_EXTRA_IN_PLAY,1);
  seek(deck,900);uint64_t before=debug(deck).cue;pad_key(deck,2,1);pad_key(deck,2,0);
  assert(debug(deck).cue==before&&debug(deck).state==XZ_XP_CUED); /* setting is not recall */
  struct xz_extra_deck_event clear=event(deck,XZ_EXTRA_IN_HOT_CUE,1);clear.hot_cue=2;clear.shift=1;
  assert(input(clear));step();clear.pressed=0;assert(input(clear));step();assert(debug(deck).cue==before);
  /* A queued press owns its settings, and its release survives disabling Gate. */
  struct xz_extra_deck_event key=event(deck,XZ_EXTRA_IN_HOT_CUE,1);key.hot_cue=0;assert(input(key));
  settings.gate=0;settings.revision++;xz_xp_set_performance_settings(p,&settings);step();
  key.pressed=0;assert(input(key));step();assert(debug(deck).state==XZ_XP_CUED&&debug(deck).position==ms_frames(deck,300));
  pad_key(deck,7,1);pad_key(deck,7,0);assert(debug(deck).state==XZ_XP_PLAYING&&debug(deck).cue==ms_frames(deck,1500));
  hold(deck,XZ_EXTRA_IN_PLAY,1);settings.gate=1;settings.revision++;xz_xp_set_performance_settings(p,&settings);
 }
 pad_key(0,0,1);load(0,2);pad_key(0,0,0);assert(debug(0).state==XZ_XP_CUED&&debug(0).position==0);
 xz_xp_destroy(p);p=NULL;puts("PASS MODS Gate/Smart Cue: both software decks, release return, overlapping pads, PLAY latch, recall-only follow, queued policy and load reset");
}

#include "audio/stem_media.h"
/* AUTO CUE LEVEL (manual p.117): 0.5 s silence, 0.5 s at -54 dBFS, then -30 dBFS. The first sound is found at each
   level's threshold: -78/-60 dB at 0.5 s, -48/-36 dB at 1 s; a level above all sound finds none. */
static void test_auto_cue_level(void){
 char path[600];snprintf(path,sizeof path,"%s/autocue.wav",fixtures);
 FILE *w=fopen(path,"wb");assert(w);
 const uint32_t rate=44100,frames=rate*2;
 uint32_t data=frames*4,riff=36+data,fmt=16,byte_rate=rate*4;uint16_t pcm=1,ch=2,align=4,bits=16;
 fwrite("RIFF",1,4,w);fwrite(&riff,4,1,w);fwrite("WAVEfmt ",1,8,w);fwrite(&fmt,4,1,w);fwrite(&pcm,2,1,w);fwrite(&ch,2,1,w);
 fwrite(&rate,4,1,w);fwrite(&byte_rate,4,1,w);fwrite(&align,2,1,w);fwrite(&bits,2,1,w);fwrite("data",1,4,w);fwrite(&data,4,1,w);
 for(uint32_t i=0;i<frames;i++){
  double a=i<rate/2?0:i<rate?pow(10,-54/20.0):pow(10,-30/20.0);
  int16_t s=(int16_t)lrint(32767*a*(i%2?1:-1));fwrite(&s,2,1,w);fwrite(&s,2,1,w);
 }
 fclose(w);
 struct xz_stem_media *m=xz_stem_media_open(path,0);assert(m);
 uint64_t n=xz_stem_media_frames(m);assert(n==frames);
 int64_t at78=xz_xp_first_sound(m,n,rate,-78),at60=xz_xp_first_sound(m,n,rate,-60),at48=xz_xp_first_sound(m,n,rate,-48),
         at36=xz_xp_first_sound(m,n,rate,-36),none=xz_xp_first_sound(m,n,rate,-6);
 xz_stem_media_close(m);
 assert(at78==rate/2&&at60==rate/2&&"AUTO_CUE_LEVEL_LOW");
 assert(at48==rate&&at36==rate&&"AUTO_CUE_LEVEL_HIGH");
 assert(none==-1&&"AUTO_CUE_LEVEL_NONE");
 printf("PASS AUTO CUE LEVEL: -78/-60 dB at %lld, -48/-36 dB at %lld frames, -6 dB none\n",(long long)at60,(long long)at48);
}
/* An AAC-LC M4A loads, plays, seeks and starts again on both decks at once; the M4A types the reader does not play are
   refused by name, on LOAD and on the next track, and the deck takes the track after them. */
static void test_m4a(void){
 wire_horizon=0;position_interval=position_noise=position_blocked=pump_turn_frames=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(1);step();master=0;
 for(int d=0;d<2;d++){load(d,5);assert(debug(d).state==XZ_XP_CUED&&debug(d).source_rate==44100&&view.deck[d].loaded);
  assert(view.deck[d].total_ms==55296*1000/44100);press(d,XZ_EXTRA_IN_PLAY);}
 advance(500);assert(debug(0).state==XZ_XP_PLAYING&&debug(1).state==XZ_XP_PLAYING);
 seek(0,100);advance(200);seek(1,700);advance(100);seek(0,0);advance(100);
 assert(debug(0).state==XZ_XP_PLAYING&&debug(1).state==XZ_XP_PLAYING);
 press(0,XZ_EXTRA_IN_PLAY);press(1,XZ_EXTRA_IN_PLAY);advance(30);
 static const char *const said[]={"ALAC NOT SUPPORTED ON DECK 3/4","HE-AAC NOT SUPPORTED ON DECK 3/4","AAC TYPE NOT SUPPORTED ON DECK 3/4"};
 for(uint32_t i=0;i<3;i++){uint32_t seq=view.notice_seq;load(0,6+i);expect_notice(said[i],&seq);
  assert(debug(0).state==XZ_XP_ERROR&&!view.deck[0].loaded);}
 load(0,5);assert(debug(0).state==XZ_XP_CUED);
 xz_xp_destroy(p);p=NULL;
 puts("PASS M4A: AAC-LC loads, plays and seeks on both decks; ALAC, HE-AAC and protected files are refused by name");
}
/* decks34 stream (fb1125/decks34): stock-parity fixes of decks 3/4 that show on the 2 s fixture. Track 1: beats at
   100/600/1100/1600 ms. The measurements with numbers are fb1125/decks34/host/probe34.c. */
static int32_t heard34(void){xz_xp_read(p,&view);return view.deck[0].elapsed_ms;}
static void until34(int32_t ms){for(int i=0;i<400&&heard34()<ms;i++)advance(10);assert(heard34()>=ms);}
static void test_decks34(void){
 wire_horizon=0;position_interval=position_noise=position_blocked=pump_turn_frames=0;threaded_clock=0;
 struct xz_xp_env env={{NULL,fake_link,fake_submit,fake_flush,fake_position,fake_transition},now_ms,resolve,master_bpm,NULL,NULL,0,0};
 p=xz_xp_create(&env);assert(p);fake_route(1);step();master=0;
 /* A3: SLIP on, RELOOP plays the loop over a running background; EXIT returns to it (p.58, p.61). */
 load(0,1);seek(0,250);press(0,XZ_EXTRA_IN_PLAY);until34(300);
 press(0,XZ_EXTRA_IN_LOOP_IN);until34(600);press(0,XZ_EXTRA_IN_LOOP_OUT);
 press(0,XZ_EXTRA_IN_RELOOP);press(0,XZ_EXTRA_IN_SLIP);
 until34(700);
 int32_t from=heard34();press(0,XZ_EXTRA_IN_RELOOP);assert(view.deck[0].loop.active&&view.deck[0].slip_active);
 advance(300);press(0,XZ_EXTRA_IN_RELOOP);advance(20);
 assert(!view.deck[0].loop.active&&abs(heard34()-(from+320))<=40);
 press(0,XZ_EXTRA_IN_SLIP);press(0,XZ_EXTRA_IN_PLAY);
 /* A4: QUANTIZE on, REV turns at the next beat (1100 ms), not at the press (p.42, p.116); a second press before
    it takes the turn back. */
 press(0,XZ_EXTRA_IN_QUANTIZE);assert(view.deck[0].quantize);
 seek(0,650);press(0,XZ_EXTRA_IN_PLAY);advance(100);
 press(0,XZ_EXTRA_IN_REVERSE);assert(!view.deck[0].reverse);
 int32_t top=0;while(!view.deck[0].reverse&&heard34()<1300){if(heard34()>top)top=heard34();advance(10);}
 if(heard34()>top)top=heard34();
 assert(view.deck[0].reverse&&top>=1070&&top<=1110);
 advance(100);assert(heard34()<1100&&heard34()>950);
 press(0,XZ_EXTRA_IN_REVERSE);press(0,XZ_EXTRA_IN_REVERSE);advance(600);   /* reserved, then taken back */
 assert(view.deck[0].reverse);
 press(0,XZ_EXTRA_IN_PLAY);press(0,XZ_EXTRA_IN_QUANTIZE);press(0,XZ_EXTRA_IN_REVERSE);assert(!view.deck[0].reverse);
 /* A9: paused inside a loop, 4/8BEAT halves the loop and SHIFT + 4/8BEAT doubles it; no memory point is called
    (track 1 has one at 500 ms), the position and the cue stay (p.49). */
 load(0,1);seek(0,1000);press(0,XZ_EXTRA_IN_PLAY);until34(1100);
 press(0,XZ_EXTRA_IN_LOOP_IN);until34(1900);press(0,XZ_EXTRA_IN_LOOP_OUT);
 advance(200);press(0,XZ_EXTRA_IN_PLAY);assert(!view.deck[0].playing&&view.deck[0].loop.active);
 int32_t pos=heard34(),cue=view.deck[0].cue_ms,in=view.deck[0].loop.in_ms,length=view.deck[0].loop.out_ms-in;
 press(0,XZ_EXTRA_IN_LOOP_4_8);
 assert(view.deck[0].loop.active&&view.deck[0].loop.in_ms==in&&abs(view.deck[0].loop.out_ms-in-length/2)<=1);
 assert(view.deck[0].cue_ms==cue&&!view.deck[0].playing&&(heard34()==pos||heard34()<in+length/2));
 {struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_LOOP_4_8,1);e.shift=1;assert(input(e));e.pressed=0;assert(input(e));step();}
 assert(view.deck[0].loop.active&&abs(view.deck[0].loop.out_ms-in-length)<=1&&view.deck[0].cue_ms==cue);
 /* D1: VINYL + SLIP, the platter held still 300 ms: on release playback goes on from the background (p.59). */
 load(0,1);press(0,XZ_EXTRA_IN_VINYL);press(0,XZ_EXTRA_IN_SLIP);seek(0,200);press(0,XZ_EXTRA_IN_PLAY);until34(400);
 int32_t touch=heard34();uint32_t touched=clock_ms;
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,1);assert(view.deck[0].slip_active);advance(300);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,0);advance(20);
 assert(view.deck[0].playing&&!view.deck[0].slip_active&&abs(heard34()-(touch+(int32_t)(clock_ms-touched)))<=30);
 press(0,XZ_EXTRA_IN_PLAY);advance(400);press(0,XZ_EXTRA_IN_SLIP);
 /* D2: VINYL, playing, platter held: a needle search moves the position and the deck stays held (p.63, p.43). */
 seek(0,300);press(0,XZ_EXTRA_IN_PLAY);until34(400);hold(0,XZ_EXTRA_IN_JOG_TOUCH,1);advance(30);
 seek(0,1500);advance(50);
 assert(debug(0).state==XZ_XP_SCRATCHING&&abs(to_ms_test(0,debug(0).position)-1500)<=10);
 hold(0,XZ_EXTRA_IN_JOG_TOUCH,0);advance(60);
 assert(view.deck[0].playing&&heard34()>=1500&&heard34()<1600);
 press(0,XZ_EXTRA_IN_PLAY);press(0,XZ_EXTRA_IN_VINYL);
 /* D3: synced to 126 BPM, the hand moves the held-back slider to +2 %; SYNC off keeps +5 %, a reload plays at +2 %
    (p.64). */
 load(0,1);press(0,XZ_EXTRA_IN_PLAY);master=12600;press(0,XZ_EXTRA_IN_SYNC);advance(30);
 assert(view.deck[0].sync.requested&&view.deck[0].tempo_x100==500);
 {struct xz_extra_deck_event slider=event(0,XZ_EXTRA_IN_TEMPO,1);slider.held=1;slider.tempo_position=XZ_EXTRA_TEMPO_SPAN/5;
  assert(input(slider));step();}
 advance(20);assert(view.deck[0].tempo_x100==500);
 press(0,XZ_EXTRA_IN_SYNC);advance(20);assert(!view.deck[0].sync.requested&&view.deck[0].tempo_x100==500);
 load(0,1);advance(20);assert(view.deck[0].tempo_x100==200&&fabs(debug(0).speed-1.02)<1e-9);
 master=0;press(0,XZ_EXTRA_IN_PLAY);
 /* D4: QUANTIZE on, a loop hot cue (600..1100 on pad C) pressed half a beat after 1100: it starts on the next beat
    (1600), from IN (p.116), not at the press. */
 load(0,1);press(0,XZ_EXTRA_IN_QUANTIZE);assert(view.deck[0].quantize);
 seek(0,550);press(0,XZ_EXTRA_IN_PLAY);until34(620);press(0,XZ_EXTRA_IN_LOOP_IN);until34(1080);press(0,XZ_EXTRA_IN_LOOP_OUT);
 assert(view.deck[0].loop.active&&view.deck[0].loop.in_ms==600&&view.deck[0].loop.out_ms==1100);
 {struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_HOT_CUE,1);e.hot_cue=2;assert(input(e));step();e.pressed=0;assert(input(e));step();}
 assert(view.deck[0].hot_cue[2].set&&view.deck[0].hot_cue[2].end_ms==1100);
 press(0,XZ_EXTRA_IN_RELOOP);seek(0,1300);advance(50);
 {struct xz_extra_deck_event e=event(0,XZ_EXTRA_IN_HOT_CUE,1);e.hot_cue=2;assert(input(e));step();e.pressed=0;assert(input(e));step();}
 assert(!view.deck[0].loop.active&&heard34()>1300);
 int32_t last=heard34();for(int i=0;i<40&&!view.deck[0].loop.active;i++){last=heard34();advance(10);}
 assert(view.deck[0].loop.active&&last>=1570&&last<=1600&&heard34()>=600&&heard34()<640);
 press(0,XZ_EXTRA_IN_PLAY);press(0,XZ_EXTRA_IN_QUANTIZE);
 /* D5: TEMPO RESET on a synced deck turns SYNC off and plays at the track's own speed (p.35, stock setTempoReset). */
 load(0,1);press(0,XZ_EXTRA_IN_PLAY);master=12600;press(0,XZ_EXTRA_IN_SYNC);advance(30);
 assert(view.deck[0].sync.requested&&view.deck[0].tempo_x100==500);
 press(0,XZ_EXTRA_IN_TEMPO_RESET);advance(20);
 assert(!view.deck[0].sync.requested&&view.deck[0].tempo_reset&&view.deck[0].tempo_x100==0&&fabs(debug(0).speed-1)<1e-9);
 press(0,XZ_EXTRA_IN_TEMPO_RESET);assert(!view.deck[0].tempo_reset);
 master=0;press(0,XZ_EXTRA_IN_PLAY);
 /* D6: synced far beyond the slider's range (120 BPM to 139.2: +16 % at +-10), SYNC off, TEMPO RESET on and off: the slider
    stands at +2 % of +-10, and that is the tempo at every range (stock). It was +16 %, and +160 % at WIDE. */
 load(0,1);press(0,XZ_EXTRA_IN_PLAY);while(view.deck[0].tempo_range!=10)press(0,XZ_EXTRA_IN_TEMPO_RANGE);
 {struct xz_extra_deck_event slider=event(0,XZ_EXTRA_IN_TEMPO,1);slider.tempo_position=XZ_EXTRA_TEMPO_SPAN/5;assert(input(slider));step();}
 advance(20);assert(view.deck[0].tempo_x100==200);
 master=13920;press(0,XZ_EXTRA_IN_SYNC);advance(30);assert(view.deck[0].sync.requested&&view.deck[0].tempo_x100==1600);
 press(0,XZ_EXTRA_IN_SYNC);advance(20);assert(!view.deck[0].sync.requested&&view.deck[0].tempo_x100==1600);
 press(0,XZ_EXTRA_IN_TEMPO_RESET);advance(20);assert(view.deck[0].tempo_x100==0);
 press(0,XZ_EXTRA_IN_TEMPO_RESET);advance(20);assert(view.deck[0].tempo_x100==200);
 press(0,XZ_EXTRA_IN_TEMPO_RANGE);advance(20);assert(view.deck[0].tempo_range==16&&view.deck[0].tempo_x100==320);
 press(0,XZ_EXTRA_IN_TEMPO_RANGE);advance(20);assert(view.deck[0].tempo_range==100&&view.deck[0].tempo_x100==2000&&fabs(debug(0).speed-1.2)<1e-9);
 while(view.deck[0].tempo_range!=10)press(0,XZ_EXTRA_IN_TEMPO_RANGE);
 master=0;press(0,XZ_EXTRA_IN_PLAY);
 xz_xp_destroy(p);p=NULL;
 puts("PASS decks34: RELOOP with SLIP; REV on the beat with QUANTIZE; 4/8BEAT in a paused loop; slip scratch; needle under a held platter; reload after SYNC off; loop hot cue on the beat; TEMPO RESET under SYNC, and after a tempo beyond the slider");
}

int main(int argc, char **argv) {
 assert(argc == 2 || argc == 3);
 assert(!pthread_mutex_init(&f.lock, NULL));
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]);
 snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 build_analysis();
 if(argc==3){if(!strcmp(argv[2],"held-controls"))return test_held_controls()?0:1;assert(!strcmp(argv[2],"controls-coast"));test_coast_control_interactions();return 0;}
 test_parsers();
 test_mods_jump();
 test_mods_sync_gesture();
 test_players();
 test_loop_and_range();
 test_vinyl();
 test_checked_resolver();
 test_completed_timeline();
 test_sync_coordinator();
 test_native_sync_cache();
 test_native_sync_rate_exact();
 test_native_phase_sync();
 test_sync_missing_sources();
 test_sync_nonzero_loop();
 test_sync_concurrent_groups();
 test_ordered_next();
 test_player_recovery();
 test_player_release();
 if(!test_player_trajectory())return 1;
#ifdef XZ_XP_TEST_RENDER_HOOK
 test_reconnect_during_render();
#endif
 test_threads();
 /* Last: the SYNC sparse-noise cases depend on the fake transport's per-side position-call phase. */
 test_controls();
 test_coast_control_interactions();
 if(!test_held_controls())return 1;
 test_stock_sync();
 test_native_master_handoff();
 test_quantize_parity();
 test_stock_parity_b();
 test_loop_exit_exact();
 test_super_fast_search();
 test_super_fast_track_search();
 test_auto_play();
 test_hot_cue_auto_load();
 test_auto_cue_level();
 test_m4a();
 test_completed_rate();
 test_mods_cue();
 test_decks34();
 printf("PASS anlz parsers; load/CUED, play/pause at heard, CUE set/sampler/back cue, hot cue store/jump/clear, "
        "tempo rate, jog bend decay and search, SYNC, MASTER TEMPO, SEEK, EOF, 44.1/48 kHz, load while playing, "
        "retire grace, resolver and read failures, route down, full queue, threaded snapshots (%lu)\n", snapshots);
 return 0;
}

