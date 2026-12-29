/* DECK 3/4 over two sticks, for test_usb_stop_decks.c and test_deck_unload.c, after test_extra_player.c: the stick is a
   folder, its open descriptors are counted through /proc/self/fd. Linux only. */
#include "ram/budget.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static char stick[2][512], track_path[3][600];
static atomic_uint stick_generation[2];
static uint64_t gone_generation(void *unused, unsigned source) {
 (void)unused; assert(source == 1 || source == 2);
 return atomic_load(&stick_generation[source - 1]);
}
static uint64_t gone_cue_generation(unsigned source) { return gone_generation(NULL, source); }
/* Tracks 1 and 2 are on the stick in USB 1, track 3 on the one in USB 2. */
static int gone_resolve(int source, uint32_t id, uint64_t generation, struct xz_extra_track *out) {
 if (id < 1 || id > 3 || source != (id == 3 ? 2 : 1) || generation != gone_generation(NULL, (unsigned)source)) return -1;
 int rc = resolve(source, 1, out);
 out->source = source; out->track_id = id;
 snprintf(out->path, sizeof out->path, "%s", track_path[id - 1]);
 return rc;
}
static int no_cue_write(int deck, const struct xz_extra_track *t, uint64_t gen, int32_t length, const struct xz_saved_cues *s,
                        const struct xz_cue_edit *edit) {
 (void)deck; (void)t; (void)gen; (void)length; (void)s; (void)edit; return 1;
}

/* What each deck answered. */
static struct { int deck, slot; uint32_t stop; enum xz_xp_release what; } said[16];
static int says;
static void answer(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 assert(ctx == &says && says < 16);
 said[says].deck = deck; said[says].slot = slot; said[says].stop = stop; said[says].what = what; says++;
}
static int answered(int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 for (int i = 0; i < says; i++)
  if (said[i].deck == deck && said[i].slot == slot && said[i].stop == stop && said[i].what == what) return 1;
 return 0;
}

/* Open descriptors of this process on one stick (a folder standing in for its mount point). */
static int stick_fds(int slot) {
 DIR *dir = opendir("/proc/self/fd");
 assert(dir);
 int n = 0; size_t len = strlen(stick[slot - 1]);
 struct dirent *entry;
 while ((entry = readdir(dir))) {
  char link[300], target[1024];
  if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
  snprintf(link, sizeof link, "/proc/self/fd/%s", entry->d_name);
  ssize_t got = readlink(link, target, sizeof target - 1);
  if (got <= 0) continue;
  target[got] = 0;
  if (!strncmp(target, stick[slot - 1], len) && target[len] == '/') n++;
 }
 closedir(dir);
 return n;
}
static uint64_t wall_ms(void) {
 struct timespec t; assert(!clock_gettime(CLOCK_MONOTONIC, &t));
 return (uint64_t)t.tv_sec * 1000u + (unsigned long)t.tv_nsec / 1000000u;
}
static void real_nap(void) { struct timespec t = {0, 2000000}; nanosleep(&t, NULL); }
/* Background workers (the RAM copy service) close on their own time: wait for it, bounded. */
static void wait_stick_fds(int slot, int want, int stepping) {
 uint64_t deadline = wall_ms() + 10000;
 while (stick_fds(slot) != want) {
  if (wall_ms() >= deadline) { fprintf(stderr, "USB %d: %d descriptor(s) open, expected %d\n", slot, stick_fds(slot), want); assert(0); }
  if (stepping) advance(10);
  real_nap();
 }
}
static struct xz_ram_status ram_of(struct xz_ram_extra *s, unsigned d) { struct xz_ram_status r; xz_ram_extra_status(s, d, &r); return r; }
static void copy_file(const char *from, const char *to) {
 FILE *in = fopen(from, "rb"), *out = fopen(to, "wb"); assert(in && out);
 unsigned char b[32768]; size_t n;
 while ((n = fread(b, 1, sizeof b, in))) assert(fwrite(b, 1, n, out) == n);
 assert(!ferror(in)); fclose(in); assert(!fclose(out));
}
static void load_from(int d, uint32_t id) {
 struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = id == 3 ? 2 : 1; e.load.track_id = id; e.load.media_generation = gone_generation(NULL, (unsigned)e.load.source);
 assert(input(e)); step();
 assert(view.deck[d].loaded);
}
static unsigned submitted(int d) { pthread_mutex_lock(&f.lock); unsigned n = f.submits[d]; pthread_mutex_unlock(&f.lock); return n; }
static void make_sticks(const char *folder, const char *reference) {
 snprintf(fixtures, sizeof fixtures, "%s", folder);
 snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", folder);
 build_analysis();
 for (int slot = 1; slot <= 2; slot++) {
  assert(snprintf(stick[slot - 1], sizeof stick[0], "%s/usb%d", folder, slot) < (int)sizeof stick[0]);
  mkdir(stick[slot - 1], 0700);
 }
 const char *names[3] = {"usb1/a.wav", "usb1/b.wav", "usb2/c.wav"};
 for (int i = 0; i < 3; i++) {
  assert(snprintf(track_path[i], sizeof track_path[0], "%s/%s", folder, names[i]) < (int)sizeof track_path[0]);
  copy_file(reference, track_path[i]);
 }
}
