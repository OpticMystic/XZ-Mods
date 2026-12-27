/* ARM32 non-portable hook test for classic_load.c (executed under qemu-arm by verify_track_search.py).
   Verifies xz_classic_load_start() guard bytes (0xbe400, 0xbddd4, 0x27e220), Total_Main_CheckLoadLock + synchronous
   0xbf19c {0,0} ui::Player::isTrackLoadable during 0x40e, asynchronous 0x13a4 -> 0x283fdc -> 0x27e220
   ui::Player::isTrackLoadable (uif::UiObject::Channel at player+0x26, music_id at DBIF_MusicInfo+0..7), stock LOAD LOCK
   preservation for ordinary loads, and partial-hook wedge prevention when 0x27e220 is unavailable. */
#ifdef NDEBUG
#error classic_load ARM hook test requires assertions
#endif
#ifdef XZ_CLASSIC_LOAD_PORTABLE_TEST
#error test_classic_load_arm.c must compile the real ARM32 hooks without XZ_CLASSIC_LOAD_PORTABLE_TEST
#endif
#include "../classic_load.h"
#include "../classic_popup.h"
#include "../runtime.h"
#include "../doom/native_bridge.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t now_clock = 1000, deck_state[2] = {18, 18};
static int load_lock_on = 1, deck_playing[2] = {1, 1}, fail_27e220_hook;
static int (*hooked_proc)(uint32_t, void *);
static int (*hooked_check_lock)(int);
static int (*hooked_is_loadable)(const void *, const void *);
static int proc_unload_loadable, proc_lock_blocked;

uint32_t xz_game_milliseconds(void) { return now_clock; }
void xz_log(const char *msg) { (void)msg; }
struct xz_extra_route xz_extra_decks_route(void) { struct xz_extra_route r = {0}; return r; }
uint32_t xz_extra_decks_epoch(void) { return 1; }
int xz_extra_deck_input(const struct xz_extra_deck_event *e) { (void)e; return 0; }

int xz_read_memory(uint32_t a, void *out, size_t n) {
 static const unsigned char proc_g[8] = {0x12,0x37,0x00,0xe3,0x03,0x00,0x50,0xe1};
 static const unsigned char send_g[8] = {0xf0,0x4f,0x2d,0xe9,0x14,0xd0,0x4d,0xe2};
 static const unsigned char lock_g[8] = {0x70,0x40,0x2d,0xe9,0x00,0x50,0xa0,0xe1};
 static const unsigned char loadable_g[8] = {0x10,0x40,0x2d,0xe9,0x00,0x40,0xa0,0xe1};
 static const uint32_t pool[2] = {0x3eabe90u, 0x2247c94u};
 if (n == 8 && a == 0xbe400u) { memcpy(out, proc_g, 8); return 0; }
 if (n == 8 && a == 0xb9858u) { memcpy(out, send_g, 8); return 0; }
 if (n == 8 && a == 0xbf3d8u) { memcpy(out, pool, 8); return 0; }
 if (n == 8 && a == 0xbddd4u) { memcpy(out, lock_g, 8); return 0; }
 if (n == 8 && a == 0x27e220u) {
  unsigned char g[8]; memcpy(g, loadable_g, 8);
  if (fail_27e220_hook) g[0] ^= 0xffu;
  memcpy(out, g, 8); return 0;
 }
 for (int d = 0; d < 2; d++)
  if (n == 4 && a == 0x2247cacu + 0x1610u + (uint32_t)d * 0x60u) { memcpy(out, &deck_state[d], 4); return 0; }
 return -1;
}

static int fake_stock_check_lock(int deck) { return load_lock_on && deck >= 0 && deck <= 1 && deck_playing[deck]; }
static int fake_stock_is_loadable(const void *player, const void *info) {
 (void)info;
 uint8_t ch = *((const unsigned char *)player + 0x26u);
 int d = (int)ch - 1;
 return !(load_lock_on && d >= 0 && d <= 1 && deck_playing[d]);
}
static int fake_stock_proc(uint32_t id, void *message) {
 assert(id == XZ_CL_MSG_DND_LOAD);
 uint32_t deck = 0; memcpy(&deck, (const unsigned char *)message + 0x44u, 4);
 if (hooked_check_lock((int)deck)) { proc_lock_blocked = 1; return 1; }
 proc_lock_blocked = 0;
 deck_state[deck] = 7;
 unsigned char player[0x40] = {0}, zero_info[0x10] = {0};
 player[0x26] = (uint8_t)(deck + 1u);
 proc_unload_loadable = hooked_is_loadable ? hooked_is_loadable(player, zero_info) : fake_stock_is_loadable(player, zero_info);
 return 1;
}

int xz_hook_arm(uint32_t a, const unsigned char guard[8], void *rep, void **orig) {
 unsigned char actual[8];
 if (xz_read_memory(a, actual, 8) || memcmp(actual, guard, 8)) return -1;
 if (a == 0xbe400u) { *orig = (void *)fake_stock_proc; hooked_proc = (int (*)(uint32_t, void *))rep; return 0; }
 if (a == 0xbddd4u) { *orig = (void *)fake_stock_check_lock; hooked_check_lock = (int (*)(int))rep; return 0; }
 if (a == 0x27e220u) { *orig = (void *)fake_stock_is_loadable; hooked_is_loadable = (int (*)(const void *, const void *))rep; return 0; }
 return -1;
}

static void make_40e(unsigned char msg[0x50], int deck, uint32_t kind, uint32_t hi, uint32_t lo) {
 memset(msg, 0, 0x50);
 uint32_t d = (uint32_t)deck;
 memcpy(msg + 0x24, &hi, 4); memcpy(msg + 0x28, &lo, 4); memcpy(msg + 0x40, &kind, 4); memcpy(msg + 0x44, &d, 4);
}
static void make_player_and_info(unsigned char player[0x40], unsigned char info[0x20], uint8_t ch, uint32_t hi, uint32_t lo) {
 memset(player, 0, 0x40); memset(info, 0, 0x20);
 player[0x26] = ch;
 memcpy(info, &hi, 4); memcpy(info + 4, &lo, 4);
}

int main(int argc, char **argv) {
 const uint32_t usb[2] = {0x00010200u, 0x00010300u};
 if (argc > 1 && !strcmp(argv[1], "--partial")) {
  fail_27e220_hook = 1;
  assert(xz_classic_load_start() == 0);
  assert(hooked_proc && hooked_check_lock && !hooked_is_loadable);
  unsigned char msg[0x50];
  xz_classic_load_track_search(0, 2, 777u, 1, now_clock);
  make_40e(msg, 0, 2u, usb[0], 777u);
  hooked_proc(XZ_CL_MSG_DND_LOAD, msg);
  /* Without 0x27e220 hooked, 0xbf0e4 must NOT bypass CheckLoadLock and wedge state 7/14! */
  assert(proc_lock_blocked == 1 && deck_state[0] == 18);
  return 0;
 }
 assert(xz_classic_load_start() == 0);
 assert(hooked_proc && hooked_check_lock && hooked_is_loadable);
 for (int d = 0; d < 2; d++) {
  unsigned char msg[0x50], player[0x40], other_player[0x40], info[0x20], wrong_info[0x20];
  deck_state[d] = 18; deck_playing[d] = 1; load_lock_on = 1;

  /* 1. Ordinary unarmed 0x40e on a playing deck with LOAD LOCK = ON stays blocked in Total AND isTrackLoadable. */
  make_40e(msg, d, 2u, usb[d], 501u + (uint32_t)d);
  hooked_proc(XZ_CL_MSG_DND_LOAD, msg);
  assert(proc_lock_blocked == 1 && deck_state[d] == 18);
  make_player_and_info(player, info, (uint8_t)(d + 1), usb[d], 501u + (uint32_t)d);
  assert(hooked_is_loadable(player, info) == 0);

  /* 2. Armed SFS 0x40e passes Total_Main_CheckLoadLock + 0xbf19c {0,0} unload, then passes 0x13a4 -> 0x27e220 once! */
  xz_classic_load_track_search(d, (uint8_t)(d + 2), 777u + (uint32_t)d, 1, now_clock);
  make_40e(msg, d, 2u, usb[d], 777u + (uint32_t)d);
  hooked_proc(XZ_CL_MSG_DND_LOAD, msg);
  assert(proc_lock_blocked == 0 && proc_unload_loadable == 1 && deck_state[d] == 7);

  /* Other deck, invalid channel, and mismatched track_id remain locked while 0x13a4 is in flight. */
  make_player_and_info(other_player, info, (uint8_t)((1 - d) + 1), usb[d], 777u + (uint32_t)d);
  assert(hooked_is_loadable(other_player, info) == 0);
  make_player_and_info(other_player, info, 0, usb[d], 777u + (uint32_t)d);
  assert(hooked_is_loadable(other_player, info) == 1); /* channel 0 is not a playing deck */
  make_player_and_info(player, wrong_info, (uint8_t)(d + 1), usb[d], 999u);
  assert(hooked_is_loadable(player, wrong_info) == 0);

  /* Exact 0x13a4 DB reply passes ui::Player::isTrackLoadable (0x27e220) and consumes the one-shot ticket. */
  make_player_and_info(player, info, (uint8_t)(d + 1), usb[d], 777u + (uint32_t)d);
  assert(hooked_is_loadable(player, info) == 1);
  deck_state[d] = 18;

  /* Immediately repeating isTrackLoadable or posting an ordinary 0x40e obeys stock LOAD LOCK again. */
  assert(hooked_is_loadable(player, info) == 0);
  hooked_proc(XZ_CL_MSG_DND_LOAD, msg);
  assert(proc_lock_blocked == 1 && deck_state[d] == 18);
 }
 puts("PASS ARM32 classic_load hooks (0xbe400 + 0xbddd4 + 0x27e220)");
 return 0;
}
