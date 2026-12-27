/* SPDX-License-Identifier: MIT */
/* Which stick the stock player works from (usb_stock.h). Pure over an injected memory reader. */
#include "usb_stock.h"
#include <string.h>

/* Firmware 1.26. The vtable words identify each object before anything else of it is believed. */
#define MOUNT_MANAGER 0x01c8a380u          /* ui::UsbMountManager::_singletonInstance */
#define MANAGER_CALLBACKS 0x44u            /* std::list<UsbMountCallback *> */
#define MANAGER_DECIDER 0x4cu              /* PathDecider *[2] */
#define DECIDER_VTABLE 0x00479f18u
#define DECIDER_SELECTED 0x18u             /* juce::String */
#define DECIDER_LIST 0x1cu                 /* std::vector<StPathInfo>: begin, end */
#define DECIDER_SLOT 0x28u                 /* 1 or 2 */
#define PATH_INFO_SIZE 12u                 /* juce::String, then a byte: has a library */
#define STORAGE_VTABLE 0x0047aa90u         /* ui::UsbStorageManager; its UsbMountCallback base is at +0x78 */
#define STORAGE_CALLBACK 0x78u
#define STORAGE_SLOT 0x84u
#define STORAGE_STATE 0x88u                /* 0 no stick, 1 mounted, 2 attached, 3 pulled, 4 stopping */
#define STORAGE_PENDING 0x94u              /* four bytes: recording, deck 1, deck 2, database still to be let go */

struct reader { xz_usb_stock_read read; void *ctx; };
static int word(const struct reader *r, uint32_t at, uint32_t *value) { return !r->read(r->ctx, at, value, 4); }
static int pointer(uint32_t p) { return p >= 0x10000u && !(p & 3u) && p < 0xffff0000u; }

/* A mount point under /media/usbN: juce keeps 32-bit characters. */
static int text(const struct reader *r, uint32_t string, char out[XZ_USB_STOCK_PATH]) {
 uint32_t at;
 if (!word(r, string, &at) || !pointer(at)) return 0;
 for (unsigned i = 0; i < XZ_USB_STOCK_PATH; i++) {
  uint32_t c;
  if (!word(r, at + i * 4u, &c) || (c && (c < 0x20u || c > 0x7eu))) return 0;
  out[i] = (char)c;
  if (!c) return 1;
 }
 return 0;
}
static int storage_idle(const struct reader *r, uint32_t manager, int port, int *idle) {
 uint32_t head = manager + MANAGER_CALLBACKS, node;
 if (!word(r, head, &node)) return 0;
 for (int i = 0; i < 16 && node != head; i++) {
  uint32_t callback, vtable, slot, state, pending;
  if (!pointer(node) || !word(r, node + 8u, &callback)) return 0;
  if (pointer(callback) && word(r, callback - STORAGE_CALLBACK, &vtable) && vtable == STORAGE_VTABLE) {
   uint32_t storage = callback - STORAGE_CALLBACK;
   if (!word(r, storage + STORAGE_SLOT, &slot)) return 0;
   if (slot == (uint32_t)port + 1u) {
    if (!word(r, storage + STORAGE_STATE, &state) || !word(r, storage + STORAGE_PENDING, &pending)) return 0;
    *idle = !state && !pending;
    return 1;
   }
  }
  if (!word(r, node, &node)) return 0;
 }
 return 0;
}
static int port_once(const struct reader *r, int port, struct xz_usb_stock_port *out) {
 uint32_t manager, decider, vtable, slot, begin, end;
 memset(out, 0, sizeof *out);
 if (!word(r, MOUNT_MANAGER, &manager) || !pointer(manager) ||
     !word(r, manager + MANAGER_DECIDER + (uint32_t)port * 4u, &decider) || !pointer(decider) ||
     !word(r, decider, &vtable) || vtable != DECIDER_VTABLE ||
     !word(r, decider + DECIDER_SLOT, &slot) || slot != (uint32_t)port + 1u ||
     !text(r, decider + DECIDER_SELECTED, out->selected) ||
     !word(r, decider + DECIDER_LIST, &begin) || !word(r, decider + DECIDER_LIST + 4u, &end)) return 0;
 if (end < begin || (end - begin) % PATH_INFO_SIZE || (begin != end && !pointer(begin))) return 0;
 uint32_t count = (end - begin) / PATH_INFO_SIZE;
 if (count > XZ_USB_STOCK_LIST) return 0;
 out->listed = (int)count;
 for (uint32_t i = 0; i < count; i++) {
  uint32_t flags;
  if (!text(r, begin + i * PATH_INFO_SIZE, out->list[i].path) || !word(r, begin + i * PATH_INFO_SIZE + 4u, &flags)) return 0;
  out->list[i].library = (flags & 0xffu) != 0;
 }
 return storage_idle(r, manager, port, &out->idle);
}
int xz_usb_stock_port(xz_usb_stock_read read, void *ctx, int port, struct xz_usb_stock_port *out) {
 struct reader r = {read, ctx};
 struct xz_usb_stock_port again;
 memset(out, 0, sizeof *out);
 if (!read || port < 0 || port > 1) return 0;
 /* Stock's own thread changes these; two equal readings are one that was not torn. */
 for (int attempt = 0; attempt < 3; attempt++)
  if (port_once(&r, port, out) && port_once(&r, port, &again) && !memcmp(out, &again, sizeof again)) { out->known = 1; return 1; }
 memset(out, 0, sizeof *out);
 return 0;
}

enum xz_usb_handover xz_usb_stock_handover(const struct xz_usb_stock_port *s, int (*mounted)(void *ctx, const char *path),
                                           void *ctx, char path[XZ_USB_STOCK_PATH]) {
 path[0] = 0;
 if (!s || !s->known) return XZ_USB_HANDOVER_WAIT;
 /* Stock clears its choice after it told its storage manager: the pulled stick can still stand here for a moment. */
 if (s->selected[0]) return !s->idle && mounted(ctx, s->selected) ? XZ_USB_HANDOVER_DONE : XZ_USB_HANDOVER_WAIT;
 if (!s->idle) return XZ_USB_HANDOVER_WAIT;
 if (!s->listed) return XZ_USB_HANDOVER_DONE;
 if (s->listed + 1 > XZ_USB_STOCK_LIST_MAX) return XZ_USB_HANDOVER_FULL;
 int at = 0;
 while (at < s->listed && !s->list[at].library) at++;
 if (at == s->listed) at = 0;
 if (!mounted(ctx, s->list[at].path)) return XZ_USB_HANDOVER_WAIT; /* its own notice is on the way */
 memcpy(path, s->list[at].path, XZ_USB_STOCK_PATH);
 return XZ_USB_HANDOVER_SEND;
}
