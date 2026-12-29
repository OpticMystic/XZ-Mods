/* SPDX-License-Identifier: MIT */
/* Regression test for Bug 2 (format-string crash in shell_runtime.c my_settings_save
 * when saving MY SETTINGS to a DJ Profile whose name contains '%') and Bug 6's
 * shell_runtime -> xz_extra_decks_set_load_lock publication. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error Shell format-string regression test requires active assertions
#endif
#include "../shell_media.h"
#include "../shell_analysis.h"
static const struct xz_shmedia_paths test_shmedia_empty_paths = {0};
static int m1_race_mode;
static int test_shana_build_paths_hook(const char *root, const struct xz_shana_path *paths, uint32_t count, struct xz_shana **out);
#define xz_shmedia_system test_shmedia_empty_paths
#define xz_shana_build_paths test_shana_build_paths_hook
#include "../shell_runtime.c"
#undef xz_shana_build_paths
#undef xz_shmedia_system
#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>

static int test_shana_build_paths_hook(const char *root, const struct xz_shana_path *paths, uint32_t count, struct xz_shana **out) {
 int rc = xz_shana_build_paths(root, paths, count, out);
 if (m1_race_mode == 1) {
  /* analysis_ready_locked(0) dropped &mutex around analysis_build: switch cue_want to slot 1 (analysis[1].index == NULL). */
  pthread_mutex_lock(&mutex);
  cue_want.slot = 1;
  cue_want.id = 1;
  cue_want.pending = 1;
  pthread_mutex_unlock(&mutex);
 } else if (m1_race_mode == 2) {
  pthread_mutex_lock(&mutex);
  preview_want.slot = 1;
  preview_want.id[0] = 1;
  preview_want.n = 1;
  pthread_mutex_unlock(&mutex);
 }
 return rc;
}

static int mock_mounted_mask;
static const char *const mock_hub_roots[5] = {
 "/media/usb1/sdb1", "/media/usb1/sdc1", "/media/usb1/sdd1", "/media/usb1/sde1", "/media/usb1/sdf1"
};
static int mock_use_mounted_hook;
int xz_usb_release_mounted(const char *point) {
 if (!mock_use_mounted_hook) return 0;
 for (int i = 0; i < 5; i++)
  if (!strcmp(point, mock_hub_roots[i])) return (mock_mounted_mask >> i) & 1;
 return 0;
}

void xz_log(const char *message) { (void)message; }
void xz_link_runtime_glance(struct xz_link_glance *out) { memset(out, 0, sizeof *out); }
int xz_read_memory(uint32_t address, void *out, size_t length) { (void)address; (void)out; (void)length; return -1; }
int xz_usb_release_hidden(const char *point, unsigned long mount_id, unsigned long long dev) { (void)point; (void)mount_id; (void)dev; return 0; }
static unsigned stick_gone_calls;
static int last_gone_slot;
static char last_gone_mount[256];
void xz_usb_release_stick_gone(int slot, const char *mount, int from_stock) {
 (void)from_stock;
 stick_gone_calls++;
 last_gone_slot = slot;
 snprintf(last_gone_mount, sizeof last_gone_mount, "%s", mount ? mount : "");
}
void xz_extra_order_release(struct xz_extra_order *order) { (void)order; }
void xz_extra_order_retain(struct xz_extra_order *order) { (void)order; }
int xz_extra_order_matches(const struct xz_extra_order *order, int source, uint64_t generation, uint32_t row, uint32_t id) {
 (void)order; (void)source; (void)generation; (void)row; (void)id;
 return 0;
}
struct xz_extra_order *xz_extra_order_create(int source, uint64_t generation, const uint32_t *ids, const uint8_t *kinds, uint32_t count, uint8_t kind) {
 (void)source; (void)generation; (void)ids; (void)kinds; (void)count; (void)kind;
 return NULL;
}
int xz_native_four_mixer_order(void) { return 0; }
unsigned xz_native_browse_mode(void) { return 0; }
void xz_native_skin_request_repaint(void) {}
int xz_plus_seam_ready(void) { return 0; }
int xz_plus_row_build(struct xz_plus_row *row, const struct xz_plus_source *s) { memset(row, 0, sizeof *row); row->slot = s->slot; return 0; }
int xz_plus_rows_put(const struct xz_plus_row *row, const uint32_t *keep, int kept) { (void)row; (void)keep; (void)kept; return 0; }
void xz_plus_rows_clear_slot(int slot) { (void)slot; }
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *source, char *folder, size_t capacity, const struct xz_oc_open_options *options) {
 (void)source; (void)folder; (void)capacity; (void)options;
 return -1;
}

static int published_load_lock = -1;
static unsigned set_load_lock_calls;
void xz_extra_decks_set_load_lock(int on) {
 published_load_lock = on;
 set_load_lock_calls++;
}
static int mock_extra_load_locked;
int xz_extra_decks_load_locked(int deck) {
 return deck == 0 ? mock_extra_load_locked : 0;
}
int xz_extra_deck_input(const struct xz_extra_deck_event *e) {
 (void)e;
 return mock_extra_load_locked ? 0 : 1;
}
uint32_t xz_extra_decks_epoch(void) { return 7u; }

int main(int argc, char **argv) {
 assert(argc == 2);
 xz_shell_init(&shell);
 struct xz_shlib *real_lib = NULL;
 assert(xz_shlib_open(argv[1], 2u << 20, &real_lib) == 0 && real_lib != NULL);
 __atomic_store_n(&enabled, 1, __ATOMIC_RELEASE);
 model.clock_ms = 1000;
 browse_source = 0;
 usb[0].lib = real_lib;
 usb[0].generation = 42u;
 __atomic_store_n(&media_published[0], 42u, __ATOMIC_RELEASE);
 usb[0].rdonly = 0;
 mys_readonly = 0;
 memset(&mys[0], 0, sizeof mys[0]);
 mys[0].state[0] = XZ_SHMS_OK;

 /* Bug 2: DJ Profile name containing %s and %n format specifiers.
  * Before fix: my_settings_save passed text ("SAVED TO 100%s%s%s%n%n") as a printf format
  * string into vsnprintf, immediately crashing with SIGSEGV / abort. */
 mys_model.profile_count = 1;
 mys_profiles[0].name = "100%s%s%s%n%n";
 mys_profiles[0].damaged = 0;
 memset(&mys_job, 0, sizeof mys_job);

 struct xz_shell_action save_prof = {
  .kind = XZ_SHELL_ACT_DJ_PROFILE,
  .deck = XZ_SHELL_SRC_USB1,
  .value = 0,
  .id = XZ_SHELL_PROFILE_SAVE,
 };
 execute_locked(&save_prof, 1, 1000);
 assert(mys_job.pending == 1);
 assert(!strcmp(mys_job.done, "SAVED TO 100%s%s%s%n%n"));

 /* Plain MY SETTINGS save (NULL done) formats default "SAVED TO USB 1". */
 memset(&mys_job, 0, sizeof mys_job);
 my_settings_save(XZ_SHELL_SRC_USB1, 1000, NULL, 0, NULL);
 assert(mys_job.pending == 1);
 assert(!strcmp(mys_job.done, "SAVED TO USB 1"));

 /* A3-1: Hub slots (slots 2..9 -> USB 1B..USB 2E) format via slot_display_name(slot), never "USB 3". */
 __atomic_store_n(&media_hub_ports, 1u, __ATOMIC_RELEASE);
 usb[2].lib = real_lib;
 usb[2].generation = 43u;
 usb[2].rdonly = 0;
 memset(&mys[2], 0, sizeof mys[2]);
 mys[2].state[0] = XZ_SHMS_OK;
 browse_source = 2; /* slot 2 = 2nd drive on USB 1 hub = "USB 1B" */
 memset(&mys_job, 0, sizeof mys_job);
 my_settings_save(XZ_SHELL_SRC_USB1, 1050, NULL, 0, NULL);
 assert(mys_job.pending == 1);
 assert(!strcmp(mys_job.done, "SAVED TO USB 1B"));
 browse_source = 0;

 /* A3-3 (shell_runtime half): stick_seen reports a pulled hub drive even when !stock_stick[phys].known,
  * and also when a pulled stick in slot 0 is replaced in the same scan by a folder-only sibling. */
 stock_stick[0].known = 0;
 __atomic_store_n(&handover_due[0], 0, __ATOMIC_RELEASE);
 stick_gone_calls = 0;
 struct xz_shmedia m_present = {0}, m_sibling = {0}, m_gone = {0};
 snprintf(m_present.root, sizeof m_present.root, "/media/usb1/sdd1");
 snprintf(m_sibling.root, sizeof m_sibling.root, "/media/usb1/sdc1");
 stick_seen(2, 1, &m_present);
 stick_seen(2, 0, &m_gone);
 assert(stick_gone_calls == 1 && last_gone_slot == 1 && !strcmp(last_gone_mount, "/media/usb1/sdd1"));
 stick_seen(0, 1, &m_present);
 stick_seen(0, 1, &m_sibling);
 assert(stick_gone_calls == 2 && last_gone_slot == 1 && !strcmp(last_gone_mount, "/media/usb1/sdd1"));
 stick_seen(0, 0, &m_gone);
 assert(stick_gone_calls == 3 && last_gone_slot == 1 && !strcmp(last_gone_mount, "/media/usb1/sdc1"));
 __atomic_store_n(&media_hub_ports, 0u, __ATOMIC_RELEASE);

 /* [H3] (shell_runtime half): Single-stick non-hub port (media_hub_ports == 0) MUST NOT report from_stock=0
  * even when !stock_stick[0].known && !handover_due[0]. */
 memset(stick_was, 0, sizeof stick_was);
 memset(stick_was_hub, 0, sizeof stick_was_hub);
 memset(stick_lingering, 0, sizeof stick_lingering);
 stock_stick[0].known = 0;
 __atomic_store_n(&handover_due[0], 0, __ATOMIC_RELEASE);
 stick_gone_calls = 0;
 stick_seen(0, 1, &m_present);
 stick_seen(0, 0, &m_gone);
 assert(stick_gone_calls == 0);

 /* [H4]: Multi-slot hub retirement (found == 0) and displacement (found == 1) while 4 drives remain mounted:
  * none of the 4 still-mounted drives is dropped or overwritten, even after media_hub_ports clears to 0,
  * and all 4 fire xz_usb_release_stick_gone as each subsequently unmounts. */
 mock_use_mounted_hook = 1;
 mock_mounted_mask = 0x1f; /* sdb1..sdf1 all mounted */
 __atomic_store_n(&media_hub_ports, 1u, __ATOMIC_RELEASE);
 for (int i = 0; i < 4; i++) {
  struct xz_shmedia mh = {0};
  snprintf(mh.root, sizeof mh.root, "%s", mock_hub_roots[i]);
  stick_seen(i == 0 ? 0 : i + 1, 1, &mh); /* slots 0, 2, 3, 4 */
 }
 /* Retire slots 2, 3, 4 (found == 0) and displace slot 0 with sdf1 while sdb1..sde1 are STILL mounted! */
 {
  struct xz_shmedia m_sdf = {0};
  snprintf(m_sdf.root, sizeof m_sdf.root, "%s", mock_hub_roots[4]);
  stick_seen(0, 1, &m_sdf);
  stick_seen(2, 0, &m_gone);
  stick_seen(3, 0, &m_gone);
  stick_seen(4, 0, &m_gone);
 }
 assert(stick_gone_calls == 0);
 /* Hub flag drops to 0 while drives linger mounted; then sdb1, sdc1, sdd1, sde1 unmount one by one. */
 __atomic_store_n(&media_hub_ports, 0u, __ATOMIC_RELEASE);
 for (int i = 0; i < 4; i++) {
  mock_mounted_mask &= ~(1 << i);
  stick_lingering_sweep_port(0);
  assert(stick_gone_calls == (unsigned)(i + 1) && last_gone_slot == 1 && !strcmp(last_gone_mount, mock_hub_roots[i]));
 }
 /* Clearing sdf1 after unmount does not re-fire any already-cleared lingering root. */
 mock_mounted_mask = 0;
 stick_seen(0, 0, &m_gone);
 assert(stick_gone_calls == 5 && !strcmp(last_gone_mount, mock_hub_roots[4]));
 mock_use_mounted_hook = 0;
 memset(stick_was, 0, sizeof stick_was);
 memset(stick_was_hub, 0, sizeof stick_was_hub);
 memset(stick_lingering, 0, sizeof stick_lingering);

 /* [M1]: Slot switch on cue_want and preview_want while analysis_ready_locked(0) drops &mutex must not
  * read NULL analysis[1].index or cache false-negative state = -1 for slot 1. */
 {
  char tmp_anlz[] = "/tmp/xz-m1-anlz-XXXXXX";
  assert(mkdtemp(tmp_anlz) != NULL);
  mys_job.pending = 0;
  for (int k = 0; k < L_COUNT; k++) list_reset(&lists[k], k);
  usb[0].lib = real_lib;
  usb[1].lib = real_lib;
  memset(cue_cache, 0, sizeof cue_cache);
  memset(previews, 0, sizeof previews);
  for (int pass = 1; pass <= 2; pass++) {
   analysis_drop(0);
   analysis_drop(1);
   snprintf(analysis[0].root, sizeof analysis[0].root, "%s", tmp_anlz);
   analysis[0].pending = 1;
   if (pass == 1) {
    cue_want.slot = 0;
    cue_want.id = 1;
    cue_want.pending = 1;
    preview_want.n = 0;
   } else {
    cue_want.pending = 0;
    preview_want.slot = 0;
    preview_want.id[0] = 1;
    preview_want.n = 1;
   }
   m1_race_mode = pass;
   running = 1;
   pthread_t wt;
   assert(pthread_create(&wt, NULL, worker, NULL) == 0);
   for (int spin = 0; spin < 5000; spin++) {
    pthread_mutex_lock(&mutex);
    int built = analysis[0].index != NULL;
    pthread_mutex_unlock(&mutex);
    if (built) { usleep(5000); break; }
    usleep(1000);
   }
   pthread_mutex_lock(&mutex);
   running = 0;
   xz_wake_set(&wake);
   pthread_mutex_unlock(&mutex);
   pthread_join(wt, NULL);
   m1_race_mode = 0;
   assert(analysis[0].index != NULL && analysis[1].index == NULL);
   if (pass == 1) {
    assert(cue_find(1, 1) == NULL); /* NO false-negative state = -1 cached for slot 1! */
    assert(cue_want.pending == 1 && cue_want.slot == 1);
   } else {
    assert(preview_find(1, 1) == NULL); /* NO false-negative state = -1 cached for slot 1! */
    assert(preview_want.n == 1 && preview_want.slot == 1);
   }
  }
  analysis_drop(0);
  analysis_drop(1);
  cue_want.pending = 0;
  preview_want.n = 0;
  usb[1].lib = NULL;
  __atomic_store_n(&media_published[0], 42u, __ATOMIC_RELEASE);
  rmdir(tmp_anlz);
 }

 /* Bug 6 (shell_runtime half): publish_util_flags_locked forwards LOAD LOCK to extra_decks
  * and native_quantize_refresh re-publishes it. */
 int idx_ll = xz_shut_find(xz_shut_defs, XZ_SHUT_DEFS, XZ_SHELL_ITEM_LOAD_LOCK);
 assert(idx_ll >= 0);
 util.known[idx_ll] = 1;
 util.raw[idx_ll] = 1;
 publish_util_flags_locked();
 assert(model.settings.load_lock == 1);
 assert(__atomic_load_n(&util_load_lock, __ATOMIC_ACQUIRE) == 1);
 assert(published_load_lock == 1 && set_load_lock_calls >= 1);

 published_load_lock = 0;
 native_quantize_refresh(1);
 assert(published_load_lock == 1);

 /* Held-platter Deck 3 load refusal through execute_locked produces exact LOAD LOCK notice. */
 model.deck_count = 4;
 model.capabilities = XZ_SHELL_CAP_LOAD;
 model.deck[2].playing = 0;
 model.deck[2].held_playing = 1;
 notice_text[0] = 0;
 notice_pending = 0;
 struct xz_shell_action load_d3 = {.kind = XZ_SHELL_ACT_LOAD, .deck = 2, .id = 99};
 execute_locked(&load_d3, 1, 1200);
 publish_notice_locked();
 assert(model.notice && !strcmp(model.notice, "LOAD LOCK: DECK 3 IS PLAYING"));

 /* A tap on INFO's dim UNLOAD says why; the player is not asked. */
 model.deck[2].held_playing = 0;
 for (int why = XZ_EXTRA_UNLOAD_EMPTY; why <= XZ_EXTRA_UNLOAD_REV; why++) for (int d = 2; d < 4; d++) {
  struct xz_shell_action unload = {.kind = XZ_SHELL_ACT_UNLOAD, .deck = d, .value = 0, .id = 5};
  model.deck[d].unload = why; notice_text[0] = 0; notice_pending = 0;
  execute_locked(&unload, 1, 1300); publish_notice_locked();
  assert(model.notice && !strcmp(model.notice, xz_extra_unload_text(d - 2, (enum xz_extra_unload)why)));
  unload.value = 1; notice_text[0] = 0; notice_pending = 0;
  execute_locked(&unload, 1, 1400); publish_notice_locked();
  assert(model.notice && !strcmp(model.notice, xz_extra_unload_text(d - 2, (enum xz_extra_unload)why)));
 }

 usb[0].lib = NULL;
 usb[2].lib = NULL;
 xz_shlib_free(real_lib);
 puts("PASS Bug 2, Bug 6, A3-1 & A3-3 (shell_runtime): %-containing DJ Profile, hub slot_display_name, stick_seen, and LOAD LOCK verified");
 return 0;
}
