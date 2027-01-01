/* SPDX-License-Identifier: MIT */
/* From the report of a stick that goes to what DECK 3/4 are asked: the real usb_release.c (its open() is this file's, so
   the mounts are the test's) and the real ask of extra_decks.c. A pull asks for the Emergency Loop, whoever reports it;
   USB STOP and EJECT ask for the unload. Linux only. */
#include "../extra_decks.c"
#include <assert.h>
#include <stdarg.h>

static char mounts[2048];
/* usb_release.c is built with -Dopen=xz_test_open. */
int xz_test_open(const char *path, int flags, ...);
int xz_test_open(const char *path, int flags, ...) {
 if (strcmp(path, "/proc/self/mountinfo")) { errno = ENOENT; return -1; }
 (void)flags;
 int fd[2]; assert(!pipe(fd));
 assert(write(fd[1], mounts, strlen(mounts)) == (ssize_t)strlen(mounts)); close(fd[1]);
 return fd[0];
}
static void mounted(int slot, const char *name, const char *source) {
 size_t n = strlen(mounts); static int id = 40;
 snprintf(mounts + n, sizeof mounts - n, "%d 1 8:%d / /media/usb%d/%s rw - vfat %s rw\n", id, id, slot, name, source); id++;
}
void xz_log(const char *line) { puts(line); }

static struct { const char *what; int slot, n; char stick[192]; } asked;
static unsigned ask(const char *what, int slot, const char *stick) {
 asked.what = what; asked.slot = slot; asked.n++; snprintf(asked.stick, sizeof asked.stick, "%s", stick ? stick : "(port)");
 return 0;
}
unsigned xz_xp_release_source(struct xz_xp_players *p, int slot, uint32_t stop) { (void)p; (void)stop; return ask("stop", slot, NULL); }
unsigned xz_xp_release_stick(struct xz_xp_players *p, int slot, const char *stick, uint32_t stop) { (void)p; (void)stop; return ask("eject", slot, stick); }
unsigned xz_xp_stick_pulled(struct xz_xp_players *p, int slot, const char *stick, uint32_t stop) { (void)p; (void)stop; return ask("pulled", slot, stick); }
static void expect(const char *what, int slot, const char *stick) {
 assert(asked.n == 1 && !strcmp(asked.what, what) && asked.slot == slot && !strcmp(asked.stick, stick)); memset(&asked, 0, sizeof asked);
}

/* The rest of extra_decks.c links the transport; nothing here reaches it. */
xz_usb_result xz_usb_transport_open(const char *node, xz_usb_transport **u) { (void)node; (void)u; abort(); }
xz_usb_result xz_usb_transport_close(xz_usb_transport **u) { (void)u; abort(); }
xz_usb_result xz_usb_transport_submit(xz_usb_transport *u, xz_usb_deck d, uint32_t g, const float *pcm, uint32_t n, uint64_t after) { (void)u; (void)d; (void)g; (void)pcm; (void)n; (void)after; abort(); }
xz_usb_result xz_usb_transport_flush_and_submit(xz_usb_transport *u, xz_usb_deck d, uint32_t want, const float *pcm, uint32_t n, uint64_t after, uint32_t *g) { (void)u; (void)d; (void)want; (void)pcm; (void)n; (void)after; (void)g; abort(); }
xz_usb_result xz_usb_transport_flush(xz_usb_transport *u, xz_usb_deck d, uint32_t *g) { (void)u; (void)d; (void)g; abort(); }
xz_usb_result xz_usb_transport_position(xz_usb_transport *u, xz_usb_position *out) { (void)u; (void)out; abort(); }

int main(void) {
 struct stat st;
 assert(!stat("/sys/block", &st) && stat("/sys/block/sdzx", &st)); /* the pulled sticks' names: no such disk here */
 players = (struct xz_xp_players *)&asked; route.started = 1;
 assert(xz_usb_release_holder("DECK 3/4", decks_let_go, NULL) >= 0);
 /* Stock's stick, as ram/removal.c reports it, its dead mount still listed; then one beside it, as the shell sees it. */
 mounted(1, "sdzx1", "/dev/sdzx1"); mounted(1, "sdb1", "tmpfs");
 xz_usb_release_stick_gone(1, "/media/usb1/sdzx1", 1); expect("pulled", 1, "/media/usb1/sdzx");
 xz_usb_release_stick_gone(1, "/media/usb1/sdzy1", 0); expect("pulled", 1, "/media/usb1/sdzy");
 /* The other one is still in: USB STOP, then EJECT of it. */
 xz_usb_release_begin(1); expect("stop", 1, "(port)");
 mounts[0] = 0; mounted(1, "sdc1", "tmpfs"); mounted(1, "sdd1", "tmpfs");
 (void)xz_usb_release_eject("/media/usb1/sdc1"); expect("eject", 1, "/media/usb1/sdc");
 /* The hub itself out: stock's unmount of the port may come first. Every device is gone, so it is a pull. */
 mounts[0] = 0; mounted(2, "sdzx1", "/dev/sdzx1"); mounted(2, "sdzy1", "/dev/sdzy1");
 xz_usb_release_begin(2); expect("pulled", 2, "(port)");
 /* Each ask is its own: the next stop of a stick that is in its port is a stop. */
 mounts[0] = 0; mounted(2, "sde1", "tmpfs");
 xz_usb_release_begin(2); expect("stop", 2, "(port)");
 puts("PASS a pull asks DECK 3/4 for the Emergency Loop, from stock, the shell or the port's unmount; USB STOP and EJECT ask for the unload");
 return 0;
}
