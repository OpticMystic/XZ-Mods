/* DECK 3/4 and the stick, with the real threads: real players started as the runtime starts them, the real RAM copy
   service, a fake transport. While tracks load, bind, play, are replaced under a playing deck and move to RAM, the
   real-time deck workers open, stat and close nothing on the stick (each of those waits behind every read queued at
   the stick's FUSE daemon), and the background loader runs where every MODS worker runs, off the display's core,
   however its creator was confined. Linux only; needs cores 0 to 2.
   Usage: test-deck34-rt-io FIXTURE_DIR REFERENCE_WAV (FIXTURE_DIR receives stick/). */
#define main retained_player_acceptance
#include "test_extra_player.c"
#undef main
#include "ram/budget.h"
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static char stick[512], track_path[4][600];
static dev_t stick_device; static ino_t stick_inode[4];

/* Linked with --wrap for each of these. deck_thread is set by the player's own worker_enter hook, on its workers. */
static _Thread_local int deck_thread;
static atomic_uint on_deck_thread, elsewhere;
int __real_fstat(int, struct stat *);
int __real_fstat64(int, struct stat64 *);
int __real_close(int);
int __real_fclose(FILE *);
FILE *__real_fopen(const char *, const char *);
FILE *__real_fopen64(const char *, const char *);
static void saw(const char *what, int fd) {
 struct stat s;
 if (__real_fstat(fd, &s) || s.st_dev != stick_device) return;
 for (unsigned i = 0; i < 4; i++) if (s.st_ino == stick_inode[i]) {
  if (deck_thread) { atomic_fetch_add(&on_deck_thread, 1); fprintf(stderr, "%s of a stick file on a deck's real-time thread\n", what); }
  else atomic_fetch_add(&elsewhere, 1);
 }
}
int __wrap_fstat(int fd, struct stat *s) { saw("fstat", fd); return __real_fstat(fd, s); }
int __wrap_fstat64(int fd, struct stat64 *s) { saw("fstat", fd); return __real_fstat64(fd, s); }
int __wrap_close(int fd) { saw("close", fd); return __real_close(fd); }
int __wrap_fclose(FILE *f) { saw("fclose", fileno(f)); return __real_fclose(f); }
FILE *__wrap_fopen(const char *path, const char *mode) { FILE *f = __real_fopen(path, mode); if (f) saw("fopen", fileno(f)); return f; }
FILE *__wrap_fopen64(const char *path, const char *mode) { FILE *f = __real_fopen64(path, mode); if (f) saw("fopen", fileno(f)); return f; }

static void entered(int deck) { deck_thread = 1; worker_enter_test(deck); }
static uint64_t io_generation(void *unused, unsigned source) { (void)unused; assert(source == 1); return 99; }
static uint64_t io_cue_generation(unsigned source) { return io_generation(NULL, source); }
static int io_resolve(int source, uint32_t id, uint64_t generation, struct xz_extra_track *out) {
 if (source != 1 || id < 1 || id > 4 || generation != 99) return -1;
 int rc = resolve(source, 1, out);
 out->source = source; out->track_id = id; snprintf(out->path, sizeof out->path, "%s", track_path[id - 1]);
 return rc;
}
static int io_cue_write(int deck, const struct xz_extra_track *t, uint64_t gen, int32_t length, const struct xz_saved_cues *s,
                        const struct xz_cue_edit *edit) {
 (void)deck; (void)t; (void)gen; (void)length; (void)s; (void)edit; return 1;
}
static void copy_file(const char *from, const char *to) {
 FILE *in = fopen(from, "rb"), *out = fopen(to, "wb"); assert(in && out);
 unsigned char b[32768]; size_t n;
 while ((n = fread(b, 1, sizeof b, in))) assert(fwrite(b, 1, n, out) == n);
 assert(!ferror(in)); fclose(in); assert(!fclose(out));
}
static void nap(void) { struct timespec t = {0, 1000000}; nanosleep(&t, NULL); }
#define UNTIL(condition) do { \
 uint32_t since = real_ms(); \
 while (!(condition)) { if (real_ms() - since > 20000u) { fprintf(stderr, "timeout: %s\n", #condition); assert(0); } nap(); } \
} while (0)
static uint32_t loads(int d) { xz_xp_read(p, &view); return view.deck[d].loaded ? view.deck[d].timeline.load_revision : 0; }
static int playing(int d) { xz_xp_read(p, &view); return view.deck[d].playing; }
static void load_track(int d, uint32_t id) {
 uint32_t before = loads(d);
 struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = 1; e.load.track_id = id; e.load.media_generation = 99;
 assert(input(e));
 UNTIL(loads(d) && loads(d) != before);
}
static void press_play(int d) { assert(input(event(d, XZ_EXTRA_IN_PLAY, 1))); assert(input(event(d, XZ_EXTRA_IN_PLAY, 0))); UNTIL(playing(d)); }
/* The one thread of this process with this name, and where the kernel lets it run. */
static int placed(const char *name, cpu_set_t *cores) {
 DIR *dir = opendir("/proc/self/task"); assert(dir);
 struct dirent *entry; int found = 0;
 while ((entry = readdir(dir))) {
  if (entry->d_name[0] == '.') continue;
  char path[300], comm[32] = {0}; snprintf(path, sizeof path, "/proc/self/task/%s/comm", entry->d_name);
  int fd = open(path, O_RDONLY); if (fd < 0) continue;
  ssize_t n = read(fd, comm, sizeof comm - 1); close(fd);
  if (n > 0 && comm[n - 1] == '\n') comm[n - 1] = 0;
  if (!strcmp(comm, name)) { found++; assert(!sched_getaffinity(atoi(entry->d_name), sizeof *cores, cores)); }
 }
 closedir(dir); assert(found <= 1);
 return found;
}
int main(int argc, char **argv) {
 assert(argc == 3); assert(!pthread_mutex_init(&f.lock, NULL)); owner_thread = pthread_self();
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]); snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]); build_analysis();
 snprintf(stick, sizeof stick, "%s/stick", argv[1]); (void)mkdir(stick, 0755);
 for (unsigned i = 0; i < 4; i++) {
  assert(snprintf(track_path[i], sizeof track_path[i], "%s/track-%u.wav", stick, i + 1) < (int)sizeof track_path[i]);
  copy_file(argv[2], track_path[i]);
  struct stat s; assert(!stat(track_path[i], &s)); stick_device = s.st_dev; stick_inode[i] = s.st_ino;
 }
 threaded_clock = 1; master = 12000;
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, entered, io_resolve, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(777);
 struct xz_ram_extra *service = xz_ram_extra_create(NULL, fake_link, io_generation); assert(service);
 struct xz_ram_player_service ops = xz_ram_extra_player_service(service);
 xz_xp_set_ram_service(p, &ops); xz_xp_set_source_generation(p, io_cue_generation); xz_xp_set_cue_store(p, NULL, io_cue_write);

 /* The stock player pins its threads: start the players from one confined to core 1, the display's. */
 cpu_set_t mine, display, worker, seen;
 CPU_ZERO(&display); CPU_SET(1, &display); CPU_ZERO(&worker); CPU_SET(0, &worker); CPU_SET(2, &worker);
 assert(!sched_getaffinity(0, sizeof mine, &mine));
 assert(CPU_ISSET(0, &mine) && CPU_ISSET(1, &mine) && CPU_ISSET(2, &mine)); /* else this host cannot run the test */
 assert(!sched_setaffinity(0, sizeof display, &display));
 assert(!xz_xp_start(p));
 assert(!sched_setaffinity(0, sizeof mine, &mine));
 UNTIL(placed("xz-deck-load", &seen));
 if (!CPU_EQUAL(&seen, &worker)) fprintf(stderr, "loader thread: core 0 %d, core 1 %d, core 2 %d\n", !!CPU_ISSET(0, &seen), !!CPU_ISSET(1, &seen), !!CPU_ISSET(2, &seen));
 assert(CPU_EQUAL(&seen, &worker));

 __atomic_store_n(&stop_usb, 0, __ATOMIC_RELEASE); pthread_t wire; assert(!pthread_create(&wire, NULL, usb, NULL));
 UNTIL(__atomic_load_n(&entered_worker[0], __ATOMIC_RELAXED) && __atomic_load_n(&entered_worker[1], __ATOMIC_RELAXED));
 load_track(0, 1); press_play(0);
 load_track(1, 2); press_play(1);         /* while DECK 3 plays */
 /* Rapid burst exceeding the historical 8-slot dispose cap: RT deck threads still never close or stat stick files. */
 for (unsigned burst = 0; burst < 12; burst++) load_track((int)(burst & 1u), (burst % 4u) + 1u);
 load_track(0, 3); press_play(0);         /* over a playing deck: the old track is retired, the new one cued (AUTO CUE) */
 load_track(1, 4); press_play(1);
 for (unsigned d = 0; d < 2; d++) {       /* the copy takes its descriptor and is attached under the playing deck */
  struct xz_ram_status s;
  UNTIL((xz_ram_extra_status(service, d, &s), assert(s.state != XZ_RAM_ERROR), s.state == XZ_RAM_READY));
  struct stat file; assert(!stat(track_path[d + 2], &file)); assert(s.bytes == (uint32_t)file.st_size);
  assert(playing((int)d));
 }
 xz_xp_stop(p);
 __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE); assert(!pthread_join(wire, NULL));
 xz_ram_extra_destroy(service); xz_xp_destroy(p); p = NULL;
 assert(atomic_load(&elsewhere) >= 12); /* the probes are live: four opens, stats and closes at least, all off the decks */
 assert(!atomic_load(&on_deck_thread));
 printf("PASS deck 3/4 RT I/O: loader on cores 0 and 2; four loads, two under a playing deck, and two RAM attaches with no open, stat or close of a stick file on a deck's real-time thread (%u elsewhere)\n", atomic_load(&elsewhere));
 return 0;
}
