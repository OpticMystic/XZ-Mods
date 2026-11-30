/* SPDX-License-Identifier: MIT */
#ifndef XZ_LIVE_STEMS_H
#define XZ_LIVE_STEMS_H
/* Live stems: stems that a computer on the Link separates while the track is loaded, for a track that has no
   prepared set on its stick. This is the player half; the xz-livestems helper, a separate process, does all
   network work (helpers/livestems). The two share one file (helpers/livestems/ls_bus.h).

   On while the MODS setting LIVE STEMS is on (its default, settings.h XZ_LIVE_STEMS_*) or XZ_MODS_LIVE_STEMS is 1 or
   auto; XZ_MODS_LIVE_STEMS=0 or the setting switched off turns it off. Off means off: xz_live_stems_start returns at once and no thread,
   socket, timer, file or mapping exists; every other call answers "off" from one load of a flag.

   Threads, all at normal priority:
     service   created by start when the switch is on; a 100 ms tick: the shared file, the helper's start, restart
               and stop, each stock deck's load record, the decks' wishes, waking the stem preparation worker
               when a deck's track is listed.
     stream    the stem engine's own stream worker calls the page source below: a look at the published bitmap,
               a wish written into the shared file, naps of 1 ms until the helper answered (2 s at most).
     others    ask, cancel, status and the bench operation: flags and copies under a priority-inheriting mutex.
   The audio thread and the deck workers never come here: they read built store chunks, nothing else.

   A stick's prepared set wins: the stem engine reports a deck as a candidate only after it found no prepared
   stems for the track. A live stream holds no file on a stick, so it is not a USB STOP holder. */
#include <stddef.h>
#include <stdint.h>
#include "audio/overcue.h"

#ifndef XZ_LIVE_DIR
#define XZ_LIVE_DIR "/dev/shm/xz-livestems"
#endif
#define XZ_LIVE_HELPER XZ_LIVE_DIR "/xz-livestems"
#define XZ_LIVE_BUS XZ_LIVE_DIR "/bus"
#define XZ_LIVE_LOG XZ_LIVE_DIR "/log"
#ifndef XZ_LIVE_STALE_HEARTBEAT_US          /* host tests shorten both */
#define XZ_LIVE_STALE_HEARTBEAT_US 5000000u /* restart a helper whose heartbeat is older */
#define XZ_LIVE_RESTART_US 30000000u        /* at most one start per 30 s */
#endif
#define XZ_LIVE_PAGE_WAIT_MS 2000u          /* a stream worker waits this long for one page */

/* Start after the stem engine, stop before it. 0 when off or started; -1 when the switch is on but the service
   thread could not be created (the feature then stays off). */
int xz_live_stems_start(void);
void xz_live_stems_stop(void);
/* The MODS setting LIVE STEMS (settings live_stems, xz_live_stems_setting_on): on starts the service in its automatic
   mode, off stops it.
   Ignored while XZ_MODS_LIVE_STEMS is set. 0 done, -1 the service thread could not be created. */
int xz_live_stems_set_enabled(int on);
int xz_live_stems_on(void);

/* Stem engine, preparation worker. candidate: this generation's track has no prepared set and stems are enabled.
   A new generation or candidate 0 ends whatever was asked for the deck. */
void xz_live_stems_track(int deck, uint32_t generation, int candidate);
/* Stem engine, preparation worker: 1 and a description to open a live stream with (xz_oc_stream_open_live) when
   the provider lists this generation's track and no stream was opened for it yet. The description's context is
   released by the stream. 0 otherwise. */
int xz_live_stems_listed(int deck, uint32_t generation, struct xz_oc_live *out);
/* Called from the service thread when a deck's track turns listed. */
void xz_live_stems_set_wake(void (*wake)(void));

/* Controls (a bench operation today, a screen later). 0 done; -EOPNOTSUPP off; -EINVAL no such deck;
   -ENOENT the deck's track is no candidate (no track, a prepared set exists, stems off, no library number). */
int xz_live_stems_ask(int deck);
int xz_live_stems_cancel(int deck);
/* Bench operation 23. deck 0 or 1, action 0 read, 1 ask, 2 cancel: out = state, pages published (the least of the
   three singles), pages in all, pages fetched. deck 4, action 0: out = bits (1 on, 2 helper alive, 4 provider
   present, 8 auto), provider IPv4 as a number, RPC timeouts, helper starts. */
int xz_live_stems_bench(int deck, int action, int32_t out[4]);
/* The PLAY screen's words for a deck on its way to live stems, in the place its stem buttons will take: 0 nothing
   to say (no ask, usable, off), 1 a stage ("LIVE STEMS · WAITING FOR DECK 1", "SEPARATING", "ARRIVING"), 2 a
   failure in plain words ("LIVE STEMS · STEMS SERVER GONE"). out gets a NUL-terminated UTF-8 line; brief (may be
   NULL) a few words for a narrow slot (CLASSIC's stem row: "WAIT D1", "SPLITTING", "ARRIVING", "FAILED"). The bar
   and the time beside it come from xz_live_stems_progress. */
int xz_live_stems_note(int deck, char *out, size_t capacity, char *brief, size_t brief_capacity);
/* The deck's way toward usable stems (live_progress.h): stage, the bar toward usable (per mille, never down within
   a job, full exactly when the stems play at the playhead), moving when the amount is unknown, time left when
   measured, the share of the track built after that. 1 when there is something to show; 0 (stage NONE) else.
   NO_SERVER is shown only once a stems server was heard since LIVE STEMS went on (it is on by default; with no
   server on the Link a deck shows nothing, as with it off). The note above follows.
   Any thread: a copy under the state lock, stepped by the service thread every 100 ms. */
struct xz_live_progress;
int xz_live_stems_progress(int deck, struct xz_live_progress *out);
/* The connected sign: the stems server the helper talks to. OFF: LIVE STEMS is off (nothing is shown). SEARCHING:
   on, none heard yet (or the helper is starting). CONNECTED: one is heard now (its announcements every 1-2 s).
   LOST: one was heard since LIVE STEMS was turned on and is silent now (the helper drops a server after 10 s of
   silence, 30 s for an OverCue-type one that goes quiet while it separates); ip and name are the last one's.
   CONNECTED means the server has answered this unit (it polled it, or its file service replied), not merely that it
   is heard. NOT_ANSWERING: heard for 5 s and never answered: the unit's packets do not reach it, most likely because
   another program on that computer holds the Pro DJ Link ports. A server heard for less than that, not yet
   answering, is still SEARCHING. An older helper that does not report answers: heard counts as CONNECTED. */
enum xz_live_server_state { XZ_LIVE_SERVER_OFF = 0, XZ_LIVE_SERVER_SEARCHING = 1, XZ_LIVE_SERVER_CONNECTED = 2, XZ_LIVE_SERVER_LOST = 3,
                            XZ_LIVE_SERVER_NOT_ANSWERING = 4 };
#define XZ_LIVE_SERVER_STATES 5
struct xz_live_server {
 int state;          /* enum xz_live_server_state */
 uint8_t ip[4];
 char name[21];      /* from its keep-alive; may be empty (OverCue sends none) */
 uint32_t age_ms;    /* since it was last heard (CONNECTED) */
 uint8_t broadcast;  /* the helper reaches it through the broadcast fallback */
 uint8_t several;    /* another OverCue-type server is heard too, so no broadcast fallback */
};
int xz_live_stems_server(struct xz_live_server *out);
/* The sign on the play screens' STEMS button: as xz_live_stems_server, but OFF while it searches and no stems server
   was heard since LIVE STEMS went on. MODS > STEMS keeps the full state (SEARCHING THE LINK). */
int xz_live_stems_sign(void);
/* A JSON object for the stem status document. 0 when it does not fit. */
size_t xz_live_stems_status_json(char *out, size_t capacity);

/* Host tests replace process, clock and native-memory operations. NULL members keep the real ones. */
struct xz_live_test_ops {
 uint64_t (*now_us)(void);
 int32_t (*spawn)(void);         /* returns a pid, or -1 */
 int (*terminate)(int32_t pid);  /* 1 when signalled */
 int (*reap)(int32_t pid);       /* 1 when the child has exited */
 int (*loaded)(int deck, uint8_t record[16]); /* the deck's load record; 0 when read consistently */
 int (*on_air)(int deck);        /* the mixer's on-air state for the deck's channel: 1, 0, -1 unknown */
};
void xz_live_stems_test_install(const struct xz_live_test_ops *);
#endif
