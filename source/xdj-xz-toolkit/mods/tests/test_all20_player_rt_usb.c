/* SPDX-License-Identifier: MIT */
/* Fail-on-revert regression suite for [H1] (1, 2) and [H2] (1, 2, 3):
 *  - [H1(1)] RAM-kept track (XZ_XP_RELEASE_KEPT) during active ram_extra post-attach cleanup:
 *            Deck 3/4 RT worker executes 0 stick close/fclose/fstat syscalls and 0 nanosleep spin,
 *            and release_answer fires only after ram_extra finishes closing stick FDs.
 *  - [H1(2)] Non-RAM playing track release (XZ_XP_RELEASE_UNLOADED):
 *            Deck 3/4 RT worker executes 0 stick close/fclose/fstat syscalls and release_answer fires
 *            only after background disposal closes all stick FDs.
 *  - [H2(1)] Single-stick hub eject (g->port == 0) in window around resolve_checked before loader_path:
 *            aborts without opening t.path and defers release_answer until export.pdb FD closes,
 *            while preserving sibling-stick hub loads.
 *  - [H2(2)] Whole-port USB 1 STOP after a queued USB 2 load overwrites loader_req:
 *            defers release_answer until active USB 1 loader job closes export.pdb AND preserves USB 2 load.
 *  - [H2(3)] USB STOP while already in I/O-error Emergency Loop (d->emergency.active == 1):
 *            ram_extra's source_fd and media are closed BEFORE release_answer fires XZ_XP_RELEASE_UNLOADED.
 */
#define main retained_player_acceptance
#include "test_extra_player.c"
#undef main
#include "ram/budget.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static char usb1_dir[540], usb2_dir[540];
static char stick_a[560], stick_b[560], stick_c[560];
static char dir_a[580], dir_b[580], dir_c[580];
static char track_file[3][620], pdb_file[3][620];
static dev_t watched_dev;
static ino_t watched_inodes[8];
static unsigned watched_inode_count;
static ino_t track_a_inode;

static _Thread_local int deck_thread;
static atomic_uint rt_stick_syscalls;
static atomic_int arm_post_attach_close_gate, hold_stick_close_gate, stick_close_entered;
static atomic_int hold_ram_pread_gate, ram_pread_entered;
static atomic_uint track_a_opens;

int __real_fstat(int, struct stat *);
int __real_fstat64(int, struct stat64 *);
int __real_close(int);
int __real_fclose(FILE *);
FILE *__real_fopen(const char *, const char *);
FILE *__real_fopen64(const char *, const char *);
ssize_t __real_pread(int, void *, size_t, off_t);
ssize_t __real_pread64(int, void *, size_t, off64_t);
int __real_posix_fadvise(int, off_t, off_t, int);
int __real_posix_fadvise64(int, off64_t, off64_t, int);

static int is_track_a_fd(int fd) {
 struct stat s;
 return fd >= 0 && !__real_fstat(fd, &s) && s.st_dev == watched_dev && s.st_ino == track_a_inode;
}

static int is_watched_fd(int fd) {
 struct stat s;
 if (fd < 0 || __real_fstat(fd, &s) || s.st_dev != watched_dev) return 0;
 unsigned n = watched_inode_count;
 for (unsigned i = 0; i < n; i++)
  if (s.st_ino == watched_inodes[i]) return 1;
 return 0;
}
static void note_rt_io(const char *op, int fd) {
 if (!is_watched_fd(fd)) return;
 if (deck_thread) {
  atomic_fetch_add(&rt_stick_syscalls, 1);
  fprintf(stderr, "RT VIOLATION: %s on stick fd %d ran on Deck 3/4 thread!\n", op, fd);
 }
}
int __wrap_fstat(int fd, struct stat *s) { note_rt_io("fstat", fd); return __real_fstat(fd, s); }
int __wrap_fstat64(int fd, struct stat64 *s) { note_rt_io("fstat64", fd); return __real_fstat64(fd, s); }
int __wrap_close(int fd) {
 int watched = is_watched_fd(fd);
 if (watched && deck_thread) {
  atomic_fetch_add(&rt_stick_syscalls, 1);
  fprintf(stderr, "RT VIOLATION: close on stick fd %d ran on Deck 3/4 thread!\n", fd);
 }
 if (!deck_thread && is_track_a_fd(fd) && atomic_load(&hold_stick_close_gate)) {
  atomic_store(&stick_close_entered, 1);
  while (atomic_load(&hold_stick_close_gate)) {
   struct timespec t = {0, 1000000L};
   nanosleep(&t, NULL);
  }
 }
 return __real_close(fd);
}
int __wrap_fclose(FILE *fp) {
 note_rt_io("fclose", fileno(fp));
 return __real_fclose(fp);
}
static void check_track_a_open(FILE *fp) {
 if (!fp) return;
 struct stat s;
 if (!__real_fstat(fileno(fp), &s) && s.st_dev == watched_dev && s.st_ino == track_a_inode)
  atomic_fetch_add(&track_a_opens, 1);
}
FILE *__wrap_fopen(const char *path, const char *mode) {
 FILE *fp = __real_fopen(path, mode);
 if (fp) { note_rt_io("fopen", fileno(fp)); check_track_a_open(fp); }
 return fp;
}
FILE *__wrap_fopen64(const char *path, const char *mode) {
 FILE *fp = __real_fopen64(path, mode);
 if (fp) { note_rt_io("fopen64", fileno(fp)); check_track_a_open(fp); }
 return fp;
}
static void maybe_hold_pread(int fd) {
 if (!deck_thread && is_watched_fd(fd) && atomic_load(&hold_ram_pread_gate)) {
  atomic_store(&ram_pread_entered, 1);
  while (atomic_load(&hold_ram_pread_gate)) {
   struct timespec t = {0, 1000000L};
   nanosleep(&t, NULL);
  }
 }
}
ssize_t __wrap_pread(int fd, void *buf, size_t count, off_t offset) {
 maybe_hold_pread(fd);
 return __real_pread(fd, buf, count, offset);
}
ssize_t __wrap_pread64(int fd, void *buf, size_t count, off64_t offset) {
 maybe_hold_pread(fd);
 return __real_pread64(fd, buf, count, offset);
}
static void maybe_arm_post_attach_close(int fd) {
 if (!deck_thread && is_track_a_fd(fd) && atomic_exchange(&arm_post_attach_close_gate, 0))
  atomic_store(&hold_stick_close_gate, 1);
}
int __wrap_posix_fadvise(int fd, off_t offset, off_t len, int advice) {
 maybe_arm_post_attach_close(fd);
 return __real_posix_fadvise(fd, offset, len, advice);
}
int __wrap_posix_fadvise64(int fd, off64_t offset, off64_t len, int advice) {
 maybe_arm_post_attach_close(fd);
 return __real_posix_fadvise64(fd, offset, len, advice);
}

static void on_worker_enter(int deck) {
 deck_thread = 1;
 worker_enter_test(deck);
}

static void refresh_watched_inodes(void) {
 watched_inode_count = 0;
 for (unsigned i = 0; i < 3; i++) {
  struct stat s;
  if (!stat(track_file[i], &s)) {
   watched_dev = s.st_dev;
   watched_inodes[watched_inode_count++] = s.st_ino;
   if (i == 0) track_a_inode = s.st_ino;
  }
  if (!stat(pdb_file[i], &s)) {
   watched_dev = s.st_dev;
   watched_inodes[watched_inode_count++] = s.st_ino;
  }
 }
}

static int fds_under(const char *prefix) {
 DIR *dir = opendir("/proc/self/fd");
 assert(dir);
 int count = 0;
 size_t len = strlen(prefix);
 struct dirent *e;
 while ((e = readdir(dir))) {
  if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
  char link[300], target[1024];
  snprintf(link, sizeof link, "/proc/self/fd/%s", e->d_name);
  ssize_t got = readlink(link, target, sizeof target - 1);
  if (got <= 0) continue;
  target[got] = 0;
  if (!strncmp(target, prefix, len) && (prefix[len - 1] == '/' || target[len] == '/' || target[len] == '1'))
   count++;
 }
 closedir(dir);
 return count;
}

static uint64_t mono_wall_ms(void) {
 struct timespec t;
 assert(!clock_gettime(CLOCK_MONOTONIC, &t));
 return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
static void sleep_1ms(void) {
 struct timespec t = {0, 1000000L};
 nanosleep(&t, NULL);
}
#define WAIT_UNTIL(cond, timeout_ms) do { \
 uint64_t _dl = mono_wall_ms() + (timeout_ms); \
 while (!(cond)) { \
  if (mono_wall_ms() > _dl) { fprintf(stderr, "TIMEOUT at line %d: %s\n", __LINE__, #cond); assert(0); } \
  sleep_1ms(); \
 } \
} while (0)

static atomic_uint src_gen[4];
static uint64_t get_gen(void *unused, unsigned source) {
 (void)unused;
 assert(source >= 1 && source <= 3);
 return atomic_load(&src_gen[source]);
}
static uint64_t get_cue_gen(unsigned source) { return get_gen(NULL, source); }
static int noop_cue_write(int deck, const struct xz_extra_track *t, uint64_t gen, int32_t length,
                          const struct xz_saved_cues *s, const struct xz_cue_edit *edit) {
 (void)deck; (void)t; (void)gen; (void)length; (void)s; (void)edit;
 return 1;
}

/* Gate inside resolve_checked so H2(1) and H2(2) can hold an export.pdb FD open on loader_worker. */
static atomic_int gate_source, gate_state; /* state: 0 off, 1 armed, 2 entered, 0 released */
static int gated_resolve(int source, uint32_t id, uint64_t generation, struct xz_extra_track *out) {
 if (source < 1 || source > 3 || id < 1 || id > 3) return -1;
 if (generation != get_gen(NULL, (unsigned)source)) return -1;
 int idx = id - 1;
 int pdb_fd = open(pdb_file[idx], O_RDONLY | O_CLOEXEC);
 assert(pdb_fd >= 0);
 if (atomic_load(&gate_state) == 1 && atomic_load(&gate_source) == source) {
  atomic_store(&gate_state, 2);
  while (atomic_load(&gate_state) == 2) sleep_1ms();
 }
 __real_close(pdb_fd);
 int rc = resolve(1, 1, out);
 out->source = source;
 out->physical_source = source == 2 ? 2 : 1;
 out->track_id = id;
 snprintf(out->path, sizeof out->path, "%s", track_file[idx]);
 return rc;
}

struct answer_rec {
 int deck, slot;
 uint32_t stop;
 enum xz_xp_release what;
 int fds_usb1, fds_stick_a;
};
static pthread_mutex_t ans_lock = PTHREAD_MUTEX_INITIALIZER;
static struct answer_rec answers[32];
static unsigned answer_count;

static void record_answer(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 (void)ctx;
 int f1 = fds_under(usb1_dir);
 int fa = fds_under(dir_a);
 pthread_mutex_lock(&ans_lock);
 assert(answer_count < 32);
 answers[answer_count++] = (struct answer_rec){deck, slot, stop, what, f1, fa};
 pthread_mutex_unlock(&ans_lock);
}
static void reset_answers(void) {
 pthread_mutex_lock(&ans_lock);
 answer_count = 0;
 pthread_mutex_unlock(&ans_lock);
}
static int find_answer(int deck, int slot, uint32_t stop, struct answer_rec *out) {
 int found = 0;
 pthread_mutex_lock(&ans_lock);
 for (unsigned i = 0; i < answer_count; i++) {
  if (answers[i].deck == deck && answers[i].slot == slot && answers[i].stop == stop) {
   if (out) *out = answers[i];
   found = 1;
   break;
  }
 }
 pthread_mutex_unlock(&ans_lock);
 return found;
}

static void copy_file_contents(const char *from, const char *to) {
 FILE *in = __real_fopen(from, "rb"), *out = __real_fopen(to, "wb");
 assert(in && out);
 unsigned char buf[32768];
 size_t n;
 while ((n = fread(buf, 1, sizeof buf, in))) assert(fwrite(buf, 1, n, out) == n);
 assert(!ferror(in));
 __real_fclose(in);
 assert(!__real_fclose(out));
}

static void queue_load(int deck, int source, uint32_t id) {
 struct xz_extra_deck_event e = event(deck, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = source;
 e.load.track_id = id;
 e.load.media_generation = get_gen(NULL, (unsigned)source);
 assert(xz_xp_input(p, &e));
}

static int deck_in_emergency(const struct xz_extra_deck *d) {
 return d->loaded && d->key_state.audio_state == XZ_KEY_AUDIO_EMERGENCY;
}

/* ---- [H1(1)] & [H1(2)] ---- */
static void test_h1_zero_rt_spin_and_close(const char *ref_wav) {
 copy_file_contents(ref_wav, track_file[0]);
 copy_file_contents(ref_wav, track_file[1]);
 refresh_watched_inodes();
 atomic_store(&rt_stick_syscalls, 0);
 atomic_store(&src_gen[1], 101);
 atomic_store(&src_gen[2], 202);
 atomic_store(&src_gen[3], 303);
 reset_answers();

 threaded_clock = 1;
 master = 12000;
 struct xz_xp_env env = {
  {NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
  now_ms, resolve, master_bpm, on_worker_enter, gated_resolve, 0, 0
 };
 p = xz_xp_create(&env);
 assert(p);
 fake_route(555);
 struct xz_ram_extra *svc = xz_ram_extra_create(NULL, fake_link, get_gen);
 assert(svc);
 struct xz_ram_player_service ops = xz_ram_extra_player_service(svc);
 xz_xp_set_ram_service(p, &ops);
 xz_xp_set_source_generation(p, get_cue_gen);
 xz_xp_set_cue_store(p, NULL, noop_cue_write);
 xz_xp_set_release_answer(p, record_answer, NULL);
 assert(!xz_xp_start(p));
 __atomic_store_n(&stop_usb, 0, __ATOMIC_RELEASE);
 pthread_t wire;
 assert(!pthread_create(&wire, NULL, usb, NULL));

 /* First load Deck 4 (d=1) on sibling stick_b -> gate ram_extra pread so RAM copy cannot finish before XZ_RAM_CANCEL! */
 struct xz_ram_status rs;
 atomic_store(&hold_ram_pread_gate, 1);
 queue_load(1, 3, 2);
 WAIT_UNTIL((xz_xp_read(p, &view), view.deck[1].loaded && view.deck[1].track_id == 2), 15000);
 WAIT_UNTIL((xz_ram_extra_status(svc, 1, &rs), rs.key.session != 0), 5000);
 assert(xz_ram_extra_command(svc, 1, XZ_RAM_CANCEL, &rs.key) == XZ_RAM_ACCEPTED);
 atomic_store(&hold_ram_pread_gate, 0);
 assert(xz_xp_input(p, &(struct xz_extra_deck_event){.deck = 1, .kind = XZ_EXTRA_IN_PLAY, .pressed = 1}));
 assert(xz_xp_input(p, &(struct xz_extra_deck_event){.deck = 1, .kind = XZ_EXTRA_IN_PLAY, .pressed = 0}));
 WAIT_UNTIL((xz_xp_read(p, &view), view.deck[1].playing && view.deck[1].elapsed_ms >= 3200), 15000);

 /* [H1(1)]: Load Deck 3 (d=0) on stick_a and intercept ram_extra's post-attach task==1 right after
  * posix_fadvise(POSIX_FADV_DONTNEED) inside close_owned(&s->source_fd), so s->attached==1 && s->busy==1! */
 atomic_store(&stick_close_entered, 0);
 atomic_store(&hold_stick_close_gate, 0);
 atomic_store(&arm_post_attach_close_gate, 1);
 queue_load(0, 1, 1);
 WAIT_UNTIL((xz_xp_read(p, &view), view.deck[0].loaded && view.deck[0].track_id == 1), 15000);
 assert(xz_xp_input(p, &(struct xz_extra_deck_event){.deck = 0, .kind = XZ_EXTRA_IN_PLAY, .pressed = 1}));
 assert(xz_xp_input(p, &(struct xz_extra_deck_event){.deck = 0, .kind = XZ_EXTRA_IN_PLAY, .pressed = 0}));
 WAIT_UNTIL(atomic_load(&stick_close_entered) == 1, 15000);

 xz_ram_extra_stick_gone(svc, stick_a);
 pthread_mutex_lock(&f.lock);
 unsigned submits_before = f.submits[0];
 pthread_mutex_unlock(&f.lock);
 assert(xz_xp_release_stick(p, 1, stick_a, 201) == 2);
 /* Deck 3 processes source_gone and keeps submitting audio blocks while ram_extra is frozen inside close()! */
 unsigned submits_during = 0;
 WAIT_UNTIL((pthread_mutex_lock(&f.lock), submits_during = f.submits[0], pthread_mutex_unlock(&f.lock),
             submits_during > submits_before + 8), 2000);
 /* And release_answer has NOT fired prematurely while ram_extra is still closing stick_a FDs! */
 assert(!find_answer(0, 1, 201, NULL));
 atomic_store(&hold_stick_close_gate, 0);

 struct answer_rec a0;
 WAIT_UNTIL(find_answer(0, 1, 201, &a0), 5000);
 assert(a0.what == XZ_XP_RELEASE_KEPT && a0.fds_stick_a == 0);
 assert(atomic_load(&rt_stick_syscalls) == 0);

 /* [H1(2)]: Release stick_b under playing non-RAM Deck 4 -> unloads cleanly with 0 RT close/fclose and 0 open FDs! */
 xz_ram_extra_stick_gone(svc, stick_b);
 assert(xz_xp_release_stick(p, 1, stick_b, 202) == 2);
 struct answer_rec a1;
 WAIT_UNTIL(find_answer(1, 1, 202, &a1), 5000);
 assert(a1.what == XZ_XP_RELEASE_UNLOADED && a1.fds_usb1 == 0);
 xz_xp_read(p, &view);
 assert(!view.deck[1].loaded);
 assert(atomic_load(&rt_stick_syscalls) == 0);

 xz_xp_stop(p);
 __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE);
 assert(!pthread_join(wire, NULL));
 xz_ram_extra_destroy(svc);
 xz_xp_destroy(p);
 p = NULL;
 assert(atomic_load(&rt_stick_syscalls) == 0);
 puts("PASS [H1(1)+(2)]: 0 stick close/fclose/fstat and 0 spin on Deck 3/4 RT threads across RAM-kept and non-RAM release");
}

/* ---- [H2(1)] & [H2(2)] ---- */
static void test_h2_loader_windows_and_queue_overwrite(const char *ref_wav) {
 for (int i = 0; i < 3; i++) copy_file_contents(ref_wav, track_file[i]);
 refresh_watched_inodes();
 atomic_store(&src_gen[1], 111);
 atomic_store(&src_gen[2], 222);
 atomic_store(&src_gen[3], 333);
 reset_answers();

 threaded_clock = 1;
 master = 12000;
 struct xz_xp_env env = {
  {NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
  now_ms, resolve, master_bpm, on_worker_enter, gated_resolve, 0, 0
 };
 p = xz_xp_create(&env);
 assert(p);
 fake_route(777);
 xz_xp_set_source_generation(p, get_cue_gen);
 xz_xp_set_cue_store(p, NULL, noop_cue_write);
 xz_xp_set_release_answer(p, record_answer, NULL);
 assert(!xz_xp_start(p));
 __atomic_store_n(&stop_usb, 0, __ATOMIC_RELEASE);
 pthread_t wire;
 assert(!pthread_create(&wire, NULL, usb, NULL));

 /* [H2(1)]: Single-stick hub eject (g->port == 0) while resolve_checked is running (loader_path == "").
  * Must hold release_answer until export.pdb closes AND abort before opening track_file[0]! */
 atomic_store(&track_a_opens, 0);
 atomic_store(&gate_source, 1);
 atomic_store(&gate_state, 1);
 queue_load(0, 1, 1);
 WAIT_UNTIL(atomic_load(&gate_state) == 2, 5000);
 assert(fds_under(dir_a) == 1); /* export.pdb is open on loader_worker */

 assert(xz_xp_release_stick(p, 1, stick_a, 301) == 2);
 for (int i = 0; i < 30; i++) sleep_1ms();
 /* Deck 0 MUST NOT have answered yet because loader_worker still holds dir_a/export.pdb! */
 assert(!find_answer(0, 1, 301, NULL));

 atomic_store(&gate_state, 0);
 struct answer_rec r301;
 WAIT_UNTIL(find_answer(0, 1, 301, &r301), 5000);
 assert(r301.what == XZ_XP_RELEASE_NOTHING && r301.fds_stick_a == 0);
 /* And prepare_load aborted post-resolve WITHOUT ever opening track_file[0]! */
 for (int i = 0; i < 30; i++) sleep_1ms();
 assert(atomic_load(&track_a_opens) == 0);
 xz_xp_read(p, &view);
 assert(!view.deck[0].loaded);

 /* [H2(2)]: Start loading USB 1 (paused in resolve_checked holding dir_a/export.pdb), then queue USB 2 load
  * (overwriting loader_req[0] with source=2), then fire whole-port USB 1 STOP (g->port == 1)!
  * Must NOT fire release_answer while dir_a/export.pdb is open, AND must preserve the queued USB 2 load! */
 reset_answers();
 atomic_store(&gate_source, 1);
 atomic_store(&gate_state, 1);
 queue_load(0, 1, 1);
 WAIT_UNTIL(atomic_load(&gate_state) == 2, 5000);
 assert(fds_under(usb1_dir) == 1);

 /* Overwrite loader_req[0] with a USB 2 load (source=2, track_id=3). */
 queue_load(0, 2, 3);
 /* Fire whole-port USB 1 STOP. */
 assert(xz_xp_release_source(p, 1, 302) == 2);
 for (int i = 0; i < 30; i++) sleep_1ms();
 assert(!find_answer(0, 1, 302, NULL)); /* still holding usb1/export.pdb! */

 atomic_store(&gate_state, 0);
 struct answer_rec r302;
 WAIT_UNTIL(find_answer(0, 1, 302, &r302), 5000);
 assert(r302.fds_usb1 == 0);
 /* And the queued USB 2 load was NOT cancelled — it finishes loading on Deck 3! */
 WAIT_UNTIL((xz_xp_read(p, &view), view.deck[0].loaded && view.deck[0].source == 2 && view.deck[0].track_id == 3), 10000);

 xz_xp_stop(p);
 __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE);
 assert(!pthread_join(wire, NULL));
 xz_xp_destroy(p);
 p = NULL;
 puts("PASS [H2(1)+(2)]: post-resolve stick eject aborts before opening media and waits for export.pdb; USB 2 overwrite preserves load while waiting for USB 1 drain");
}

/* ---- [H2(3)] ---- */
static void test_h2_3_usb_stop_in_io_error_emergency_loop(const char *ref_wav, int live_threads) {
 copy_file_contents(ref_wav, track_file[0]);
 refresh_watched_inodes();
 atomic_store(&rt_stick_syscalls, 0);
 atomic_store(&src_gen[1], 404);
 reset_answers();

 threaded_clock = live_threads;
 clock_ms = 1000;
 master = 12000;
 struct xz_xp_env env = {
  {NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
  now_ms, resolve, master_bpm, live_threads ? on_worker_enter : NULL, gated_resolve, 0, 0
 };
 p = xz_xp_create(&env);
 assert(p);
 fake_route(888);
 if (!live_threads) step();
 struct xz_ram_extra *svc = xz_ram_extra_create(NULL, fake_link, get_gen);
 assert(svc);
 struct xz_ram_player_service ops = xz_ram_extra_player_service(svc);
 xz_xp_set_ram_service(p, &ops);
 xz_xp_set_source_generation(p, get_cue_gen);
 xz_xp_set_cue_store(p, NULL, noop_cue_write);
 xz_xp_set_release_answer(p, record_answer, NULL);

 pthread_t wire;
 if (live_threads) {
  assert(!xz_xp_start(p));
  __atomic_store_n(&stop_usb, 0, __ATOMIC_RELEASE);
  assert(!pthread_create(&wire, NULL, usb, NULL));
  /* Hold ram_extra inside pread(s->source_fd) so source_fd >= 0 is deterministically open and unattached! */
  atomic_store(&ram_pread_entered, 0);
  atomic_store(&hold_ram_pread_gate, 1);
  queue_load(0, 1, 1);
  WAIT_UNTIL((xz_xp_read(p, &view), view.deck[0].loaded), 10000);
  assert(xz_xp_input(p, &(struct xz_extra_deck_event){.deck = 0, .kind = XZ_EXTRA_IN_PLAY, .pressed = 1}));
  assert(xz_xp_input(p, &(struct xz_extra_deck_event){.deck = 0, .kind = XZ_EXTRA_IN_PLAY, .pressed = 0}));
  WAIT_UNTIL((xz_xp_read(p, &view), view.deck[0].playing && view.deck[0].elapsed_ms >= 3200), 15000);
  WAIT_UNTIL(atomic_load(&ram_pread_entered) == 1, 5000);
  assert(!truncate(track_file[0], 0));
  WAIT_UNTIL((xz_xp_read(p, &view), deck_in_emergency(&view.deck[0])), 10000);

  xz_ram_extra_source_gone(svc, 1);
  assert(xz_xp_release_source(p, 1, 303) == 2);
  /* While ram_extra is still held inside pread with source_fd open, release_answer MUST NOT fire! */
  for (int i = 0; i < 25; i++) sleep_1ms();
  assert(!find_answer(0, 1, 303, NULL));
  atomic_store(&hold_ram_pread_gate, 0);

  struct answer_rec r303;
  WAIT_UNTIL(find_answer(0, 1, 303, &r303), 5000);
  assert(r303.what == XZ_XP_RELEASE_UNLOADED);
  assert(r303.fds_usb1 == 0); /* 0 open FDs at the exact moment release_answer fired! */
  assert(atomic_load(&rt_stick_syscalls) == 0);

  xz_xp_stop(p);
  __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE);
  assert(!pthread_join(wire, NULL));
 } else {
  atomic_store(&ram_pread_entered, 0);
  atomic_store(&hold_ram_pread_gate, 1);
  struct xz_extra_deck_event le = event(0, XZ_EXTRA_IN_LOAD, 1);
  le.load.source = 1; le.load.track_id = 1; le.load.media_generation = 404;
  assert(input(le)); step();
  press(0, XZ_EXTRA_IN_PLAY);
  for (int i = 0; i < 65; i++) { advance(50); sleep_1ms(); }
  assert(!truncate(track_file[0], 0));
  for (int i = 0; i < 100 && !(xz_xp_read(p, &view), deck_in_emergency(&view.deck[0])); i++) advance(10);
  assert(deck_in_emergency(&view.deck[0]));

  xz_ram_extra_source_gone(svc, 1);
  assert(xz_xp_release_source(p, 1, 304) == 2);
  atomic_store(&hold_ram_pread_gate, 0);
  step();
  struct answer_rec r304;
  assert(find_answer(0, 1, 304, &r304));
  assert(r304.what == XZ_XP_RELEASE_UNLOADED);
  assert(r304.fds_usb1 == 0); /* 0 open FDs at the exact moment release_answer fired! */
  xz_xp_stop(p);
 }
 xz_ram_extra_destroy(svc);
 xz_xp_destroy(p);
 p = NULL;
 printf("PASS [H2(3)] (%s): USB STOP in I/O-error Emergency Loop closes source_fd & media BEFORE release_answer fires\n",
        live_threads ? "live threads" : "single-threaded step");
}

int main(int argc, char **argv) {
 assert(argc == 3);
 assert(!pthread_mutex_init(&f.lock, NULL));
 owner_thread = pthread_self();
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]);
 snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 mkdir(anlz_dir, 0755);
 build_analysis();

 snprintf(usb1_dir, sizeof usb1_dir, "%s/usb1", argv[1]);
 snprintf(usb2_dir, sizeof usb2_dir, "%s/usb2", argv[1]);
 mkdir(usb1_dir, 0755);
 mkdir(usb2_dir, 0755);
 snprintf(stick_a, sizeof stick_a, "%s/sda", usb1_dir);
 snprintf(stick_b, sizeof stick_b, "%s/sdb", usb1_dir);
 snprintf(stick_c, sizeof stick_c, "%s/sdc", usb2_dir);
 assert(strlen(stick_a) < 185);
 snprintf(dir_a, sizeof dir_a, "%s1", stick_a);
 snprintf(dir_b, sizeof dir_b, "%s1", stick_b);
 snprintf(dir_c, sizeof dir_c, "%s1", stick_c);
 mkdir(dir_a, 0755);
 mkdir(dir_b, 0755);
 mkdir(dir_c, 0755);

 snprintf(track_file[0], sizeof track_file[0], "%s/a.wav", dir_a);
 snprintf(track_file[1], sizeof track_file[1], "%s/b.wav", dir_b);
 snprintf(track_file[2], sizeof track_file[2], "%s/c.wav", dir_c);
 snprintf(pdb_file[0], sizeof pdb_file[0], "%s/export.pdb", dir_a);
 snprintf(pdb_file[1], sizeof pdb_file[1], "%s/export.pdb", dir_b);
 snprintf(pdb_file[2], sizeof pdb_file[2], "%s/export.pdb", dir_c);
 for (int i = 0; i < 3; i++) {
  int fd = open(pdb_file[i], O_WRONLY | O_CREAT | O_TRUNC, 0644);
  assert(fd >= 0 && write(fd, "PDB", 3) == 3);
  __real_close(fd);
 }

 test_h1_zero_rt_spin_and_close(argv[2]);
 test_h2_loader_windows_and_queue_overwrite(argv[2]);
 test_h2_3_usb_stop_in_io_error_emergency_loop(argv[2], 0);
 test_h2_3_usb_stop_in_io_error_emergency_loop(argv[2], 1);

 pthread_mutex_destroy(&f.lock);
 return 0;
}
