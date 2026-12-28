/* SPDX-License-Identifier: MIT */
#ifndef XZ_RAM_LEDGER_H
#define XZ_RAM_LEDGER_H
#include <stdint.h>
#include "cache.h"
enum xz_ram_allocation { XZ_RAM_ORIGINAL, XZ_RAM_ASSETS };
enum xz_ram_admission { XZ_RAM_ADMITTED, XZ_RAM_BAD_SIZE, XZ_RAM_FULL, XZ_RAM_LOW_MEMORY };
/* Move-only: zero the old owner after transfer. Release only after final unmap/close. */
struct xz_ram_ticket { uint64_t bytes; unsigned assets, held; };
struct xz_ram_usage { uint64_t original_pending, original_held, assets_pending, assets_held; };
uint64_t xz_ram_round(uint64_t);
enum xz_ram_admission xz_ram_reserve(struct xz_ram_ticket *, enum xz_ram_allocation, uint64_t);
void xz_ram_publish(struct xz_ram_ticket *);
void xz_ram_return(struct xz_ram_ticket *);
void xz_ram_usage(struct xz_ram_usage *);
/* Diagnostic: the bytes the ledger counts as available now. Reads /proc/meminfo: never from a real-time thread. */
uint64_t xz_ram_available_now(void);
/* Pure parser for /proc/meminfo text: clean, reclaimable file cache in bytes. Exposed for host tests. */
uint64_t xz_ram_droppable_from_meminfo(const char *text);
/* Serializes original-file materialization, never held by a playback/UI worker. */
void xz_ram_copy_lock(int manual);
void xz_ram_copy_unlock(void);
/* Marks the active original-file copy paused (e.g. standing back under remote_fetch_hold()): while paused
 * no RAM copy reads USB, so xz_ram_track_load_busy() reflects the track-load window alone. */
void xz_ram_copy_pause(int paused);
/* Test injection, installed before consumers start. NULL restores sysinfo. */
void xz_ram_free_sampler(uint64_t (*)(void));
/* Existing prepared-stream ABI. Each input is page-rounded by the pin owner. */
/* Track loads come first. A deck that starts loading a track calls begin(); background copies of stem
 * files ask busy() and stand back while it is true, so they never share the USB with a loading track. */
#define XZ_RAM_TRACK_LOAD_QUIET_MS 6000u
/* Six seconds is a guess at how long a stock deck's load takes. Whoever can read the stock player's load record calls
 * loading_seen() for as long as a deck is still loading; busy() then stays true until two seconds after the
 * last sighting, and for at most a minute after begin() so a deck stuck in that state cannot hold stems off
 * for good. */
#define XZ_RAM_TRACK_LOADING_HOLD_MS 2000u
#define XZ_RAM_TRACK_LOADING_LIMIT_MS 60000u
/* DECK 3/4 (extra_player.c): the load has the stick from begin() to its own end(), however short or long it is (a
 * minute at most, for a read that hangs). Always in pairs, on any thread. end() comes before the load asks the stem
 * service for anything: that may wait for the stem worker, which waits for this window. */
void xz_ram_track_load_begin(void);
void xz_ram_track_load_end(void);
void xz_ram_native_load_begin(void);         /* a stock deck: its load can be seen to end, below */
/* The same load, once its reader is open: the six seconds count from here. Not a new load: one that was seen loading
 * while the reader opened, and is over by now, has been seen (a second begin() made such a load wait out the guess). */
void xz_ram_native_load_opened(void);
void xz_ram_track_loading_seen(void);
/* Whoever reads the stock player's load records found none loading. The window of the newest stock load ends now, if
 * that load had been seen loading since it began; it need not wait out the guess (stems waited up to 7 s for loads
 * that were over). A load nobody saw keeps the six seconds. */
void xz_ram_native_loads_settled(void);
int xz_ram_track_load_busy(void);
/* The USB has an order of use: a loading track, then the RAM copy of a playing track's own file, then stem
 * work. busy() is what stem work asks: it is also true while an original-file copy runs or waits its turn,
 * because a deck plays from the USB until that copy is done and must not share the stick with a 100 MB stem
 * copy. The original-file copy itself asks window(), the track-load part alone. */
int xz_ram_track_load_window(void);
/* A stems server reads a deck's track from this unit now (live_stems.c, about every refresh): RAM copies wait as in a
   load window for 2 s after the last call, at most 90 s per fetch (budget.c). */
void xz_ram_remote_fetch_seen(void);
int xz_ram_remote_fetch_hold(void);
/* The two worker cores have an order too. Workers that copy a track's own file run at this nice value, above
 * stem workers (nice 10, audio/overcue_stream.c) and below the system's helpers. They used to run at
 * SCHED_IDLE, which never ran at all while a stem worker was busy on the same core. */
#define XZ_RAM_COPY_NICE 5
int xz_ram_assets_reserve(uint64_t);
/* For a store that can be given back at once (the whole-track stem store while it is being built): admitted
 * against the reserve alone, without the unused RAM-track budget kept free in front of it. Its owner must
 * watch xz_ram_track_refusals() and return the memory when the count moves: tracks come first. */
int xz_ram_assets_reserve_yielding(uint64_t);
uint32_t xz_ram_track_refusals(void);
/* A track copy was refused for want of memory by somebody else than the ledger (the RAM disk, the address zone). */
void xz_ram_track_refused(void);
/* Asking again.
 *
 * A track copy that finds no memory is refused, and the stem pool gives some back when it sees the refusal, a second
 * or two too late for the copy it was given back for. Nobody asked again, so that track was played from the stick
 * until the next load, a stick that four decks' stems are read from as well: DECK 3/4 dropped out for up to a second
 * whenever its queue was long. So both workers ask again by this record, one a loaded track, all zero to begin with.
 *  - Want of memory: first after XZ_RAM_AGAIN_MS, then after twice as long each time. Every refusal takes memory from
 *    the stems, and a track there is no room for at all must not empty their pool over and over.
 *  - The tracks' own limit (XZ_RAM_TOTAL_LIMIT): no stem can help there. Looked at every XZ_RAM_AGAIN_MS, and asked
 *    for only when the track fits, so nothing is refused and no message flickers meanwhile. */
#ifndef XZ_RAM_AGAIN_MS
#define XZ_RAM_AGAIN_MS 4000u
#endif
struct xz_ram_again { uint32_t at, wait; uint64_t bytes; int limit; };
void xz_ram_again_refused(struct xz_ram_again *, int limit, uint64_t bytes);
int xz_ram_again_due(struct xz_ram_again *); /* worker threads; the owner of the record holds its own lock */
void xz_ram_assets_publish(uint64_t);
void xz_ram_assets_cancel(uint64_t);
void xz_ram_assets_release(uint64_t);
#endif
