/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_DRIVE_WATCH_H
#define XZ_DRIVE_WATCH_H
#include <stddef.h>
/* When a drive turns read-only, goes or comes, the player's log says so with the time, and has the kernel's lines.
 * See drive_watch.c. Call about once a second from one normal-priority thread; the first call starts a thread of its
 * own. */
void xz_drive_watch_service(void);
/* One look at the mounts: how many drives changed (came, went, turned read-only or writable again). Bits of
 * kernel_lines.h in *why say what the kernel's lines are wanted for. seconds: the time since the system's start. */
int xz_drive_watch_look(unsigned long seconds, unsigned *why);

/* What the DJ is told. A drive that is read-only takes no recording, no history, no cue and no setting, and the player's
 * own words for it are REC ERROR or USB FULL. MASTER REC records to USB 2 only. Short enough for every place a notice
 * is drawn (64 bytes with the end). */
#define XZ_DRIVE_READ_ONLY_REC "USB2 IS READ-ONLY: CANNOT RECORD, CHECK IT ON A COMPUTER"
#define XZ_DRIVE_READ_ONLY_SAVE "USB1 IS READ-ONLY: NOTHING IS SAVED, CHECK IT ON A COMPUTER"
/* The ports with a drive that is read-only now, as of the last look: bit 0 for USB 1, bit 1 for USB 2. Any thread. */
#define XZ_DRIVE_USB1 1u
#define XZ_DRIVE_USB2 2u
unsigned xz_drive_watch_read_only(void);
/* MASTER REC was refused: the notice, when the drive in USB 2 is read-only. The watching thread's. */
void xz_drive_watch_rec_refused(void);
/* The port of a mount: XZ_DRIVE_USB1 for "/media/usb1/...", XZ_DRIVE_USB2 for "/media/usb2/...", else 0. */
static inline unsigned xz_drive_port(const char *mount)
{
    static const char media[] = "/media/usb";
    unsigned i = 0;
    while (media[i] && mount && mount[i] == media[i]) i++;
    if (media[i] || (mount[i] != '1' && mount[i] != '2') || mount[i + 1] != '/') return 0;
    return mount[i] == '1' ? XZ_DRIVE_USB1 : XZ_DRIVE_USB2;
}
/* The notice for ports that are read-only (bits as above): the recorder's first, or NULL for none. */
static inline const char *xz_drive_read_only_notice(unsigned ports)
{
    return ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : ports & XZ_DRIVE_USB1 ? XZ_DRIVE_READ_ONLY_SAVE : NULL;
}
/* What is shown for the player's window text (stock_dialog.c): its own words, except that a recording refused while
 * the recorder's drive is read-only is said as what it is. */
static inline const char *xz_drive_window_truth(const char *window, int refuses_rec, unsigned read_only_ports)
{
    return refuses_rec && read_only_ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : window;
}
#endif
