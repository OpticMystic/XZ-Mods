/* SPDX-License-Identifier: MIT */
/* Live stems wire core for the XDJ-XZ: the control packets on the Link status port, the three RPC services
   a stems provider offers, the provider's index and the paged stem file's header and table. Pure functions:
   no socket, clock or allocation, so the same code is checked on the host and runs in the helper.
   The layouts are the ones observed and written down in live-stems/PROTOCOL.md. */
#ifndef XZ_LS_PROTO_H
#define XZ_LS_PROTO_H
#include <stddef.h>
#include <stdint.h>

#define LS_PORT_ANNOUNCE 50000u
#define LS_PORT_CONTROL 50002u
#define LS_PORT_PORTMAP 111u

/* Byte 0x0b of an f1 packet is the message version (OverCue's PROVIDER_PROTOCOL.md, overcue-stems-format
   3bd06254, 2026-11-21): 1 the compatibility announcement OVPC, 4 advert, 5 queue status, 6 request,
   8 poll, 9 poll reply. */
#define LS_SUB_OVPC 0x01u
#define LS_SUB_SERVED 0x04u
#define LS_SUB_ANNOUNCE 0x05u
#define LS_SUB_REQUEST 0x06u
#define LS_SUB_PROBE 0x08u
#define LS_SUB_CONFIRM 0x09u

#define LS_ACTION_ASK 1u
#define LS_ACTION_PAGE 2u   /* PRIORITIZE. OverCue: 0x1a is the load sequence; the XZ Mods app's server: the page */
#define LS_ACTION_CANCEL 3u /* the XZ Mods app's server only. For OverCue 3 is LOOKUP: never sent to it */

#define LS_ANNOUNCE_BYTES 28u     /* queue status with no entries; + 12 bytes per entry, up to 8 */
#define LS_ANNOUNCE_ENTRY 12u
#define LS_ANNOUNCE_MAX_ENTRIES 8u
#define LS_ANNOUNCE_EXT_BYTES 32u /* XZ Mods extension: + portmap port (u16) and two zero bytes */
#define LS_OVPC_BYTES 48u
#define LS_REQUEST_BYTES 32u
#define LS_PROBE_BYTES 40u
#define LS_CONFIRM_BYTES 128u

#define LS_FLAG_LOADED 1u
#define LS_FLAG_BOUND 2u
#define LS_FLAG_WAVEFORMS 0x10u    /* PLAYER_ACK.md WAVEFORMS_READY */
#define LS_FLAG_ALL_RESIDENT 0x20u

#define LS_LIBRARY_PDB 1u /* OVPC: this player serves PIONEER/rekordbox/export.pdb at mount /C/ */
#define LS_OVPC_PROFILE 1u /* queue/NFSv2, four-role 96 kHz progressive zlib banks */

enum ls_packet_kind {
 LS_PKT_NONE = 0,
 LS_PKT_KEEPALIVE, /* a Link keep-alive: name, device, address */
 LS_PKT_ANNOUNCE,  /* provider announcement: address */
 LS_PKT_PROBE,     /* probe: deck, address, nonce */
 LS_PKT_SERVED,    /* "stems for this track are served here": source, slot, key, address */
};

struct ls_packet {
 int kind;
 uint8_t ip[4];      /* the address carried in the packet */
 uint8_t deck;       /* probe: the deck's Link device number */
 uint8_t source, slot;
 uint8_t device;     /* keep-alive: device number */
 uint32_t key;
 uint8_t nonce[8];
 uint16_t portmap_port; /* announcement with the XZ Mods extension: the provider's portmap port; else 0 */
 char name[21];      /* keep-alive: device name */
 /* queue status (announcement without the extension): its entries */
 uint8_t entries;
 struct ls_queue_entry {
  uint8_t receiver, source, slot, state; /* state 1 processing, 2 queued, 3 paused, 4 ready; XZ Mods: 5 failed, 6 reading */
  uint32_t key;
  uint16_t published, total;
 } entry[LS_ANNOUNCE_MAX_ENTRIES];
 uint8_t queue_status; /* the XZ Mods extension with the server's own queue status (states 1, 2, 4, 5 failed, 6 reading) */
};

/* 1 and a filled packet for the kinds above, 0 for anything else. */
int ls_parse(unsigned dst_port, const uint8_t *payload, size_t len, struct ls_packet *out);

/* `sequence`: for LS_ACTION_PAGE to the XZ Mods app's server the wanted page, otherwise the load sequence. */
size_t ls_build_request(uint8_t out[LS_REQUEST_BYTES], uint8_t source, uint8_t slot, uint32_t key, uint8_t deck,
                        uint8_t action, uint16_t sequence);

/* OVPC version 1: "player `number` at `ip` speaks profile 1 and serves its own export.pdb library at slot 3".
   Sent after the stock player's own keep-alive for that number, at least every 1.5 s. `session` is non-zero
   and stays the same until the helper restarts. 0 when an argument is out of range. */
size_t ls_build_ovpc(uint8_t out[LS_OVPC_BYTES], uint8_t number, const uint8_t ip[4], uint64_t session);

struct ls_confirm {
 uint8_t deck;        /* Link device number of the deck */
 uint8_t source;      /* source player of the loaded track, 0 when none */
 uint32_t key;        /* library track number, 0 when none */
 uint8_t nonce[8];    /* from the probe */
 uint64_t run;        /* the same for one run of the helper, never 0 */
 uint64_t load;       /* changes with every load, 0 when nothing is loaded */
 uint64_t bind;       /* changes with every bound bundle, 0 when none */
 uint64_t sequence;   /* rises with every confirmation */
 uint32_t total;      /* stem pages of the bound bundle */
 uint32_t required;   /* stem pages the store needs */
 uint32_t resident;   /* of those, in RAM */
 uint8_t waves;       /* the bound bank's own stem waveform is installed on the screen's model (WAVEFORMS_READY) */
 char bundle[17];     /* 16 lowercase hex characters, or empty */
 uint8_t slot;        /* source slot of the loaded track, 0 when none (reply v9 byte 0x0e) */
 uint8_t library;     /* 1 export.pdb, 0 unknown (byte 0x0f) */
 uint32_t clock_ms;   /* the helper's monotonic clock (0x48) */
 uint32_t playhead_page; /* page under the playhead, 0xffffffff unknown (0x60) */
};
/* Chooses only flags whose rules are known: loaded, bound, all resident. Fields that would break a rule
   are left out (a bundle without a bind counter is not sent as bound). */
size_t ls_build_confirm(uint8_t out[LS_CONFIRM_BYTES], const struct ls_confirm *);

/* ---- RPC over UDP (ONC RPC version 2, no credentials) ------------------------------------------ */

#define LS_PROG_PORTMAP 100000u
#define LS_PROG_MOUNT 100005u
#define LS_PROG_NFS 100003u
#define LS_FH_BYTES 32u
#define LS_RPC_MAX 9000u
#define LS_READ_CHUNK 8192u

/* Each returns the datagram length, 0 when it does not fit. Names are sent as UTF-16LE, as on the Link. */
size_t ls_rpc_getport(uint8_t *out, size_t cap, uint32_t xid, uint32_t program, uint32_t version);
size_t ls_rpc_mount(uint8_t *out, size_t cap, uint32_t xid, const char *path);
size_t ls_rpc_lookup(uint8_t *out, size_t cap, uint32_t xid, const uint8_t dir[LS_FH_BYTES], const char *name);
size_t ls_rpc_read(uint8_t *out, size_t cap, uint32_t xid, const uint8_t file[LS_FH_BYTES], uint32_t offset, uint32_t count);

/* Reply checks. 1 an accepted reply to xid with *body at the results; 0 not a reply to xid; -1 refused. */
int ls_rpc_reply(const uint8_t *data, size_t len, uint32_t xid, const uint8_t **body, size_t *body_len);
int ls_rpc_port_result(const uint8_t *body, size_t len, uint32_t *port);
/* The three below: 0 success, above 0 the service's status, -1 malformed. */
int ls_rpc_mount_result(const uint8_t *body, size_t len, uint8_t handle[LS_FH_BYTES]);
int ls_rpc_lookup_result(const uint8_t *body, size_t len, uint8_t handle[LS_FH_BYTES], uint32_t *type, uint32_t *size);
int ls_rpc_read_result(const uint8_t *body, size_t len, const uint8_t **data, uint32_t *count);

/* ---- the provider's index ------------------------------------------------------------------------ */

struct ls_index_entry {
 char bundle[17];
 uint64_t frames;
 uint32_t page_bytes;
 uint32_t sample_rate; /* 0 when the entry names none (the 96 kHz profile) */
 int progressive;
};
/* 1 the track number is listed and its entry is usable, 0 not listed, -1 the document or entry is unusable. */
int ls_index_find(const char *json, size_t len, uint32_t key, struct ls_index_entry *out);

/* ---- paged stem file -------------------------------------------------------------------------------- */

#define LS_PGZ_HEADER 24u
#define LS_PGZ_ENTRY 48u

struct ls_pgz {
 unsigned codec; /* 1, 3 or 4 */
 uint32_t sample_rate, page_count;
 uint64_t bytes;
};
/* 0 and the header's values when it describes `frames` stereo frames in 131,072-byte pages, else -1. */
int ls_pgz_header(const uint8_t raw[LS_PGZ_HEADER], uint64_t frames, struct ls_pgz *out);

struct ls_page_entry {
 uint64_t offset;
 uint32_t compressed, bytes;
 uint8_t sha[32];
};
/* One table entry of page `index`: 1 published and plausible, 0 not published yet (all zero), -1 unusable. */
int ls_pgz_entry(const uint8_t raw[LS_PGZ_ENTRY], const struct ls_pgz *file, uint32_t index, struct ls_page_entry *out);
#endif
