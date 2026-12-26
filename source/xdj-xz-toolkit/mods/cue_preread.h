/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef XZ_CUE_PREREAD_H
#define XZ_CUE_PREREAD_H
/* DECK 3/4: the audio at the places a button jumps to, decoded before the button is pressed.
 *
 * A jump used to seek, read the stick and decode on the deck's real-time thread, with the output queue just flushed.
 * Now the deck keeps a short plan of where it can be sent (the CUE point, the loop IN, the hot cues, the memory
 * points on either side of the playhead), and the background loader decodes those places into fixed slots with a
 * reader of its own. The jump copies from the slot. When the slot runs out the deck's own reader goes on: by then the
 * output queue is full, and the RAM service has been told (resume) which part of the file comes next, so the megabyte
 * after the slot is in the file cache (ram/extra.c, "Leading").
 *
 * Not decode-ahead: only a jump away from the reader's own place looks here. Playing through a cue, scratching around
 * the reader's place, reverse play from a cue and beat jumps read as before, and so does a jump to a place that is not
 * decoded yet.
 *
 * Bounded: 12 slots of 160 KiB, 1.9 MiB for a deck, allocated once by the loader when a deck first has something to
 * decode and kept. A slot holds 40961 frames (0.93 s at 44.1 kHz) as 16-bit samples when the file's samples are
 * exactly that (MP3, AAC and 16-bit files), else 20481 frames as floats. Both give back the samples the reader gives.
 *
 * No locks. A slot belongs to one thread at a time: WANTED is the loader's, every other state is the deck's. The deck
 * writes what it wants and stores WANTED; the loader fills the slot and stores READY or FAILED. A slot counts only for
 * the load it was made for (serial), so a new track, an unload or a USB STOP makes all of them void at once. The
 * deck's thread allocates nothing, frees nothing and makes no system call for any of this. */
#include "audio/stem_media.h"
#include "extra_player.h"
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define XZ_PREREAD_SLOTS 12u
#define XZ_PREREAD_TILE 4096u        /* the deck reads in these; the loader looks between them whether to stop */
#define XZ_PREREAD_TILES 10u         /* a hot cue recalled with QUANTIZE lands up to a beat after its point */
#define XZ_PREREAD_FLOAT_TILES 5u
#define XZ_PREREAD_BEFORE 1152u      /* Master Tempo reads 512 frames, at 44.1 kHz, before the place it plays */
#define XZ_PREREAD_SLOT_BYTES (((size_t)XZ_PREREAD_TILE * XZ_PREREAD_TILES + 2u) * 2u * sizeof(int16_t))
#define XZ_PREREAD_BACK (80u << 10)  /* a decoder has read up to 64 KiB more than it has played, and seeks back a little */
#define XZ_PREREAD_PLAN_MS 20u
_Static_assert(XZ_PREREAD_FLOAT_TILES * 2u == XZ_PREREAD_TILES, "a slot holds half as many frames as floats");
_Static_assert(XZ_PREREAD_SLOTS * XZ_PREREAD_SLOT_BYTES <= 2u << 20, "the pre-read of one deck stays below 2 MiB");

/* One load of one track, as the loader needs it to open the file again. Made and freed by the loader. */
struct xz_preread_track {
 struct xz_preread_track *next;       /* on the retired list */
 struct xz_media_index *index;
 uint64_t serial;                     /* never used twice, unlike an address */
 uint64_t generation;                 /* the source's when it was loaded; 0: not known */
 int source;
 atomic_int hold;                     /* set by the deck: no new open, and stop the one in progress */
 char path[sizeof ((struct xz_extra_track *)0)->path];
};
enum xz_preread_state { XZ_PREREAD_EMPTY, XZ_PREREAD_WANTED, XZ_PREREAD_READY, XZ_PREREAD_FAILED };
struct xz_preread_slot {
 atomic_uint state;
 /* the deck's, written before WANTED */
 struct xz_preread_track *track;      /* followed only by the loader, and only while WANTED */
 uint64_t serial, begin;
 unsigned rank;
 /* the loader's, written before READY */
 int floats;
 uint32_t frames, resume;             /* resume: where the file goes on after the slot, 4 KiB units, plus one */
};
struct xz_preread {
 struct xz_preread_slot slot[XZ_PREREAD_SLOTS];
 unsigned char *pcm;                  /* the slots' samples: the loader's to set, before any READY */
 float *tile;                         /* loader only */
 struct xz_preread_track *track;      /* the deck's: what is on it now */
 uint32_t planned_at; int planned;
};
/* Test probe, NULL in the runtime: called by the loader when a slot is finished. */
extern void (*xz_preread_probe)(unsigned deck, uint64_t begin, uint32_t frames, int ready);

static inline unsigned char *xz_preread_pcm(const struct xz_preread *b, unsigned slot) {
 return b->pcm + slot * XZ_PREREAD_SLOT_BYTES;
}

/* ---- the deck's thread ---- */
/* Copies count frames from first out of a slot. The slot, or -1: read the file. */
static inline int xz_preread_copy(struct xz_preread *b, int64_t first, uint32_t count, float *out) {
 if (!b->track || first + (int64_t)count <= 0) return -1;
 uint32_t silent = first < 0 ? (uint32_t)-first : 0; /* before the track's start, as the reader gives it */
 uint64_t from = first < 0 ? 0 : (uint64_t)first, to = (uint64_t)(first + (int64_t)count);
 for (unsigned k = 0; k < XZ_PREREAD_SLOTS; ++k) {
  struct xz_preread_slot *s = &b->slot[k];
  if (atomic_load_explicit(&s->state, memory_order_acquire) != XZ_PREREAD_READY || s->serial != b->track->serial ||
      from < s->begin || to > s->begin + s->frames) continue;
  size_t at = (size_t)(from - s->begin) * 2u, samples = (size_t)(to - from) * 2u;
  memset(out, 0, silent * 2u * sizeof *out);
  out += silent * 2u;
  if (s->floats) memcpy(out, (const float *)(const void *)xz_preread_pcm(b, k) + at, samples * sizeof *out);
  else {
   const int16_t *pcm = (const int16_t *)(const void *)xz_preread_pcm(b, k) + at;
   for (size_t i = 0; i < samples; ++i) out[i] = (float)pcm[i] * (1.0f / 32768.0f);
  }
  return (int)k;
 }
 return -1;
}
/* A plan under construction: where slots must begin, the most likely jump first. */
struct xz_preread_plan { uint64_t begin[XZ_PREREAD_SLOTS]; unsigned count; };
static inline void xz_preread_want(struct xz_preread_plan *plan, uint64_t frame, uint64_t frames) {
 if (frame >= frames || plan->count == XZ_PREREAD_SLOTS) return;
 uint64_t begin = (frame > XZ_PREREAD_BEFORE ? frame - XZ_PREREAD_BEFORE : 0) / XZ_PREREAD_TILE * XZ_PREREAD_TILE;
 for (unsigned i = 0; i < plan->count; ++i) if (plan->begin[i] == begin) return;
 plan->begin[plan->count++] = begin;
}
/* Asks for what the plan has and no slot holds. live: the slot being played, which is not given up, or -1. */
static inline void xz_preread_ask(struct xz_preread *b, const struct xz_preread_plan *plan, int live) {
 unsigned kept = live >= 0 ? 1u << live : 0, missing = 0;
 for (unsigned i = 0; i < plan->count; ++i) {
  unsigned k;
  for (k = 0; k < XZ_PREREAD_SLOTS; ++k)
   if (b->slot[k].serial == b->track->serial && b->slot[k].begin == plan->begin[i] &&
       atomic_load_explicit(&b->slot[k].state, memory_order_acquire) != XZ_PREREAD_EMPTY) break;
  if (k < XZ_PREREAD_SLOTS) kept |= 1u << k; else missing |= 1u << i;
 }
 for (unsigned i = 0, k = 0; missing >> i; ++i) {
  if (!(missing >> i & 1u)) continue;
  while (k < XZ_PREREAD_SLOTS && (kept >> k & 1u ||
         atomic_load_explicit(&b->slot[k].state, memory_order_acquire) == XZ_PREREAD_WANTED)) ++k;
  if (k == XZ_PREREAD_SLOTS) return; /* the loader still has them: ask again on a later pass */
  struct xz_preread_slot *s = &b->slot[k++];
  s->track = b->track; s->serial = b->track->serial; s->begin = plan->begin[i]; s->rank = i;
  atomic_store_explicit(&s->state, XZ_PREREAD_WANTED, memory_order_release);
 }
}
/* The deck lets go of its track. One compare-and-swap; the loader frees it (xz_preread_collect). */
static inline void xz_preread_retire(struct xz_preread *b, _Atomic(struct xz_preread_track *) *retired) {
 struct xz_preread_track *t = b->track;
 b->track = NULL;
 if (!t) return;
 atomic_store_explicit(&t->hold, 1, memory_order_release);
 t->next = atomic_load_explicit(retired, memory_order_relaxed);
 while (!atomic_compare_exchange_weak_explicit(retired, &t->next, t, memory_order_release, memory_order_relaxed)) {}
}

/* ---- the loader's thread ---- */
static inline void xz_preread_track_free(struct xz_preread_track *t) {
 if (t) xz_media_index_free(t->index);
 free(t);
}
/* From the reader the loader has just opened, before the deck has it. NULL: this load is played without pre-read. */
static inline struct xz_preread_track *xz_preread_track_make(const struct xz_stem_media *media, const char *path,
                                                            int source, uint64_t generation, uint64_t serial) {
 struct xz_preread_track *t = calloc(1, sizeof *t);
 if (!t) return NULL;
 size_t length = strlen(path);
 if (length >= sizeof t->path || !(t->index = xz_stem_media_index(media))) { free(t); return NULL; }
 memcpy(t->path, path, length + 1u);
 t->source = source; t->generation = generation; t->serial = serial;
 atomic_init(&t->hold, 0);
 return t;
}
static inline void xz_preread_settle(struct xz_preread_slot *s, int ready) {
 atomic_store_explicit(&s->state, ready ? XZ_PREREAD_READY : XZ_PREREAD_FAILED, memory_order_release);
}
/* The most wanted slot, of one track or (NULL) of any. */
static inline struct xz_preread_slot *xz_preread_next(struct xz_preread *b, const struct xz_preread_track *only) {
 struct xz_preread_slot *best = NULL;
 for (unsigned k = 0; k < XZ_PREREAD_SLOTS; ++k) {
  struct xz_preread_slot *s = &b->slot[k];
  if (atomic_load_explicit(&s->state, memory_order_acquire) == XZ_PREREAD_WANTED && (!only || s->track == only) &&
      (!best || s->rank < best->rank)) best = s;
 }
 return best;
}
static inline void xz_preread_give_up(struct xz_preread *b, const struct xz_preread_track *t) {
 for (struct xz_preread_slot *s; (s = xz_preread_next(b, t));) xz_preread_settle(s, 0);
}
/* Frees the tracks the decks let go of. Nothing asks for them any more; what was asked before is given back first. */
static inline void xz_preread_collect(struct xz_preread *const *decks, unsigned count,
                                      _Atomic(struct xz_preread_track *) *retired) {
 struct xz_preread_track *t = atomic_exchange_explicit(retired, NULL, memory_order_acquire);
 while (t) {
  struct xz_preread_track *next = t->next;
  for (unsigned i = 0; i < count; ++i) xz_preread_give_up(decks[i], t);
  xz_preread_track_free(t);
  t = next;
 }
}
static inline int xz_preread_allocate(struct xz_preread *b) {
 if (b->pcm) return 1;
 size_t slots = XZ_PREREAD_SLOTS * XZ_PREREAD_SLOT_BYTES, bytes = slots + XZ_PREREAD_TILE * 2u * sizeof(float);
 unsigned char *pcm = malloc(bytes);
 if (!pcm) return 0;
 memset(pcm, 0, bytes); /* every page is there before the deck's thread reads one */
 b->tile = (float *)(void *)(pcm + slots); b->pcm = pcm;
 return 1;
}
/* 1 when all n samples are 16-bit samples exactly; they are then in pcm. */
static inline int xz_preread_exact(const float *in, size_t n, int16_t *pcm) {
 for (size_t i = 0; i < n; ++i) {
  float v = in[i] * 32768.0f;
  if (!(v >= -32768.0f && v <= 32767.0f)) return 0;
  int whole = (int)v;
  if ((float)whole != v) return 0;
  pcm[i] = (int16_t)whole;
 }
 return 1;
}
/* Decodes one slot. 1 filled, 0 stopped by stop() (still wanted), -1 the file cannot be read there. */
static inline int xz_preread_fill(struct xz_preread *b, struct xz_preread_slot *s, struct xz_stem_media *reader,
                                  int (*stop)(void *), void *context) {
 unsigned char *raw = xz_preread_pcm(b, (unsigned)(s - b->slot));
 int16_t *pcm = (int16_t *)(void *)raw;
 float *wide = (float *)(void *)raw;
 uint64_t at[XZ_PREREAD_TILES + 1u];
 uint32_t have = 0, limit = XZ_PREREAD_TILES * XZ_PREREAD_TILE + 1u; /* the deck interpolates into one more frame */
 int floats = 0;
 while (have < limit) {
  if (stop(context)) return 0;
  uint32_t n = limit - have < XZ_PREREAD_TILE ? limit - have : XZ_PREREAD_TILE;
  at[have / XZ_PREREAD_TILE] = xz_stem_media_source_offset(reader);
  if (xz_stem_media_read(reader, (int64_t)(s->begin + have), n, b->tile)) return -1;
  if (!floats && !xz_preread_exact(b->tile, n * 2u, pcm + have * 2u)) {
   floats = 1; limit = XZ_PREREAD_FLOAT_TILES * XZ_PREREAD_TILE + 1u;
   uint32_t keep = have < limit ? have : limit;
   for (size_t i = keep * 2u; i--;) { float v = (float)pcm[i] * (1.0f / 32768.0f); memcpy(wide + i, &v, sizeof v); }
   if (have >= limit) break;
  }
  if (floats) {
   if (n > limit - have) n = limit - have;
   memcpy(wide + have * 2u, b->tile, n * 2u * sizeof(float));
  }
  have += n;
 }
 uint64_t last = at[limit / XZ_PREREAD_TILE - 1u];
 last = last > XZ_PREREAD_BACK ? last - 1u - XZ_PREREAD_BACK : 0;
 s->resume = last >> 12 < UINT32_MAX ? (uint32_t)(last >> 12) + 1u : 1u;
 s->floats = floats; s->frames = limit;
 return 1;
}
#endif
