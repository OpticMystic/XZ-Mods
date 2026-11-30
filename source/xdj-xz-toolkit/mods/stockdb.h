/* SPDX-License-Identifier: MIT */
#ifndef XZ_STOCKDB_H
#define XZ_STOCKDB_H
#include <stdint.h>
/* A client of the stock player's own database service, the way its own tasks reach it (rbp 1.26, captured with
   build.py --dbtap on the unit, 2026-11-25): the eXtremeDB agent's local transport. The client makes
   <dir>/svr_<name> and <dir>/cli_<name>, writes int32 1 and its name to <dir>/req_LocalDBServer (each value a type
   byte, then big-endian: 01 + u32, 03 + u32 length + bytes) and reads int32 1 back on cli_; from then on the pipes
   carry the Pro DJ Link dbserver protocol (init 11 00000001, setup as player 0xff, requests and replies).
   Blocking calls with timeouts: never from a real-time thread. One connection, guarded by its own mutex. */
#define XZ_STOCKDB_DIR "/tmp"
/* slot: the dbserver slot of the stick (3 = the USB the XZ calls USB 2, as stock's own requests carry it). */
int xz_stockdb_tagged(const char *dir, int slot, uint32_t track_id);           /* 1, 0, or <0 error */
int xz_stockdb_tag(const char *dir, int slot, uint32_t track_id, int add);      /* 0 ok, <0 error */
int xz_stockdb_taglist(const char *dir, int slot, uint32_t *ids, int cap);     /* count (may exceed cap), <0 error */
void xz_stockdb_close(void);
extern uint32_t xz_stockdb_setup_reply[4], xz_stockdb_tx_low; extern int xz_stockdb_setup_count;
extern int xz_stockdb_stage, xz_stockdb_first_stage, xz_stockdb_first_errno, xz_stockdb_last_byte; /* 1 request opened, 2 written, 3/4 cli open/answer, 5 svr open, 6 init, 7 setup, 8 connected */
/* The DMST word stock's own requests carry: player 0, menu, slot, track type 1 (rekordbox). */
static inline uint32_t xz_stockdb_dmst(unsigned menu, unsigned slot) { return (menu & 255u) << 16 | (slot & 255u) << 8 | 1u; }
/* Device kind of a track (2 USB1, 3 USB2, as the shell's music ids) -> dbserver slot. USB2 = 3 is measured; USB1 is
   taken as 4 (the slot the XZ's database server answers empty for while the stick is in USB2). */
static inline int xz_stockdb_slot(int device_kind) { return device_kind == 3 ? 3 : device_kind == 2 ? 4 : -1; }
#endif
