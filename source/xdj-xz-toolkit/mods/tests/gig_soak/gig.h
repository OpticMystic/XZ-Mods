/* SPDX-License-Identifier: MIT */
#ifndef XZ_GIG_SOAK_H
#define XZ_GIG_SOAK_H
/* The virtual gig (tests/verify_gig_soak.py). The mods code is the real one; this is what stands around it:

     kernel.c   sticks as folders under /media/usbN, the mount table, sysfs, umount with a real EBUSY, pulled sticks
                whose open files answer EIO, stock's mount notices
     stock.c    the stock player: decks 1/2, its audio blocks, its choice of stick, USB STOP, MASTER REC, the loopback
                cable's USB transport
     shell_part.c, usb_part.c, rec_part.c   the mods sources that need a seam, included
     soak.c     the DJs, the schedule, the checks

   Everything here may be called from any thread. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

#ifdef NDEBUG
#error The gig soak needs active assertions
#endif

/* ---- soak.c ---- */
_Noreturn void gig_fail(const char *file, int line, const char *format, ...) __attribute__((format(printf, 3, 4)));
#define FAIL(...) gig_fail(__FILE__, __LINE__, __VA_ARGS__)
#define CHECK(c) do { if (!(c)) FAIL("CHECK(%s)", #c); } while (0)
uint32_t gig_ms(void);
uint64_t gig_us(void);
void gig_nap(unsigned ms);
uint32_t gig_random(void);                       /* per thread, seeded from --seed */
static inline uint32_t gig_below(uint32_t n) { return gig_random() % n; }
void gig_thread_seed(uint32_t salt);
extern double gig_speed;                         /* virtual seconds a real second */

/* ---- kernel.c ---- */
#define GIG_STICKS 5
struct gig_track { uint32_t id; int stems; char *path; }; /* path below the stick's root */
struct gig_stick {
 char name, letter; int port;                    /* port 0 USB 1, 1 USB 2 */
 char store[300], mount[64], block[300];
 struct gig_track *track; unsigned tracks;
};
extern struct gig_stick gig_stick[GIG_STICKS];
extern char gig_mountinfo[300], gig_mounts[300], gig_block[300], gig_params[300];
void gig_kernel_start(const char *base);
void gig_kernel_stop(void);
int gig_mounted(int stick);
void gig_plug(int stick);                        /* waits until nothing holds files of its last visit */
void gig_pull(int stick);                        /* no warning: open files answer EIO from now on */
void gig_hub(int on);                            /* the hub in USB 1, as xz_hub_depth reports it */
int gig_stick_of(const char *mount);             /* -1: none */
int gig_fds_under(const char *prefix, char *first, size_t cap);
int gig_files_left(void);                        /* sticks pulled or stopped by force that something still holds */
int gig_notice_fd(void);                         /* stock's end of /proc/udev_usbN: "mount <path>" and "umount <path>" records */
/* The seams of usb_release.c. */
int gig_open(const char *path, int flags, ...);
int gig_stat(const char *path, struct stat *out);
long gig_syscall(long number, const char *target, int flags);
struct gig_kernel_counts { unsigned plugs, pulls, clean, busy, forced, eio, freads; };
void gig_kernel_counts(struct gig_kernel_counts *);

/* ---- stock.c ---- */
void gig_stock_start(void);                      /* its memory, before the mods start */
void gig_stock_run(void);                        /* its threads, once the mods have armed their hooks */
void gig_stock_stop(void);
void gig_stock_free(void);
void gig_rec_press(int on);
void gig_rec_track_mark(void);
int gig_recording(void);
void gig_stock_press(int deck);                  /* PLAY/PAUSE on deck 0/1 */
void gig_stock_seek(int deck, int32_t ms);
void gig_stock_cue(int deck, unsigned cue, int32_t frame); /* 0 the cue, 1 to 8 hot cues A to H; -1 clears it */
void gig_stock_stop_usb(int port);               /* USB STOP held */
int gig_stock_stopping(int port);
int gig_stock_loaded(int deck, uint32_t *id);
void gig_stock_unload(int deck);
void gig_stock_master(int deck);
int gig_stock_selected(int port);                /* the stick stock works from, -1 none */
int gig_stock_load(int deck, const unsigned char id[8], int kind); /* what the mods call at stock's own address */
void gig_cable(int in);
int gig_transports(void);
struct gig_stock_counts { unsigned loads, stem_blocks, stops, stops_forced, takeovers, recordings, splits, rec_lost, transports; uint64_t audio_blocks, usb_frames; };
void gig_stock_counts(struct gig_stock_counts *);

/* ---- rec_part.c ---- */
void gig_rec_layout(uint32_t engine, uint32_t scratch, uint32_t ring); /* puts the recorder's objects there */
void gig_rec_set(int recording, int32_t file, uint32_t frames, const char *path);
int gig_rec_code(uint32_t address, void *out, size_t n);
void gig_memory_put(uint32_t address, uint32_t value); /* stock.c: one word of stock's memory */
void gig_memory_bytes(uint32_t address, const void *bytes, size_t n);
void gig_memory_map(uint32_t address, uint32_t n);

/* ---- shell_part.c ---- */
enum gig_key { GIG_BROWSE = 0x209, GIG_TAG_LIST = 0x20a, GIG_INFO = 0x206, GIG_MENU = 0x20b, GIG_SHORTCUT = 0x20e, GIG_USB1 = 0x203,
               GIG_USB2 = 0x204, GIG_BACK = 0x4208, GIG_TAG = 0x420c, GIG_FILTER = 0x420d, GIG_LOAD = 0x430f };
void gig_shell_setup(void);                      /* paths and stock's code guards, before the shell starts */
void gig_shell_search(const char *text);         /* BROWSE held, then the letters */
int gig_shell_screen(void);
struct gig_shell_view { int ready, loading, lists, order, tracks[10], total, eject; };
void gig_shell_view(struct gig_shell_view *);
void gig_shell_list(int slot, int category, unsigned row); /* asks for a list and moves the window */
void gig_shell_eject(int slot);
void gig_shell_after_stop(void);
#endif
