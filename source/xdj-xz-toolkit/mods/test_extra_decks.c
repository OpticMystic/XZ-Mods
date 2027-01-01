// SPDX-License-Identifier: GPL-2.0-only
/* The route connector of extra_decks.c against a fake transport. Linux host only. Built with
   -DUSB_MAJOR=1 so /dev/null passes the node check: the connector only stats the node, and the fake
   transport never opens anything. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error "Extra decks acceptance requires active assertions"
#endif
#include "extra_player.h"
#include "audio/usb_transport/usb_transport.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef XZ_PLACEMENT_CONNECTOR_TEST
static _Thread_local int entered_connector;
static pthread_t test_parent;
void xz_extra_thread_place(const char *role) {
 assert(!pthread_equal(test_parent, pthread_self()));
 if (!strcmp(role, "connector")) entered_connector = 1;
}
#endif
void xz_xp_test_render_hook(void) {}
extern const struct xz_xp_sink *xz_extra_decks_test_sink(void);
static unsigned ended_lines, wire_lines; static char ended[112];
void xz_log(const char *message) { /* the connector's thread only writes the two counted here */
 if (!strncmp(message, "DECK 3/4 route ended", 20)) { snprintf(ended, sizeof ended, "%s", message); __atomic_add_fetch(&ended_lines, 1, __ATOMIC_RELEASE); }
 if (!strncmp(message, "DECK 3/4 WIRE GAP", 17)) __atomic_add_fetch(&wire_lines, 1, __ATOMIC_RELEASE);
}
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *source, char *folder, size_t capacity, const struct xz_oc_open_options *options) { (void)options; (void)source; (void)folder; (void)capacity; return -1; }

struct xz_usb_transport { int unused; };
static struct xz_usb_transport handle;
static struct { xz_usb_result open_result; int opens, closes, close_timeouts, open_handles; xz_usb_state state, open_state; uint32_t generation[2]; } t;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned asset_services;
void xz_jog_display_runtime_service_assets(void) {
#ifdef XZ_PLACEMENT_CONNECTOR_TEST
 assert(entered_connector);
#endif
 struct xz_extra_wave_chunk chunk;
 enum xz_extra_wave_copy_result result=xz_extra_decks_copy_wave(0,NULL,0,&chunk);
 assert(result==XZ_EXTRA_WAVE_COPY_ABSENT||result==XZ_EXTRA_WAVE_COPY_BUSY);
 __atomic_add_fetch(&asset_services,1,__ATOMIC_RELAXED);
}
xz_usb_result xz_usb_transport_open(const char *node, xz_usb_transport **out) {
 assert(!strcmp(node, "/dev/null"));
#ifdef XZ_PLACEMENT_CONNECTOR_TEST
 assert(entered_connector);
#endif
 pthread_mutex_lock(&lock);
 t.opens++;
 xz_usb_result r = t.open_result;
 if (r == XZ_USB_OK) {
  assert(t.open_handles == 0);
  t.open_handles++; t.state = t.open_state; *out = &handle;
  t.generation[0] = t.generation[1] = XZ_USB_INITIAL_GENERATION;
 }
 pthread_mutex_unlock(&lock);
 return r;
}
xz_usb_result xz_usb_transport_submit(xz_usb_transport *u, xz_usb_deck d, uint32_t g, const float *pcm, uint32_t n, uint64_t after) {
 (void)d; (void)g; (void)pcm; (void)n; (void)after;
 assert(u == &handle && t.open_handles == 1);
 return XZ_USB_OK;
}
xz_usb_result xz_usb_transport_flush_and_submit(xz_usb_transport *u, xz_usb_deck d, uint32_t expected, const float *pcm, uint32_t n, uint64_t after, uint32_t *generation) {
 (void)pcm; (void)n; (void)after;
 assert(u == &handle && t.open_handles == 1);
 if (expected != t.generation[d == XZ_USB_DECK_4]) return XZ_USB_STALE;
 *generation = ++t.generation[d == XZ_USB_DECK_4];
 return XZ_USB_OK;
}
xz_usb_result xz_usb_transport_flush(xz_usb_transport *u, xz_usb_deck d, uint32_t *g) {
 assert(u == &handle && t.open_handles == 1);
 *g = ++t.generation[d == XZ_USB_DECK_4];
 return XZ_USB_OK;
}
xz_usb_result xz_usb_transport_position(xz_usb_transport *u, xz_usb_position *out) {
 assert(u == &handle);
 pthread_mutex_lock(&lock);
 memset(out, 0, sizeof *out);
 out->state = t.state; out->fault = t.state == XZ_USB_FAULTED ? XZ_USB_TIMEOUT : XZ_USB_OK; out->system_errno = t.state == XZ_USB_FAULTED ? 110 : 0;
 out->maximum_completion_gap_us = 1234; out->wire_idle_us = 9000;
 out->deck[0].applied_generation = t.generation[0]; out->deck[1].applied_generation = t.generation[1];
 pthread_mutex_unlock(&lock);
 return XZ_USB_OK;
}
xz_usb_result xz_usb_transport_close(xz_usb_transport **u) {
 pthread_mutex_lock(&lock);
 xz_usb_result r = XZ_USB_OK;
 if (t.close_timeouts) { t.close_timeouts--; r = XZ_USB_TIMEOUT; }
 else { t.closes++; t.open_handles--; *u = NULL; }
 pthread_mutex_unlock(&lock);
 return r;
}

/* The capture of what the mixer sends: this fake has none. */
xz_usb_result xz_usb_transport_capture(xz_usb_transport *u, uint8_t *b, uint32_t n) { (void)u; (void)b; (void)n; return XZ_USB_STOPPED; }
xz_usb_result xz_usb_transport_capture_channels(xz_usb_transport *u, uint8_t *b, uint32_t n, unsigned first, unsigned channels) { (void)u; (void)b; (void)n; (void)first; (void)channels; return XZ_USB_STOPPED; }
uint32_t xz_usb_transport_capture_filled(xz_usb_transport *u, int *done) { (void)u; if (done) *done = 1; return 0; }

static void set(xz_usb_result open_result, xz_usb_state state) {
 pthread_mutex_lock(&lock); t.open_result = open_result; t.state = t.open_state = state; pthread_mutex_unlock(&lock);
}
static int read_int(const int *v) { pthread_mutex_lock(&lock); int n = *v; pthread_mutex_unlock(&lock); return n; }
static void wait_ms(unsigned ms) { struct timespec d = {0, (long)ms * 1000000L}; nanosleep(&d, NULL); }
static int until_route(int up) {
 for (int i = 0; i < 400; ++i) { if (xz_extra_decks_route().route_up == up) return 1; wait_ms(5); }
 return 0;
}
static struct xz_extra_decks view;
static void expect_notice(const char *text, uint32_t seq) {
 xz_extra_decks_snapshot(&view);
 assert(view.notice_seq == seq && !strcmp(view.notice, text));
}
static int tempo(void) {
 struct xz_extra_deck_event e; memset(&e, 0, sizeof e);
 e.kind = XZ_EXTRA_IN_TEMPO; e.tempo_position = 100;
 return xz_extra_deck_input(&e);
}

int main(void) {
#ifdef XZ_PLACEMENT_CONNECTOR_TEST
 test_parent = pthread_self();
#endif
 setenv("XZ_MODS_EXTRA_USB_NODE", "/dev/null", 1);
 setenv("XZ_MODS_FOUR_DECK", "0", 1);
 assert(!xz_extra_decks_start());
 assert(!xz_extra_decks_route().available && !xz_extra_decks_snapshot(&view) && !tempo());
 unsetenv("XZ_MODS_FOUR_DECK");

 set(XZ_USB_BUSY, XZ_USB_CLOSED);
 assert(!xz_extra_decks_start());
 wait_ms(200);
 assert(xz_extra_decks_route().available && !xz_extra_decks_route().route_up && read_int(&t.opens) >= 3);
 expect_notice("DECK 3/4 ROUTE IS IN USE", 1);
 assert(!tempo());

 set(XZ_USB_OK, XZ_USB_STARTING);
 for (int i = 0; i < 200 && !read_int(&t.open_handles); ++i) wait_ms(5);
 wait_ms(50);
 assert(read_int(&t.open_handles) == 1 && !xz_extra_decks_route().route_up);   /* STARTING is not up */
 set(XZ_USB_OK, XZ_USB_RUNNING);
 assert(until_route(1) && tempo());
 for(int i=0;i<200&&!__atomic_load_n(&asset_services,__ATOMIC_RELAXED);i++)wait_ms(5);
 assert(__atomic_load_n(&asset_services,__ATOMIC_RELAXED));
 const struct xz_xp_sink *sink = xz_extra_decks_test_sink();
 uint32_t old_epoch = sink->link(NULL); assert(old_epoch);
 uint32_t control_before=xz_extra_decks_control_revision();
 xz_extra_decks_publish_sides(1, 0);
 assert(xz_extra_decks_control_revision()!=control_before);
 assert(xz_extra_decks_snapshot(&view) && view.left_on_3 && !view.right_on_4);
 assert(view.control_revision==xz_extra_decks_control_revision());
 uint32_t control_same=view.control_revision;xz_extra_decks_publish_sides(1,0);assert(xz_extra_decks_control_revision()==control_same);

 set(XZ_USB_BUSY, XZ_USB_FAULTED);
 assert(until_route(0));
 wait_ms(20);
 expect_notice("DECK 3/4 ROUTE LOST", 2);
 assert(!view.left_on_3 && !tempo() && read_int(&t.closes) == 1);
 /* The log says why the route ended, once; time off the wire while neither deck plays is no gap. */
 assert(__atomic_load_n(&ended_lines, __ATOMIC_ACQUIRE) == 1 && !__atomic_load_n(&wire_lines, __ATOMIC_ACQUIRE));
 assert(!strcmp(ended, "DECK 3/4 route ended: state 4, result 8, error 110, longest pause between completions 1234 us"));
 set(XZ_USB_OK, XZ_USB_RUNNING);
 assert(until_route(1) && read_int(&t.opens) >= 5 && tempo());

 assert(sink->link(NULL) != old_epoch);
 float pcm[2] = {0}; uint32_t generation = 777;
 xz_usb_position untouched; memset(&untouched, 0x5a, sizeof untouched);
 xz_usb_position position = untouched;
 assert(sink->submit(NULL, old_epoch, 0, 1, pcm, 1, 1) == XZ_USB_STOPPED);
 assert(sink->transition(NULL, old_epoch, 0, 1, pcm, 1, 1, &generation) == XZ_USB_STOPPED);
 assert(sink->flush(NULL, old_epoch, 0, &generation) == XZ_USB_STOPPED);
 assert(sink->position(NULL, old_epoch, &position) == XZ_USB_STOPPED);
 assert(generation == 777 && !memcmp(&position, &untouched, sizeof position));
 pthread_mutex_lock(&lock); assert(t.generation[0] == XZ_USB_INITIAL_GENERATION); pthread_mutex_unlock(&lock);
 puts("PASS actual connector rejects old epoch for submit, transition, flush and position after reconnect");

 pthread_mutex_lock(&lock); t.close_timeouts = 2; pthread_mutex_unlock(&lock);
 int opens = read_int(&t.opens);
 set(XZ_USB_BUSY, XZ_USB_FAULTED);
 assert(until_route(0));
 wait_ms(25);
 /* A close that timed out keeps the handle: no new open until it really closed. */
 assert(read_int(&t.open_handles) == 1 && read_int(&t.opens) == opens);
 set(XZ_USB_OK, XZ_USB_RUNNING);
 assert(until_route(1) && read_int(&t.closes) == 2 && read_int(&t.opens) > opens);

 xz_extra_decks_stop();
 unsigned services_after_join=__atomic_load_n(&asset_services,__ATOMIC_RELAXED);
 wait_ms(20);assert(__atomic_load_n(&asset_services,__ATOMIC_RELAXED)==services_after_join);
 assert(!xz_extra_decks_route().available && !xz_extra_decks_route().route_up && read_int(&t.open_handles) == 0);
 puts("PASS route connector: disabled, busy notice once, STARTING not up, running up, lost notice and close, reconnect, close timeout retained and retried, stop");
 return 0;
}
