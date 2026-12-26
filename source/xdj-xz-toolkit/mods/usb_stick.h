/* SPDX-License-Identifier: MIT */
#ifndef XZ_USB_STICK_H
#define XZ_USB_STICK_H
/* A part of a top port by path. Stock's udev rule mounts each partition at /media/usbN/<kernel name>, so:
     "/media/usb1/sdb"  one stick: the drive sdb, every partition of it (sdb1, sdb2, or sdb itself)
     "/media/usb1/"     the whole port
   Several sticks share a port behind a USB hub. */
#include <string.h>

/* 1 when path is on that stick or port. */
static inline int xz_usb_on_stick(const char *path, const char *stick) {
 size_t n = path && stick ? strlen(stick) : 0;
 if (!n || strncmp(path, stick, n)) return 0;
 if (stick[n - 1] == '/') return 1;
 const char *s = path + n;
 if (!(stick[n - 1] >= '0' && stick[n - 1] <= '9')) while (*s >= '0' && *s <= '9') s++;
 return !*s || *s == '/';
}
#endif
