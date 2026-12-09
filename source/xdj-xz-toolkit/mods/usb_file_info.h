/* SPDX-License-Identifier: MIT */
#ifndef XZ_USB_FILE_INFO_H
#define XZ_USB_FILE_INFO_H
/* A music file's length, bitrate and size from its own header, for a file of a stick listed by folder.

   A deck 1/2 load is given a database row for the file (plus_rows.h); stock plays an MP3 or WAV without a length in
   that row, but not a FLAC (unit, r186: a FLAC loaded with a 5 s length and did not play), and the row is what stock
   shows. The length comes from the header, as stock's own folder mode reads it: MP3 (the Xing/Info or VBRI frame
   count, else the first frame's bitrate over the file), FLAC (STREAMINFO), WAV (fmt + data), AIFF (COMM). Others
   (M4A/AAC/MP4) are left unknown. Reads at most the first 256 KiB; nothing is written. Portable C11 + stdio. */
#include <stdint.h>

struct xz_usbfi { uint32_t duration_ms, bitrate_kbps, sample_rate; uint64_t size; };
/* type: rekordbox's file type (usb_folders.h: 1 MP3, 4 M4A, 5 FLAC, 11 WAV, 12 AIFF). 0 read (fields not found stay 0),
   -1 the file could not be read. */
int xz_usbfi_read(const char *path, unsigned type, struct xz_usbfi *out);
/* The same over bytes already read (head: the file's first bytes; size: the whole file's). For the host tests. */
int xz_usbfi_parse(const unsigned char *head, uint32_t n, uint64_t size, unsigned type, struct xz_usbfi *out);
#endif
