/* SPDX-License-Identifier: MIT */
/* The real shell_runtime.c over the gig's mount table and stock's clock (stock.c). Its worker, its library openers, its
   lists, its resolver for decks 3/4 and its picker's EJECT run as they do in the player. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "../../shell_media.h"
#include "../../sync_native.h"
#include "gig.h"
static struct xz_shmedia_paths gig_tree;
#undef XZ_SHMEDIA_HUB_PARAMS_SYSTEM
#define XZ_SHMEDIA_HUB_PARAMS_SYSTEM gig_params
#define xz_shmedia_system gig_tree
int gig_native_clock(xz_sync_native_read_fn read, void *read_context, xz_sync_native_now_us now, void *clock_context, int other,
                     struct xz_sync_native_snapshot *out);
#define xz_sync_native_read_part gig_native_clock
#include "../../shell_runtime.c"

void gig_shell_setup(void) {
 gig_tree = (struct xz_shmedia_paths){gig_mountinfo, "/media", gig_block, gig_mounts};
 gig_memory_map(0x135728, 16); gig_memory_bytes(0x135728, load_code, sizeof load_code);
 gig_memory_map(0x13ba38, 8); gig_memory_bytes(0x13ba38, music_id_code, sizeof music_id_code);
 gig_memory_map(TOTAL_WK + 0x1610u, 2 * 0x60);
}
void gig_shell_search(const char *text) {
 lock_as("gig");
 struct list_slot *ls = &lists[L_SEARCH];
 snprintf(ls->req.query, sizeof ls->req.query, "%s", text);
 if (browse_source >= 0) { ls->source = browse_source; ls->requested = 1; list_rebuild(ls); }
 pthread_mutex_unlock(&mutex);
}
/* What the list screens ask for, through browse_action: a category, then its rows' folders, sorts and windows. */
void gig_shell_list(int slot, int category, unsigned row) {
 lock_as("gig");
 if (slot >= 0 && slot < XZ_SHMEDIA_SLOTS && usb[slot].lib) browse_source = slot;
 if (browse_source >= 0 && usb[browse_source].lib) {
  struct list_slot *ls = &lists[shown_list(NULL)];
  if (category >= 0) browse_action(category, XZ_SHELL_BROWSE_CATEGORY);
  else if (ls->result && ls->built == ls->wanted && ls->result->total > 0) {
   int32_t at = (int32_t)(row % (unsigned)ls->result->total);
   if (ls->result->kind[at] == XZ_SHELL_ROW_FOLDER) browse_action((int32_t)ls->result->id[at], XZ_SHELL_BROWSE_OPEN);
   else if (!(row & 15u)) browse_action((int32_t)(row >> 4) % XZ_SHELL_COL_COUNT | (int32_t)(row >> 9 & 1u) << 8, XZ_SHELL_BROWSE_SORT);
   else browse_action(at, XZ_SHELL_BROWSE_REQUEST_WINDOW);
  }
  dirty_flag = 1;
  if (refreshed) fill_slots_locked();
 }
 pthread_mutex_unlock(&mutex);
}
int gig_shell_screen(void) { return xz_shell_runtime_screen(); }
void gig_shell_eject(int slot) {
 lock_as("gig");
 struct xz_shell_action a = {XZ_SHELL_ACT_EJECT, -1, 0, slot + 1};
 execute_locked(&a, 1, now_ms());
 pthread_mutex_unlock(&mutex);
}
void gig_shell_view(struct gig_shell_view *out) {
 memset(out, 0, sizeof *out);
 lock_as("gig");
 for (int i = 0; i < XZ_SHMEDIA_SLOTS; i++) { out->tracks[i] = usb[i].lib ? (int)usb[i].tracks : -1; out->ready += usb[i].status == USB_READY; out->loading += usb[i].status == USB_LOADING; }
 for (int k = 0; k < L_COUNT; k++) { out->lists += lists[k].result != NULL; out->order += lists[k].order != NULL; }
 if (lists[L_BROWSE].result) out->total = lists[L_BROWSE].result->total;
 out->eject = eject.busy;
 pthread_mutex_unlock(&mutex);
}
/* What stays by design after the shell stopped, so that the leak check sees only what nobody owns. */
void gig_shell_after_stop(void) {
 pthread_mutex_lock(&resolver_lock);
 for (int s = 0; s < XZ_SHMEDIA_SLOTS; s++) own_drop(s);
 pthread_mutex_unlock(&resolver_lock);
 for (int s = 0; s < XZ_SHMEDIA_SLOTS; s++) xz_shpl_free(&edits[s]);
}
