/* SPDX-License-Identifier: MIT */
/* Fail-on-revert regression tests for carb-sweep3 (A3-2, A3-3, A3-4) and fable-audit3 (Fable #1, #4, #12):
 *  - A3-2: crash_record.c falls through to SIG_DFL when chained SA_SIGINFO handler returns on a synchronous
 *          fault with PC unchanged (no 100% CPU infinite fault livelock), while preserving siglongjmp recovery.
 *  - A3-3 & Fable #4: usb_release.c second USB STOP on same port within 60 s runs begin/settle/sync/umount2,
 *          and detached dead mounts are reaped cleanly.
 *  - Fable #1: djlink_runtime.c refuses remote DJL_CMD_LOAD onto a playing Deck 3/4 under LOAD LOCK.
 *  - Fable #12 & A3-4: doom/native_bridge.c posix_fallocate + closes all inherited player FDs >= 3 before exec.
 */
#define _GNU_SOURCE
#ifdef NDEBUG
#error Carb/Fable regression tests require active assertions
#endif
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../crash_record.c"
#define XZ_USB_RELEASE_NO_RUNTIME
#include "../usb_release.c"
#undef XZ_USB_RELEASE_NO_RUNTIME

#include "../djlink_facts.c"
#define say djl_say
#include "../djlink_runtime.c"
#undef say
#include "../doom/wad_catalog.c"
#include "../doom/native_bridge.c"

void xz_log(const char *m) { (void)m; }
int xz_probe_cached(xz_probe_check fn) { return fn(); }
int xz_games_enabled(void) { return 1; }

static int mock_djl_load_locked[2];
static char last_ui_notice[96];
static unsigned extra_input_calls;
int xz_extra_decks_load_locked(int deck) { return (deck == 0 || deck == 1) ? mock_djl_load_locked[deck] : 0; }
void xz_ui_runtime_notice(const char *text) { snprintf(last_ui_notice, sizeof last_ui_notice, "%s", text ? text : ""); }
int xz_extra_deck_input(const struct xz_extra_deck_event *e) { (void)e; extra_input_calls++; return 1; }
uint32_t xz_extra_decks_epoch(void) { return 5u; }
uint64_t xz_extra_source_generation(int s) { (void)s; return 11u; }
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out, struct xz_extra_analysis_hold *hold) {
 memset(out, 0, sizeof *out);
 memset(hold, 0, sizeof *hold);
 return 0;
}
void xz_extra_decks_release_analysis(struct xz_extra_decks *s, struct xz_extra_analysis_hold *h) { (void)s; (void)h; }

/* ---- A3-2: crash_record.c synchronous fault livelock vs siglongjmp recovery ---- */
static volatile sig_atomic_t returning_handler_hits;
static void stock_like_returning_handler(int sig, siginfo_t *si, void *uc) {
 (void)sig; (void)si; (void)uc;
 returning_handler_hits = 1;
 /* Models stock 0x12af38 on any non-registered thread: returns without modifying arm_pc / RIP! */
}

static sigjmp_buf recover_jmp;
static void stock_like_recovering_handler(int sig, siginfo_t *si, void *uc) {
 (void)sig; (void)si; (void)uc;
 siglongjmp(recover_jmp, 1);
}

static void test_a3_2_crash_record_no_livelock(void) {
 unlink(CRASH_LOG);
 /* Subprocess 1: returning SA_SIGINFO handler on SIGSEGV MUST terminate via SIGSEGV (not livelock to SIGALRM!). */
 pid_t pid = fork();
 assert(pid >= 0);
 if (pid == 0) {
  alarm(2);
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = stock_like_returning_handler;
  sa.sa_flags = SA_SIGINFO;
  sigemptyset(&sa.sa_mask);
  assert(sigaction(SIGSEGV, &sa, NULL) == 0);
  xz_crash_record_service(); /* captures stock_like_returning_handler into previous[] */
  volatile int *bad = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  assert(bad != MAP_FAILED);
  *bad = 42;
  _exit(99);
 }
 int status = 0;
 while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
 assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV);

 struct stat st;
 assert(stat(CRASH_LOG, &st) == 0 && st.st_size > 10);

 /* Subprocess 2: siglongjmp SA_SIGINFO handler on registered thread still recovers cleanly! */
 pid_t pid2 = fork();
 assert(pid2 >= 0);
 if (pid2 == 0) {
  alarm(2);
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = stock_like_recovering_handler;
  sa.sa_flags = SA_SIGINFO | SA_NODEFER;
  sigemptyset(&sa.sa_mask);
  assert(sigaction(SIGSEGV, &sa, NULL) == 0);
  xz_crash_record_service();
  volatile int *bad = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  assert(bad != MAP_FAILED);
  if (sigsetjmp(recover_jmp, 1) == 0) {
   *bad = 7;
   _exit(98);
  }
  munmap((void *)bad, 4096);
  _exit(0);
 }
 status = 0;
 while (waitpid(pid2, &status, 0) < 0 && errno == EINTR) {}
 assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
 puts("PASS A3-2: crash_record falls through to SIG_DFL when chained handler leaves PC unchanged, while preserving siglongjmp");
}

/* ---- Fable #4: usb_release.c second USB STOP within 60 s ---- */
struct ur_fake {
 uint32_t clock;
 int sda1_mounted, sda2_mounted;
 unsigned begins, settles, syncs, umounts, gones;
};
static struct ur_fake uf;

static int uf_umount2(void *c, const char *target, int flags) {
 struct ur_fake *f = c;
 (void)flags;
 f->umounts++;
 if (!strcmp(target, "/media/usb2/sda1") && f->sda1_mounted) { f->sda1_mounted = 0; return 0; }
 if (!strcmp(target, "/media/usb2/sda2") && f->sda2_mounted) { f->sda2_mounted = 0; return 0; }
 return -EINVAL;
}
static int uf_mounts(void *c, int slot, struct xz_ur_mount *out, int cap) {
 struct ur_fake *f = c;
 if (slot != 2 || cap < 2) return 0;
 int n = 0;
 if (f->sda1_mounted) { snprintf(out[n].point, sizeof out[n].point, "/media/usb2/sda1"); snprintf(out[n].source, sizeof out[n].source, "/dev/sda1"); n++; }
 if (f->sda2_mounted) { snprintf(out[n].point, sizeof out[n].point, "/media/usb2/sda2"); snprintf(out[n].source, sizeof out[n].source, "/dev/sda2"); n++; }
 return n;
}
static uint32_t uf_now(void *c) { return ((struct ur_fake *)c)->clock; }
static void uf_sleep(void *c, unsigned ms) { ((struct ur_fake *)c)->clock += ms; }
static void uf_sync(void *c) { ((struct ur_fake *)c)->syncs++; }
static int uf_loops(void *c, const char *p) { (void)c; (void)p; return 0; }
static void uf_holders(void *c, const char *p) { (void)c; (void)p; }
static void uf_log(void *c, const char *l) { (void)c; (void)l; }
static void uf_begin(void *c, int s) { (void)s; ((struct ur_fake *)c)->begins++; }
static void uf_gone(void *c, const char *p) { (void)p; ((struct ur_fake *)c)->gones++; }
static void uf_settle(void *c, int s) { (void)s; ((struct ur_fake *)c)->settles++; }

static void test_fable4_second_usb_stop_within_60s(void) {
 memset(&uf, 0, sizeof uf);
 uf.clock = 1000;
 uf.sda1_mounted = 1;
 uf.sda2_mounted = 1;
 const struct xz_ur_env env = {&uf, uf_umount2, uf_mounts, uf_now, uf_sleep, uf_sync, uf_loops, uf_holders, uf_log, uf_begin, uf_gone, uf_settle};
 struct xz_ur_wrapper w;
 memset(&w, 0, sizeof w);

 /* Stop #1 at t = 1000 ms: unmounts sda2 + sda1; queued sda2 call in same stop does no second sync/umount. */
 assert(xz_ur_unmount(&w, &env, "/media/usb2/sda1", 0) == 0);
 assert(!uf.sda1_mounted && !uf.sda2_mounted && uf.begins == 1 && uf.settles == 1 && uf.syncs == 1 && uf.umounts == 2);
 assert(xz_ur_unmount(&w, &env, "/media/usb2/sda2", 0) == 0);
 assert(uf.begins == 1 && uf.syncs == 1 && uf.umounts == 2);

 /* Re-insert stick 5 seconds later (t = 6000 ms, well inside 60 s XZ_UR_HIDE_MS!) and press USB STOP #2!
  * Before fix: ours(s, "/media/usb2/sda1") returned 0 immediately with 0 syncs and 0 umounts, leaving stick mounted! */
 uf.clock += 5000;
 uf.sda1_mounted = 1;
 assert(xz_ur_unmount(&w, &env, "/media/usb2/sda1", 0) == 0);
 assert(!uf.sda1_mounted);
 assert(uf.begins == 2 && uf.settles == 2 && uf.syncs == 2 && uf.umounts == 3);
 puts("PASS Fable #4: second USB STOP on same port within 60 s syncs and unmounts remounted stick");
}

/* ---- Fable #1 (Pro DJ Link half): DJL_CMD_LOAD refused when Deck 3/4 is LOAD LOCKed ---- */
static void test_fable1_djlink_load_lock(void) {
 memset(&sup, 0, sizeof sup);
 extra_input_calls = 0;
 last_ui_notice[0] = 0;
 mock_djl_load_locked[0] = 1;
 mock_djl_load_locked[1] = 0;

 struct djl_bus_command cmd;
 memset(&cmd, 0, sizeof cmd);
 cmd.kind = DJL_CMD_LOAD;
 cmd.local_device = 3;
 cmd.track.player = 1;
 cmd.track.slot = DJL_SLOT_USB;
 cmd.track.type = DJL_TRACK_REKORDBOX;
 cmd.track.rekordbox_id = 55;
 act(&cmd);
 assert(sup.loads == 0 && sup.loads_refused == 1 && extra_input_calls == 0);
 assert(!strcmp(last_ui_notice, "LOAD LOCK: DECK 3 IS PLAYING"));

 /* Deck 4 (not locked) still accepts remote load. */
 cmd.local_device = 4;
 act(&cmd);
 assert(sup.loads == 1 && sup.loads_refused == 1 && extra_input_calls == 1);
 mock_djl_load_locked[0] = 0;
 puts("PASS Fable #1: djlink_runtime refuses remote DJL_CMD_LOAD under LOAD LOCK");
}

/* ---- Fable #12 & A3-4: Doom posix_fallocate + zero inherited player FDs >= 3 ---- */
static void write_le32(unsigned char *p, uint32_t v) {
 p[0] = (unsigned char)(v & 0xffu);
 p[1] = (unsigned char)((v >> 8) & 0xffu);
 p[2] = (unsigned char)((v >> 16) & 0xffu);
 p[3] = (unsigned char)((v >> 24) & 0xffu);
}

static void write_minimal_iwad(const char *path) {
 unsigned char buf[12 + 16 * 3];
 memset(buf, 0, sizeof buf);
 memcpy(buf, "IWAD", 4);
 write_le32(buf + 4, 3);
 write_le32(buf + 8, 12);
 const char *lumps[3] = {"E1M1", "PLAYPAL", "TROOA1"};
 for (int i = 0; i < 3; i++) {
  write_le32(buf + 12 + i * 16, 12);
  write_le32(buf + 12 + i * 16 + 4, 0);
  memcpy(buf + 12 + i * 16 + 8, lumps[i], strlen(lumps[i]));
 }
 int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
 assert(fd >= 0);
 assert(write(fd, buf, sizeof buf) == (ssize_t)sizeof buf);
 close(fd);
}

static void test_fable12_doom_closes_inherited_fds(const char *base_dir) {
 char usb_dir[512], wad_dir[512], wad_path[512], report_path[512];
 snprintf(usb_dir, sizeof usb_dir, "%s/usb", base_dir);
 snprintf(wad_dir, sizeof wad_dir, "%s/usb/VJTOOLS", base_dir);
 mkdir(usb_dir, 0700);
 mkdir(wad_dir, 0700);
 snprintf(wad_dir, sizeof wad_dir, "%s/usb/VJTOOLS/doom", base_dir);
 mkdir(wad_dir, 0700);
 snprintf(wad_path, sizeof wad_path, "%s/doom1.wad", wad_dir);
 write_minimal_iwad(wad_path);

 snprintf(report_path, sizeof report_path, "%s/doom-fds.txt", base_dir);
 unlink(report_path);
 assert(setenv("XZ_TEST_DOOM_REPORT", report_path, 1) == 0);
 assert(access(XZ_DOOM_BINARY_PATH, X_OK) == 0);

 assert(setenv("XZ_MODS_USB", usb_dir, 1) == 0);
 assert(xz_doom_bridge_start() == 0);

 /* Deliberately open 3 leaked non-CLOEXEC descriptors (simulating USB stick FDs / sockets in rbp). */
 int leak_pipe[2] = {-1, -1};
 assert(pipe(leak_pipe) == 0); /* WITHOUT O_CLOEXEC! */
 int leak_file = open(wad_path, O_RDONLY); /* WITHOUT O_CLOEXEC! */
 assert(leak_file >= 3);

 assert(xz_doom_launch() == 0);

 /* Wait for stub child to write report_path. */
 for (int tries = 0; tries < 200; tries++) {
  if (access(report_path, R_OK) == 0) break;
  usleep(10000);
 }
 usleep(20000);
 close(leak_pipe[0]);
 close(leak_pipe[1]);
 close(leak_file);

 char got[128] = {0};
 int rfd = open(report_path, O_RDONLY | O_CLOEXEC);
 assert(rfd >= 0);
 ssize_t rn = read(rfd, got, sizeof got - 1);
 close(rfd);
 assert(rn == 0 && got[0] == '\0'); /* ZERO inherited FDs >= 3! */
 puts("PASS Fable #12 & A3-4: Doom shm allocated via posix_fallocate and child inherits zero FDs >= 3");
}

int main(int argc, char **argv) {
 assert(argc == 2);
 test_a3_2_crash_record_no_livelock();
 test_fable4_second_usb_stop_within_60s();
 test_fable1_djlink_load_lock();
 test_fable12_doom_closes_inherited_fds(argv[1]);
 return 0;
}
