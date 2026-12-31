/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* drive_watch.c and kernel_lines.c on a copy of /proc/mounts and a kernel buffer of this file's own. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
static char kernel[40000];
static long kernel_error;
static long kernel_read(char *out, size_t room);
#define XZ_KERNEL_LINES_READ(buffer, room) kernel_read((buffer), (room))
#define XZ_DRIVE_WATCH_NO_RUNTIME
#define XZ_DRIVE_WATCH_MOUNTS "mounts"
#include "kernel_lines.c"
#include "drive_watch.c"
#include "stock_dialog.h"
static unsigned lines;
static char all[200000];
static unsigned told;
static char shell_notice[64], ui_notice[64];
void xz_shell_runtime_notice(const char *text) { told++; snprintf(shell_notice, sizeof shell_notice, "%s", text); }
void xz_ui_runtime_notice(const char *text) { snprintf(ui_notice, sizeof ui_notice, "%s", text); }
void xz_log(const char *text) { lines++; assert(strlen(all) + strlen(text) + 2 < sizeof all); strcat(all, text); strcat(all, "\n"); }
/* The kernel keeps the last 16 KiB and gives the end of it. */
static long kernel_read(char *out, size_t room)
{
    if (kernel_error) { errno = (int)kernel_error; return -1; }
    size_t n = strlen(kernel), from = n > 16384 ? n - 16384 : 0;
    assert(n - from <= room);
    memcpy(out, kernel + from, n - from);
    return (long)(n - from);
}
static void printk(const char *text) { assert(strlen(kernel) + strlen(text) < sizeof kernel); strcat(kernel, text); }
static void mounts(const char *text) { FILE *f = fopen("mounts", "w"); assert(f && fputs(text, f) >= 0 && !fclose(f)); }
static unsigned count(const char *word) { unsigned n = 0; for (const char *at = all; (at = strstr(at, word)); at++) n++; return n; }
static void fresh(void) { all[0] = 0; lines = 0; }
#define ROOT "rootfs / rootfs rw 0 0\n/dev/root / cramfs ro,relatime 0 0\ntmpfs /dev/shm tmpfs rw,relatime 0 0\n"
#define VFAT ",noatime,fmask=0000,dmask=0000,allow_utime=0022,codepage=cp437,iocharset=iso8859-1,shortname=mixed,utf8,flush,errors=remount-ro 0 0\n"
int main(void)
{
    unsigned why = 0;
    /* ---- which lines of the kernel are wanted ---- */
    static const char *const wanted[] = {
        "usb 2-1.2: USB disconnect, device number 3", "hub 2-1:1.0: port 1 disabled by hub (EMI?), re-enabling...",
        "usb 2-1.1: reset high speed USB device number 4 using fsl-ehci", "sd 0:0:0:0: [sda] Unhandled error code",
        "end_request: I/O error, dev sda, sector 123456", "Buffer I/O error on device sda1, logical block 77",
        "lost page write due to I/O error on sda1", "FAT-fs (sda1): error, fat_get_cluster: invalid cluster chain (i_pos 8123)",
        "FAT-fs (sda1): Filesystem has been set read-only", "FAT-fs (sda1): FAT read failed (blocknr 4711)", "sd 1:0:0:0: rejecting I/O to offline device",
        "sd 2:0:0:0: [sdc] Write Protect is on", " sdc: sdc1", "scsi 1:0:0:0: Direct-Access", "FAT-fs (sda1): Directory bread(block 9) failed",
    };
    static const char *const other[] = {
        "mmc0: new high speed SDHC card", "asdbx: started", "wlan0: associated", "sdhci: Secure Digital Host Controller", "sdio: card claims", "",
        "xz_slab: order 0", "sd", "msdc ready",
    };
    for (unsigned i = 0; i < sizeof wanted / sizeof *wanted; i++) assert(xz_kernel_line_wanted(wanted[i], strlen(wanted[i])));
    for (unsigned i = 0; i < sizeof other / sizeof *other; i++) assert(!xz_kernel_line_wanted(other[i], strlen(other[i])));
    /* ---- what is new ---- */
    int round = 7;
    assert(xz_kernel_lines_new("abc\ndef\n", 8, NULL, 0, &round) == 0 && !round);
    assert(xz_kernel_lines_new("abc\ndef\nghi\n", 12, "def\n", 4, &round) == 8 && !round);
    assert(xz_kernel_lines_new("def\nx\ndef\ny\n", 12, "def\n", 4, &round) == 10 && !round); /* the last place */
    assert(xz_kernel_lines_new("abc\n", 4, "zzz\n", 4, &round) == 0 && round);
    assert(xz_kernel_lines_new("c\n", 2, "abc\n", 4, &round) == 0 && round);              /* longer than what there is */

    /* ---- the first look of a player: the last twelve of what was printed before it, no more ---- */
    for (unsigned i = 0; i < 30; i++) { char l[80]; snprintf(l, sizeof l, "<6>usb 1-1: boot line %u\n<6>mmc0: nothing %u\n", i, i); printk(l); }
    assert(xz_kernel_lines_look(0, 10) == 12 && lines == 12);
    assert(strstr(all, "KERNEL 10 s: usb 1-1: boot line 29\n") && strstr(all, "boot line 18") && !strstr(all, "boot line 17") && !strstr(all, "mmc0") && !strstr(all, "<6>"));
    fresh();
    assert(xz_kernel_lines_look(0, 12) == 0 && !lines);                                    /* nothing new: nothing said */
    /* ---- the night of 2027-01-01: each line once, when it is printed, with the time ---- */
    printk("<6>usb 2-1.2: USB disconnect, device number 3\n<6>wlan0: beacon\n<3>lost page write due to I/O error on sda1\n");
    printk("<3>FAT-fs (sda1): error, fat_get_cluster: invalid cluster chain (i_pos 8123)\n<3>FAT-fs (sda1): Filesystem has been set read-only\n<6>usb 2-1.2: half a li");
    assert(xz_kernel_lines_look(0, 11172) == 4 && lines == 4);
    assert(strstr(all, "KERNEL 11172 s: FAT-fs (sda1): Filesystem has been set read-only\n") && strstr(all, "KERNEL 11172 s: lost page write") && !strstr(all, "half a li") && !strstr(all, "beacon"));
    fresh();
    printk("ne\n");                                                                       /* the line the kernel was in the middle of */
    assert(xz_kernel_lines_look(0, 11174) == 1 && strstr(all, "KERNEL 11174 s: usb 2-1.2: half a line\n"));
    fresh();
    assert(xz_kernel_lines_look(0, 11176) == 0 && !lines);
    /* ---- hours later REC is refused: the last twelve again, under a line that says who asked ---- */
    xz_kernel_lines_ask(XZ_KERNEL_LINES_REC);
    xz_kernel_lines_ask(XZ_KERNEL_LINES_READ_ONLY);
    why = xz_kernel_lines_asked();
    assert(why == (XZ_KERNEL_LINES_REC | XZ_KERNEL_LINES_READ_ONLY) && !xz_kernel_lines_asked());
    assert(xz_kernel_lines_look(why, 20000) == 12 && lines == 13);
    assert(strstr(all, "KERNEL 20000 s: asked for after a refused MASTER REC a drive that is read-only") && strstr(all, "(said before, or from before this player)"));
    assert(strstr(all, "KERNEL 20000 s: FAT-fs (sda1): Filesystem has been set read-only\n") && strstr(all, "boot line 29") && !strstr(all, "boot line 22"));
    fresh();
    /* New lines and somebody who asks: the new ones, and older ones up to twelve. */
    printk("<6>usb 2-1.2: new high speed USB device number 5 using fsl-ehci\n");
    assert(xz_kernel_lines_look(XZ_KERNEL_LINES_LOOPBACK, 20002) == 12 && strstr(all, "after the end of the DECK 3/4 route") && strstr(all, "device number 5"));
    fresh();
    /* ---- a stick that prints without end: the newest 24 a look, 120 in ten minutes, and what was left out is said ---- */
    for (unsigned i = 0; i < 40; i++) { char l[80]; snprintf(l, sizeof l, "<3>Buffer I/O error on device sdb1, logical block %u\n", i); printk(l); }
    assert(xz_kernel_lines_look(0, 20004) == 24 && lines == 25 && strstr(all, "KERNEL 20004 s: 16 earlier lines not written\n") && strstr(all, "block 39\n") && strstr(all, "block 16\n") && !strstr(all, "block 15\n"));
    fresh();
    for (unsigned look = 0; look < 6; look++) {
        for (unsigned i = 0; i < 24; i++) { char l[80]; snprintf(l, sizeof l, "<3>end_request: I/O error, dev sdb, sector %u\n", look * 100 + i); printk(l); }
        (void)xz_kernel_lines_look(0, 20006 + look);
    }
    assert(count("end_request") == 120 - 12 - 12 - 24); /* what the ten minutes that began at 20000 s had left */
    fresh();
    printk("<6>usb 2-1.1: reset high speed USB device number 4 using fsl-ehci\n");
    assert(xz_kernel_lines_look(0, 20700) == 1 && lines == 2 && strstr(all, "more lines were not written in the ten minutes before"));
    fresh();
    /* ---- more printed than the kernel keeps between two looks: said, and what is there is taken as new ---- */
    for (unsigned i = 0; i < 400; i++) { char l[80]; snprintf(l, sizeof l, "<6>wlan0: a line that nobody wants, number %u\n", i); printk(l); }
    printk("<6>usb 2-1.1: USB disconnect, device number 4\n");
    assert(xz_kernel_lines_look(0, 21400) == 1 && lines == 2 && strstr(all, "the kernel printed more than it keeps since the last look"));
    fresh();
    /* ---- a kernel that refuses: said once ---- */
    kernel_error = EPERM;
    assert(xz_kernel_lines_look(0, 21402) == 0 && xz_kernel_lines_look(XZ_KERNEL_LINES_REC, 21404) == 0 && lines == 1 && strstr(all, "cannot be read (error 1)"));
    kernel_error = 0;
    fresh();

    /* ---- the mounts ---- */
    assert(!xz_drive_watch_look(1, &why));                                                 /* no file: nothing */
    mounts(ROOT "/dev/sda1 /media/usb2/sda1 vfat rw" VFAT "/dev/sdb1 /media/usb1/sdb1 vfat rw" VFAT "/dev/loop0 /mnt/iso iso9660 ro,relatime 0 0\n");
    why = 0;
    assert(!xz_drive_watch_look(100, &why) && !lines && !why);                             /* writable drives at the start: the ordinary case */
    assert(!xz_drive_watch_read_only() && !told);
    xz_drive_watch_rec_refused();                                                          /* REC refused for another reason: not our notice */
    assert(!told && !lines);
    assert(!xz_drive_watch_look(101, &why) && !lines && !why);
    /* The same device at the same place turns read-only: the kernel's own doing. One line, with both times. */
    mounts(ROOT "/dev/sda1 /media/usb2/sda1 vfat ro" VFAT "/dev/sdb1 /media/usb1/sdb1 vfat rw" VFAT);
    assert(xz_drive_watch_look(102, &why) == 1 && lines == 2 && why == XZ_KERNEL_LINES_READ_ONLY);
    /* The DJ is told in that moment, in MODERN and in CLASSIC, and the log has what was said. */
    assert(told == 1 && !strcmp(shell_notice, "USB2 IS READ-ONLY: CANNOT RECORD, CHECK IT ON A COMPUTER") && !strcmp(ui_notice, shell_notice));
    assert(strstr(all, "DRIVE notice: USB2 IS READ-ONLY: CANNOT RECORD, CHECK IT ON A COMPUTER\n") && xz_drive_watch_read_only() == XZ_DRIVE_USB2);
    assert(strstr(all, "DRIVE /media/usb2/sda1 (sda1, vfat) went from writable to read-only between 101 and 102 s after the system's start (20") && strstr(all, " UTC by the unit's clock)"));
    assert(!xz_drive_watch_look(103, &why) && lines == 2 && told == 1);                    /* said once */
    /* REC is pressed and refused: said again, each time. */
    xz_drive_watch_rec_refused();
    xz_drive_watch_rec_refused();
    assert(told == 3 && lines == 4 && count("DRIVE notice: USB2 IS READ-ONLY") == 3);
    fresh(); why = 0;
    /* A stick is pulled. */
    mounts(ROOT "/dev/sda1 /media/usb2/sda1 vfat ro" VFAT);
    assert(xz_drive_watch_look(104, &why) == 1 && why == XZ_KERNEL_LINES_DRIVE && strstr(all, "DRIVE /media/usb1/sdb1 (sdb1, vfat) is no longer mounted: it went between 103 and 104 s"));
    fresh(); why = 0;
    /* It comes back under another name, writable: no line of its own, but the kernel's lines are asked for. */
    mounts(ROOT "/dev/sda1 /media/usb2/sda1 vfat ro" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT);
    assert(xz_drive_watch_look(105, &why) == 1 && !lines && why == XZ_KERNEL_LINES_DRIVE && told == 3);
    why = 0;
    /* A drive that comes back read-only from its start is another case than one that turned: another device, said so. */
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat ro" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT);
    assert(xz_drive_watch_look(106, &why) == 2 && lines == 3 && why == (XZ_KERNEL_LINES_DRIVE | XZ_KERNEL_LINES_READ_ONLY) && told == 4);
    assert(strstr(all, "DRIVE /media/usb2/sdd1 (sdd1, vfat) was mounted read-only when it came, at 106 s") && strstr(all, "DRIVE /media/usb2/sda1 (sda1, vfat) (read-only) is no longer mounted"));
    fresh(); why = 0;
    /* Writable again (a remount). */
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rw" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT);
    assert(xz_drive_watch_look(107, &why) == 1 && strstr(all, "went from read-only to writable between 106 and 107 s") && told == 4 && !xz_drive_watch_read_only());
    xz_drive_watch_rec_refused();
    assert(told == 4);
    /* The stick in USB 1 turns read-only: its own words, for nothing records there. Both at once: the recorder's drive is said. */
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rw" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat ro" VFAT);
    assert(xz_drive_watch_look(107, &why) == 1 && told == 5 && !strcmp(shell_notice, "USB1 IS READ-ONLY: NOTHING IS SAVED, CHECK IT ON A COMPUTER") && xz_drive_watch_read_only() == XZ_DRIVE_USB1);
    xz_drive_watch_rec_refused();                                                          /* REC goes to USB 2, which is writable */
    assert(told == 5);
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rw" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT);
    (void)xz_drive_watch_look(107, &why);
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat ro" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat ro" VFAT);
    assert(xz_drive_watch_look(107, &why) == 2 && told == 6 && !strcmp(shell_notice, XZ_DRIVE_READ_ONLY_REC) && xz_drive_watch_read_only() == (XZ_DRIVE_USB1 | XZ_DRIVE_USB2));
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rw" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT);
    (void)xz_drive_watch_look(107, &why);
    /* A drive elsewhere under /media is no port of the player: a line, no notice. */
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rw" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT "/dev/sdf1 /media/other/sdf1 vfat ro" VFAT);
    assert(xz_drive_watch_look(107, &why) == 1 && told == 6 && !xz_drive_watch_read_only());
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rw" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT);
    (void)xz_drive_watch_look(107, &why);
    fresh();
    /* Another device at a place that was taken is another drive, not the old one turning read-only. */
    mounts(ROOT "/dev/sde1 /media/usb2/sdd1 vfat ro" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT);
    assert(xz_drive_watch_look(108, &why) == 2 && strstr(all, "(sde1, vfat) was mounted read-only when it came") && !strstr(all, "went from writable") && told == 7);
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rw" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT);
    (void)xz_drive_watch_look(108, &why);
    fresh();
    /* "rodir" and the like are not "ro"; a cut line is no record. */
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rodir,rw" VFAT "/dev/sdc1 /media/usb1/sdc1 vfat rw" VFAT "/dev/sde1 /media/usb1/sde1 vfat");
    assert(!xz_drive_watch_look(108, &why) && !lines);
    /* A loose plug: forty lines in ten minutes, the last says that it is the last, and then lines again. */
    for (unsigned i = 0; i < 60; i++) {
        mounts(i & 1u ? ROOT "/dev/sdd1 /media/usb2/sdd1 vfat rw" VFAT : ROOT "/dev/sdd1 /media/usb2/sdd1 vfat ro" VFAT);
        (void)xz_drive_watch_look(700 + i, &why);
    }
    assert(count("DRIVE /media/usb2/sdd1") == 39 && count("no more such lines for ten minutes") == 1); /* and one line for sdc1 */
    assert(count("DRIVE notice") == 20 && told == 7 + 20);                                 /* the DJ is told no more often than the log */
    fresh();
    mounts(ROOT "/dev/sdd1 /media/usb2/sdd1 vfat ro" VFAT);
    assert(xz_drive_watch_look(1400, &why) == 1 && lines == 2 && told == 7 + 20 + 1);

    /* ---- what is shown for the player's window ---- */
    assert(!strcmp(xz_drive_window_truth("REC ERROR", xz_stock_window_refuses_rec("REC ERROR"), XZ_DRIVE_USB2), XZ_DRIVE_READ_ONLY_REC));
    assert(!strcmp(xz_drive_window_truth("USB FULL", xz_stock_window_refuses_rec("USB FULL"), XZ_DRIVE_USB1 | XZ_DRIVE_USB2), XZ_DRIVE_READ_ONLY_REC));
    assert(!strcmp(xz_drive_window_truth("USB FULL", xz_stock_window_refuses_rec("USB FULL"), 0), "USB FULL"));          /* it may be full */
    assert(!strcmp(xz_drive_window_truth("REC ERROR", xz_stock_window_refuses_rec("REC ERROR"), XZ_DRIVE_USB1), "REC ERROR")); /* nothing records to USB 1 */
    assert(!strcmp(xz_drive_window_truth("E-8304: USB ACCESS ERROR", xz_stock_window_refuses_rec("E-8304: USB ACCESS ERROR"), XZ_DRIVE_USB2), "E-8304: USB ACCESS ERROR"));
    assert(xz_drive_port("/media/usb1/sdb1") == XZ_DRIVE_USB1 && xz_drive_port("/media/usb2/sda") == XZ_DRIVE_USB2 && !xz_drive_port("/media/usb3/sda") && !xz_drive_port("/media/usb2") && !xz_drive_port("/mnt/usb1/x"));
    assert(strlen(XZ_DRIVE_READ_ONLY_REC) < 64 && strlen(XZ_DRIVE_READ_ONLY_SAVE) < 64);
    /* ---- the two windows of a refused recording ---- */
    assert(xz_stock_window_refuses_rec("REC ERROR") && xz_stock_window_refuses_rec("USB FULL") && xz_stock_window_refuses_rec("E-1234: USB FULL"));
    assert(!xz_stock_window_refuses_rec("") && !xz_stock_window_refuses_rec(NULL) && !xz_stock_window_refuses_rec("E-8304: USB ACCESS ERROR") && !xz_stock_window_refuses_rec("REC ERR"));
    printf("PASS drive_watch and kernel_lines: %u wanted lines, what is new, the budget, read-only told from mounted read-only\n", (unsigned)(sizeof wanted / sizeof *wanted));
    return 0;
}
