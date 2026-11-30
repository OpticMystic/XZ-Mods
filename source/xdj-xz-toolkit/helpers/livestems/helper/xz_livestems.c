/* SPDX-License-Identifier: MIT */
/* xz-livestems: the network half of live stems on the XDJ-XZ.

   The player (mods/live_stems.c) owns the shared file (ls_bus.h) and says what each stock deck has loaded and
   wants. This process hears a stems provider on the Link, answers its probe, asks it for the stems of a
   loaded track, and reads the provider's stem files page by page when the player wants a page. Every socket
   of the feature lives here; the player has none.

   The stock player owns UDP 50002 on the unit, so provider packets are heard through a packet tap, as
   xz-djlink hears the Link. Requests, confirmations and RPC calls leave from one UDP socket on a free port.
   Host tests replace the tap with a plain UDP socket (--control-port) and move the provider's ports.

   One thread, one loop. An RPC call waits for its answer inside the loop, and provider packets are still
   served during that wait, so a slow read never costs a probe its answer. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/filter.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <sched.h>
#include <sys/prctl.h>
#include <ifaddrs.h>
#endif
#include "../ls_bus.h"
#include "../ls_proto.h"

#define ASK_REPEAT_US 1000000u
#define INDEX_POLL_US 250000u
#define CACHE_POLL_US 1000000u
#define TABLE_POLL_US 500000u
#define PAGE_HINT_US 1000000u
#define TABLE_WINDOW 170u /* entries in one 8,160-byte read */
#define INDEX_MAX 65536u
#define OVPC_REPEAT_US 1000000u /* OverCue's profile expires 6 s after the last announcement; it asks for 1.5 s */
#define BUNDLE_CACHE_CAP 32u

static struct {
 const char *iface, *bus_path, *log_path, *unit_ip;
 const char *broadcast_ip;  /* host tests: where the broadcast fallback sends (no broadcast on loopback) */
 int broadcast_fallback;    /* --broadcast-fallback (or --broadcast-ip): off by default, see send_provider */
 int control_port;          /* 0: packet tap on the interface; else a UDP port to hear the provider on */
 int portmap_port;          /* the provider's portmap when its announcement names none */
 int verbose;
 unsigned ask_limit;        /* requests sent, one a second, while the provider has not listed the track */
 unsigned silent_ms;        /* a provider not heard for this long is gone */
 unsigned again_ms, nudge_ms; /* session_recover: a refused ask asked again after; a stalled listing nudged after */
 unsigned wait_s;           /* an asked track not listed after this long counts as refused; 0: 60, or --ask-limit
                               when that was given (host tests). A provider that copies a long track from the unit
                               first lists it only after the copy (unit, 2026-11-25: over 15 s for two tracks). */
} opt = {.iface = "eth0", .bus_path = "/dev/shm/xz-livestems/bus", .portmap_port = LS_PORT_PORTMAP, .ask_limit = 15,
         .silent_ms = 10000, .again_ms = 20000, .nudge_ms = 30000};

static struct ls_bus *bus;
static int log_fd = -1, tx_fd = -1, rx_fd = -1;
static volatile sig_atomic_t stop_requested;
static uint8_t unit_ip[4];
static int unit_ok;
static uint64_t own_seen_us[7]; /* when the unit's own keep-alive for player n was last seen on the tap */
static uint64_t run_id, confirm_sequence;
static uint32_t next_xid;

static struct {
 uint32_t rx_control, tx_control, probes, confirmations, rpc_calls, rpc_retries, rpc_timeouts, ovpc;
 uint64_t rpc_bytes;
} count;

static struct {
 int present, ports_ok, mounted;
 int extended;                 /* it announces with the XZ Mods extension: a server set up for this unit */
 uint8_t ip[4], device;
 char name[21];
 uint64_t heard_us;
 uint16_t control_port;        /* where its control packets come from: requests and confirmations go there */
 uint16_t portmap_port;        /* from its announcement, else the default */
 uint64_t ovpc_at_us;          /* next OVPC announcement (OverCue providers only) */
 uint64_t adopted_us;          /* first heard */
 uint64_t answered_us;         /* first poll from it, or first track of ours it listed; 0: none yet */
 uint64_t answer_us;           /* its latest poll or listing (answered_us is the first) */
 uint64_t announced_us;        /* its latest announcement or poll: heard by its own packets, not only keep-alives */
 uint64_t progress_us;         /* its latest sign of work for a deck: a queue entry, a page published */
 int queue_seen;               /* an extended server that sent its own queue status (XZ Mods app from 0.6.1): its
                                  jobs are known, so a deck's ask without an entry, or a job that left it, times out */
 int needs_broadcast;          /* an OverCue-type server that never answered unicast (sticks for this adoption) */
 int broadcasting;             /* needs_broadcast and no other OverCue-type server heard: the fallback is on */
 uint32_t mount_port, nfs_port;
 uint8_t root[LS_FH_BYTES];
} provider;

struct stem_file {
 uint8_t handle[LS_FH_BYTES];
 struct ls_pgz pgz;
 struct ls_page_entry *entry; /* [page_count] */
 uint8_t *known;              /* [page_count]: 1 once the entry was read as published */
 uint32_t published, frontier, scan;
};

static struct session {
 uint32_t generation, state, key, attempt, asks_sent, table_reads, pages_served;
 uint8_t source, slot, kind, asked;
 uint64_t ask_at_us, asked_since_us, index_at_us, table_at_us, hint_at_us, lost_at_us, missing_since_us;
 struct ls_index_entry index;
 struct stem_file file[LS_FILES];
 int bound, held;
 uint64_t first_ask_us, listed_us; /* the hold of the other deck ends after a while (a job can fail unseen) */
 uint64_t queued_us, published_us; /* toward OverCue: first queue entry for this deck's track, first with pages */
 uint8_t queue_state, queue_percent; /* its last queue entry: state (1 processing, 2 queued), percent + 1 */
 uint8_t turn_deck;                  /* while held: the deck (1-based) whose turn it waits for */
 uint64_t entry_us;                  /* last queue entry for this deck's track (servers with queue_seen) */
 uint64_t good_read_us, bad_read_us; /* latest read of this deck's files that was answered / that failed */
 uint64_t progress_us;               /* latest page of this deck's track seen published (or the listing) */
 uint64_t nudge_at_us, refused_us;
 uint8_t nudges, again;              /* asks repeated for a stalled listing; asks again after a refusal */
 uint64_t stick_since_us;            /* the first ask waits for a track load to end (round 6) */
 uint8_t stick_logged;
 char error[64];
} session[LS_DECKS];

static const char *const file_name[LS_FILES] = {
 "stems-sidecar-drums.s16le.pgz", "stems-sidecar-harmonics.s16le.pgz", "stems-sidecar-vocal.s16le.pgz",
 "stems-sidecar-full-mix.s16le.pgz"};

static uint64_t mono_us(void)
{
 struct timespec t;
 clock_gettime(CLOCK_MONOTONIC, &t);
 return (uint64_t)t.tv_sec * 1000000u + (uint64_t)(t.tv_nsec / 1000);
}

static void logj(const char *event, const char *format, ...)
{
 if (log_fd < 0) return;
 char line[512];
 int n = snprintf(line, sizeof line, "{\"t\":%.3f,\"event\":\"%s\"", (double)mono_us() / 1e6, event);
 if (format && n > 0 && (size_t)n < sizeof line - 2) {
  va_list ap;
  va_start(ap, format);
  line[n++] = ',';
  int m = vsnprintf(line + n, sizeof line - (size_t)n - 2, format, ap);
  va_end(ap);
  if (m > 0) n += m < (int)(sizeof line - (size_t)n - 2) ? m : (int)(sizeof line - (size_t)n - 3);
 }
 if (n > 0 && (size_t)n < sizeof line - 2) {
  line[n++] = '}';
  line[n++] = '\n';
  if (write(log_fd, line, (size_t)n) < 0) {}
 }
}

static void ip_text(const uint8_t ip[4], char out[16]) { snprintf(out, 16, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]); }

/* ---- sending ------------------------------------------------------------------------------------------- */

static int send_to(const uint8_t ip[4], int port, const uint8_t *data, size_t len)
{
 if (tx_fd < 0) return 0;
 struct sockaddr_in to;
 memset(&to, 0, sizeof to);
 to.sin_family = AF_INET;
 to.sin_port = htons((uint16_t)port);
 memcpy(&to.sin_addr, ip, 4);
 return sendto(tx_fd, data, len, 0, (struct sockaddr *)&to, sizeof to) == (ssize_t)len;
}

/* The broadcast fallback (owner's decision, 2026-11-26). Windows hands a unicast datagram for a UDP port that two
   programs hold to one of them only, so on a computer where another program also holds the Pro DJ Link ports
   (VJ.Tools Library, rekordbox) OverCue never hears the unit's OVPC, requests or poll answers. A broadcast reaches
   every program on the port. So when an OverCue-type server is heard but has not answered the unit for
   LS_NOT_ANSWERING_MS of unicast, what it must receive on its control port goes to the broadcast address as well.
   Unicast stays the first try and is always sent too. Only while that server is the only OverCue-type server heard:
   the OVPC names no server, so every such server that hears it would treat the unit as supported and might read the
   stick, and two readers kill the stock file service.
   Off unless the helper is started with --broadcast-fallback: OverCue Desktop 2.2.74 receives these broadcasts and
   acts on none of them (lab, 2026-11-26: 114 OVPC and 10 requests to 172.28.15.255:50002 reached its socket, no poll,
   no job), so by default the unit sends no broadcast that could only reach other devices. */
static int parse_ip(const char *text, uint8_t out[4]);
static uint8_t broadcast_ip[4];
static int broadcast_ok;
static uint32_t broadcast_sent;

static int send_provider(const uint8_t ip[4], int port, const uint8_t *data, size_t len)
{
 int ok = send_to(ip, port, data, len);
 if (provider.broadcasting && broadcast_ok && provider.present && !memcmp(ip, provider.ip, 4) && port == provider.control_port &&
     send_to(broadcast_ip, port, data, len))
  broadcast_sent++;
 return ok;
}

static void send_control(const uint8_t *data, size_t len)
{
 if (provider.present && provider.control_port && send_provider(provider.ip, provider.control_port, data, len)) count.tx_control++;
}

static void provider_answered(const char *how, uint64_t now)
{
 if (!provider.present) return;
 provider.answer_us = now;
 if (provider.answered_us) return;
 provider.answered_us = now;
 logj("answered", "\"how\":\"%s\",\"after_ms\":%u,\"broadcast\":%d", how,
      (unsigned)((now - provider.adopted_us) / 1000u), provider.broadcasting);
}

/* ---- the provider ---------------------------------------------------------------------------------------- */

/* Remembered (source, slot, key) -> completed bundle on the current provider. Cleared on any provider change or
   mount reset so a stale mapping from another server or restarted instance is never trusted. Checked read-only
   over NFS even while another deck holds overcue_turn, so reloading a cached track binds immediately without
   sending a competing ASK or waiting for the other deck's separation to finish. */
static struct bundle_cache_entry {
 int valid;
 uint8_t source, slot;
 uint32_t key, sample_rate, codec, page_count;
 uint64_t frames, used_us;
 char bundle[17];
} bundle_cache[BUNDLE_CACHE_CAP];

/* Local XZ decks report source=1 on deck 1 and source=2 on deck 2 for the same physical USB stick (slot=2/3);
   normalize both to 0 so a track completed on deck 1 hits the LRU when reloaded on deck 2 (and vice versa),
   while keeping remote Pro DJ Link players (source >= 3) distinct. */
static uint8_t bundle_cache_source(uint8_t source) { return source <= 2 ? 0 : source; }

static void bundle_cache_clear(void) { memset(bundle_cache, 0, sizeof bundle_cache); }

static struct bundle_cache_entry *bundle_cache_find(uint8_t source, uint8_t slot, uint32_t key)
{
 if (!key) return NULL;
 uint8_t ns = bundle_cache_source(source);
 for (unsigned i = 0; i < BUNDLE_CACHE_CAP; i++)
  if (bundle_cache[i].valid && bundle_cache[i].source == ns && bundle_cache[i].slot == slot && bundle_cache[i].key == key)
   return &bundle_cache[i];
 return NULL;
}

static void bundle_cache_put(uint8_t source, uint8_t slot, uint32_t key, const char bundle[17],
                             uint64_t frames, uint32_t sample_rate, uint32_t codec, uint32_t page_count, uint64_t now)
{
 if (!key || !bundle[0] || !frames || !page_count) return;
 uint8_t ns = bundle_cache_source(source);
 struct bundle_cache_entry *e = bundle_cache_find(ns, slot, key);
 if (!e) {
  unsigned victim = 0;
  for (unsigned i = 0; i < BUNDLE_CACHE_CAP; i++) {
   if (!bundle_cache[i].valid) { victim = i; break; }
   if (bundle_cache[i].used_us < bundle_cache[victim].used_us) victim = i;
  }
  e = &bundle_cache[victim];
 }
 memset(e, 0, sizeof *e);
 e->valid = 1;
 e->source = ns;
 e->slot = slot;
 e->key = key;
 e->sample_rate = sample_rate;
 e->codec = codec;
 e->page_count = page_count;
 e->frames = frames;
 e->used_us = now;
 memcpy(e->bundle, bundle, 17);
}

static void bundle_cache_drop(uint8_t source, uint8_t slot, uint32_t key)
{
 struct bundle_cache_entry *e = bundle_cache_find(source, slot, key);
 if (e) memset(e, 0, sizeof *e);
}

static void session_publish(unsigned d);

static void provider_forget(const char *why)
{
 if (!provider.present) return;
 char ip[16];
 ip_text(provider.ip, ip);
 logj("provider_lost", "\"ip\":\"%s\",\"why\":\"%s\"", ip, why);
 memset(&provider, 0, sizeof provider);
 bundle_cache_clear();
 uint64_t now = mono_us();
 for (unsigned d = 0; d < LS_DECKS; d++) {
  struct session *s = &session[d];
  if (s->state == LS_ASKED || s->state == LS_LISTED || s->state == LS_RECEIVING) {
   s->state = LS_LOST;
   s->lost_at_us = now;
  } else if (s->state == LS_IDLE) s->state = LS_NO_PROVIDER;
  session_publish(d);
 }
}

static uint64_t rpc_quiet_until_us; /* defined with the RPC code below */

/* A provider is an address and the port its control packets come from: 50002 for an OverCue server, whatever
   port was free for the XZ Mods app's server. Two can sit at one address (both programs on one computer). */
static int provider_is(const uint8_t ip[4], unsigned port)
{
 return provider.present && !memcmp(provider.ip, ip, 4) && provider.control_port == port;
}

static void provider_adopt(const uint8_t ip[4], unsigned port, unsigned portmap_port, int extended, uint64_t now)
{
 char text[16];
 memset(&provider, 0, sizeof provider);
 bundle_cache_clear();
 memcpy(provider.ip, ip, 4);
 provider.present = 1;
 provider.extended = extended;
 provider.control_port = (uint16_t)port;
 provider.portmap_port = (uint16_t)portmap_port;
 provider.heard_us = now;
 provider.adopted_us = now;
 provider.announced_us = now;
 rpc_quiet_until_us = 0;
 ip_text(ip, text);
 logj("provider", "\"ip\":\"%s\",\"port\":%u,\"portmap\":%u,\"for_this_unit\":%d", text, port, portmap_port, extended);
 for (unsigned d = 0; d < LS_DECKS; d++) {
  struct session *s = &session[d];
  if (s->state == LS_NO_PROVIDER) s->state = LS_IDLE;
  /* A provider that comes back, or another one: ask again; the same bundle and length carry on. What an
     earlier provider refused, this one may take. */
  if (s->state == LS_LOST || (s->state == LS_REFUSED && s->attempt)) {
   s->state = LS_ASKED;
   s->asked_since_us = now;
   s->ask_at_us = 0;
   s->asks_sent = 0;
  }
  session_publish(d);
 }
}

/* OverCue providers heard on the Link besides the one in use (an OverCue Desktop and a phone running OverCue Stems
   on one network) are logged and otherwise left alone: no OVPC, no answers to their polls. A provider that sees the
   unit as supported reads its tracks from the stock file service, and that service kills the player under two
   readers at once (unit, 2026-11-25: two readers dead in 9 s, one reader never). One provider, one reader. */
#define OTHER_PROVIDERS 4
/* A deck held behind the other deck's ask (one reader of the stick) asks anyway once that ask has gone unlisted
   for 90 s, or listed without a page for 4 min: a provider's job can fail without a word (the owner's phone,
   2026-11-25: "Couldn't separate", the other deck waited for ever). */
#define HOLD_ASKED_US 90000000u
#define HOLD_LISTED_US 600000000u
/* A phone working on a job can go quiet for longer than a computer: an OverCue-style provider is gone after 30 s
   of silence (10 s dropped the owner's phone mid-job, twice, and its "responding" count fell). */
#define OVERCUE_SILENT_MS 30000u
static struct other_provider {
 uint8_t ip[4];
 uint16_t port, portmap;
 uint8_t extended;
 uint64_t heard_us;
 uint64_t polled_us; /* it polls the unit (shown the unit by an earlier helper or provider in use): it answers */
 uint64_t mute_us;   /* when it was given up as heard but not answering (provider_switch_check) */
} others[OTHER_PROVIDERS];

static void broadcast_update(uint64_t now);

static struct other_provider *other_find(const uint8_t ip[4], unsigned port)
{
 for (unsigned i = 0; i < OTHER_PROVIDERS; i++)
  if (others[i].heard_us && !memcmp(others[i].ip, ip, 4) && others[i].port == port) return &others[i];
 return NULL;
}

static struct other_provider *other_heard(const uint8_t ip[4], unsigned port, unsigned portmap, int extended, int polled, uint64_t now)
{
 struct other_provider *o = other_find(ip, port);
 if (!o) {
  unsigned slot = 0;
  for (unsigned i = 1; i < OTHER_PROVIDERS; i++)
   if (others[i].heard_us < others[slot].heard_us) slot = i;
  o = &others[slot];
  char text[16];
  ip_text(ip, text);
  logj("provider_seen", "\"ip\":\"%s\",\"port\":%u", text, port);
  memset(o, 0, sizeof *o);
  memcpy(o->ip, ip, 4);
  o->port = (uint16_t)port;
  o->portmap = (uint16_t)portmap;
 }
 o->heard_us = now;
 if (extended) o->extended = 1;
 if (portmap && extended) o->portmap = (uint16_t)portmap;
 if (polled) o->polled_us = now;
 /* Stops the broadcast before anything else is sent, also when this runs inside a file service call's wait. */
 if (provider.broadcasting) broadcast_update(now);
 return o;
}

/* Another OverCue-type server heard within this long counts as present: the broadcast fallback stays off. */
#define OTHERS_RECENT_US 10000000u

static int others_recent(uint64_t now)
{
 for (unsigned i = 0; i < OTHER_PROVIDERS; i++)
  if (others[i].heard_us && !others[i].extended && now - others[i].heard_us < OTHERS_RECENT_US) return 1;
 return 0;
}

/* ---- a provider heard but not answering gives way (round 6, 2026-11-27) ----
   The owner's phone app said "Player protocol not supported" because the unit kept OverCue Desktop as the provider in
   use: heard (its broadcasts reach the unit) but never answering (another program on that computer held the Pro DJ
   Link ports and took every packet the unit sent it), while the phone, which would have answered, was only logged.
   The provider in use is MUTE when it is still heard by its own packets (announcements, LS_HEARD_RECENT_US) and has
   neither polled the unit, listed a track nor shown work for a deck (queue entry, page published) for LS_MUTE_US.
   A mute provider gives way to another provider heard within OTHERS_RECENT_US; the one given up is tried again only
   after LS_MUTE_RETRY_US (two mute providers do not swap every 15 s). An answering provider is never mute, so two that
   both answer never swap: the first one in use stays (and the XZ Mods app's server still takes the place of an
   OverCue-type one, unless it was itself given up as mute). Still one provider shown the unit at any moment: the one
   given up gets no OVPC and no answers from the switch on, as every provider not in use.
   LS_MUTE_US = 15 s: an answering provider polls twice a second; the first answer after it was taken came 2.9 s
   (OverCue Desktop, round 4) and 6.1 s (the owner's phone, 2026-11-27) after; 15 s is 2.5 times the slower of those,
   and well inside the 60 s a deck's ask waits before it counts as refused, so the ask moves before it fails. A phone
   that goes quiet while it separates sends no announcements (PHONE-BEHAVIOUR.md row 6), so it is not "heard" and the
   silence rule (30 s) applies to it, not this one. */
#define LS_MUTE_US 15000000u
#define LS_HEARD_RECENT_US 5000000u
#define LS_MUTE_RETRY_US 60000000u
/* Preference between two providers that both answer (the owner's choice, asked separately): today the XZ Mods app's
   server first (handle_control, LS_PKT_ANNOUNCE), otherwise the provider in use stays. A preference would plug in
   at provider_prefer(): return 1 to let the candidate take the place of an answering provider in use. */
static int provider_prefer(const struct other_provider *candidate) { return candidate->extended && !provider.extended; }

static uint64_t provider_last_sign(void)
{
 uint64_t last = provider.adopted_us;
 if (provider.answer_us > last) last = provider.answer_us;
 if (provider.progress_us > last) last = provider.progress_us;
 return last;
}

static int provider_mute(uint64_t now)
{
 if (!provider.present || now < provider.announced_us || now - provider.announced_us > LS_HEARD_RECENT_US) return 0;
 uint64_t last = provider_last_sign();
 return now > last && now - last >= LS_MUTE_US;
}

static void provider_forget(const char *why);
static void provider_adopt(const uint8_t ip[4], unsigned port, unsigned portmap_port, int extended, uint64_t now);

static void provider_switch_check(uint64_t now)
{
 if (!provider_mute(now)) return;
 struct other_provider *best = NULL;
 for (unsigned i = 0; i < OTHER_PROVIDERS; i++) {
  struct other_provider *o = &others[i];
  if (!o->heard_us || now - o->heard_us >= OTHERS_RECENT_US) continue;
  if (o->mute_us && now - o->mute_us < LS_MUTE_RETRY_US) continue;
  /* the XZ Mods app's server first, then one that polls the unit, then the latest heard */
  if (!best || o->extended > best->extended ||
      (o->extended == best->extended && (o->polled_us > best->polled_us ||
                                         (o->polled_us == best->polled_us && o->heard_us > best->heard_us))))
   best = o;
 }
 if (!best) return;
 struct other_provider next = *best, old;
 memset(best, 0, sizeof *best);
 memset(&old, 0, sizeof old);
 memcpy(old.ip, provider.ip, 4);
 old.port = provider.control_port;
 old.portmap = provider.portmap_port;
 old.extended = (uint8_t)provider.extended;
 old.heard_us = provider.announced_us;
 old.mute_us = now;
 char from[16], to[16];
 ip_text(old.ip, from);
 ip_text(next.ip, to);
 logj("switch", "\"from\":\"%s\",\"from_port\":%u,\"to\":\"%s\",\"to_port\":%u,\"silent_ms\":%u,\"answered_before\":%d,\"polled\":%d",
      from, old.port, to, next.port, (unsigned)((now - provider_last_sign()) / 1000u), provider.answered_us != 0,
      next.polled_us != 0);
 provider_forget("heard but not answering");
 provider_adopt(next.ip, next.port, next.portmap ? next.portmap : (unsigned)opt.portmap_port, next.extended, now);
 /* the one given up stays known as heard, so it can be taken again when the new one goes */
 struct other_provider *slot = other_heard(old.ip, old.port, old.portmap, old.extended, 0, old.heard_us);
 if (slot) slot->mute_us = now;
}

/* The broadcast address of the interface that holds the unit's Link address; a host test names its own. */
static void broadcast_find(void)
{
 if (broadcast_ok || !unit_ok) return;
 if (opt.broadcast_ip) { broadcast_ok = parse_ip(opt.broadcast_ip, broadcast_ip); return; }
#if defined(__linux__)
 struct ifaddrs *list = NULL;
 if (getifaddrs(&list)) return;
 for (struct ifaddrs *a = list; a; a = a->ifa_next) {
  if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_BROADCAST) || !a->ifa_netmask) continue;
  if (memcmp(&((struct sockaddr_in *)a->ifa_addr)->sin_addr, unit_ip, 4)) continue;
  /* From the netmask: an address added without "brd" reports 0.0.0.0 as its broadcast address. */
  const uint8_t *mask = (const uint8_t *)&((struct sockaddr_in *)a->ifa_netmask)->sin_addr;
  for (unsigned i = 0; i < 4; i++) broadcast_ip[i] = (uint8_t)(unit_ip[i] | (uint8_t)~mask[i]);
  broadcast_ok = 1;
 }
 freeifaddrs(list);
 if (!broadcast_ok) {  /* the Link address is not on an interface (a stand-in): the limited broadcast */
  memset(broadcast_ip, 255, 4);
  broadcast_ok = 1;
 }
 char text[16];
 ip_text(broadcast_ip, text);
 logj("broadcast_address", "\"ip\":\"%s\"", text);
#endif
}

/* Once a pass: turns the broadcast fallback on for an OverCue-type server that was heard for LS_NOT_ANSWERING_MS
   without answering, and off at once while another OverCue-type server is heard. */
static void broadcast_update(uint64_t now)
{
 if (!opt.broadcast_fallback || !provider.present || provider.extended) { provider.broadcasting = 0; return; }
 if (!provider.needs_broadcast && !provider.answered_us && now - provider.adopted_us >= (uint64_t)LS_NOT_ANSWERING_MS * 1000u) {
  provider.needs_broadcast = 1;
  logj("not_answering", "\"after_ms\":%u", (unsigned)((now - provider.adopted_us) / 1000u));
 }
 int on = provider.needs_broadcast && !others_recent(now);
 if (on == provider.broadcasting) return;
 broadcast_find();
 if (on && !broadcast_ok) return;
 provider.broadcasting = on;
 char text[16];
 ip_text(broadcast_ip, text);
 if (on) logj("broadcast_started", "\"to\":\"%s\",\"port\":%u", text, provider.control_port);
 else logj("broadcast_stopped", "\"why\":\"another stems server is heard\",\"sent\":%u", broadcast_sent);
}

static int overcue_turn(uint64_t now);
/* Decks whose first ask waits for a track load to end (session_service): their tracks are not shown in poll answers. */
static unsigned stick_wait_mask;
#define STICK_WAIT_US 60000000u

static void answer_probe(const struct ls_packet *p, const uint8_t to[4], unsigned to_port, int in_use)
{
 static unsigned polled;
 count.probes++;
 if (p->deck < 32 && !(polled & (1u << p->deck))) {
  polled |= 1u << p->deck;
  logj("polled", "\"deck\":%u,\"port\":%u,\"loaded\":%d", p->deck, to_port, p->deck >= 1 && p->deck <= LS_DECKS);
 }
 if (p->deck < 1 || p->deck > LS_DECKS) return;
 unsigned d = p->deck - 1u;
 struct ls_bus_wish wish;
 if (!ls_seq_read(&bus->wish[d], sizeof wish, &wish)) return;
 const struct session *s = &session[d];
 struct ls_confirm c;
 memset(&c, 0, sizeof c);
 c.deck = p->deck;
 memcpy(c.nonce, p->nonce, 8);
 c.run = run_id;
 c.clock_ms = (uint32_t)(mono_us() / 1000u);
 c.sequence = ++confirm_sequence;
 /* Toward an OverCue-type provider at most one deck shows its track at any time: the deck whose turn it is, or,
    with no turn, the lowest deck with a track. A finished deck shown next to another makes such a provider read
    both (the owner's phone, reopened with two finished decks, 2026-11-25: player dead 18 s later). */
 int turn = overcue_turn(mono_us()), waiting = 0;
 if (!provider.extended) {
  int shown = turn;
  for (unsigned o = 0; shown < 0 && o < LS_DECKS; o++) {
   struct ls_bus_wish w;
   if (ls_seq_read(&bus->wish[o], sizeof w, &w) && w.loaded && w.key) shown = (int)o;
  }
  waiting = shown >= 0 && (unsigned)shown != d;
  if (shown >= 0 && (stick_wait_mask & (1u << shown))) waiting = 1; /* a load first: no track shown at all */
 }
 if (wish.loaded && wish.key && !waiting) {
  c.source = wish.source;
  c.slot = wish.slot;
  c.library = LS_LIBRARY_PDB;
  c.key = wish.key;
  c.load = wish.generation;
  c.playhead_page = wish.want_page == LS_NO_PAGE ? 0xffffffffu : wish.want_page;
  if (in_use && wish.bound && s->bound && s->generation == wish.generation) {
   c.bind = wish.generation;
   c.total = s->file[0].pgz.page_count;
   c.required = wish.required;
   c.resident = wish.resident;
   c.waves = wish.waves && wish.waves == wish.generation; /* installed, as PLAYER_ACK.md asks; received is not enough */
   memcpy(c.bundle, s->index.bundle, 17);
  }
 }
 uint8_t out[LS_CONFIRM_BYTES];
 size_t n = ls_build_confirm(out, &c);
 if (send_provider(to, (int)to_port, out, n)) count.tx_control++;  /* to the poll's own source address and port */
 count.confirmations++;
}

static void session_fail(unsigned d, const char *why);

static void handle_control(unsigned dst_port, const uint8_t src[4], unsigned src_port, const uint8_t *payload, size_t len, uint64_t now)
{
 struct ls_packet p;
 if (!ls_parse(dst_port, payload, len, &p)) return;
 count.rx_control++;
 switch (p.kind) {
 case LS_PKT_ANNOUNCE: {
  /* The address in the packet is the provider's; a packet relayed from elsewhere is not believed. */
  if (memcmp(p.ip, src, 4) || !src_port) break;
  int extended = p.portmap_port != 0;
  unsigned portmap = extended ? p.portmap_port : (unsigned)opt.portmap_port;
  if (provider.present && !provider_is(src, src_port)) {
   /* One provider at a time, the first heard. But a server that announces itself for this unit (the XZ Mods
      extension) takes the place of one that announces as OverCue's does: that one serves other players, and
      it announces to every address it was given, this unit's included. Not one given up as mute within
      LS_MUTE_RETRY_US: it would take the place of an answering provider again at every announcement. */
   struct other_provider *o = other_heard(src, src_port, portmap, extended, 0, now);
   if (!provider_prefer(o) || (o->mute_us && now - o->mute_us < LS_MUTE_RETRY_US)) break;
   memset(o, 0, sizeof *o);
   provider_forget("a server for this unit announced itself");
  }
  if (!provider.present) {
   /* With no provider in use, one given up as mute a moment ago waits while another is heard. */
   struct other_provider *o = other_find(src, src_port);
   if (o && o->mute_us && now - o->mute_us < LS_MUTE_RETRY_US) {
    for (unsigned i = 0; i < OTHER_PROVIDERS; i++)
     if (&others[i] != o && others[i].heard_us && now - others[i].heard_us < OTHERS_RECENT_US &&
         !(others[i].mute_us && now - others[i].mute_us < LS_MUTE_RETRY_US)) { o->heard_us = now; o = NULL; break; }
    if (!o) break;
   }
   if (o) memset(o, 0, sizeof *o);
   provider_adopt(src, src_port, portmap, extended, now);
   break;
  }
  provider.heard_us = now;
  provider.announced_us = now;
  provider.extended = extended;
  /* OverCue's queue status lists the jobs (under the shared receiver number, overcue_receiver). An entry for a
     deck's own source and track means the provider is working on it: the ask is not refused while it is listed,
     and published pages say "look now". */
  if (p.queue_status && extended && !provider.queue_seen) { provider.queue_seen = 1; logj("queue_status", "\"from\":\"server\""); }
  for (unsigned i = 0; i < p.entries; i++)
   for (unsigned d = 0; d < LS_DECKS; d++)
    if (p.entry[i].key && p.entry[i].key == session[d].key && p.entry[i].source == session[d].source &&
        session[d].state >= LS_ASKED && session[d].state <= LS_RECEIVING) {
     session[d].entry_us = now;
     /* The XZ Mods app's server says its job failed (it could not read the track from the stick, or separate it):
        the deck shows the failure instead of waiting. An entry seen within 1.5 s of this ask can be the one before
        it (the server keeps a failed job until the deck asks again). */
     if (p.entry[i].state == 5) {
      if (extended && session[d].first_ask_us && now > session[d].first_ask_us + 1500000u) session_fail(d, "the stems server could not prepare this track");
      continue;
     }
     uint8_t percent = p.entry[i].total ? (uint8_t)(1u + 100u * (p.entry[i].published < p.entry[i].total ? p.entry[i].published : p.entry[i].total) / p.entry[i].total) : 0;
     provider.progress_us = now; /* it works on a deck's track */
     if (session[d].queue_state != p.entry[i].state || session[d].queue_percent != percent) {
      session[d].queue_state = p.entry[i].state;
      session[d].queue_percent = percent;
      session_publish(d);
     }
     if (session[d].state != LS_ASKED) continue;
     session[d].asked_since_us = now;
     if (!session[d].queued_us) session[d].queued_us = now;
     if (p.entry[i].published && !session[d].published_us) session[d].published_us = now;
     if (p.entry[i].published) session[d].index_at_us = 0;
    }
  if (provider.portmap_port != portmap) { /* another file service: look its ports up again */
   provider.portmap_port = (uint16_t)portmap;
   provider.ports_ok = 0;
   provider.mounted = 0;
   bundle_cache_clear();
  }
  break;
 }
 case LS_PKT_PROBE:
  if (memcmp(p.ip, src, 4) || !src_port) break;
  if (!provider.present) provider_adopt(src, src_port, (unsigned)opt.portmap_port, 0, now); /* before any announcement */
  if (!provider_is(src, src_port)) {
   other_heard(src, src_port, (unsigned)opt.portmap_port, 0, 1, now);
   break;
  }
  provider.heard_us = now;
  provider.announced_us = now;
  provider_answered("poll", now);
  answer_probe(&p, src, src_port, 1);
  break;
 case LS_PKT_SERVED:
  if (provider_is(src, src_port)) {
   provider.heard_us = now;
   for (unsigned d = 0; d < LS_DECKS; d++)
    if (session[d].state == LS_ASKED && session[d].key == p.key) session[d].index_at_us = 0; /* look now */
  }
  break;
 case LS_PKT_KEEPALIVE:
  /* OverCue's keep-alive comes from another socket than its control packets. With two providers at one
     address, one that announces for this unit is known by its control port. */
  if (provider.present && !memcmp(provider.ip, src, 4) && !memcmp(p.ip, src, 4) && (!provider.extended || src_port == provider.control_port)) {
   provider.heard_us = now;
   provider.device = p.device;
   memcpy(provider.name, p.name, sizeof provider.name);
  }
  break;
 default:
  break;
 }
}

/* ---- receiving provider packets ---------------------------------------------------------------------------- */

#if defined(__linux__)
/* IPv4, UDP, not a fragment, destination port 50000-50002. */
static struct sock_filter port_filter[] = {
 BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 12),
 BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ETH_P_IP, 0, 9),
 BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 23),
 BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_UDP, 0, 7),
 BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 20),
 BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x3fff, 5, 0),
 BPF_STMT(BPF_LDX | BPF_B | BPF_MSH, 14),
 BPF_STMT(BPF_LD | BPF_H | BPF_IND, 16),
 BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, LS_PORT_ANNOUNCE, 0, 2),
 BPF_JUMP(BPF_JMP | BPF_JGT | BPF_K, LS_PORT_CONTROL, 1, 0),
 BPF_STMT(BPF_RET | BPF_K, 0x40000),
 BPF_STMT(BPF_RET | BPF_K, 0),
};

static int tap_open(void)
{
 unsigned ifindex = if_nametoindex(opt.iface);
 if (!ifindex) return -1;
 int fd = socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, 0);
 if (fd < 0) return -1;
 struct sock_fprog prog = {sizeof port_filter / sizeof port_filter[0], port_filter};
 struct sockaddr_ll a;
 memset(&a, 0, sizeof a);
 a.sll_family = AF_PACKET;
 /* ETH_P_ALL: only taps for every protocol get the unit's own outgoing frames (the stock keep-alive that names the
    Link address); the filter above still passes IPv4 UDP to ports 50000-50002 and nothing else. */
 a.sll_protocol = htons(ETH_P_ALL);
 a.sll_ifindex = (int)ifindex;
 if (setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &prog, sizeof prog) != 0 || bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
  logj("tap_failed", "\"iface\":\"%s\",\"errno\":%d", opt.iface, errno);
  close(fd);
  return -1;
 }
 return fd;
}

static int interface_address(uint8_t out[4])
{
 int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
 if (fd < 0) return 0;
 struct ifreq request;
 memset(&request, 0, sizeof request);
 snprintf(request.ifr_name, sizeof request.ifr_name, "%s", opt.iface);
 int ok = ioctl(fd, SIOCGIFADDR, &request) == 0 && request.ifr_addr.sa_family == AF_INET;
 if (ok) memcpy(out, &((struct sockaddr_in *)&request.ifr_addr)->sin_addr, 4);
 close(fd);
 return ok && (out[0] | out[1] | out[2] | out[3]);
}

/* The unit's address on the Link, from the stock player's own keep-alive. A change (DHCP, link-local) moves the
   sending socket to the new address on the next pass. */
static void learn_link_address(const uint8_t address[4])
{
 if (opt.unit_ip) return; /* given on the command line (host tests) */
 if (!(address[0] | address[1] | address[2] | address[3]) || address[0] == 127 || (address[0] & 0xf0) == 0xe0) return;
 if (unit_ok && !memcmp(unit_ip, address, 4)) return;
 char text[16];
 ip_text(address, text);
 logj("link_address", "\"unit\":\"%s\",\"was\":%d", text, unit_ok);
 memcpy(unit_ip, address, 4);
 unit_ok = 1;
 if (tx_fd >= 0) {
  close(tx_fd);
  tx_fd = -1;
 }
}
#endif

static int udp_open(const uint8_t ip[4], int port, int device)
{
 int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
 if (fd < 0) return -1;
 struct sockaddr_in a;
 memset(&a, 0, sizeof a);
 a.sin_family = AF_INET;
 a.sin_port = htons((uint16_t)port);
 memcpy(&a.sin_addr, ip, 4);
#if defined(__linux__)
 if (device && setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, opt.iface, (socklen_t)strlen(opt.iface) + 1) != 0)
  logj("bind_device_failed", "\"errno\":%d", errno);
#else
 (void)device;
#endif
 int yes = 1;
 if (!port) setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes); /* the sending socket: broadcast fallback */
 /* The sending socket also receives the file service's answers, up to READ_WINDOW_MAX 8 KB reads at once (the
    kernel caps this at its rmem_max; best effort). */
 int room = 512 * 1024;
 if (!port) setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &room, sizeof room);
 if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
  logj("udp_failed", "\"port\":%d,\"errno\":%d", port, errno);
  close(fd);
  return -1;
 }
 return fd;
}

/* Reads every waiting provider packet. */
static void drain_control(void)
{
 static uint8_t frame[2048];
 for (int n = 0; n < 64; n++) {
  uint64_t now = mono_us();
  if (opt.control_port) {
   struct sockaddr_in from;
   socklen_t from_len = sizeof from;
   ssize_t got = recvfrom(rx_fd, frame, sizeof frame, MSG_DONTWAIT, (struct sockaddr *)&from, &from_len);
   if (got < 0) return;
   if (got < 12) continue;
   uint8_t src[4];
   memcpy(src, &from.sin_addr, 4);
   handle_control(frame[10] == 0x06 ? LS_PORT_ANNOUNCE : LS_PORT_CONTROL, src, ntohs(from.sin_port), frame, (size_t)got, now);
   continue;
  }
#if defined(__linux__)
  struct sockaddr_ll from;
  socklen_t from_len = sizeof from;
  ssize_t got = recvfrom(rx_fd, frame, sizeof frame, MSG_DONTWAIT | MSG_TRUNC, (struct sockaddr *)&from, &from_len);
  if (got < 0) return;
  if ((size_t)got > sizeof frame || got < 14 + 20 + 8) continue;
  const uint8_t *ip = frame + 14;
  size_t header = (size_t)(ip[0] & 15u) * 4u;
  if ((ip[0] >> 4) != 4 || header < 20 || (size_t)got < 14 + header + 8) continue;
  const uint8_t *udp = ip + header;
  size_t udp_len = (size_t)udp[4] << 8 | udp[5];
  if (udp_len < 8 || 14 + header + udp_len > (size_t)got) continue;
  if (from.sll_pkttype == PACKET_OUTGOING) {
   /* The stock player's own keep-alive names the address the unit has on the Link (link-local on a network
      without DHCP for it, even when the mods gave eth0 another address). OverCue accepts OVPC and file reads
      only from that address. */
   const uint8_t *p = udp + 8;
   size_t n = udp_len - 8;
   unsigned sport = (unsigned)udp[0] << 8 | udp[1], dport = (unsigned)udp[2] << 8 | udp[3];
   (void)sport; /* the stock player sends its keep-alives from ephemeral ports (unit capture, 2026-11-25) */
   if (dport == LS_PORT_ANNOUNCE && n >= 0x30 && !memcmp(p, "Qspt1WmJOL", 10) && p[0x0a] == 0x06 &&
       p[0x24] >= 1 && p[0x24] <= 6 && !memcmp(p + 0x2c, ip + 12, 4)) {
    learn_link_address(p + 0x2c);
    if (!memcmp(p + 0x2c, unit_ip, 4)) own_seen_us[p[0x24]] = now;
   }
   continue;
  }
  if (!unit_ok || memcmp(ip + 16, unit_ip, 4)) continue; /* addressed to the unit only */
  handle_control((unsigned)udp[2] << 8 | udp[3], ip + 12, (unsigned)udp[0] << 8 | udp[1], udp + 8, udp_len - 8, now);
#else
  return;
#endif
 }
}

/* ---- RPC --------------------------------------------------------------------------------------------------- */

static uint8_t rpc_rx[LS_RPC_MAX];
static uint64_t rpc_quiet_until_us; /* after a call went unanswered: further calls fail at once for a second */

/* One call, three tries (250, 500, 1000 ms). Provider packets are served while it waits.
   0 with the results in *body; -1 no usable answer. */
static int rpc(uint32_t port, const uint8_t *call, size_t call_len, uint32_t xid, const uint8_t **body, size_t *body_len)
{
 static const int wait_ms[3] = {250, 500, 1000};
 if (!call_len || !provider.present || mono_us() < rpc_quiet_until_us) return -1;
 count.rpc_calls++;
 for (int attempt = 0; attempt < 3 && !stop_requested; attempt++) {
  if (attempt) count.rpc_retries++;
  if (!send_to(provider.ip, (int)port, call, call_len)) return -1;
  uint64_t deadline = mono_us() + (uint64_t)wait_ms[attempt] * 1000u;
  for (;;) {
   uint64_t now = mono_us();
   if (now >= deadline) break;
   struct pollfd fds[2] = {{tx_fd, POLLIN, 0}, {rx_fd, POLLIN, 0}};
   int ready = poll(fds, 2, (int)((deadline - now) / 1000u) + 1);
   if (ready < 0 && errno != EINTR) return -1;
   if (ready <= 0) continue;
   if (fds[1].revents & POLLIN) drain_control();
   if (!(fds[0].revents & POLLIN)) continue;
   struct sockaddr_in from;
   socklen_t from_len = sizeof from;
   ssize_t got = recvfrom(tx_fd, rpc_rx, sizeof rpc_rx, MSG_DONTWAIT, (struct sockaddr *)&from, &from_len);
   if (got < 0 || !provider.present || memcmp(&from.sin_addr, provider.ip, 4)) continue;
   int verdict = ls_rpc_reply(rpc_rx, (size_t)got, xid, body, body_len);
   if (!verdict) continue; /* an answer to an earlier try or call */
   count.rpc_bytes += (uint64_t)got;
   /* Not an answer to the unit's control packets: OverCue's file service has ports of its own and replies even
      while another program takes everything sent to its control port (lab, 2026-11-26). */
   return verdict > 0 ? 0 : -1;
  }
 }
 count.rpc_timeouts++;
 rpc_quiet_until_us = mono_us() + 1000000u;
 return -1;
}

static int provider_ready(void)
{
 uint8_t call[256];
 const uint8_t *body;
 size_t n;
 if (!provider.present) return 0;
 if (!provider.ports_ok) {
  uint32_t xid = ++next_xid;
  if (!provider.portmap_port) return 0;
  if (rpc(provider.portmap_port, call, ls_rpc_getport(call, sizeof call, xid, LS_PROG_MOUNT, 1), xid, &body, &n) ||
      ls_rpc_port_result(body, n, &provider.mount_port))
   return 0;
  xid = ++next_xid;
  if (rpc(provider.portmap_port, call, ls_rpc_getport(call, sizeof call, xid, LS_PROG_NFS, 2), xid, &body, &n) ||
      ls_rpc_port_result(body, n, &provider.nfs_port))
   return 0;
  provider.ports_ok = 1;
 }
 if (!provider.mounted) {
  uint32_t xid = ++next_xid;
  if (rpc(provider.mount_port, call, ls_rpc_mount(call, sizeof call, xid, "/C/"), xid, &body, &n) ||
      ls_rpc_mount_result(body, n, provider.root))
   return 0;
  provider.mounted = 1;
  logj("mounted", "\"mount_port\":%u,\"nfs_port\":%u", provider.mount_port, provider.nfs_port);
 }
 return 1;
}

/* 0 found; 1 no such name (or another service status); -1 no answer. */
static int lookup(const uint8_t dir[LS_FH_BYTES], const char *name, uint8_t out[LS_FH_BYTES], uint32_t *size)
{
 uint8_t call[512];
 const uint8_t *body;
 size_t n;
 uint32_t xid = ++next_xid, type = 0;
 if (rpc(provider.nfs_port, call, ls_rpc_lookup(call, sizeof call, xid, dir, name), xid, &body, &n)) return -1;
 int status = ls_rpc_lookup_result(body, n, out, &type, size);
 return status == 0 ? 0 : status > 0 ? 1 : -1;
}

/* Reads [offset, offset + want) of a file into out. Bytes read, which is short at the file's end; -1 no answer. */
/* Reads [offset, offset + want) of a file with several NFS reads in flight (NFS version 2 reads at most 8 KB a
   call). One call at a time made every page cost about 15 round trips: against OverCue Desktop on this network
   7.4 ms each, 1.1 MB/s, about playing speed for its 96 kHz pages (unit, 2026-11-27: 28,131 calls for 1,899 pages
   in 207 s). The window grows by one after a range read without a retry and halves after one (8 KB answers travel
   as six fragments: a burst a busy path drops shows as a retry). Each call keeps its own xid through its three tries
   (250, 500, 1000 ms), as rpc() does; provider packets are served while it waits. Returns the bytes read (short only
   at the end of the file) or -1. */
/* At most 4 calls in flight (2026-11-27): OverCue Desktop answers one call at a time (about 4.7 ms each with 16 in
   flight or with 4), so more gain nothing there; and with 16 in flight, and a first 32 KB call, a helper's later asks
   to OverCue were taken and never published (r146-r149, 5 of 7), while a fresh helper's first ask always was. */
#define READ_WINDOW_MAX 4u
static unsigned read_window = 2;
/* Bytes asked per call: 32 KB first (OverCue Desktop answered every 8 KB call in about 4.7 ms however many were in
   flight, a cost per call on its side: unit, r146, 2026-11-27); a server that answers less than asked (NFS version 2
   allows 8 KB; most cap there) sets it to what it answered, for good. In-flight bytes stay within 128 KB: the unit's
   socket receive buffer is capped at rmem_max = 128 KB. */
#define READ_FLIGHT_BYTES 131072u
static uint32_t read_chunk = LS_READ_CHUNK; /* 8 KB, as NFS version 2 allows; a server's shorter answer lowers it */
static uint8_t read_rx[65536 + 1024];
static long read_range(const uint8_t file[LS_FH_BYTES], uint64_t offset, uint32_t want, uint8_t *out)
{
 static const int wait_ms[3] = {250, 500, 1000};
 struct { uint32_t xid, at, ask; uint64_t deadline; int tries, busy; uint8_t call[128]; size_t len; } fly[READ_WINDOW_MAX];
 memset(fly, 0, sizeof fly);
 if (!provider.present || mono_us() < rpc_quiet_until_us) return -1;
 uint32_t issued = 0, done = 0, end = want; /* end: lowered when the file turns out shorter */
 unsigned window = read_window < 1 ? 1 : read_window > READ_WINDOW_MAX ? READ_WINDOW_MAX : read_window;
 unsigned bytes_cap = READ_FLIGHT_BYTES / read_chunk;
 if (window > bytes_cap) window = bytes_cap ? bytes_cap : 1;
 int retried = 0;
 for (;;) {
  unsigned flying = 0;
  for (unsigned i = 0; i < READ_WINDOW_MAX; i++) flying += fly[i].busy;
  /* Every byte up to `end` is in: the gaps a short answer left were asked again below. */
  if (!flying && issued >= end) break;
  for (unsigned i = 0; i < window && issued < end && !stop_requested; i++) {
   if (fly[i].busy) continue;
   uint32_t ask = end - issued > read_chunk ? read_chunk : end - issued;
   fly[i].xid = ++next_xid;
   fly[i].at = issued;
   fly[i].ask = ask;
   fly[i].tries = 0;
   fly[i].len = ls_rpc_read(fly[i].call, sizeof fly[i].call, fly[i].xid, file, (uint32_t)(offset + issued), ask);
   if (!fly[i].len || !send_to(provider.ip, (int)provider.nfs_port, fly[i].call, fly[i].len)) return -1;
   count.rpc_calls++;
   fly[i].deadline = mono_us() + (uint64_t)wait_ms[0] * 1000u;
   fly[i].busy = 1;
   issued += ask;
  }
  if (stop_requested) return -1;
  uint64_t now = mono_us(), soonest = UINT64_MAX;
  for (unsigned i = 0; i < READ_WINDOW_MAX; i++) {
   if (!fly[i].busy) continue;
   if (now >= fly[i].deadline) {
    if (++fly[i].tries >= 3) {
     count.rpc_timeouts++;
     rpc_quiet_until_us = mono_us() + 1000000u;
     read_window = window / 2 ? window / 2 : 1;
     return -1;
    }
    count.rpc_retries++;
    retried = 1;
    if (!send_to(provider.ip, (int)provider.nfs_port, fly[i].call, fly[i].len)) return -1;
    fly[i].deadline = now + (uint64_t)wait_ms[fly[i].tries] * 1000u;
   }
   if (fly[i].deadline < soonest) soonest = fly[i].deadline;
  }
  if (soonest == UINT64_MAX) continue;
  struct pollfd fds[2] = {{tx_fd, POLLIN, 0}, {rx_fd, POLLIN, 0}};
  int ready = poll(fds, 2, (int)((soonest > now ? soonest - now : 0) / 1000u) + 1);
  if (ready < 0 && errno != EINTR) return -1;
  if (ready <= 0) continue;
  if (fds[1].revents & POLLIN) drain_control();
  if (!(fds[0].revents & POLLIN)) continue;
  /* Every answer waiting now, before the next calls go out. */
  for (;;) {
   struct sockaddr_in from;
   socklen_t from_len = sizeof from;
   ssize_t got = recvfrom(tx_fd, read_rx, sizeof read_rx, MSG_DONTWAIT, (struct sockaddr *)&from, &from_len);
   if (got < 0) break;
   if (got < 4 || !provider.present || memcmp(&from.sin_addr, provider.ip, 4)) continue;
   uint32_t xid = (uint32_t)read_rx[0] << 24 | (uint32_t)read_rx[1] << 16 | (uint32_t)read_rx[2] << 8 | read_rx[3];
   unsigned i = 0;
   while (i < READ_WINDOW_MAX && !(fly[i].busy && fly[i].xid == xid)) i++;
   if (i == READ_WINDOW_MAX) continue; /* an answer to an earlier try or call */
   const uint8_t *body, *data;
   size_t n;
   uint32_t count_got = 0;
   int verdict = ls_rpc_reply(read_rx, (size_t)got, xid, &body, &n);
   if (!verdict) continue;
   count.rpc_bytes += (uint64_t)got;
   if (verdict < 0 || ls_rpc_read_result(body, n, &data, &count_got) || count_got > fly[i].ask) return -1;
   memcpy(out + fly[i].at, data, count_got);
   fly[i].busy = 0;
   done += count_got;
   if (count_got < fly[i].ask) {
    /* Short: the end of the file, or a server that answers less than asked. Ask the rest of this call again;
       a call that brought nothing ends the range there. A short answer inside the range is the server's limit. */
    if (count_got && fly[i].at + count_got < end && count_got < read_chunk && count_got >= 1024u) {
     logj("read_size", "\"asked\":%u,\"answered\":%u", read_chunk, count_got);
     read_chunk = count_got;
    }
    if (!count_got) { if (fly[i].at < end) end = fly[i].at; }
    else {
     for (unsigned j = 0; j < READ_WINDOW_MAX; j++)
      if (!fly[j].busy) {
       fly[j].xid = ++next_xid;
       fly[j].at = fly[i].at + count_got;
       fly[j].ask = fly[i].ask - count_got;
       fly[j].tries = 0;
       fly[j].len = ls_rpc_read(fly[j].call, sizeof fly[j].call, fly[j].xid, file, (uint32_t)(offset + fly[j].at), fly[j].ask);
       if (!fly[j].len || !send_to(provider.ip, (int)provider.nfs_port, fly[j].call, fly[j].len)) return -1;
       count.rpc_calls++;
       fly[j].deadline = mono_us() + (uint64_t)wait_ms[0] * 1000u;
       fly[j].busy = 1;
       break;
      }
    }
   }
  }
 }
 if (end < want) {
  /* The file ended early: every byte before `end` must be in, and calls past it brought nothing. */
  done = end;
 }
 read_window = retried ? (window / 2 ? window / 2 : 1) : window < READ_WINDOW_MAX ? window + 1 : READ_WINDOW_MAX;
 return (long)done;
}

/* ---- sessions ------------------------------------------------------------------------------------------------ */

static void session_publish(unsigned d)
{
 const struct session *s = &session[d];
 struct ls_bus_session copy, *o = &copy;
 memset(o, 0, sizeof *o);
 o->generation = s->generation;
 o->state = s->state;
 o->key = s->key;
 memset(o->bundle, 0, sizeof o->bundle);
 if (s->bound) memcpy(o->bundle, s->index.bundle, 17);
 o->sample_rate = s->bound ? s->file[0].pgz.sample_rate : 0;
 o->page_count = s->bound ? s->file[0].pgz.page_count : 0;
 o->codec = s->bound ? s->file[0].pgz.codec : 0;
 o->frames = s->bound ? s->index.frames : 0;
 for (unsigned f = 0; f < LS_FILES; f++) o->published[f] = s->bound ? s->file[f].published : 0;
 o->asks_sent = s->asks_sent;
 o->table_reads = s->table_reads;
 o->pages_served = s->pages_served;
 memcpy(o->error, s->error, sizeof o->error);
 if (s->held) o->detail = LS_DETAIL(LS_DETAIL_WAITING_TURN, s->turn_deck, 0);
 else if (s->queue_state == 1 || s->queue_state == 4) o->detail = LS_DETAIL(LS_DETAIL_PROCESSING, 0, s->queue_percent);
 else if (s->queue_state == 2 || s->queue_state == 3) o->detail = LS_DETAIL(LS_DETAIL_QUEUED, 0, s->queue_percent);
 ls_seq_write(&bus->session[d], o, sizeof *o);
}

/* Read ahead: after the player took page p of a stem file, the helper reads page p + 1 of that file while the
   player decodes and builds (the store asks the three singles' pages in step, playhead first and onward), so the
   next wish is answered from memory instead of after a network read. One page per stem file and deck. */
static struct ahead_page {
 int valid;
 uint32_t page, compressed;
 uint8_t data[LS_PAGE_DATA_MAX];
} ahead[LS_DECKS][3];
static struct { int want; uint32_t page; } ahead_next[LS_DECKS][3];
static uint32_t ahead_hits, ahead_reads;

static void session_unbind(struct session *s)
{
 unsigned d = (unsigned)(s - session);
 if (d < LS_DECKS)
  for (unsigned f = 0; f < 3; f++) { ahead[d][f].valid = 0; ahead_next[d][f].want = 0; }
 for (unsigned f = 0; f < LS_FILES; f++) {
  free(s->file[f].entry);
  free(s->file[f].known);
 }
 memset(s->file, 0, sizeof s->file);
 s->bound = 0;
}

static void bitmap_clear(unsigned d, uint32_t generation)
{
 struct ls_bus_pages *p = &bus->pages[d];
 for (unsigned f = 0; f < LS_FILES; f++)
  for (unsigned w = 0; w < LS_BITMAP_WORDS; w++) __atomic_store_n(&p->bitmap[f][w], 0, __ATOMIC_RELEASE);
 __atomic_store_n(&p->generation, generation, __ATOMIC_RELEASE);
}

static void session_fail(unsigned d, const char *why)
{
 struct session *s = &session[d];
 s->state = LS_ERROR;
 snprintf(s->error, sizeof s->error, "%s", why);
 logj("session_error", "\"deck\":%u,\"key\":%u,\"why\":\"%s\"", d + 1, s->key, why);
 session_publish(d);
}

/* The player numbers this unit announces on the Link at its address: 1 and 2 from the stock player, 3 and 4 as
   well with PRO DJ LINK DECKS 3/4. Seen in the unit's own keep-alives on the tap; 1 and 2 until one was seen. */
static unsigned own_numbers(uint64_t now)
{
 unsigned mask = 0;
 for (unsigned n = 1; n <= 6; n++)
  if (own_seen_us[n] && now - own_seen_us[n] < 5000000u) mask |= 1u << n;
 return mask ? mask : (1u << 1) | (1u << 2);
}

/* OverCue Desktop 2.2.74 serves one index per client address, and with several players at one address it is
   the index of the highest-numbered one (lab, 2026-11-25: deck 1's listed track vanished from the index the
   moment player 2 appeared at the same address; a request naming player 2 as the receiver for deck 1's track
   was listed there). So every request to OverCue names that player as the receiver; source and track are the
   asking deck's own. One receiver holds any number of jobs: in the lab both decks' tracks were listed together and
   both completed, whether asked together, back to back or one mid-transfer (OverCue separates one track at a time,
   the newest request first). This extends to decks 3/4 unchanged. */
/* The one deck whose track an OverCue-type provider may read now, or -1 when none waits (or toward the XZ Mods app,
   which reads a unit under one lock itself). The stock file service dies under two readers at once, and such a
   provider reads on its own as well as on request: it looks up every track it sees loaded in our poll answers, and
   after a restart it resumes its saved jobs (unit, 2026-11-25: the player died 18 s after the owner's phone app
   was reopened with both decks loaded). So only the deck whose turn it is shows its track and asks; a deck waiting
   its turn answers polls as empty. A turn lasts until the deck's stems are complete (every page published: the
   provider is done with the file; the owner's phone publishes pages while it still reads, and the player died
   19 s after a turn that ended at the first page, 2026-11-25), its session ends in any way, or 90 s unlisted /
   10 min listed. Decks that never asked go before decks
   whose turn ran out; lower decks first. */
static int deck_active(unsigned o, uint64_t now)
{
 const struct session *t = &session[o];
 return t->asks_sent && ((t->state == LS_ASKED && now - t->first_ask_us < HOLD_ASKED_US) ||
                         ((t->state == LS_LISTED || t->state == LS_RECEIVING) && now - t->listed_us < HOLD_LISTED_US));
}

static int overcue_turn(uint64_t now)
{
 if (!provider.present || provider.extended) return -1;
 for (unsigned o = 0; o < LS_DECKS; o++)
  if (deck_active(o, now)) return (int)o;
 for (unsigned o = 0; o < LS_DECKS; o++)
  if (session[o].state == LS_ASKED && !session[o].asks_sent) return (int)o;
 for (unsigned o = 0; o < LS_DECKS; o++)
  if (session[o].state == LS_ASKED) return (int)o;
 return -1;
}

static uint8_t overcue_receiver(uint64_t now)
{
 unsigned mask = own_numbers(now), top = 1;
 for (unsigned n = 1; n <= 6; n++)
  if (mask & (1u << n)) top = n;
 return (uint8_t)top;
}

static void send_request(unsigned d, uint8_t action, uint16_t page)
{
 const struct session *s = &session[d];
 uint8_t out[LS_REQUEST_BYTES], receiver = (uint8_t)(d + 1);
 if (!provider.extended) {
  /* OverCue (PROVIDER_PROTOCOL.md, request v6): 0x1a is the press/load sequence, and action 3 is LOOKUP, not a
     cancel. A track change on the deck is how OverCue learns that the stems are no longer wanted. */
  if (action == LS_ACTION_CANCEL) return;
  page = (uint16_t)s->generation;
  receiver = overcue_receiver(mono_us());
 }
 send_control(out, ls_build_request(out, s->source, s->slot, s->key, receiver, action, page));
}

/* OVPC version 1 for every player number this unit announces, to an OverCue provider, once a second. The
   stock player's keep-alives give the same numbers and this address; the unit keeps its own name. */
static void send_ovpc(uint64_t now)
{
 static uint64_t at_us;
 if (!unit_ok || now < at_us) return;
 at_us = now + OVPC_REPEAT_US;
 unsigned mask = own_numbers(now);
 for (int target = -1; target < OTHER_PROVIDERS; target++) {
  const uint8_t *ip;
  unsigned port;
  if (target < 0) {
   if (!provider.present || provider.extended) continue;
   ip = provider.ip;
   port = provider.control_port;
  } else {
   continue; /* other providers: see others[] */
  }
  for (unsigned n = 1; n <= 6; n++) {
   if (!(mask & (1u << n))) continue;
   uint8_t out[LS_OVPC_BYTES];
   size_t len = ls_build_ovpc(out, (uint8_t)n, unit_ip, run_id);
   if (len && send_provider(ip, (int)port, out, len)) count.ovpc++; /* 50002 for OverCue */
  }
 }
}

/* The wish changed its track: forget the old one. */
static void session_reset(unsigned d, const struct ls_bus_wish *wish)
{
 struct session *s = &session[d];
 if (s->asked && provider.present && s->key) send_request(d, LS_ACTION_CANCEL, 0);
 session_unbind(s);
 memset(s, 0, sizeof *s);
 s->generation = wish->generation;
 s->key = wish->loaded ? wish->key : 0;
 s->source = wish->source;
 s->slot = wish->slot;
 s->kind = wish->kind;
 s->state = provider.present ? LS_IDLE : LS_NO_PROVIDER;
 bitmap_clear(d, wish->generation);
 session_publish(d);
}

/* Reads the provider's index and, when it lists the track, the four files' handles and headers. */
/* Why the index looks of an ask did not list its track yet: logged every 20 looks (5 s) and at a refusal. */
static struct look_stats { uint32_t looks, not_ready, no_lookup, size_bad, short_read, not_found, last_size, last_got; } look[LS_DECKS];
static void look_say(unsigned d, const char *why)
{
 const struct look_stats *l = &look[d];
 logj("looks", "\"deck\":%u,\"why\":\"%s\",\"looks\":%u,\"not_ready\":%u,\"no_lookup\":%u,\"size_bad\":%u,\"short_read\":%u,"
      "\"not_found\":%u,\"size\":%u,\"got\":%u,\"read_window\":%u,\"read_chunk\":%u",
      d + 1, why, l->looks, l->not_ready, l->no_lookup, l->size_bad, l->short_read, l->not_found, l->last_size, l->last_got,
      read_window, read_chunk);
}

/* Validates and binds a bundle's four PGZ files under CDJMODS/stems/<bundle>/.
   from_cache == 0: normal listing after ASK (header errors fail the session).
   from_cache != 0: read-only cache check (errors or missing/unpopulated files return 0 without failing the session).
   verify_populated != 0 (used for remembered LRU bundles not in index.json): confirms page 0 and the last page of
   drums are published so an evicted/stub bank is never bound. Returns 1 when bound, 0 otherwise. */
static int session_bind_bundle(unsigned d, const uint8_t mods[LS_FH_BYTES], const struct ls_index_entry *entry,
                               int from_cache, int verify_populated, const char *via)
{
 struct session *s = &session[d];
 uint8_t stems[LS_FH_BYTES], folder[LS_FH_BYTES];
 if (s->bound) {
  /* After a provider came back: the same bundle and length carry on, anything else ends the stems. */
  if (strcmp(entry->bundle, s->index.bundle) || entry->frames != s->index.frames) {
   if (!from_cache) session_fail(d, "the provider now offers another bundle");
   return 0;
  }
 }
 struct stem_file fresh[LS_FILES];
 memset(fresh, 0, sizeof fresh);
 if (lookup(mods, "stems", stems, NULL) || lookup(stems, entry->bundle, folder, NULL)) return 0;
 for (unsigned f = 0; f < LS_FILES; f++) {
  uint8_t header[LS_PGZ_HEADER];
  if (lookup(folder, file_name[f], fresh[f].handle, NULL)) return 0;
  if (read_range(fresh[f].handle, 0, LS_PGZ_HEADER, header) != (long)LS_PGZ_HEADER) return 0;
  if (ls_pgz_header(header, entry->frames, &fresh[f].pgz)) {
   if (!from_cache) session_fail(d, "a stem file's header does not fit the index");
   return 0;
  }
  if (f && (fresh[f].pgz.codec != fresh[0].pgz.codec || fresh[f].pgz.page_count != fresh[0].pgz.page_count)) {
   if (!from_cache) session_fail(d, "the stem files disagree");
   return 0;
  }
 }
 if (entry->sample_rate && entry->sample_rate != fresh[0].pgz.sample_rate) {
  if (!from_cache) session_fail(d, "the index names another sample rate");
  return 0;
 }
 if (verify_populated) {
  uint8_t raw[LS_PGZ_ENTRY];
  struct ls_page_entry pe;
  uint32_t last = fresh[0].pgz.page_count - 1u;
  if (read_range(fresh[0].handle, LS_PGZ_HEADER, LS_PGZ_ENTRY, raw) != (long)LS_PGZ_ENTRY ||
      ls_pgz_entry(raw, &fresh[0].pgz, 0, &pe) != 1)
   return 0;
  if (last && (read_range(fresh[0].handle, LS_PGZ_HEADER + (uint64_t)last * LS_PGZ_ENTRY, LS_PGZ_ENTRY, raw) != (long)LS_PGZ_ENTRY ||
               ls_pgz_entry(raw, &fresh[0].pgz, last, &pe) != 1))
   return 0;
 }
 if (s->bound) {
  for (unsigned f = 0; f < LS_FILES; f++) memcpy(s->file[f].handle, fresh[f].handle, LS_FH_BYTES);
 } else {
  for (unsigned f = 0; f < LS_FILES; f++) {
   fresh[f].entry = calloc(fresh[f].pgz.page_count, sizeof(struct ls_page_entry));
   fresh[f].known = calloc(fresh[f].pgz.page_count, 1);
   if (!fresh[f].entry || !fresh[f].known) {
    for (unsigned k = 0; k <= f; k++) { free(fresh[k].entry); free(fresh[k].known); }
    if (!from_cache) session_fail(d, "no memory for the page tables");
    return 0;
   }
  }
  memcpy(s->file, fresh, sizeof fresh);
  s->index = *entry;
  s->bound = 1;
 }
 s->state = LS_LISTED;
 s->held = 0;
 s->listed_us = mono_us();
 s->progress_us = s->good_read_us = s->listed_us;
 s->bad_read_us = 0;
 s->table_at_us = 0;
 provider_answered(from_cache ? "cache" : "listed", mono_us());
 if (from_cache)
  logj("cache_hit", "\"deck\":%u,\"key\":%u,\"bundle\":\"%s\",\"via\":\"%s\",\"pages\":%u,\"rate\":%u,\"codec\":%u",
       d + 1, s->key, entry->bundle, via, s->file[0].pgz.page_count, s->file[0].pgz.sample_rate, s->file[0].pgz.codec);
 else
  logj("listed", "\"deck\":%u,\"key\":%u,\"bundle\":\"%s\",\"pages\":%u,\"rate\":%u,\"codec\":%u", d + 1, s->key, entry->bundle,
       s->file[0].pgz.page_count, s->file[0].pgz.sample_rate, s->file[0].pgz.codec);
 session_publish(d);
 return 1;
}

/* Read-only NFS cache check (never sends ASK, never touches the XZ's USB).
   check_index != 0: also checks CDJMODS/index.json (used while held behind another deck's overcue_turn).
   Always checks the helper's 32-entry LRU of previously-completed bundles on this provider. Returns 1 on bind. */
static int session_look_cache(unsigned d, uint64_t now, int check_index)
{
 struct session *s = &session[d];
 static char text[INDEX_MAX + 1];
 uint8_t mods[LS_FH_BYTES], index[LS_FH_BYTES];
 uint32_t size = 0;
 if (!provider_ready()) return 0;
 if (lookup(provider.root, "CDJMODS", mods, NULL)) return 0;
 if (check_index && !lookup(mods, "index.json", index, &size) && size && size <= INDEX_MAX) {
  long got = read_range(index, 0, size, (uint8_t *)text);
  if (got >= 2) {
   text[got] = 0;
   struct ls_index_entry entry;
   if (ls_index_find(text, (size_t)got, s->key, &entry) == 1 &&
       session_bind_bundle(d, mods, &entry, 1, 0, "index"))
    return 1;
  }
 }
 struct bundle_cache_entry *ce = bundle_cache_find(s->source, s->slot, s->key);
 if (ce) {
  struct ls_index_entry entry;
  memset(&entry, 0, sizeof entry);
  memcpy(entry.bundle, ce->bundle, 17);
  entry.frames = ce->frames;
  entry.sample_rate = ce->sample_rate;
  if (session_bind_bundle(d, mods, &entry, 1, 1, "lru")) {
   ce->used_us = now;
   return 1;
  }
  bundle_cache_drop(s->source, s->slot, s->key);
 }
 return 0;
}

static void session_look(unsigned d, uint64_t now)
{
 struct session *s = &session[d];
 static char text[INDEX_MAX + 1];
 uint8_t mods[LS_FH_BYTES], index[LS_FH_BYTES];
 uint32_t size = 0;
 struct look_stats *l = &look[d];
 s->index_at_us = now + INDEX_POLL_US;
 if (!(++l->looks % 20u)) look_say(d, "waiting");
 if (!provider_ready()) { l->not_ready++; return; }
 if (lookup(provider.root, "CDJMODS", mods, NULL) || lookup(mods, "index.json", index, &size)) { l->no_lookup++; return; }
 l->last_size = size;
 if (!size || size > INDEX_MAX) { l->size_bad++; return; }
 long got = read_range(index, 0, size, (uint8_t *)text);
 l->last_got = got > 0 ? (uint32_t)got : 0;
 if (got < 2) { l->short_read++; return; }
 text[got] = 0;
 struct ls_index_entry entry;
 int found = ls_index_find(text, (size_t)got, s->key, &entry);
 if (found < 0) { session_fail(d, "the provider's index is not usable"); return; }
 if (!found) { l->not_found++; return; }
 memset(l, 0, sizeof *l);
 (void)session_bind_bundle(d, mods, &entry, 0, 0, "listed");
}

/* Reads table entries [first, first + count) of one file and records the published ones. -1 no answer. */
static int table_window(unsigned d, unsigned f, uint32_t first, uint32_t count)
{
 struct session *s = &session[d];
 struct stem_file *file = &s->file[f];
 static uint8_t raw[TABLE_WINDOW * LS_PGZ_ENTRY];
 if (first >= file->pgz.page_count) return 0;
 if (count > TABLE_WINDOW) count = TABLE_WINDOW;
 if (first + count > file->pgz.page_count) count = file->pgz.page_count - first;
 long got = read_range(file->handle, LS_PGZ_HEADER + (uint64_t)first * LS_PGZ_ENTRY, count * LS_PGZ_ENTRY, raw);
 s->table_reads++;
 uint64_t now = mono_us();
 if (got < 0) { s->bad_read_us = now; return -1; }
 s->good_read_us = now;
 uint32_t before = file->published;
 for (uint32_t i = 0; i < count && (i + 1) * LS_PGZ_ENTRY <= (uint32_t)got; i++) {
  uint32_t page = first + i;
  if (file->known[page]) continue;
  struct ls_page_entry entry;
  int verdict = ls_pgz_entry(raw + i * LS_PGZ_ENTRY, &file->pgz, page, &entry);
  if (verdict < 0) { session_fail(d, "a page table entry is not usable"); return -1; }
  if (!verdict) continue;
  file->entry[page] = entry;
  file->known[page] = 1;
  file->published++;
  __atomic_or_fetch(&bus->pages[d].bitmap[f][page / 32u], 1u << (page % 32u), __ATOMIC_RELEASE);
 }
 while (file->frontier < file->pgz.page_count && file->known[file->frontier]) file->frontier++;
 if (file->published != before) s->progress_us = provider.progress_us = now;
 return 0;
}

static void session_tables(unsigned d, uint64_t now, uint32_t want_page)
{
 struct session *s = &session[d];
 s->table_at_us = now + TABLE_POLL_US;
 int complete = 1;
 for (unsigned f = 0; f < LS_FILES && s->state != LS_ERROR; f++) {
  struct stem_file *file = &s->file[f];
  if (file->published >= file->pgz.page_count) continue;
  if (table_window(d, f, file->frontier, TABLE_WINDOW) < 0) return;
  if (s->state == LS_ERROR) return;
  /* Pages may be published out of order after a jump: look around the playhead, and walk the rest. */
  if (want_page != LS_NO_PAGE && want_page < file->pgz.page_count && !file->known[want_page] &&
      (want_page < file->frontier || want_page >= file->frontier + TABLE_WINDOW) && table_window(d, f, want_page, TABLE_WINDOW) < 0)
   return;
  if (file->published < file->pgz.page_count && file->frontier + TABLE_WINDOW < file->pgz.page_count) {
   if (file->scan <= file->frontier || file->scan >= file->pgz.page_count) file->scan = file->frontier + TABLE_WINDOW;
   if (table_window(d, f, file->scan, TABLE_WINDOW) < 0) return;
   file->scan += TABLE_WINDOW;
  }
  if (file->published < file->pgz.page_count) complete = 0;
 }
 if (s->state == LS_ERROR) return;
 uint32_t any = 0;
 for (unsigned f = 0; f < LS_FILES; f++) any |= s->file[f].published;
 uint32_t next = complete ? LS_COMPLETE : any ? LS_RECEIVING : LS_LISTED;
 if (next != s->state && next == LS_COMPLETE) {
  bundle_cache_put(s->source, s->slot, s->key, s->index.bundle, s->index.frames,
                   s->file[0].pgz.sample_rate, s->file[0].pgz.codec, s->file[0].pgz.page_count, mono_us());
  logj("complete", "\"deck\":%u,\"key\":%u,\"rpc_calls\":%u,\"rpc_retries\":%u,\"read_window\":%u,\"ahead_hits\":%u,\"ahead_reads\":%u", d + 1, s->key, count.rpc_calls, count.rpc_retries, read_window, ahead_hits, ahead_reads);
 }
 s->state = next;
 session_publish(d);
}

/* Answers a page wish of the player, if one waits. */
static void serve_page(unsigned d, uint64_t now)
{
 struct ls_bus_page *slot = &bus->page[d];
 uint32_t want = __atomic_load_n(&slot->want_seq, __ATOMIC_ACQUIRE);
 if (want == __atomic_load_n(&slot->done_seq, __ATOMIC_RELAXED)) return;
 struct session *s = &session[d];
 uint32_t generation = slot->generation, f = slot->file, page = slot->page;
 int32_t status = 1; /* not there yet: also the answer while the provider is away */
 if (generation != s->generation || !s->bound || s->state == LS_ERROR || s->state == LS_REFUSED || f >= LS_FILES ||
     page >= s->file[f < LS_FILES ? f : 0].pgz.page_count)
  status = -1;
 else if (provider.present && (s->state == LS_LISTED || s->state == LS_RECEIVING || s->state == LS_COMPLETE)) {
  struct stem_file *file = &s->file[f];
  if (!file->known[page]) (void)table_window(d, f, page, 8);
  if (s->state == LS_ERROR) status = -1;
  else if (file->known[page]) {
   const struct ls_page_entry *e = &file->entry[page];
   struct ahead_page *a = f < 3 ? &ahead[d][f] : NULL;
   int hit = a && a->valid && a->page == page && a->compressed == e->compressed && e->compressed <= LS_PAGE_DATA_MAX;
   if (hit) { memcpy(slot->data, a->data, e->compressed); ahead_hits++; }
   int ok = e->compressed <= LS_PAGE_DATA_MAX && (hit || read_range(file->handle, e->offset, e->compressed, slot->data) == (long)e->compressed);
   if (!hit && e->compressed <= LS_PAGE_DATA_MAX) *(ok ? &s->good_read_us : &s->bad_read_us) = mono_us();
   if (ok) {
    slot->offset = e->offset;
    slot->compressed = e->compressed;
    slot->bytes = e->bytes;
    memcpy(slot->sha, e->sha, 32);
    status = 0;
    s->pages_served++;
    if (!(s->pages_served % 300u))
     logj("pages", "\"deck\":%u,\"served\":%u,\"rpc_calls\":%u,\"rpc_retries\":%u,\"read_window\":%u,\"ahead_hits\":%u,\"ahead_reads\":%u",
          d + 1, s->pages_served, count.rpc_calls, count.rpc_retries, read_window, ahead_hits, ahead_reads);
    if (f < 3) { ahead_next[d][f].want = 1; ahead_next[d][f].page = page + 1; }
   }
  }
 }
 (void)now;
 slot->status = status;
 __atomic_store_n(&slot->done_seq, want, __ATOMIC_RELEASE);
 if (!status) session_publish(d);
}

/* Reads one page ahead for a deck while the player has no wish waiting: at most one network read per call, so a
   wish that comes in meanwhile waits for one page at most. 1 when it read one. */
static int read_ahead(unsigned d)
{
 struct ls_bus_page *slot = &bus->page[d];
 struct session *s = &session[d];
 if (!s->bound || !provider.present || !(s->state == LS_LISTED || s->state == LS_RECEIVING || s->state == LS_COMPLETE)) return 0;
 for (unsigned f = 0; f < 3; f++) {
  if (__atomic_load_n(&slot->want_seq, __ATOMIC_ACQUIRE) != __atomic_load_n(&slot->done_seq, __ATOMIC_RELAXED)) return 0;
  if (!ahead_next[d][f].want) continue;
  uint32_t page = ahead_next[d][f].page;
  struct stem_file *file = &s->file[f];
  struct ahead_page *a = &ahead[d][f];
  ahead_next[d][f].want = 0;
  if (page >= file->pgz.page_count || !file->known[page] || (a->valid && a->page == page)) continue;
  const struct ls_page_entry *e = &file->entry[page];
  if (e->compressed > LS_PAGE_DATA_MAX) continue;
  a->valid = 0;
  if (read_range(file->handle, e->offset, e->compressed, a->data) != (long)e->compressed) return 1;
  a->page = page;
  a->compressed = e->compressed;
  a->valid = 1;
  ahead_reads++;
  return 1;
 }
 return 0;
}

/* ---- a deck tries again by itself (round 6, 2026-11-27) ----
   READS_DEAD_US: every read of a listed track's files has failed for this long (a provider process that restarted
   mid-transfer answers its old handles stale or not at all, and may have dropped the job): the deck asks again, with
   the file service looked up and mounted anew; the same bundle carries on from the pages the unit has.
   STALL_NUDGE_US: an unfinished listing gained no page for this long while its provider answers: the request is sent
   again (the one the deck sends once a second while it asks), at most STALL_NUDGES times.
   AGAIN_*: an ask refused (not listed within the wait: unit, 2026-11-27, OverCue's fetch of the track from the unit
   failed under load in 5 of 5 two-deck runs) is asked again, AGAIN_LIMIT times, AGAIN_AFTER_US apart, only while the
   deck still holds that track and wants its stems, and the provider in use answers. */
#define READS_DEAD_US 10000000u
#define STALL_NUDGE_US ((uint64_t)opt.nudge_ms * 1000u) /* 30 s; host tests set less */
#define STALL_NUDGES 6u
#define AGAIN_AFTER_US ((uint64_t)opt.again_ms * 1000u) /* 20 s; host tests set less */
#define AGAIN_LIMIT 2u

static void session_ask_again(struct session *s, uint64_t now)
{
 s->state = LS_ASKED;
 s->asked_since_us = now;
 s->ask_at_us = s->index_at_us = 0;
 s->asks_sent = 0;
 s->first_ask_us = s->queued_us = s->published_us = s->entry_us = 0;
 s->queue_state = s->queue_percent = 0;
 s->stick_since_us = 0;
 s->stick_logged = 0;
}

static int provider_answering(uint64_t now)
{
 return provider.present && provider.answer_us && now >= provider.answer_us && now - provider.answer_us < LS_MUTE_US;
}

static void session_recover(unsigned d, const struct ls_bus_wish *wish, uint64_t now)
{
 struct session *s = &session[d];
 if (s->state == LS_LISTED || s->state == LS_RECEIVING) {
  if (s->bad_read_us > s->good_read_us && now > s->good_read_us && now - s->good_read_us >= READS_DEAD_US) {
   logj("resume", "\"deck\":%u,\"key\":%u,\"why\":\"reads failing\",\"failing_ms\":%u", d + 1, s->key,
        (unsigned)((now - s->good_read_us) / 1000u));
   provider.ports_ok = provider.mounted = 0;
   bundle_cache_clear();
   rpc_quiet_until_us = 0;
   session_ask_again(s, now);
   session_publish(d);
   return;
  }
  int turn = overcue_turn(now);
  if (provider_answering(now) && (turn < 0 || (unsigned)turn == d) && s->nudges < STALL_NUDGES &&
      now > s->progress_us && now - s->progress_us >= STALL_NUDGE_US && now >= s->nudge_at_us) {
   s->nudges++;
   s->nudge_at_us = now + STALL_NUDGE_US;
   logj("nudge", "\"deck\":%u,\"key\":%u,\"still_ms\":%u,\"n\":%u", d + 1, s->key, (unsigned)((now - s->progress_us) / 1000u), s->nudges);
   send_request(d, LS_ACTION_ASK, 0);
  }
  return;
 }
 if (s->state == LS_REFUSED && s->attempt && wish->ask == s->attempt && wish->loaded && s->key && s->again < AGAIN_LIMIT &&
     provider_answering(now) && now > s->refused_us && now - s->refused_us >= AGAIN_AFTER_US) {
  s->again++;
  logj("ask_again", "\"deck\":%u,\"key\":%u,\"n\":%u", d + 1, s->key, s->again);
  session_ask_again(s, now);
  session_publish(d);
 }
}

static void session_service(unsigned d, uint64_t now)
{
 struct session *s = &session[d];
 struct ls_bus_wish wish;
 if (!ls_seq_read(&bus->wish[d], sizeof wish, &wish)) return;
 if (wish.generation != s->generation || (wish.loaded ? wish.key : 0) != s->key) session_reset(d, &wish);
 if (!wish.ask && s->attempt) session_reset(d, &wish); /* no longer wanted */
 if (wish.ask && wish.ask != s->attempt && s->key && wish.loaded) {
  if (s->attempt) session_reset(d, &wish); /* another try for the same track */
  s->attempt = wish.ask;
  s->asked = 1;
  s->state = provider.present ? LS_ASKED : LS_LOST;
  s->asked_since_us = s->lost_at_us = now;
  s->ask_at_us = s->index_at_us = 0;
  logj("ask", "\"deck\":%u,\"key\":%u,\"source\":%u,\"slot\":%u,\"try\":%u", d + 1, s->key, s->source, s->slot, s->attempt);
  session_publish(d);
 }
 if (provider.present) {
  /* Toward OverCue, a deck asks only once no other deck's ask is still before its first page: the provider then
     reads one track from the unit at a time (two readers kill the stock player).
     Read-only NFS cache checks are decoupled from overcue_turn: if this track's bundle is already cached and
     valid on the provider's NFS export (either in our 32-entry LRU of completed bundles or currently listed in
     index.json while held), bind it immediately without waiting for overcue_turn and without sending a competing ASK. */
  int turn = overcue_turn(now), held = s->state == LS_ASKED && turn >= 0 && (unsigned)turn != d;
  if (s->state == LS_ASKED && !s->asks_sent && now >= s->index_at_us) {
   if (held) {
    if (!session_look_cache(d, now, 1)) s->index_at_us = now + CACHE_POLL_US;
   } else if (bundle_cache_find(s->source, s->slot, s->key)) {
    (void)session_look_cache(d, now, 0);
   }
   held = s->state == LS_ASKED && turn >= 0 && (unsigned)turn != d;
  }
  if (!held && s->held) { logj("hold_over", "\"deck\":%u", d + 1); s->held = 0; session_publish(d); }
  if (held) {
   if (!s->held || s->turn_deck != (uint8_t)(turn + 1)) {
    if (!s->held) logj("held", "\"deck\":%u,\"turn\":%d", d + 1, turn + 1);
    s->held = 1;
    s->turn_deck = (uint8_t)(turn + 1);
    session_publish(d);
   }
   s->asked_since_us = now;
  }
  /* Round 6 (2026-11-27, r154 with the owner's OverCue Desktop): a provider reads the whole track from this unit
     before it lists it, and that read fails when it lands on a track load (OverCue "track fetch" failed at the moment
     DECK 4 loaded). While the player says a track loads (wish.stick_busy), a deck's first ask waits, at most
     STICK_WAIT_US; the wait does not count toward a refusal, and its track is not shown in poll answers meanwhile. */
  int quiet_wait = 0;
  if (s->state == LS_ASKED && !held && !s->asks_sent && wish.stick_busy) {
   if (!s->stick_since_us) {
    s->stick_since_us = now;
    logj("stick_wait", "\"deck\":%u", d + 1);
   }
   quiet_wait = now - s->stick_since_us < STICK_WAIT_US;
  } else if (s->stick_since_us && !s->stick_logged) {
   logj("stick_quiet", "\"deck\":%u,\"waited_ms\":%u", d + 1, (unsigned)((now - s->stick_since_us) / 1000u));
   s->stick_logged = 1;
  }
  if (quiet_wait) { s->asked_since_us = now; stick_wait_mask |= 1u << d; }
  else stick_wait_mask &= ~(1u << d);
  if (s->state == LS_ASKED && !held && !quiet_wait) {
   if (now >= s->ask_at_us && s->asks_sent < opt.ask_limit) {
    send_request(d, LS_ACTION_ASK, 0);
    if (!s->asks_sent) s->first_ask_us = now;
    s->asks_sent++;
    s->ask_at_us = now + ASK_REPEAT_US;
    session_publish(d);
   }
   if (now >= s->index_at_us) session_look(d, now);
   /* asked_since_us can be later than now: a queue entry seen during an RPC wait in this very pass refreshes it */
   /* The XZ Mods app's own server (extended) copies tracks from the unit one at a time and says nothing about its
      queue: a deck asking second waits behind the first copy (unit, 2026-11-25: refused at 60 s while queued). Toward
      it the wait is ten minutes; a server that stops is still caught by the silence rule. */
   /* A server that sends its queue status (queue_seen) lists the job at once, so the usual wait counts from its
      last entry for this track (each entry refreshes asked_since_us above). */
   uint64_t wait_us = (uint64_t)(provider.extended && !provider.queue_seen && opt.wait_s < 600 && opt.wait_s >= 60 ? 600 : opt.wait_s) * 1000000u;
   if (s->state == LS_ASKED && now > s->asked_since_us && now - s->asked_since_us > wait_us) {
    s->state = LS_REFUSED;
    s->refused_us = now;
    logj("refused", "\"deck\":%u,\"key\":%u", d + 1, s->key);
    look_say(d, "refused");
    memset(&look[d], 0, sizeof look[d]);
    session_publish(d);
   }
  }
  /* A job that left a server's queue status before it was whole: it was dropped without a word. */
  if ((s->state == LS_LISTED || s->state == LS_RECEIVING) && provider.extended && provider.queue_seen && s->entry_us &&
      now > s->entry_us + (uint64_t)opt.wait_s * 1000000u)
   session_fail(d, "the stems server stopped working on this track");
  session_recover(d, &wish, now);
  if ((s->state == LS_LISTED || s->state == LS_RECEIVING) && now >= s->table_at_us) session_tables(d, now, wish.want_page);
  /* The page under the playhead stays unpublished (a jump ahead, or a provider that started elsewhere):
     say which page is wanted, after 1.5 s and then every 2 s. */
  if ((s->state == LS_LISTED || s->state == LS_RECEIVING) && wish.want_page != LS_NO_PAGE && wish.want_page < s->file[0].pgz.page_count) {
   int missing = 0;
   for (unsigned f = 0; f < 3; f++) missing |= !s->file[f].known[wish.want_page];
   if (!missing) s->missing_since_us = 0;
   else if (!s->missing_since_us) s->missing_since_us = now;
   else if (now - s->missing_since_us >= 1500000u && now >= s->hint_at_us) {
    send_request(d, LS_ACTION_PAGE, (uint16_t)wish.want_page);
    s->hint_at_us = now + 2000000u;
   }
  } else s->missing_since_us = 0;
 }
 serve_page(d, now);
}

static void helper_publish(uint64_t now)
{
 static int32_t pid;
 if (!pid) pid = (int32_t)getpid();
 struct ls_bus_helper copy, *o = &copy;
 memset(o, 0, sizeof *o);
 o->pid = pid;
 o->heartbeat_us = now;
 memcpy(o->unit_ip, unit_ip, 4);
 o->unit_ok = (uint8_t)unit_ok;
 o->provider_present = (uint8_t)provider.present;
 o->provider_device = provider.device;
 /* Answered: it answered since it was taken and has not gone mute since (a provider whose ports another program took
    after a restart stops answering; the white dot must not stay). Mute counts as not answering. */
 int mute = provider_mute(now);
 o->provider_flags = (uint8_t)(LS_HELPER_VALID | (provider.present && provider.answered_us && !mute ? LS_HELPER_ANSWERED : 0) |
                               (provider.present && ((!provider.answered_us && now - provider.adopted_us >= (uint64_t)LS_NOT_ANSWERING_MS * 1000u) || mute) ? LS_HELPER_NOT_ANSWERING : 0) |
                               (provider.broadcasting ? LS_HELPER_BROADCAST : 0) |
                               (provider.present && !provider.extended && others_recent(now) ? LS_HELPER_SEVERAL : 0));
 memcpy(o->provider_ip, provider.ip, 4);
 memset(o->provider_name, 0, sizeof o->provider_name);
 memcpy(o->provider_name, provider.name, strnlen(provider.name, sizeof o->provider_name));
 o->provider_heard_us = provider.heard_us;
 o->rx_control = count.rx_control;
 o->tx_control = count.tx_control;
 o->probes = count.probes;
 o->confirmations = count.confirmations;
 o->rpc_calls = count.rpc_calls;
 o->rpc_retries = count.rpc_retries;
 o->rpc_timeouts = count.rpc_timeouts;
 o->rpc_bytes = count.rpc_bytes;
 o->fetch_decks = 0;
 if (provider.present)
  for (unsigned d = 0; d < LS_DECKS; d++) {
   const struct session *s = &session[d];
   int any_page = 0;
   for (unsigned f = 0; f < LS_FILES && s->bound; f++) any_page |= s->file[f].published != 0;
   if (s->asks_sent && ((s->state == LS_ASKED && !s->held) || (s->state == LS_LISTED && !any_page))) o->fetch_decks |= 1u << d;
  }
 ls_seq_write(&bus->helper, o, sizeof *o);
}

/* ---- main ------------------------------------------------------------------------------------------------------ */

static void on_signal(int sig)
{
 (void)sig;
 stop_requested = 1;
}

static int bus_open(void)
{
 int fd = open(opt.bus_path, O_RDWR | O_CLOEXEC);
 if (fd < 0) return 0;
 struct stat st;
 if (fstat(fd, &st) || (size_t)st.st_size != sizeof(struct ls_bus)) { close(fd); return 0; }
 void *map = mmap(NULL, sizeof(struct ls_bus), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
 close(fd);
 if (map == MAP_FAILED) return 0;
 bus = map;
 return ls_bus_header_ok(bus);
}

static int parse_ip(const char *text, uint8_t out[4])
{
 struct in_addr a;
 if (inet_pton(AF_INET, text, &a) != 1) return 0;
 memcpy(out, &a, 4);
 return 1;
}

static int parse_args(int argc, char **argv)
{
 for (int i = 1; i < argc; i++) {
  const char *a = argv[i];
  if (!strcmp(a, "--verbose")) opt.verbose = 1;
  else if (i + 1 < argc && !strcmp(a, "--iface")) opt.iface = argv[++i];
  else if (i + 1 < argc && !strcmp(a, "--bus")) opt.bus_path = argv[++i];
  else if (i + 1 < argc && !strcmp(a, "--log")) opt.log_path = argv[++i];
  else if (i + 1 < argc && !strcmp(a, "--unit-ip")) opt.unit_ip = argv[++i];
  else if (i + 1 < argc && !strcmp(a, "--control-port")) opt.control_port = atoi(argv[++i]);
  else if (i + 1 < argc && !strcmp(a, "--portmap-port")) opt.portmap_port = atoi(argv[++i]);
  else if (i + 1 < argc && !strcmp(a, "--ask-limit")) { opt.ask_limit = (unsigned)atoi(argv[++i]); if (!opt.wait_s) opt.wait_s = opt.ask_limit; }
  else if (i + 1 < argc && !strcmp(a, "--wait-s")) opt.wait_s = (unsigned)atoi(argv[++i]);
  else if (i + 1 < argc && !strcmp(a, "--silent-ms")) opt.silent_ms = (unsigned)atoi(argv[++i]);
  else if (i + 1 < argc && !strcmp(a, "--again-ms")) opt.again_ms = (unsigned)atoi(argv[++i]);
  else if (i + 1 < argc && !strcmp(a, "--nudge-ms")) opt.nudge_ms = (unsigned)atoi(argv[++i]);
  else if (i + 1 < argc && !strcmp(a, "--broadcast-ip")) { opt.broadcast_ip = argv[++i]; opt.broadcast_fallback = 1; }
  else if (!strcmp(a, "--broadcast-fallback")) opt.broadcast_fallback = 1;
  else if (!strcmp(a, "--help")) {
   puts("usage: xz-livestems [--iface eth0] [--bus PATH] [--log PATH] [--verbose]\n"
        "  host tests: --unit-ip A.B.C.D --control-port N --portmap-port N\n"
        "              --ask-limit N --wait-s N --silent-ms N --again-ms N --nudge-ms N\n"
        "  --broadcast-fallback: also broadcast to a server heard but not answering (--broadcast-ip A.B.C.D names the address)");
   exit(0);
  }
  else return 0;
 }
 if (!opt.wait_s) opt.wait_s = 60;
 return opt.wait_s <= 600 && opt.control_port >= 0 && opt.control_port < 65536 && opt.portmap_port > 0 && opt.portmap_port < 65536 && opt.ask_limit >= 1 && opt.ask_limit <= 60 && opt.silent_ms >= 500 && opt.again_ms >= 500 && opt.nudge_ms >= 500;
}

int main(int argc, char **argv)
{
 if (!parse_args(argc, argv)) return 2;
 if (opt.log_path) log_fd = open(opt.log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
 struct sigaction sa;
 memset(&sa, 0, sizeof sa);
 sa.sa_handler = on_signal;
 sigaction(SIGTERM, &sa, NULL);
 sigaction(SIGINT, &sa, NULL);
 signal(SIGPIPE, SIG_IGN);
#if defined(__linux__)
 prctl(PR_SET_NAME, "xz-livestems", 0, 0, 0);
#if defined(__arm__)
 if (sysconf(_SC_NPROCESSORS_ONLN) >= 4) {
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(0, &set);
  CPU_SET(2, &set);
  sched_setaffinity(0, sizeof set, &set);
 }
#endif
#endif
 setpriority(PRIO_PROCESS, 0, 10);
 if (!bus_open()) {
  logj("bus_missing", "\"path\":\"%s\"", opt.bus_path);
  return 3;
 }
 uint64_t start = mono_us();
 run_id = (start << 16) ^ (uint64_t)getpid() ^ UINT64_C(0x5a17e5);
 if (!run_id) run_id = 1;
 next_xid = (uint32_t)(start ^ ((uint64_t)getpid() << 20));
 logj("start", "\"pid\":%d,\"iface\":\"%s\",\"control_port\":%d", (int)getpid(), opt.iface, opt.control_port);
 pid_t parent = getppid();
 for (unsigned d = 0; d < LS_DECKS; d++) {
  session[d].state = LS_NO_PROVIDER;
  bitmap_clear(d, 0);
  session_publish(d);
 }
 uint64_t open_retry_us = 0;
 while (!stop_requested) {
  uint64_t now = mono_us();
  if (!ls_bus_header_ok(bus) || getppid() != parent) break; /* the player took the bus away, or is gone */
  if ((!unit_ok || tx_fd < 0 || rx_fd < 0) && now >= open_retry_us) {
   open_retry_us = now + 1000000u;
   if (!unit_ok) {
    if (opt.unit_ip) unit_ok = parse_ip(opt.unit_ip, unit_ip);
#if defined(__linux__)
    /* On the tap the stock player's own keep-alive gives the Link address (learn_link_address); only when
       none was heard for 3 s does the interface's first address stand in. */
    else if (now - start >= 3000000u && interface_address(unit_ip)) {
     unit_ok = 1;
     logj("link_address_fallback", NULL);
    }
#endif
   }
   if (unit_ok && tx_fd < 0) tx_fd = udp_open(unit_ip, 0, !opt.control_port);
   if (rx_fd < 0) {
    if (opt.control_port) { if (unit_ok) rx_fd = udp_open(unit_ip, opt.control_port, 0); }
#if defined(__linux__)
    else rx_fd = tap_open();
#endif
   }
   if (unit_ok && tx_fd >= 0 && rx_fd >= 0) {
    char ip[16];
    ip_text(unit_ip, ip);
    logj("ready", "\"unit\":\"%s\"", ip);
   }
  }
  if (rx_fd >= 0 && tx_fd < 0) drain_control(); /* the tap alone: the stock keep-alive names the Link address */
  if (tx_fd >= 0 && rx_fd >= 0) {
   drain_control();
   now = mono_us(); /* after the packets were stamped */
   provider_switch_check(now);
   broadcast_update(now);
   send_ovpc(now);
   unsigned silent_ms = !provider.extended && opt.silent_ms < OVERCUE_SILENT_MS && opt.silent_ms >= 10000u ? OVERCUE_SILENT_MS : opt.silent_ms;
   if (provider.present && now > provider.heard_us && now - provider.heard_us > (uint64_t)silent_ms * 1000u) provider_forget("silent");
   for (unsigned d = 0; d < LS_DECKS; d++) session_service(d, mono_us());
   /* Idle: one page read ahead (the deck with a wish waiting is served first on the next pass). */
   for (unsigned d = 0; d < LS_DECKS; d++)
    if (read_ahead(d)) { serve_page(d, mono_us()); break; }
  }
  helper_publish(mono_us());
  struct pollfd fds[1] = {{rx_fd, POLLIN, 0}};
  /* A page wish must not wait a whole pass: 2 ms naps while a stream is being fed, 20 ms otherwise. */
  int busy = 0;
  for (unsigned d = 0; d < LS_DECKS; d++) busy |= session[d].state == LS_LISTED || session[d].state == LS_RECEIVING || session[d].state == LS_COMPLETE;
  poll(fds, rx_fd >= 0 ? 1 : 0, busy ? 2 : 20);
 }
 if (provider.present)
  for (unsigned d = 0; d < LS_DECKS; d++)
   if (session[d].asked && session[d].key) send_request(d, LS_ACTION_CANCEL, 0);
 logj("stop", "\"rpc_calls\":%u,\"rpc_timeouts\":%u,\"ovpc\":%u,\"ahead_hits\":%u,\"ahead_reads\":%u", count.rpc_calls, count.rpc_timeouts, count.ovpc, ahead_hits, ahead_reads);
 return 0;
}
