/* SPDX-License-Identifier: MIT */
/* Which stick stock works from, and the one notice that hands a port over (usb_stock.c). Stock's own list rules
   (UsbMountManager::run 0x297ed8, PathDecider::timerCallback 0x298b9c, firmware 1.26) are played here over a small
   image of its objects, so the notice is judged by what stock then chooses. */
#include "../usb_stock.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ---- stock's objects in a small address space ---- */
#define BASE 0x10000u
static unsigned char memory[0x4000];
static unsigned reads, tear_at;
static void put(uint32_t at, uint32_t value) { assert(at >= BASE && at + 4u <= BASE + sizeof memory); memcpy(memory + (at - BASE), &value, 4); }
static uint32_t singleton;
static int unreadable;
static int read_memory(void *ctx, uint32_t at, void *out, size_t n) {
 (void)ctx;
 reads++;
 if (unreadable) return -1;
 if (at == 0x01c8a380u && n == 4) { memcpy(out, &singleton, 4); return 0; }
 if (at < BASE || at + n > BASE + sizeof memory) return -1;
 memcpy(out, memory + (at - BASE), n);
 if (tear_at && reads == tear_at) put(BASE + 0x100u + 0x1cu + 4u, 0); /* stock changes the list under the read */
 return 0;
}
#define MANAGER (BASE + 0x40u)
#define DECIDER(p) (BASE + 0x100u + (uint32_t)(p) * 0x80u)
#define STORAGE(p) (BASE + 0x400u + (uint32_t)(p) * 0x200u)
#define NODE(i) (BASE + 0x200u + (uint32_t)(i) * 0x10u)
#define LIST(p) (BASE + 0x1000u + (uint32_t)(p) * 0x200u)
#define TEXT(p, i) (BASE + 0x1800u + ((uint32_t)(p) * 18u + (uint32_t)(i)) * 0x100u)
static void text(uint32_t string, uint32_t at, const char *s) {
 put(string, at);
 for (unsigned i = 0; i <= strlen(s); i++) put(at + i * 4u, (uint32_t)(unsigned char)s[i]);
}
/* A port as stock would hold it. */
static struct { char selected[64]; char path[16][64]; int library[16]; int count; uint32_t state, pending; } stock[2];
static void image(void) {
 memset(memory, 0, sizeof memory);
 singleton = MANAGER;
 /* The callback list also holds others; only the storage managers count. */
 put(MANAGER + 0x44u, NODE(0)); put(NODE(0), NODE(1)); put(NODE(1), NODE(2)); put(NODE(2), MANAGER + 0x44u);
 put(NODE(0) + 8u, BASE + 0x20u + 0x78u);
 for (int p = 0; p < 2; p++) {
  put(NODE(p + 1) + 8u, STORAGE(p) + 0x78u);
  put(STORAGE(p), 0x0047aa90u); put(STORAGE(p) + 0x84u, (uint32_t)p + 1u);
  put(STORAGE(p) + 0x88u, stock[p].state); put(STORAGE(p) + 0x94u, stock[p].pending);
  put(MANAGER + 0x4cu + (uint32_t)p * 4u, DECIDER(p));
  put(DECIDER(p), 0x00479f18u); put(DECIDER(p) + 0x28u, (uint32_t)p + 1u);
  text(DECIDER(p) + 0x18u, TEXT(p, 16), stock[p].selected);
  put(DECIDER(p) + 0x1cu, LIST(p)); put(DECIDER(p) + 0x20u, LIST(p) + (uint32_t)stock[p].count * 12u);
  for (int i = 0; i < stock[p].count; i++) {
   text(LIST(p) + (uint32_t)i * 12u, TEXT(p, i), stock[p].path[i]);
   put(LIST(p) + (uint32_t)i * 12u + 4u, (stock[p].library[i] ? 1u : 0u) | 0x00abcd00u);
  }
 }
}

/* ---- stock's rules for a notice ---- */
static void choose(int p) {
 if (!stock[p].count || stock[p].count > 4) return;
 int at = 0;
 while (at < stock[p].count && !stock[p].library[at]) at++;
 if (at == stock[p].count) at = 0;
 if (stock[p].selected[0]) return;
 strcpy(stock[p].selected, stock[p].path[at]); stock[p].state = 1;
}
static void notice_mount(int p, const char *path, int library) {
 assert(stock[p].count < 16);
 strcpy(stock[p].path[stock[p].count], path); stock[p].library[stock[p].count++] = library;
 choose(p);
}
/* A pulled stick: stock tells its storage manager first, then clears the choice and the list. */
static void notice_umount(int p, const char *path, int finish) {
 if (!strcmp(stock[p].selected, path)) {
  stock[p].state = 3; stock[p].pending = 0x01020201u;
  if (!finish) return;
  stock[p].selected[0] = 0;
 }
 int kept = 0;
 for (int i = 0; i < stock[p].count; i++) if (strcmp(stock[p].path[i], path)) {
  memmove(stock[p].path[kept], stock[p].path[i], 64); stock[p].library[kept++] = stock[p].library[i];
 }
 stock[p].count = kept;
}
static void unloaded(int p) { stock[p].state = 0; stock[p].pending = 0; }

static const char *mounts[8]; static int mount_count;
static int mounted(void *ctx, const char *path) {
 assert(ctx == mounts);
 for (int i = 0; i < mount_count; i++) if (!strcmp(mounts[i], path)) return 1;
 return 0;
}
static enum xz_usb_handover next(int p, char path[XZ_USB_STOCK_PATH]) {
 struct xz_usb_stock_port port; image(); assert(xz_usb_stock_port(read_memory, NULL, p, &port));
 return xz_usb_stock_handover(&port, mounted, mounts, path);
}
/* Asks until it is over; the notices sent, the last path in *path. */
static int hand_over(int p, char path[XZ_USB_STOCK_PATH]) {
 int sent = 0;
 for (int pass = 0; pass < 8; pass++) {
  char to[XZ_USB_STOCK_PATH]; enum xz_usb_handover n = next(p, to);
  if (n == XZ_USB_HANDOVER_SEND) { sent++; strcpy(path, to); notice_mount(p, to, 1); break; }
  if (n == XZ_USB_HANDOVER_DONE) break;
 }
 return sent;
}
static void fresh(void) { memset(stock, 0, sizeof stock); mount_count = 0; }

static void reads_stock(void) {
 fresh();
 notice_mount(0, "/media/usb1/sda1", 0); notice_mount(0, "/media/usb1/sdb1", 1);
 notice_mount(1, "/media/usb2/sdc2", 1); stock[1].state = 2;
 image();
 struct xz_usb_stock_port port;
 assert(xz_usb_stock_port(read_memory, NULL, 0, &port) && port.known && !strcmp(port.selected, "/media/usb1/sda1") && !port.idle);
 assert(port.listed == 2 && !port.list[0].library && port.list[1].library && !strcmp(port.list[1].path, "/media/usb1/sdb1"));
 assert(xz_usb_stock_port(read_memory, NULL, 1, &port) && !strcmp(port.selected, "/media/usb2/sdc2") && port.listed == 1);
 /* Nothing is believed that is not stock's: another firmware, a wrong port, no reader, an address that is not one. */
 put(DECIDER(0), 0x00479f1cu); assert(!xz_usb_stock_port(read_memory, NULL, 0, &port) && !port.known && !port.selected[0]);
 image(); put(DECIDER(0) + 0x28u, 2); assert(!xz_usb_stock_port(read_memory, NULL, 0, &port));
 image(); put(STORAGE(0), 0); assert(!xz_usb_stock_port(read_memory, NULL, 0, &port)); /* no storage manager: its state is not known */
 image(); put(NODE(1), NODE(0)); put(STORAGE(1), 0); assert(!xz_usb_stock_port(read_memory, NULL, 1, &port)); /* a list that never ends */
 image(); put(DECIDER(0) + 0x18u, 3); assert(!xz_usb_stock_port(read_memory, NULL, 0, &port));
 image(); put(TEXT(0, 16), 0x1f600u); assert(!xz_usb_stock_port(read_memory, NULL, 0, &port));
 image(); put(DECIDER(0) + 0x20u, LIST(0) + 17u * 12u); assert(!xz_usb_stock_port(read_memory, NULL, 0, &port));
 image(); singleton = 0; assert(!xz_usb_stock_port(read_memory, NULL, 0, &port));
 image(); unreadable = 1; assert(!xz_usb_stock_port(read_memory, NULL, 0, &port)); unreadable = 0;
 assert(!xz_usb_stock_port(read_memory, NULL, 2, &port) && !xz_usb_stock_port(read_memory, NULL, -1, &port) && !xz_usb_stock_port(NULL, NULL, 0, &port));
 char path[XZ_USB_STOCK_PATH]; assert(xz_usb_stock_handover(&port, mounted, mounts, path) == XZ_USB_HANDOVER_WAIT && !path[0]);
 /* A list that changes under the read is read again. */
 for (unsigned at = 1; at < 60; at++) {
  image(); put(DECIDER(0) + 0x1cu, 0); put(DECIDER(0) + 0x20u, 0); image(); reads = 0; tear_at = at;
  int ok = xz_usb_stock_port(read_memory, NULL, 0, &port); tear_at = 0;
  assert(!ok || port.listed == 2 || !port.listed);
 }
}

/* A selected, B and C beside it. */
static void three(void) {
 fresh();
 notice_mount(0, "/media/usb1/sda1", 1); notice_mount(0, "/media/usb1/sdb1", 1); notice_mount(0, "/media/usb1/sdc1", 1);
 stock[0].state = 2;
 mounts[0] = "/media/usb1/sdb1"; mounts[1] = "/media/usb1/sdc1"; mount_count = 2;
 assert(!strcmp(stock[0].selected, "/media/usb1/sda1"));
}
static void hands_over(void) {
 char path[XZ_USB_STOCK_PATH] = "";
 /* Nothing is sent while stock still holds the stick, tells its manager, or unloads the decks. */
 three();
 notice_umount(0, "/media/usb1/sda1", 0); assert(next(0, path) == XZ_USB_HANDOVER_WAIT);
 notice_umount(0, "/media/usb1/sda1", 1); assert(next(0, path) == XZ_USB_HANDOVER_WAIT);
 stock[0].state = 0; assert(next(0, path) == XZ_USB_HANDOVER_WAIT); /* one deck still to be let go */
 unloaded(0);
 assert(hand_over(0, path) == 1 && !strcmp(path, "/media/usb1/sdb1") && !strcmp(stock[0].selected, path)); /* stock took what it was told */
 assert(next(0, path) == XZ_USB_HANDOVER_DONE);
 /* The next one: B is on the list twice now and leaves it whole. */
 stock[0].state = 2; notice_umount(0, "/media/usb1/sdb1", 1); unloaded(0); mounts[0] = "/media/usb1/sdc1"; mount_count = 1;
 assert(hand_over(0, path) == 1 && !strcmp(path, "/media/usb1/sdc1") && !strcmp(stock[0].selected, path) && stock[0].count == 2);
 /* The last one: nobody is left, nothing is sent. */
 stock[0].state = 2; notice_umount(0, "/media/usb1/sdc1", 1); unloaded(0); mount_count = 0;
 assert(hand_over(0, path) == 0 && !stock[0].count && !stock[0].selected[0]);
 /* One stick alone: none. */
 fresh(); notice_mount(1, "/media/usb2/sda1", 1); stock[1].state = 2; notice_umount(1, "/media/usb2/sda1", 1); unloaded(1);
 assert(hand_over(1, path) == 0);
 /* A pulled stick with two partitions: its second one is still listed for a moment, a stick beside it is chosen. */
 fresh(); notice_mount(0, "/media/usb1/sda2", 1); notice_mount(0, "/media/usb1/sda1", 0); notice_mount(0, "/media/usb1/sdb1", 1);
 stock[0].state = 2; mounts[0] = "/media/usb1/sdb1"; mount_count = 1;
 notice_umount(0, "/media/usb1/sda2", 1); unloaded(0);
 assert(hand_over(0, path) == 1 && !strcmp(path, "/media/usb1/sdb1"));
 /* ... alone: stock's list still names the dead partition; nothing is told to take it. */
 fresh(); notice_mount(0, "/media/usb1/sda2", 1); notice_mount(0, "/media/usb1/sda1", 0); stock[0].state = 2;
 notice_umount(0, "/media/usb1/sda2", 1); unloaded(0); mount_count = 0;
 assert(next(0, path) == XZ_USB_HANDOVER_WAIT); notice_umount(0, "/media/usb1/sda1", 1); assert(next(0, path) == XZ_USB_HANDOVER_DONE);
 /* Stock chose by itself (a stick plugged in meanwhile): nothing more to do. */
 three(); notice_umount(0, "/media/usb1/sda1", 1); unloaded(0); notice_mount(0, "/media/usb1/sdd1", 1);
 assert(stock[0].selected[0] && next(0, path) == XZ_USB_HANDOVER_DONE);
}
/* Stock chooses from four partitions at most, the notice included. */
static void full(void) {
 char path[XZ_USB_STOCK_PATH] = "";
 static const char *const all[5] = {"/media/usb1/sda1", "/media/usb1/sdb1", "/media/usb1/sdc1", "/media/usb1/sdd1", "/media/usb1/sde1"};
 fresh(); for (int i = 0; i < 5; i++) notice_mount(0, all[i], 1);
 stock[0].state = 2; for (int i = 1; i < 5; i++) mounts[i - 1] = all[i];
 mount_count = 4;
 notice_umount(0, all[0], 1); unloaded(0);
 assert(next(0, path) == XZ_USB_HANDOVER_FULL && !path[0]);
 notice_umount(0, all[1], 1); mounts[0] = all[4]; mount_count = 3; /* another stick goes: now it fits */
 assert(hand_over(0, path) == 1 && !strcmp(path, all[2]) && !strcmp(stock[0].selected, all[2]));
}
int main(void) {
 reads_stock(); hands_over(); full();
 puts("PASS usb_stock: stock's selected stick, the hand-over's one notice, none without a sibling, stock's limit of four");
 return 0;
}
