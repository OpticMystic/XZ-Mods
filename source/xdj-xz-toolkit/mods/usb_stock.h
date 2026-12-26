/* SPDX-License-Identifier: MIT */
#ifndef XZ_USB_STOCK_H
#define XZ_USB_STOCK_H
/* Which stick the stock player works from, read from its own objects (firmware 1.26). Read only.

   Stock keeps one stick per top port. ui::UsbMountManager::run (0x297ed8) reads the notices udev writes to
   /proc/udev_usbN ("mount <path>", "umount <path>") into one PathDecider per port: a list of every mounted
   partition with a flag for a rekordbox library, and the one path it chose, which getMountPath (0x297c54) returns.
    - A partition with a library is chosen as soon as its notice arrives, any other one five seconds later
      (timerCallback, 0x298b9c). It takes the first listed partition with a library, else the first listed. While
      one is chosen, later ones are only listed ("UNMOUNT was not executed before").
    - With more than four partitions listed it chooses nothing ("No Path Candidate").
    - The notice that the chosen one went clears the choice and tells ui::UsbStorageManager, which unloads decks 1
      and 2 and detaches the database. Nothing is chosen in its place until the next mount notice.
    - The notice that another one went only takes it off the list (0x29873c).
   The node queues each write as one record (fs/proc/udev_usb.c), so two notices never run together. */
#include <stddef.h>
#include <stdint.h>

#define XZ_USB_STOCK_PATH 64
#define XZ_USB_STOCK_LIST 16
#define XZ_USB_STOCK_LIST_MAX 4 /* stock chooses nothing from a longer list */

/* 0 on success, as xz_read_memory. */
typedef int (*xz_usb_stock_read)(void *ctx, uint32_t address, void *out, size_t length);

struct xz_usb_stock_port {
 int known;                                /* 0: nothing below was read (another firmware, or it changed under the read) */
 char selected[XZ_USB_STOCK_PATH];         /* the chosen partition's mount point, "" none */
 int listed;                               /* partitions on stock's list, duplicates included */
 struct { char path[XZ_USB_STOCK_PATH]; int library; } list[XZ_USB_STOCK_LIST];
 int idle;                                 /* stock holds no stick on this port and is not letting go of one */
};
/* port 0 = USB 1, 1 = USB 2. Returns out->known. */
int xz_usb_stock_port(xz_usb_stock_read read, void *ctx, int port, struct xz_usb_stock_port *out);

/* After the chosen stick was pulled: the mount point to tell stock about, so that it takes over a stick still mounted
   on the port. One notice adds its path to the list a second time and makes stock choose, so the path returned is
   the one stock will choose. */
enum xz_usb_handover {
 XZ_USB_HANDOVER_WAIT,   /* stock still lets go of the pulled stick, or its state could not be read: ask again */
 XZ_USB_HANDOVER_SEND,   /* write "mount <path>" once */
 XZ_USB_HANDOVER_DONE,   /* stock has chosen a stick, or none is left on the port */
 XZ_USB_HANDOVER_FULL,   /* too many partitions listed for stock to choose from: ask again when one goes */
};
/* mounted(ctx, path): 1 when the partition is mounted and nothing is taking it away. */
enum xz_usb_handover xz_usb_stock_handover(const struct xz_usb_stock_port *, int (*mounted)(void *ctx, const char *path),
                                           void *ctx, char path[XZ_USB_STOCK_PATH]);
#endif
