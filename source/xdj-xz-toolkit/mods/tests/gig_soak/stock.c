/* SPDX-License-Identifier: MIT */
/* The stock player of the gig soak (gig.h): enough of firmware 1.26 for the mods to run against. Its memory is a low
   mapping, so the 32-bit addresses in it are real ones and the stem hook reads its reader directly, as on the unit.
     audio thread   blocks of 256 frames for decks 1/2 through the mods' stem hook; the master into the recorder's ring
     loader thread  a LOAD: the record says "loading", then the reader's load and unload hooks run
     mount thread   udev's notices, the stick it works from, USB STOP and its umount calls
     recorder       RECTMP.WAV on the stick, renamed when the file closes, a new file after three hours of audio
     loopback       the CH3/CH4 USB transport of decks 3/4: takes blocks at the real rate and reports what it played */
#define _GNU_SOURCE
#include "gig.h"
#include "../../audio/runtime.h"
#include "../../audio/usb_transport/usb_transport.h"
#include "../../recorder_ring.h"
#include "../../recorder_state.h"
#include "../../runtime.h"
#include "../../sync_native.h"
#include "../../usb_release.h"
#include "../../usb_stock.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <unistd.h>

#define COUNT(f) __atomic_add_fetch(&counts.f, 1u, __ATOMIC_RELAXED)
static struct gig_stock_counts counts; /* atomics */
static int running;                    /* atomic */

/* ---- memory ---- */
#define READER_BYTES 0x140da08u
#define DECK_SPAN 0x1420000u
#define SCRATCH 0x10000u
#define REC_RING 8000000u
#define MAPPED (2u * DECK_SPAN + SCRATCH + REC_RING + 0x2000u)
#define ENGINE_CELL 0x010e9688u
#define READER_VPTR 0x003b8330u        /* common::PcmReader, audio/runtime.c PCM_READER_VPTR */
#define RING_SLOTS 0x300000u
static uint32_t low;                   /* where the mapping lies */
static uint32_t self_at(int d) { return low + (uint32_t)d * DECK_SPAN; }
static uint32_t reader_at(int d) { return self_at(d) + 0x100; }
static uint32_t impl_at(int d) { return self_at(d) + 0x1411000; }
static uint32_t scratch_at(void) { return low + 2 * DECK_SPAN; }
static uint32_t player_at(int d) { return scratch_at() + 0x1000 + (uint32_t)d * 0x200; }
static uint32_t file_at(int d) { return scratch_at() + 0x2000 + (uint32_t)d * 0x40; }
static uint32_t cues_at(int d) { return scratch_at() + 0x3000 + (uint32_t)d * 0x400; } /* nine cues of 68 bytes, the IN point at +0x24 */
static uint32_t rec_ring_at(void) { return scratch_at() + SCRATCH; }
static struct { uint32_t at, n; unsigned char *bytes; } region[8]; static unsigned regions; /* fixed before any thread runs */
void gig_memory_map(uint32_t address, uint32_t n) {
 CHECK(regions < 8); region[regions].at = address; region[regions].n = n; region[regions].bytes = calloc(1, n); CHECK(region[regions].bytes); regions++;
}
static unsigned char *place(uint32_t a, size_t n) {
 if (low && a >= low && (uint64_t)a + n <= (uint64_t)low + MAPPED) return (unsigned char *)(uintptr_t)a;
 for (unsigned i = 0; i < regions; i++) if (a >= region[i].at && (uint64_t)a + n <= (uint64_t)region[i].at + region[i].n) return region[i].bytes + (a - region[i].at);
 return NULL;
}
/* Other threads read this memory while stock writes it, as on the unit: every access is atomic, words as words. */
int xz_read_memory(uint32_t a, void *out, size_t n) {
 const unsigned char *p = place(a, n); unsigned char *o = out;
 if (!p) return gig_rec_code(a, out, n);
 while (n) {
  if (!((uintptr_t)p & 3u) && n >= 4) { uint32_t w = __atomic_load_n((const uint32_t *)(const void *)p, __ATOMIC_RELAXED); memcpy(o, &w, 4); p += 4; o += 4; n -= 4; }
  else { *o++ = __atomic_load_n(p++, __ATOMIC_RELAXED); n--; }
 }
 return 0;
}
void gig_memory_put(uint32_t a, uint32_t v) { unsigned char *p = place(a, 4); CHECK(p && !((uintptr_t)p & 3u)); __atomic_store_n((uint32_t *)(void *)p, v, __ATOMIC_RELAXED); }
void gig_memory_bytes(uint32_t a, const void *bytes, size_t n) {
 unsigned char *p = place(a, n); CHECK(p);
 for (size_t i = 0; i < n; i++) __atomic_store_n(p + i, ((const unsigned char *)bytes)[i], __ATOMIC_RELAXED);
}
#define RECORD(d) (0x2247cacu + 0x1610u + (uint32_t)(d) * 0x60u)
static void record(int d, uint32_t state, uint8_t kind, uint32_t id) {
 unsigned char head[4] = {0, kind, 1, 0};
 gig_memory_put(RECORD(d), state); gig_memory_bytes(RECORD(d) + 8, head, 4); gig_memory_put(RECORD(d) + 12, id);
}

/* ---- hooks the mods arm ---- */
static int (*hook_load)(void *, const void *); static void (*hook_unload)(void *); static uint32_t (*hook_stream)(void *, int32_t, void *, uint32_t);
static struct deck {
 int audible, busy;                    /* atomics: the audio thread may read it; it is in a block of it */
 int playing;                          /* atomic */
 uint32_t frame, frames, serial;       /* atomics */
 int state, port, stick; uint32_t id;  /* under lock: 0 empty, 1 loading, 2 loaded */
 int pending; uint8_t kind; uint32_t wanted;
} deck[2];
static int master;                     /* atomic */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; /* a leaf: nothing of the mods is called under it */
static int stock_load(void *reader, const void *track) {
 int d = (uint32_t)(uintptr_t)reader == reader_at(1);
 gig_memory_bytes(impl_at(d), track, strlen(track) + 1);
 uint32_t frames = __atomic_load_n(&deck[d].frames, __ATOMIC_ACQUIRE);
 gig_memory_put(file_at(d) + 0x14, frames); gig_memory_put(file_at(d) + 0x18, 44100);
 unsigned char one = 1; gig_memory_bytes(reader_at(d) + 0x9c, &one, 1); gig_memory_bytes(reader_at(d) + 0x69, &one, 1);
 return 0;
}
/* The current cue (0) or hot cue A to H; frame -1 clears it. */
void gig_stock_cue(int d, unsigned cue, int32_t frame) { CHECK((unsigned)d < 2 && cue < 9); gig_memory_put(cues_at(d) + cue * 68u + 0x24u, (uint32_t)frame); }
static void stock_unload(void *reader) {
 unsigned char none = 0; uint32_t r = (uint32_t)(uintptr_t)reader;
 gig_memory_bytes(r + 0x9c, &none, 1); gig_memory_bytes(r + 0x69, &none, 1);
}
static uint32_t stock_stream(void *self, int32_t position, void *buffer, uint32_t frames) {
 (void)self; float *pcm = buffer;
 for (uint32_t i = 0; i < frames; i++) pcm[i * 2] = pcm[i * 2 + 1] = (float)((position + (int32_t)i) % 441) / 882.0f;
 return frames;
}
int xz_hook_arm(uint32_t address, const unsigned char guard[8], void *replacement, void **original) {
 (void)guard;
 switch (address) {
 case 0x34ba0: *original = (void *)stock_load; hook_load = (int (*)(void *, const void *))replacement; return 0;
 case 0x348dc: *original = (void *)stock_unload; hook_unload = (void (*)(void *))replacement; return 0;
 case 0x8fd5c: *original = (void *)stock_stream; hook_stream = (uint32_t (*)(void *, int32_t, void *, uint32_t))replacement; return 0;
 }
 return -1;
}
/* ram/runtime.c (RAM copies of decks 1/2) hands stock's own decoder another file descriptor; it has its suite. */
struct xz126_deck_source;
void xz_ram_bind(int d, const struct xz126_deck_source *source); void xz_ram_bind(int d, const struct xz126_deck_source *source) { (void)d; (void)source; }
void xz_ram_invalidate(int d); void xz_ram_invalidate(int d) { (void)d; }

/* ---- decks 1/2 ---- */
static void silence(int d) {
 __atomic_store_n(&deck[d].audible, 0, __ATOMIC_SEQ_CST); __atomic_store_n(&deck[d].playing, 0, __ATOMIC_RELEASE);
 while (__atomic_load_n(&deck[d].busy, __ATOMIC_SEQ_CST)) gig_nap(1);
}
static pthread_mutex_t reader_lock[2] = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER}; /* one load or unload of a reader at a time */
void gig_stock_unload(int d) {
 pthread_mutex_lock(&reader_lock[d]);
 pthread_mutex_lock(&lock); int held = deck[d].state; deck[d].state = 0; deck[d].id = 0; deck[d].stick = -1; pthread_mutex_unlock(&lock);
 if (held) { silence(d); hook_unload((void *)(uintptr_t)reader_at(d)); record(d, 1, 0, 0); }
 pthread_mutex_unlock(&reader_lock[d]);
}
/* Stock's CmnFunc load request, called by the mods at its own address (a trampoline). 1: posted. */
int gig_stock_load(int d, const unsigned char id[8], int kind) {
 uint32_t track; memcpy(&track, id + 4, 4);
 CHECK((unsigned)d < 2 && kind == 2 && (id[1] == 2 || id[1] == 3) && id[2] == 1 && track);
 pthread_mutex_lock(&lock);
 int take = !deck[d].pending && deck[d].state != 1;
 if (take) { deck[d].pending = 1; deck[d].kind = id[1]; deck[d].wanted = track; }
 pthread_mutex_unlock(&lock);
 if (take) record(d, 7, id[1], 0);
 return take;
}
static int selected_stick(int port);
static int stop_asked[2], stopping[2]; /* atomics */
/* No load and no recording begins on a USB that stops: until 2026-12-29 they did here, and now and then one of them kept the
   stick busy to the end of the stop, which looked like a file of the mods. */
static int usable_stick(int port) { return __atomic_load_n(&stopping[port], __ATOMIC_SEQ_CST) ? -1 : selected_stick(port); }
static const struct gig_track *track_of(int stick, uint32_t id) {
 const struct gig_stick *s = &gig_stick[stick];
 for (unsigned i = id && id <= s->tracks ? id - 1 : 0; i < s->tracks; i++) if (s->track[i].id == id) return &s->track[i];
 return NULL;
}
static void *loader_main(void *arg) {
 int d = (int)(intptr_t)arg; gig_thread_seed(20u + (uint32_t)d);
 while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
  pthread_mutex_lock(&lock);
  int go = deck[d].pending; uint8_t kind = deck[d].kind; uint32_t id = deck[d].wanted;
  if (go) { deck[d].pending = 0; deck[d].state = 1; }
  pthread_mutex_unlock(&lock);
  if (!go) { gig_nap(5); continue; }
  pthread_mutex_lock(&reader_lock[d]);
  silence(d); hook_unload((void *)(uintptr_t)reader_at(d));
  gig_nap(60 + gig_below(200));
  int port = kind - 2, stick = usable_stick(port);
  const struct gig_track *t = stick >= 0 ? track_of(stick, id) : NULL;
  char path[1100]; int ok = 0;
  if (t && snprintf(path, sizeof path, "%s%s", gig_stick[stick].mount, t->path) < 1024) {
   int fd = open(path, O_RDONLY | O_CLOEXEC); ok = fd >= 0; if (ok) close(fd);
  }
  if (ok) {
   __atomic_store_n(&deck[d].frames, 24u * 44100u, __ATOMIC_RELEASE); __atomic_store_n(&deck[d].frame, 0, __ATOMIC_RELEASE);
   ok = !hook_load((void *)(uintptr_t)reader_at(d), path);
  }
  pthread_mutex_lock(&lock);
  deck[d].state = ok ? 2 : 0; deck[d].id = ok ? id : 0; deck[d].port = port; deck[d].stick = ok ? stick : -1;
  pthread_mutex_unlock(&lock);
  if (ok) {
   __atomic_add_fetch(&deck[d].serial, 1, __ATOMIC_ACQ_REL); COUNT(loads);
   record(d, 2, kind, id); __atomic_store_n(&deck[d].audible, 1, __ATOMIC_SEQ_CST);
   __atomic_store_n(&deck[d].playing, (gig_random() & 3u) != 0, __ATOMIC_RELEASE);
  } else record(d, 1, 0, 0);
  pthread_mutex_unlock(&reader_lock[d]);
 }
 return NULL;
}
void gig_stock_press(int d) { if (__atomic_load_n(&deck[d].audible, __ATOMIC_ACQUIRE)) __atomic_store_n(&deck[d].playing, !__atomic_load_n(&deck[d].playing, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE); }
void gig_stock_seek(int d, int32_t ms) { __atomic_store_n(&deck[d].frame, (uint32_t)((int64_t)ms * 44100 / 1000), __ATOMIC_RELEASE); }
void gig_stock_master(int d) { __atomic_store_n(&master, d, __ATOMIC_RELEASE); }
int gig_stock_loaded(int d, uint32_t *id) { pthread_mutex_lock(&lock); int is = deck[d].state == 2; if (id) *id = deck[d].id; pthread_mutex_unlock(&lock); return is; }
/* The native master's clock, as sync_native.c would read it out of the player. */
int gig_native_clock(xz_sync_native_read_fn read, void *read_context, xz_sync_native_now_us now, void *clock_context, int other, struct xz_sync_native_snapshot *out);
int gig_native_clock(xz_sync_native_read_fn read, void *read_context, xz_sync_native_now_us now, void *clock_context, int other, struct xz_sync_native_snapshot *out) {
 (void)read; (void)read_context; (void)other;
 int m = __atomic_load_n(&master, __ATOMIC_ACQUIRE); struct deck *k = &deck[m];
 memset(out, 0, sizeof *out); out->read_count = 1;
 for (int i = 0; i < 2; i++) if (__atomic_load_n(&deck[i].playing, __ATOMIC_ACQUIRE)) out->playing_native_mask |= 1u << i;
 if (!__atomic_load_n(&k->audible, __ATOMIC_ACQUIRE)) { out->native_deck = -1; out->master_id = -1; out->reason = XZ_SYNC_NATIVE_MASTER_UNAVAILABLE; return 0; }
 uint32_t frame = __atomic_load_n(&k->frame, __ATOMIC_ACQUIRE);
 out->available = out->phase_available = 1; out->native_deck = out->master_id = m;
 out->track_identity = __atomic_load_n(&k->serial, __ATOMIC_ACQUIRE) * 2u + (uint32_t)m + 1u;
 out->position_frames = frame; out->position_ms = (uint32_t)((uint64_t)frame * 1000 / 44100);
 out->captured_us = out->earliest_us = out->latest_us = now(clock_context); out->captured_ms = (uint32_t)(out->captured_us / 1000u);
 out->uncertainty_us = 100; out->bpm = out->nominal_bpm = 120; out->speed = 1;
 out->bar_phase = (float)fmod((out->position_ms + 1900.0) / 2000.0, 1.0);
 out->playing = __atomic_load_n(&k->playing, __ATOMIC_ACQUIRE);
 out->evidence = XZ_SYNC_NATIVE_MASTER_OBSERVED | XZ_SYNC_NATIVE_TRACK_OBSERVED | XZ_SYNC_NATIVE_OTHER_READ;
 return 1;
}

static int recording_now;              /* atomic */
static void *audio_main(void *unused) {
 (void)unused; static float pcm[2][512]; uint32_t rec = 0; uint64_t due = gig_us();
 while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
  for (int d = 0; d < 2; d++) {
   struct deck *k = &deck[d];
   __atomic_store_n(&k->busy, 1, __ATOMIC_SEQ_CST);
   if (__atomic_load_n(&k->audible, __ATOMIC_SEQ_CST)) {
    uint32_t frame = __atomic_load_n(&k->frame, __ATOMIC_ACQUIRE), frames = __atomic_load_n(&k->frames, __ATOMIC_ACQUIRE), r = reader_at(d);
    if (frame + 512 >= frames) { __atomic_compare_exchange_n(&k->frame, &frame, 0u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE); frame = 0; }
    /* The decoder's ring around the playhead; slot 0 holds frame 0 throughout. */
    gig_memory_put(r + 0x6c, frame); gig_memory_put(r + 0x74, frame % RING_SLOTS);
    gig_memory_put(r + 0x84, frames - frame < 200000 ? frames - frame : 200000); gig_memory_put(r + 0x88, frame < 100000 ? frame : 100000);
    hook_stream((void *)(uintptr_t)self_at(d), (int32_t)frame, pcm[d], 256);
    for (int i = 0; i < 512; i++) if (!isfinite(pcm[d][i]) || fabsf(pcm[d][i]) > 8) FAIL("deck %d: sample %d of the block at %u is %f", d + 1, i, frame, (double)pcm[d][i]);
    if (__atomic_load_n(&k->playing, __ATOMIC_ACQUIRE)) __atomic_compare_exchange_n(&k->frame, &frame, frame + 256, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    __atomic_add_fetch(&counts.audio_blocks, 1u, __ATOMIC_RELAXED);
   }
   __atomic_store_n(&k->busy, 0, __ATOMIC_SEQ_CST);
  }
  if (__atomic_load_n(&recording_now, __ATOMIC_ACQUIRE)) for (int i = 0; i < 256; i++, rec = (rec + 1) % (REC_RING / 8)) {
   uint32_t bits; memcpy(&bits, &pcm[0][i * 2], 4); gig_memory_put(rec_ring_at() + rec * 8, bits); gig_memory_put(rec_ring_at() + rec * 8 + 4, bits);
  }
  due += 5805; uint64_t now = gig_us();
  if (due > now) { struct timespec t = {0, (long)(due - now) * 1000L}; nanosleep(&t, NULL); } else due = now;
 }
 return NULL;
}

/* ---- MASTER REC ---- */
static int rec_want, rec_mark;         /* atomics */
static char rec_path[256];             /* under lock while recording */
static void rec_name(char *out, size_t cap, const char *mount, int number) { snprintf(out, cap, "%s/PIONEER REC/REC%03d.WAV", mount, number); }
static void *rec_main(void *unused) {
 (void)unused; gig_thread_seed(31);
 FILE *f = NULL; char tmp[256] = "", path[256] = ""; double frames = 0; int number = 0; uint64_t at = gig_us();
 while (__atomic_load_n(&running, __ATOMIC_ACQUIRE) || f) {
  int want = __atomic_load_n(&rec_want, __ATOMIC_ACQUIRE) && __atomic_load_n(&running, __ATOMIC_ACQUIRE);
  uint64_t now = gig_us(); double seconds = (double)(now - at) / 1e6 * gig_speed; at = now;
  if (want && !f) {
   int port = usable_stick(0) >= 0 ? 0 : 1, stick = usable_stick(port);
   if (stick >= 0) {
    snprintf(tmp, sizeof tmp, "%s/PIONEER REC/RECTMP.WAV", gig_stick[stick].mount);
    f = fopen(tmp, "wb");
    if (f && usable_stick(port) != stick) { fclose(f); f = NULL; }
    if (f) {
     rec_name(path, sizeof path, gig_stick[stick].mount, number = number % 990 + 1); frames = 0; COUNT(recordings);
     pthread_mutex_lock(&lock); snprintf(rec_path, sizeof rec_path, "%s", path); pthread_mutex_unlock(&lock);
     gig_rec_set(1, number, 0, path); __atomic_store_n(&recording_now, 1, __ATOMIC_RELEASE);
    }
   }
   if (!f) __atomic_store_n(&rec_want, 0, __ATOMIC_RELEASE);
  } else if (f) {
   static const char piece[2048]; frames += seconds * 44100;
   int bad = fwrite(piece, 1, sizeof piece, f) != sizeof piece || fflush(f) || access(tmp, F_OK);
   int split = frames >= XZ126_REC_MAX_FILE_FRAMES || __atomic_exchange_n(&rec_mark, 0, __ATOMIC_ACQ_REL);
   if (bad || !want || split) {
    fclose(f); f = NULL;
    if (!bad) (void)rename(tmp, path); else COUNT(rec_lost);
    if (split && want && !bad && (f = fopen(tmp, "wb"))) {
     char *slash = strstr(path, "/PIONEER REC/"); CHECK(slash); *slash = 0;
     char mount[64]; snprintf(mount, sizeof mount, "%.60s", path); frames = 0; COUNT(splits);
     rec_name(path, sizeof path, mount, number = number % 990 + 1); gig_rec_set(1, number, 0, path); xz_recorder_note_result(4);
     pthread_mutex_lock(&lock); snprintf(rec_path, sizeof rec_path, "%s", path); pthread_mutex_unlock(&lock);
    } else {
     if (f) { fclose(f); f = NULL; }
     gig_rec_set(0, number, 0, path); xz_recorder_note_result(bad ? -3 : 3);
     __atomic_store_n(&rec_want, 0, __ATOMIC_RELEASE); __atomic_store_n(&recording_now, 0, __ATOMIC_RELEASE);
    }
   } else gig_rec_set(1, number, (uint32_t)frames, path);
  }
  gig_nap(20);
 }
 return NULL;
}
void gig_rec_press(int on) { __atomic_store_n(&rec_want, on, __ATOMIC_RELEASE); }
void gig_rec_track_mark(void) { __atomic_store_n(&rec_mark, 1, __ATOMIC_RELEASE); }
int gig_recording(void) { return __atomic_load_n(&recording_now, __ATOMIC_ACQUIRE); }
static void rec_stop_for(int port) {
 char here[32]; snprintf(here, sizeof here, "/media/usb%d/", port + 1);
 pthread_mutex_lock(&lock); int mine = !strncmp(rec_path, here, strlen(here)); pthread_mutex_unlock(&lock);
 if (!mine || !gig_recording()) return;
 gig_rec_press(0);
 for (int i = 0; i < 1000 && gig_recording(); i++) gig_nap(5);
}

/* ---- which stick stock works from (usb_stock.h) ---- */
static struct xz_usb_stock_port port_state[2]; static int port_stick[2] = {-1, -1}; /* under lock */
static int selected_stick(int port) { pthread_mutex_lock(&lock); int s = port_stick[port]; pthread_mutex_unlock(&lock); return s; }
int gig_stock_selected(int port) { return selected_stick(port); }
int xz_usb_stock_port(xz_usb_stock_read read, void *ctx, int port, struct xz_usb_stock_port *out) { /* usb_stock.c's own reads stock's objects */
 (void)ctx; CHECK(read && (unsigned)port < 2);
 pthread_mutex_lock(&lock); *out = port_state[port]; pthread_mutex_unlock(&lock);
 return out->known;
}
static void take_locked(int port) {
 struct xz_usb_stock_port *p = &port_state[port];
 if (p->selected[0] || !p->listed || p->listed > XZ_USB_STOCK_LIST_MAX) return;
 int k = 0; for (int i = p->listed - 1; i >= 0; i--) if (p->list[i].library) k = i;
 memcpy(p->selected, p->list[k].path, sizeof p->selected); p->idle = 0; port_stick[port] = gig_stick_of(p->selected);
}
static void drop_locked(int port, const char *path) {
 struct xz_usb_stock_port *p = &port_state[port]; int k = 0;
 for (int i = 0; i < p->listed; i++) if (strcmp(p->list[i].path, path)) p->list[k++] = p->list[i];
 p->listed = k;
}
static void unload_port(int port) {
 for (int d = 0; d < 2; d++) { pthread_mutex_lock(&lock); int mine = deck[d].state == 2 && deck[d].port == port; pthread_mutex_unlock(&lock); if (mine) gig_stock_unload(d); }
}
static void notice_taken(char *text) {
 char *path = strchr(text, ' '); CHECK(path); *path++ = 0;
 int port = !strncmp(path, "/media/usb2/", 12), i = gig_stick_of(path); CHECK(i >= 0);
 pthread_mutex_lock(&lock);
 struct xz_usb_stock_port *p = &port_state[port];
 if (!strcmp(text, "mount")) {
  int known = 0; for (int k = 0; k < p->listed; k++) known |= !strcmp(p->list[k].path, path);
  if (known) COUNT(takeovers); /* the mods asked it to take a sibling */
  else if (p->listed < (int)(sizeof p->list / sizeof *p->list)) { snprintf(p->list[p->listed].path, sizeof p->list[0].path, "%s", path); p->list[p->listed++].library = gig_stick[i].tracks != 0; }
  take_locked(port);
  pthread_mutex_unlock(&lock);
  return;
 }
 CHECK(!strcmp(text, "umount"));
 int was = !strcmp(p->selected, path);
 drop_locked(port, path);
 pthread_mutex_unlock(&lock);
 if (!was) return;
 xz_usb_release_stick_gone(port + 1, path, 1);
 gig_nap(gig_below(120)); /* the emergency loop, then the decks let go */
 unload_port(port);
 pthread_mutex_lock(&lock); p->selected[0] = 0; p->idle = 1; port_stick[port] = -1; pthread_mutex_unlock(&lock);
}
/* USB STOP: decks, recorder and database let go, then every partition of the port is unmounted; what refuses is
   detached (ten seconds later on the unit). */
static void usb_stop(int port) {
 COUNT(stops);
 rec_stop_for(port);
 xz_usb_release_begin(port + 1);
 for (int d = 0; d < 2; d++) { pthread_mutex_lock(&reader_lock[d]); pthread_mutex_unlock(&reader_lock[d]); } /* a load that had begun */
 unload_port(port);
 for (int i = 0; i < GIG_STICKS; i++) if (gig_stick[i].port == port && gig_mounted(i)) {
  int rc = umount(gig_stick[i].mount);
  if (rc && gig_mounted(i)) { gig_nap(1500); if (umount2(gig_stick[i].mount, MNT_DETACH) == 0) COUNT(stops_forced); }
  pthread_mutex_lock(&lock); drop_locked(port, gig_stick[i].mount); pthread_mutex_unlock(&lock);
 }
 pthread_mutex_lock(&lock); port_state[port].selected[0] = 0; port_state[port].idle = 1; port_state[port].listed = 0; port_stick[port] = -1; pthread_mutex_unlock(&lock);
}
static void *mount_main(void *unused) {
 (void)unused; gig_thread_seed(32); int fd = gig_notice_fd();
 while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
  char text[256]; struct pollfd p = {fd, POLLIN, 0};
  if (poll(&p, 1, 20) > 0) { ssize_t n = recv(fd, text, sizeof text - 1, MSG_DONTWAIT); if (n > 0) { text[n] = 0; notice_taken(text); } }
  for (int port = 0; port < 2; port++) if (__atomic_load_n(&stop_asked[port], __ATOMIC_ACQUIRE)) {
   __atomic_store_n(&stopping[port], 1, __ATOMIC_SEQ_CST); usb_stop(port);
   __atomic_store_n(&stop_asked[port], 0, __ATOMIC_RELEASE); __atomic_store_n(&stopping[port], 0, __ATOMIC_RELEASE);
  }
 }
 return NULL;
}
void gig_stock_stop_usb(int port) { __atomic_store_n(&stop_asked[port], 1, __ATOMIC_RELEASE); }
int gig_stock_stopping(int port) { return __atomic_load_n(&stop_asked[port], __ATOMIC_ACQUIRE) || __atomic_load_n(&stopping[port], __ATOMIC_ACQUIRE); }

/* ---- the loopback cable: decks 3/4's USB transport, played at the real rate ---- */
#define BLOCKS 64
struct xz_usb_transport {
 struct { uint32_t generation, frames; uint64_t after; } q[2][BLOCKS];
 unsigned r[2], w[2]; uint32_t generation[2]; double credit[2], wire; uint64_t at_us; xz_usb_deck_position at[2];
};
static pthread_mutex_t wire_lock = PTHREAD_MUTEX_INITIALIZER; static int cable = 1, open_transports; /* cable atomic */
void gig_cable(int in) { __atomic_store_n(&cable, in, __ATOMIC_RELEASE); }
int gig_transports(void) { return __atomic_load_n(&open_transports, __ATOMIC_ACQUIRE); }
static void play_out(xz_usb_transport *t) {
 uint64_t now = gig_us(); double frames = (double)(now - t->at_us) * .0441; t->at_us = now; t->wire += frames;
 for (int d = 0; d < 2; d++) {
  xz_usb_deck_position *p = &t->at[d];
  if (p->applied_generation != t->generation[d]) { memset(p, 0, sizeof *p); p->applied_generation = t->generation[d]; t->credit[d] = 0; }
  t->credit[d] += frames;
  while (t->r[d] != t->w[d]) {
   unsigned i = t->r[d] % BLOCKS;
   if (t->q[d][i].generation != t->generation[d]) { t->r[d]++; continue; }
   if (t->credit[d] < t->q[d][i].frames) break;
   t->credit[d] -= t->q[d][i].frames; t->r[d]++;
   p->staged_frames += t->q[d][i].frames; p->completed_frames += t->q[d][i].frames;
   __atomic_add_fetch(&counts.usb_frames, t->q[d][i].frames, __ATOMIC_RELAXED);
   p->source_after_staged = p->source_after_completed = t->q[d][i].after; p->source_valid = 3;
   p->source_staged_output_frames = p->source_completed_output_frames = p->completed_frames;
   p->source_staged_wire_frame = p->source_completed_wire_frame = (uint64_t)(t->wire - t->credit[d] + .00001);
  }
  if (t->r[d] == t->w[d]) { p->underrun_frames += (uint64_t)t->credit[d]; t->credit[d] = 0; }
 }
}
static int side(xz_usb_deck d) { return d == XZ_USB_DECK_4; }
xz_usb_result xz_usb_transport_open(const char *node, xz_usb_transport **out) {
 (void)node; if (!__atomic_load_n(&cable, __ATOMIC_ACQUIRE)) return XZ_USB_BUSY;
 xz_usb_transport *t = calloc(1, sizeof *t); CHECK(t);
 t->generation[0] = t->generation[1] = t->at[0].applied_generation = t->at[1].applied_generation = XZ_USB_INITIAL_GENERATION; t->at_us = gig_us();
 CHECK(__atomic_add_fetch(&open_transports, 1, __ATOMIC_ACQ_REL) == 1); COUNT(transports); *out = t;
 return XZ_USB_OK;
}
xz_usb_result xz_usb_transport_close(xz_usb_transport **io) {
 if (*io) { free(*io); *io = NULL; __atomic_sub_fetch(&open_transports, 1, __ATOMIC_ACQ_REL); }
 return XZ_USB_OK;
}
static xz_usb_result queue(xz_usb_transport *t, int d, uint32_t g, const float *pcm, uint32_t n, uint64_t after) {
 if (g != t->generation[d]) return XZ_USB_STALE;
 if (t->w[d] - t->r[d] >= BLOCKS) return XZ_USB_AGAIN;
 CHECK(n && n <= XZ_USB_BLOCK_FRAMES);
 for (uint32_t i = 0; i < n * 2; i++) if (!isfinite(pcm[i]) || fabsf(pcm[i]) > 1) FAIL("deck %d gave the mixer %f", d + 3, (double)pcm[i]);
 unsigned i = t->w[d]++ % BLOCKS; t->q[d][i].generation = g; t->q[d][i].frames = n; t->q[d][i].after = after;
 return XZ_USB_OK;
}
xz_usb_result xz_usb_transport_submit(xz_usb_transport *t, xz_usb_deck d, uint32_t g, const float *pcm, uint32_t n, uint64_t after) {
 pthread_mutex_lock(&wire_lock); play_out(t); xz_usb_result r = queue(t, side(d), g, pcm, n, after); pthread_mutex_unlock(&wire_lock); return r;
}
xz_usb_result xz_usb_transport_flush(xz_usb_transport *t, xz_usb_deck d, uint32_t *g) {
 pthread_mutex_lock(&wire_lock); play_out(t); *g = ++t->generation[side(d)]; pthread_mutex_unlock(&wire_lock); return XZ_USB_OK;
}
xz_usb_result xz_usb_transport_flush_and_submit(xz_usb_transport *t, xz_usb_deck d, uint32_t expected, const float *pcm, uint32_t n, uint64_t after, uint32_t *g) {
 pthread_mutex_lock(&wire_lock); play_out(t);
 xz_usb_result r = expected != t->generation[side(d)] ? XZ_USB_STALE : XZ_USB_OK;
 if (r == XZ_USB_OK) { t->r[side(d)] = t->w[side(d)]; *g = ++t->generation[side(d)]; r = queue(t, side(d), *g, pcm, n, after); }
 pthread_mutex_unlock(&wire_lock); return r;
}
xz_usb_result xz_usb_transport_position(xz_usb_transport *t, xz_usb_position *out) {
 pthread_mutex_lock(&wire_lock); play_out(t); memset(out, 0, sizeof *out);
 out->state = __atomic_load_n(&cable, __ATOMIC_ACQUIRE) ? XZ_USB_RUNNING : XZ_USB_FAULTED;
 for (int d = 0; d < 2; d++) { out->deck[d] = t->at[d]; out->requested_generation[d] = t->generation[d]; }
 out->wire_completed_frames = out->wire_submitted_frames = (uint64_t)t->wire; out->wire_observed_at_us = t->at_us;
 pthread_mutex_unlock(&wire_lock); return XZ_USB_OK;
}
/* The bench's capture of the wire is not part of a gig. */
xz_usb_result xz_usb_transport_capture(xz_usb_transport *t, uint8_t *b, uint32_t n) { (void)t; (void)b; (void)n; return XZ_USB_INVALID; }
xz_usb_result xz_usb_transport_capture_channels(xz_usb_transport *t, uint8_t *b, uint32_t n, unsigned first, unsigned count) { (void)t; (void)b; (void)n; (void)first; (void)count; return XZ_USB_INVALID; }
uint32_t xz_usb_transport_capture_filled(xz_usb_transport *t, int *done) { (void)t; *done = 0; return 0; }

/* ---- start and stop ---- */
/* The mods call stock's LOAD at its address: a jump there to gig_stock_load. */
static void trampoline(uint32_t address, void *target) {
 unsigned char *page = mmap((void *)(uintptr_t)(address & ~0xfffu), 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
 if (page == MAP_FAILED) FAIL("no page at stock's address 0x%x: %s", address, strerror(errno));
 unsigned char *at = page + (address & 0xfffu); uint64_t to = (uint64_t)(uintptr_t)target;
#if defined(__aarch64__)
 static const uint32_t jump[2] = {0x58000050u, 0xd61f0200u}; memcpy(at, jump, 8); memcpy(at + 8, &to, 8); /* ldr x16, #8; br x16 */
#elif defined(__x86_64__)
 memcpy(at, "\x48\xb8", 2); memcpy(at + 2, &to, 8); memcpy(at + 10, "\xff\xe0", 2);                       /* mov rax, to; jmp rax */
#else
#error A 64-bit Linux host is needed
#endif
 __builtin___clear_cache((char *)page, (char *)page + 0x1000);
 CHECK(!mprotect(page, 0x1000, PROT_READ | PROT_EXEC));
}
static pthread_t threads[5];
void gig_stock_start(void) {
 void *m = mmap((void *)(uintptr_t)0x20000000, MAPPED, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
 CHECK(m != MAP_FAILED && (uintptr_t)m >= 0x10000 && (uintptr_t)m <= UINT32_MAX - MAPPED); low = (uint32_t)(uintptr_t)m;
 gig_memory_map(ENGINE_CELL, 4);
 uint32_t engine = scratch_at(), players = scratch_at() + 0x100;
 gig_memory_put(ENGINE_CELL, engine); gig_memory_put(engine + 0x0c, players); gig_memory_put(engine + 0x10, players + 8);
 for (int d = 0; d < 2; d++) {
  gig_memory_put(players + 4u * (uint32_t)d, player_at(d)); gig_memory_put(player_at(d) + 0xc8, reader_at(d)); gig_memory_put(player_at(d) + 0xd0 + 0x5c, reader_at(d));
  gig_memory_put(self_at(d) + 4, reader_at(d)); gig_memory_put(reader_at(d), READER_VPTR); gig_memory_put(reader_at(d) + 4, impl_at(d));
  gig_memory_put(reader_at(d) + 0x0c, 44100); gig_memory_put(reader_at(d) + 0x140da00u, UINT32_MAX);
  gig_memory_put(impl_at(d) + 0x694, file_at(d)); deck[d].stick = -1;
  gig_memory_put(reader_at(d) + 0xa8, cues_at(d));
  for (unsigned k = 0; k < 9; k++) gig_stock_cue(d, k, -1);
 }
 gig_rec_layout(engine, scratch_at() + 0x4000, rec_ring_at());
 for (int port = 0; port < 2; port++) { port_state[port].known = port_state[port].idle = 1; }
 trampoline(0x135728, (void *)gig_stock_load);
}
void gig_stock_run(void) {
 CHECK(hook_load && hook_unload && hook_stream);
 for (int d = 0; d < 2; d++) record(d, 1, 0, 0);
 __atomic_store_n(&running, 1, __ATOMIC_RELEASE);
 CHECK(!pthread_create(&threads[0], NULL, audio_main, NULL) && !pthread_create(&threads[1], NULL, loader_main, NULL) &&
       !pthread_create(&threads[2], NULL, loader_main, (void *)1) && !pthread_create(&threads[3], NULL, mount_main, NULL) &&
       !pthread_create(&threads[4], NULL, rec_main, NULL));
}
void gig_stock_stop(void) {
 __atomic_store_n(&running, 0, __ATOMIC_RELEASE);
 for (int i = 0; i < 5; i++) pthread_join(threads[i], NULL);
}
void gig_stock_free(void) { for (unsigned i = 0; i < regions; i++) free(region[i].bytes); regions = 0; munmap((void *)(uintptr_t)low, MAPPED); low = 0; }
void gig_stock_counts(struct gig_stock_counts *out) {
 out->loads = __atomic_load_n(&counts.loads, __ATOMIC_RELAXED); out->stops = __atomic_load_n(&counts.stops, __ATOMIC_RELAXED);
 out->stops_forced = __atomic_load_n(&counts.stops_forced, __ATOMIC_RELAXED); out->takeovers = __atomic_load_n(&counts.takeovers, __ATOMIC_RELAXED);
 out->recordings = __atomic_load_n(&counts.recordings, __ATOMIC_RELAXED); out->splits = __atomic_load_n(&counts.splits, __ATOMIC_RELAXED);
 out->rec_lost = __atomic_load_n(&counts.rec_lost, __ATOMIC_RELAXED); out->transports = __atomic_load_n(&counts.transports, __ATOMIC_RELAXED);
 out->audio_blocks = __atomic_load_n(&counts.audio_blocks, __ATOMIC_RELAXED); out->usb_frames = __atomic_load_n(&counts.usb_frames, __ATOMIC_RELAXED);
 out->stem_blocks = 0;
 for (int d = 0; d < 2; d++) { struct xz_audio_status s; if (!xz_audio_get_status(d, &s)) out->stem_blocks += s.mixed_blocks; }
}
