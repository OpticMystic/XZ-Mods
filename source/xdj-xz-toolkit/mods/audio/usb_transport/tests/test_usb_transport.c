// SPDX-License-Identifier: GPL-2.0-only
#include "../usb_transport.c"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <sched.h>
#include <stdio.h>

static struct {
    struct urb *pending[128];
    unsigned read, write, calls, fail_at, opened, closed, claimed, alt_one, alt_zero, released;
    unsigned wrong_device, busy, preexisting_alt, malformed_input, disconnect, freeze, verify_pcm;
    unsigned input_packet, bad_order, verify_generation, fast_clock, longest_output;
    uint64_t time, observed[2];
} f;
static atomic_uint hang_reap, entered_reap, producer_done;
static int fake_open(const char *p) { (void)p; ++f.opened; return 17; }
static int fake_close(int fd) { assert(fd == 17); ++f.closed; return 0; }
static int fake_wait(int fd, int ms) { assert(fd == 17); f.time += (unsigned)ms * 1000; return 0; }
static uint64_t fake_now(void) { return f.time; }
static int32_t unpack(const uint8_t *p) {
    uint32_t value = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
    return (int32_t)(value ^ 0x800000) - 0x800000;
}
static int fake_request(int fd, unsigned long request, void *arg) {
    assert(fd == 17);
    if (++f.calls == f.fail_at) { errno = EIO; return -1; }
    if (request == CONTROL) {
        struct control *c = arg;
        if (c->type == 0x80 && c->request == 6) {
            assert(c->length == 18 && !f.claimed);
            uint8_t bytes[18] = {18, 1}; bytes[8] = 0x73; bytes[9] = 0x2b; bytes[10] = f.wrong_device ? 0x2c : 0x2d;
            memcpy(c->data, bytes, 18); return 18;
        }
        if (c->type == 0x81 && c->request == 10) { assert(f.claimed); *(uint8_t *)c->data = (uint8_t)f.preexisting_alt; return 1; }
        assert(c->type == 0x22 && c->request == 1 && c->value == 0x100 && c->index == 0x82 && c->length == 3);
        assert(f.claimed && f.alt_one && !memcmp(c->data, "\x44\xac\0", 3)); return 3;
    }
    if (request == CLAIM) {
        if (f.busy) { errno = EBUSY; return -1; }
        ++f.claimed; return 0;
    }
    if (request == SET_INTERFACE) {
        struct interface *s = arg; assert(s->number == 0 && f.claimed);
        if (s->alternate) ++f.alt_one; else ++f.alt_zero;
        return 0;
    }
    if (request == RELEASE) { assert(f.claimed); ++f.released; return 0; }
    if (request == DISCARD) { ((struct urb *)arg)->status = -ECONNRESET; return 0; }
    if (request == SUBMIT) {
        struct urb *u = arg;
        assert(f.write - f.read < 128);
        assert(u->packets == PACKETS && u->type == 0 && u->flags == 2 && !u->status);
        /* The kernel takes a block of its own for each group: one page is always to be had, two in a row are not. */
        const struct slot *own = u->context;
        const struct iso *wanted = (const struct iso *)(u + 1);
        int total = 0;
        for (unsigned i = 0; i < PACKETS; ++i) { total += (int)wanted[i].length; assert(u->endpoint != 0x82 || wanted[i].length >= 16 * IN_BYTES); }
        assert(total == u->buffer_length && u->buffer == own->data && (size_t)total <= sizeof own->data);
        assert(total <= 4096);
        if (u->endpoint == 1 && (unsigned)total > f.longest_output) f.longest_output = (unsigned)total;
        if (u->endpoint == 1 && (f.verify_pcm || f.verify_generation)) {
            const uint8_t *data = u->buffer;
            for (unsigned frame = 0; frame < (unsigned)u->buffer_length / OUT_BYTES; ++frame) {
                for (unsigned ch = 0; ch < 12; ++ch)
                    if (ch < 4 || ch > 7) assert(unpack(data + frame * OUT_BYTES + ch * 3) == 0);
                for (unsigned d = 0; d < 2; ++d) {
                    int32_t value = unpack(data + frame * OUT_BYTES + (4 + 2*d) * 3);
                    assert(value == unpack(data + frame * OUT_BYTES + (5 + 2*d) * 3));
                    if (value) {
                        if (f.verify_generation) assert(value == (int32_t)((struct slot *)u->context)->deck[d].generation);
                        else assert(value == (d ? -(int32_t)++f.observed[d] : (int32_t)++f.observed[d]));
                    }
                }
            }
        }
        f.pending[f.write++ % 128] = u; return 0;
    }
    assert(request == REAP);
    if (load32(&hang_reap)) {
        store32(&entered_reap, 1);
        while (load32(&hang_reap)) { struct timespec delay = {0, 1000000}; nanosleep(&delay, NULL); }
    }
    if (f.disconnect) { errno = ENODEV; return -1; }
    if (f.freeze || f.read == f.write) { errno = EAGAIN; return -1; }
    struct urb *u = f.pending[f.read++ % 128];
    if (f.bad_order && u->endpoint == 1) ((struct slot *)u->context)->sequence += 1;
    struct iso *iso = (struct iso *)(u + 1);
    if (u->endpoint == 0x82 && !u->status) for (unsigned i = 0; i < PACKETS; ++i) {
        iso[i].actual_length = (f.fast_clock ? 14 : f.input_packet++ % 40 ? 11 : 12) * IN_BYTES;
        if (f.malformed_input) iso[i].actual_length += 1;
    }
    *(void **)arg = u;
    f.time += 100;
    return 0;
}
static const struct io_ops fake_io = {fake_open, fake_request, fake_wait, fake_close, fake_now};
static xz_usb_transport *fixture(void) {
    memset(&f, 0, sizeof(f)); f.time = 1000000;
    xz_usb_transport *t = allocate_transport(&fake_io); assert(t);
    t->fade_limit = 0; /* these tests check queue and generation identity, sample for sample; test_jump_fade turns it on */
    return t;
}
/* open_with_io for the threaded queue-identity tests: every sample on the wire must be one that was submitted, so the
   fades are off, and are switched off before the pump runs (it reads the limit). */
static xz_usb_result open_unfaded(xz_usb_transport **out) {
    xz_usb_transport *t = allocate_transport(&fake_io); assert(t);
    t->fade_limit = 0;
    xz_usb_result result = setup(t, "fake"); assert(result == XZ_USB_OK);
    assert(!pthread_create(&t->worker, NULL, worker, t)); t->threaded = 1; *out = t;
    return result;
}
static void dispose(xz_usb_transport *t) {
    restore(t); pthread_mutex_destroy(&t->snapshot_lock); free(t);
}
static void step(xz_usb_transport *t, unsigned n) { for (unsigned i = 0; i < n; ++i) assert(service(t)); }
static void constant(float *pcm, unsigned frames, float value) { for (unsigned i = 0; i < frames * 2; ++i) pcm[i] = value; }
static void test_packing_and_backpressure(void) {
    xz_usb_transport *t = fixture(); store32(&t->state, XZ_USB_RUNNING);
    float pcm[512]; constant(pcm, 256, .5f);
    pcm[0] = -2; pcm[1] = 2;
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 256, 900) == XZ_USB_OK);
    assert(unpack(t->queue[0].block[0].pcm) == -8388608);
    assert(unpack(t->queue[0].block[0].pcm + 3) == 8388607);
    pcm[0] = NAN;
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 256, 901) == XZ_USB_INVALID);
    pcm[0] = .5f;
    for (unsigned n = 1; n < BLOCKS; ++n) assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 256, n) == XZ_USB_OK);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 256, 0) == XZ_USB_AGAIN);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_4, 1, pcm, 256, 42) == XZ_USB_OK);
    assert(xz_usb_transport_submit(t, (xz_usb_deck)1, 1, pcm, 256, 0) == XZ_USB_INVALID);
    uint32_t generation;
    store32(&t->queue[0].producer, 1);
    assert(xz_usb_transport_flush(t, XZ_USB_DECK_3, &generation) == XZ_USB_BUSY);
    store32(&t->queue[0].producer, 0);
    dispose(t);
}
/* A mixer whose packets are the longest that are followed: the answer is longer than the group that came in. */
static void test_longest_packets(void) {
    xz_usb_transport *t = fixture();
    assert(setup(t, "fake") == XZ_USB_OK);
    step(t, 200);
    assert(f.longest_output == (PACKETS * 11 + 1) * OUT_BYTES); /* the usual 11 frames, and 12 now and then */
    f.fast_clock = 1; step(t, 200);
    assert(f.longest_output == PACKETS * 14 * OUT_BYTES);
    dispose(t);
}
static void test_flush_and_future_generation(void) {
    xz_usb_transport *t = fixture(); store32(&t->state, XZ_USB_RUNNING);
    float pcm[512]; constant(pcm, 256, .5f);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 256, 1000) == XZ_USB_OK);
    struct slot *s = &t->output[0];
    prepare(t, s, 0, 1);
    assert(t->queue[0].offset > 0 && t->queue[0].offset < 256);
    uint32_t generation;
    assert(xz_usb_transport_flush(t, XZ_USB_DECK_3, &generation) == XZ_USB_OK && generation == 2);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 256, 1000) == XZ_USB_STALE);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 2, pcm, 1, 2000) == XZ_USB_OK);
    assert(xz_usb_transport_flush(t, XZ_USB_DECK_3, &generation) == XZ_USB_OK && generation == 3);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 3, pcm, 1, 3000) == XZ_USB_OK);
    uint8_t wire[OUT_BYTES * 12] = {0};
    struct contribution old = {.generation=2};
    take_frames(t, 0, &old, wire, 12,0);
    assert(old.frames == 1 && old.source_after == 2000);
    assert(load32(&t->queue[0].read) == 2); /* future block remains queued */
    prepare(t, s, 0, 1);
    assert(s->deck[0].generation == 3 && s->deck[0].frames == 1 && s->deck[0].source_after == 3000);
    assert(load32(&t->queue[0].read) == 3 && t->queue[0].offset == 0);
    dispose(t);
}
static void test_cursor_wrap(void) {
    xz_usb_transport *t = fixture(); store32(&t->state, XZ_USB_RUNNING);
    store32(&t->queue[0].read, UINT32_MAX); store32(&t->queue[0].write, UINT32_MAX);
    float pcm[2] = {.25f, -.25f};
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 1, UINT64_MAX) == XZ_USB_OK);
    prepare(t, &t->output[0], 0, 1);
    assert(load32(&t->queue[0].read) == 0 && load32(&t->queue[0].write) == 0);
    assert(t->output[0].deck[0].source_after == UINT64_MAX);
    dispose(t);
}
static void test_setup_rollback(void) {
    for (unsigned failure = 1; failure <= 37; ++failure) {
        xz_usb_transport *t = fixture(); f.fail_at = failure;
        assert(setup(t, "fake") != XZ_USB_OK);
        restore(t);
        assert(f.opened == 1 && f.closed == 1);
        if (f.claimed) assert(f.released == 1);
        if (failure >= 4) assert(f.alt_zero == (failure >= 4));
        assert(f.read == f.write);
        dispose(t);
    }
    xz_usb_transport *t = fixture(); f.preexisting_alt = 1;
    assert(setup(t, "fake") == XZ_USB_BUSY); restore(t);
    assert(!f.alt_one && !f.alt_zero && f.released == 1 && f.closed == 1); dispose(t);
    t = fixture(); f.busy = 1;
    assert(setup(t, "fake") == XZ_USB_BUSY); restore(t);
    assert(!f.released && !f.alt_zero && f.closed == 1); dispose(t);
    t = fixture(); f.wrong_device = 1;
    assert(setup(t, "fake") == XZ_USB_WRONG_DEVICE); restore(t);
    assert(!f.claimed && f.closed == 1); dispose(t);
}
static void test_clock_position_and_failure(void) {
    xz_usb_transport *t = fixture(); assert(setup(t, "fake") == XZ_USB_OK);
    assert(f.write == 32 && f.claimed && f.alt_one);
    step(t, 32); assert(load32(&t->state) == XZ_USB_RUNNING);
    assert(t->live.deck[0].completed_frames == 0 && t->live.wire_completed_frames > 0);
    float pcm[512]; constant(pcm, 256, .25f);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 256, 48000) == XZ_USB_OK);
    step(t, 8); assert(t->live.deck[0].staged_frames == 256 && t->live.deck[0].completed_frames == 0);
    assert(t->live.deck[0].source_after_staged == 48000 && t->live.deck[0].source_valid == 1);
    uint64_t boundary = t->live.wire_submitted_frames; uint32_t generation;
    assert(xz_usb_transport_flush(t, XZ_USB_DECK_3, &generation) == XZ_USB_OK);
    step(t, 2);
    assert(t->live.deck[0].applied_generation == 2 && t->live.deck[0].prior_audio_through_wire_frame == boundary);
    step(t, 64); assert(t->live.deck[0].completed_frames == 0 && t->live.deck[0].source_valid == 0);
    assert(t->live.wire_completed_frames >= boundary && t->live.feedback_replaced == 0);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 2, pcm, 256, 96000) == XZ_USB_OK);
    step(t, 80);
    assert(t->live.deck[0].completed_frames == 256 && t->live.deck[0].source_after_completed == 96000);
    publish(t, 0); xz_usb_position position;
    assert(xz_usb_transport_position(t, &position) == XZ_USB_OK && position.deck[0].completed_frames == 256);
    assert(position.wire_observed_at_us == t->last_output && position.wire_observed_at_us);
    uint64_t stamp=position.wire_observed_at_us;f.time+=10000;
    assert(xz_usb_transport_position(t,&position)==XZ_USB_OK&&position.wire_observed_at_us==stamp);
    pthread_mutex_lock(&t->snapshot_lock);
    assert(xz_usb_transport_position(t, &position) == XZ_USB_AGAIN && position.state == XZ_USB_RUNNING);
    publish(t, 0); /* writer also never waits for this lock */
    pthread_mutex_unlock(&t->snapshot_lock);
    f.disconnect = 1; assert(!service(t) && load32(&t->state) == XZ_USB_FAULTED);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_4, 1, pcm, 256, 0) == XZ_USB_STOPPED);
    dispose(t); assert(f.alt_zero == 1 && f.released == 1 && f.closed == 1);
    t = fixture(); assert(setup(t, "fake") == XZ_USB_OK); f.malformed_input = 1;
    assert(!service(t) && load32(&t->fault) == XZ_USB_IO); dispose(t);
    t = fixture(); assert(setup(t, "fake") == XZ_USB_OK); f.freeze = 1;
    for (unsigned i = 0; i < 21; ++i) assert(service(t));
    assert(!service(t) && load32(&t->fault) == XZ_USB_TIMEOUT); dispose(t);
    /* The thread was away for 150 ms and the device was not: its packets are waiting, the route lives on, and the time
       beyond the 16 ms that were queued is told. */
    t = fixture(); assert(setup(t, "fake") == XZ_USB_OK); step(t, 40);
    assert(load32(&t->state) == XZ_USB_RUNNING && !t->live.wire_idle_us);
    f.time += 16000; assert(service(t) && t->live.wire_idle_us <= 100); f.time += 150000;
    uint64_t before = t->live.wire_idle_us;
    step(t, 200); assert(load32(&t->state) == XZ_USB_RUNNING);
    assert(t->live.wire_idle_us - before >= 133000 && t->live.wire_idle_us - before <= 135000); dispose(t);
    t = fixture(); assert(setup(t, "fake") == XZ_USB_OK); f.bad_order = 1;
    assert(service(t)); assert(!service(t)); dispose(t);
}
static void test_threaded_stream(void) {
    memset(&f, 0, sizeof(f)); f.time = 1000000; f.verify_pcm = 1;
    xz_usb_transport *t = NULL;
    assert(open_unfaded(&t) == XZ_USB_OK && t);
    unsigned sent[2] = {0}; const unsigned total = 1000 * XZ_USB_BLOCK_FRAMES;
    uint64_t deadline = monotonic_us() + 10000000;
    while ((sent[0] < total || sent[1] < total) && monotonic_us() < deadline) {
        for (unsigned d = 0; d < 2; ++d) if (sent[d] < total) {
            float pcm[512];
            for (unsigned n = 0; n < 256; ++n) pcm[2*n] = pcm[2*n+1] = (d ? -1.0f : 1.0f) * (float)(sent[d] + n + 1) / 8388608.0f;
            xz_usb_result result = xz_usb_transport_submit(t, d ? XZ_USB_DECK_4 : XZ_USB_DECK_3, 1, pcm, 256, sent[d] + 256);
            if (result == XZ_USB_OK) sent[d] += 256;
            else assert(result == XZ_USB_AGAIN);
        }
        sched_yield();
    }
    assert(sent[0] == total && sent[1] == total);
    xz_usb_position p;
    do {
        xz_usb_result result = xz_usb_transport_position(t, &p);
        if (result == XZ_USB_OK && p.deck[0].completed_frames == total && p.deck[1].completed_frames == total) break;
        assert(p.state == XZ_USB_RUNNING || p.state == XZ_USB_STARTING);
        sched_yield();
    } while (monotonic_us() < deadline);
    assert(p.deck[0].completed_frames == total && p.deck[1].completed_frames == total);
    assert(xz_usb_transport_close(&t) == XZ_USB_OK && !t);
    assert(f.observed[0] == total && f.observed[1] == total && f.closed == 1 && f.alt_zero == 1 && f.released == 1);
    assert(xz_usb_transport_close(&t) == XZ_USB_OK);
}
static void *racing_producer(void *arg) {
    xz_usb_transport *t = arg;
    while (!load32(&producer_done)) {
        unsigned generation = load32(&t->queue[0].generation);
        float pcm[512]; constant(pcm, 256, (float)generation / 8388608.0f);
        xz_usb_result result = xz_usb_transport_submit(t, XZ_USB_DECK_3, generation, pcm, 256, generation);
        assert(result == XZ_USB_OK || result == XZ_USB_AGAIN || result == XZ_USB_BUSY || result == XZ_USB_STALE);
        sched_yield();
    }
    return NULL;
}
static void test_concurrent_seek(void) {
    memset(&f, 0, sizeof(f)); f.time = 1000000; f.verify_generation = 1;
    xz_usb_transport *t = NULL;
    assert(open_unfaded(&t) == XZ_USB_OK);
    store32(&producer_done, 0); pthread_t producer;
    assert(!pthread_create(&producer, NULL, racing_producer, t));
    uint32_t generation = 1;
    for (unsigned i = 0; i < 2000; ) {
        xz_usb_result result = xz_usb_transport_flush(t, XZ_USB_DECK_3, &generation);
        if (result == XZ_USB_OK) ++i;
        else assert(result == XZ_USB_BUSY);
        sched_yield();
    }
    assert(generation == 2001);
    store32(&producer_done, 1); assert(!pthread_join(producer, NULL));
    assert(xz_usb_transport_close(&t) == XZ_USB_OK && !t);
}
static void test_close_timeout_retains_worker(void) {
    memset(&f, 0, sizeof(f)); f.time = 1000000;
    store32(&hang_reap, 1); store32(&entered_reap, 0);
    xz_usb_transport *t = NULL;
    assert(open_unfaded(&t) == XZ_USB_OK);
    uint64_t deadline = monotonic_us() + 3000000;
    while (!load32(&entered_reap) && monotonic_us() < deadline) sched_yield();
    assert(load32(&entered_reap));
    assert(xz_usb_transport_close(&t) == XZ_USB_TIMEOUT && t);
    assert(!f.closed && !f.alt_zero && !f.released);
    store32(&hang_reap, 0);
    assert(xz_usb_transport_close(&t) == XZ_USB_OK && !t);
    assert(f.closed == 1 && f.alt_zero == 1 && f.released == 1);
}
static void test_atomic_verify_slot(const struct slot *s,unsigned d,int32_t value) {
 unsigned frames=(unsigned)s->u.buffer_length/OUT_BYTES;
 for(unsigned i=0;i<frames;i++)for(unsigned ch=0;ch<12;ch++) {
  int32_t got=unpack(s->data+i*OUT_BYTES+ch*3);
  if(ch==4+2*d||ch==5+2*d)assert(got==value);
  else if(ch<4||ch>7)assert(!got);
 }
}

void test_atomic_packing_and_first_block(void) {
 xz_usb_transport *t=fixture();store32(&t->state,XZ_USB_RUNNING);
 float pcm[512];constant(pcm,256,.25f);uint32_t gen=999;
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,1234,&gen)==XZ_USB_OK&&gen==2);
 assert(load32(&t->queue[0].generation)==2&&load32(&t->queue[0].write)==1);
 struct slot *s=&t->output[0];prepare(t,s,0,1);assert(s->deck[0].generation==2&&s->deck[0].frames==(unsigned)s->u.buffer_length/OUT_BYTES);test_atomic_verify_slot(s,0,2097152);
 assert(load32(&t->queue[1].generation)==1&&load32(&t->queue[1].write)==0);
 dispose(t);
}
void test_atomic_failures_and_full(void) {
 xz_usb_transport *t=fixture();float pcm[512];constant(pcm,256,.25f);uint32_t out=777;
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,256,&out)==XZ_USB_AGAIN&&out==777);
 store32(&t->state,XZ_USB_RUNNING);store32(&t->queue[0].producer,1);
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,256,&out)==XZ_USB_BUSY&&out==777);
 store32(&t->queue[0].producer,0);
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,2,pcm,256,256,&out)==XZ_USB_STALE&&out==777);
 pcm[8]=NAN;assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,256,&out)==XZ_USB_INVALID&&out==777);pcm[8]=.25f;
 assert(load32(&t->queue[0].generation)==1&&load32(&t->queue[0].write)==0);
 dispose(t);
}
void test_atomic_full_queue_retry(void) {
 xz_usb_transport *t=fixture();store32(&t->state,XZ_USB_RUNNING);float pcm[512];constant(pcm,256,.25f);uint32_t out=777;
 for(unsigned i=0;i<BLOCKS;i++)assert(xz_usb_transport_submit(t,XZ_USB_DECK_3,1,pcm,256,256)==XZ_USB_OK);
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,9999,&out)==XZ_USB_AGAIN&&out==777);
 assert(load32(&t->queue[0].generation)==1&&load32(&t->queue[0].write)==32);
 for(unsigned i=0;i<3;i++)prepare(t,&t->output[0],0,1);
 constant(pcm,256,.5f);assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,9999,&out)==XZ_USB_OK&&out==2);
 prepare(t,&t->output[0],0,1);test_atomic_verify_slot(&t->output[0],0,4194304);assert(t->output[0].deck[0].frames==(unsigned)t->output[0].u.buffer_length/OUT_BYTES);
 dispose(t);
}
void test_atomic_wrap_cancel_and_loss(void) {
 xz_usb_transport *t=fixture();store32(&t->state,XZ_USB_RUNNING);float pcm[512];constant(pcm,256,.25f);uint32_t gen=0;
 store32(&t->queue[0].read,UINT32_MAX);store32(&t->queue[0].write,UINT32_MAX);
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,256,&gen)==XZ_USB_OK&&gen==2&&load32(&t->queue[0].write)==0);
 assert(xz_usb_transport_flush(t,XZ_USB_DECK_3,&gen)==XZ_USB_OK&&gen==3);
 constant(pcm,256,.5f);assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,3,pcm,256,512,&gen)==XZ_USB_OK&&gen==4);
 prepare(t,&t->output[0],0,1);test_atomic_verify_slot(&t->output[0],0,4194304);
 store32(&t->state,XZ_USB_FAULTED);unsigned write=load32(&t->queue[0].write);uint32_t out=777;
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,4,pcm,256,512,&out)==XZ_USB_STOPPED&&out==777&&load32(&t->queue[0].write)==write);
 store32(&t->state,XZ_USB_RUNNING);store32(&t->queue[0].generation,UINT32_MAX);
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,UINT32_MAX,pcm,256,512,&out)==XZ_USB_INVALID&&out==777);
 dispose(t);
}
void test_atomic_old_generation_in_progress(void) {
 xz_usb_transport *t=fixture();store32(&t->state,XZ_USB_RUNNING);float pcm[512];constant(pcm,256,.25f);uint32_t gen;
 assert(xz_usb_transport_submit(t,XZ_USB_DECK_3,1,pcm,256,256)==XZ_USB_OK);
 struct contribution old={.generation=1};uint8_t wire[OUT_BYTES*512]={0};take_frames(t,0,&old,wire,11,0);assert(old.frames==11);
 constant(pcm,256,.5f);assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,1000,&gen)==XZ_USB_OK);
 take_frames(t,0,&old,wire+11*OUT_BYTES,300,11);assert(old.frames==256&&load32(&t->queue[0].read)==1);
 assert(t->queue[0].block[1].generation==2&&t->queue[0].offset==0);
 for(unsigned i=0;i<256;i++)assert(unpack(wire+i*OUT_BYTES+12)==2097152);
 prepare(t,&t->output[0],0,1);test_atomic_verify_slot(&t->output[0],0,4194304);assert(t->live.deck[0].applied_generation==2);
 dispose(t);
}
void test_atomic_completed_prefix_and_other_deck(void) {
 xz_usb_transport *t=fixture();assert(setup(t,"fake")==XZ_USB_OK);step(t,32);
 float pcm[512];constant(pcm,256,.25f);
 assert(xz_usb_transport_submit(t,XZ_USB_DECK_3,1,pcm,256,1000)==XZ_USB_OK);
 assert(xz_usb_transport_submit(t,XZ_USB_DECK_4,1,pcm,256,2000)==XZ_USB_OK);step(t,8);
 uint64_t boundary=t->live.wire_submitted_frames;uint32_t gen=0;constant(pcm,256,.5f);
 assert(xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,1,pcm,256,9999,&gen)==XZ_USB_OK&&gen==2);
 step(t,2);assert(t->live.deck[0].applied_generation==2&&t->live.deck[0].completed_frames==0);
 assert(t->live.deck[0].prior_audio_through_wire_frame==boundary);
 step(t,80);assert(t->live.deck[0].staged_frames==256&&t->live.deck[0].completed_frames==256);
 assert(t->live.deck[0].source_after_completed==9999&&t->live.deck[0].source_valid==3);
 assert(t->live.deck[1].applied_generation==1&&t->live.deck[1].completed_frames==256&&t->live.deck[1].source_after_completed==2000);
 assert(t->live.deck[0].underrun_frames>0); /* Producer stopped: silence counters remain honest. */
 dispose(t);
}
void test_atomic_concurrent_transitions(void) {
 memset(&f,0,sizeof f);f.time=1000000;f.verify_generation=1;xz_usb_transport *t=NULL;
 assert(open_unfaded(&t)==XZ_USB_OK);
 store32(&producer_done,0);pthread_t producer;assert(!pthread_create(&producer,NULL,racing_producer,t));
 uint32_t generation=1;unsigned again=0,busy=0;
 for(unsigned i=0;i<2000;) {
  float pcm[512];constant(pcm,256,(float)(generation+1)/8388608.0f);uint32_t next=777;
  xz_usb_result r=xz_usb_transport_flush_and_submit(t,XZ_USB_DECK_3,generation,pcm,256,generation+1,&next);
  if(r==XZ_USB_OK){generation=next;i++;}else{assert(next==777);assert(r==XZ_USB_AGAIN||r==XZ_USB_BUSY);if(r==XZ_USB_AGAIN)again++;else busy++;sched_yield();}
  xz_usb_position pos;if(xz_usb_transport_position(t,&pos)==XZ_USB_OK){assert(pos.deck[0].completed_frames<=pos.deck[0].staged_frames);assert(pos.deck[0].staged_frames<=pos.wire_submitted_frames);}
 }
 store32(&producer_done,1);assert(!pthread_join(producer,NULL));assert(xz_usb_transport_close(&t)==XZ_USB_OK&&!t);
 printf("{\"case\":\"concurrent_2000_atomic_transitions\",\"generation\":%u,\"again\":%u,\"busy\":%u}\n",generation,again,busy);
}

static void test_exact_source_coordinates(void){
 xz_usb_transport *t=fixture();t->fd=17;store32(&t->state,XZ_USB_RUNNING);
 t->last_input=t->last_output=f.time;t->live.wire_submitted_frames=t->live.wire_completed_frames=10000;
 float pcm[512];constant(pcm,256,.25f);
 assert(xz_usb_transport_submit(t,XZ_USB_DECK_3,1,pcm,17,1000)==XZ_USB_OK);
 assert(xz_usb_transport_submit(t,XZ_USB_DECK_3,1,pcm,29,2000)==XZ_USB_OK);
 assert(xz_usb_transport_submit(t,XZ_USB_DECK_3,1,pcm,256,9000)==XZ_USB_OK);
 assert(xz_usb_transport_submit(t,XZ_USB_DECK_4,1,pcm,11,3000)==XZ_USB_OK);
 assert(xz_usb_transport_submit(t,XZ_USB_DECK_4,1,pcm,19,4000)==XZ_USB_OK);
 struct slot *s=&t->output[0];s->clock_generation=1;
 for(unsigned i=0;i<PACKETS;i++)s->clock[i]=i%2?14:8;
 prepare(t,s,0,1);
 assert(s->deck[0].frames>46&&s->deck[0].source_frames==46&&s->deck[0].source_wire_frame==10046);
 assert(s->deck[1].frames==30&&s->deck[1].source_frames==30&&s->deck[1].source_wire_frame==10030);
 assert(submit_slot(t,s,0));
 assert(t->live.deck[0].source_staged_output_frames==46&&t->live.deck[0].source_staged_wire_frame==10046);
 assert(!t->live.deck[0].source_completed_output_frames);
 step(t,1);
 assert(t->live.deck[0].source_after_completed==2000&&t->live.deck[0].source_completed_output_frames==46);
 assert(t->live.deck[0].source_completed_wire_frame==10046&&t->live.wire_completed_frames>10046);
 assert(t->live.deck[1].source_after_completed==4000&&t->live.deck[1].source_completed_output_frames==30);
 assert(t->live.deck[1].source_completed_wire_frame==10030);
 /* Silence may advance wire time, but never retimestamps the last tagged source boundary. */
 step(t,8);uint64_t final_tag=t->live.deck[0].source_after_completed;
 uint64_t final_wire=t->live.deck[0].source_completed_wire_frame;
 step(t,8);assert(t->live.deck[0].source_after_completed==final_tag&&t->live.deck[0].source_completed_wire_frame==final_wire);
 assert(t->live.wire_completed_frames>final_wire);
 uint32_t next;assert(xz_usb_transport_flush(t,XZ_USB_DECK_3,&next)==XZ_USB_OK);
 step(t,1);assert(t->live.deck[0].applied_generation==next&&!t->live.deck[0].source_valid&&!t->live.deck[0].source_completed_wire_frame);
 dispose(t);
 puts("PASS exact source-tag wire/output coordinates: variable packets, partial block, both decks, underrun and generation reset");
}
/* A jump on a playing deck: generation 1 sounds (a 1 kHz sine), the deck flushes and queues generation 2 (the same
   sine half a period on, the worst cut). The largest sample step across the switch against the sine's own largest
   step; with the fade the switch adds none, and 64 frames later the new audio is exact. Also the pump's cost. */
static void sine(float *pcm, unsigned frames, double phase) {
    for (unsigned i = 0; i < frames; ++i) pcm[2 * i] = pcm[2 * i + 1] = (float)(.5 * sin(phase + 6.283185307179586 * 1000. * i / 44100.));
}
static double jump_step(int *exact_after, unsigned fade) {
    xz_usb_transport *t = fixture(); store32(&t->state, XZ_USB_RUNNING); t->fade_limit = fade;
    float a[512], b[512]; sine(a, 256, 0.); sine(b, 256, 3.141592653589793 + 6.283185307179586 * 1000. * 100. / 44100.);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, a, 256, 256) == XZ_USB_OK);
    static uint8_t wire[OUT_BYTES * 512]; memset(wire, 0, sizeof wire);
    struct contribution c1 = {.generation = 1}; take_frames(t, 0, &c1, wire, 100, 0); assert(c1.frames == 100);
    uint32_t gen; assert(xz_usb_transport_flush(t, XZ_USB_DECK_3, &gen) == XZ_USB_OK && gen == 2);
    assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 2, b, 256, 512) == XZ_USB_OK);
    struct contribution c2 = {.generation = 2}; take_frames(t, 0, &c2, wire + 100 * OUT_BYTES, 200, 100); assert(c2.frames == 200);
    double worst = 0, normal = 0; int32_t prev = unpack(wire + 12);
    for (unsigned i = 1; i < 300; ++i) {
        int32_t v = unpack(wire + i * OUT_BYTES + 12); double step = fabs((double)v - prev) / 8388608.; prev = v;
        if (i >= 98 && i <= 102) { if (step > worst) worst = step; } else if (step > normal) normal = step;
    }
    *exact_after = 1;
    for (unsigned i = 100 + 64; i < 300; ++i) {
        int32_t want = (int32_t)lrintf(b[2 * (i - 100)] * 8388607.f), got = unpack(wire + i * OUT_BYTES + 12);
        if (abs(want - got) > 1) *exact_after = 0;
    }
    dispose(t);
    return worst / normal;
}
static void test_jump_fade(void) {
    int exact, cut_exact; double cut = jump_step(&cut_exact, 0), ratio = jump_step(&exact, FADE_FRAMES);
    printf("JUMP-FADE hard cut: step_at_switch/normal_step=%.2f (%+.1f dB)\n", cut, 20 * log10(cut));
    printf("JUMP-FADE %u-frame fade: step_at_switch/normal_step=%.2f (%+.1f dB) new_audio_exact_after_fade=%d\n", FADE_FRAMES, ratio, 20 * log10(ratio), exact);
    fflush(stdout);
    assert(ratio <= 1.2 && exact);
    /* Cost on the pump: 8 packets of 11 frames, with and without a fade at the switch. */
    xz_usb_transport *t = fixture(); store32(&t->state, XZ_USB_RUNNING);
    t->fade_limit = FADE_FRAMES;
    float a[512]; sine(a, 256, 0.); static uint8_t wire[OUT_BYTES * 512];
    struct timespec t0, t1; double plain = 0, faded = 0; unsigned runs = 20000;
    for (unsigned r = 0; r < runs; ++r) {
        uint32_t gen = load32(&t->queue[0].generation);
        assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, gen, a, 256, 256) == XZ_USB_OK);
        struct contribution c1 = {.generation = gen};
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (unsigned p = 0; p < 8; ++p) take_frames(t, 0, &c1, wire, 11, 0);   /* a steady slot */
        clock_gettime(CLOCK_MONOTONIC, &t1);
        plain += (t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec);
        uint32_t next; assert(xz_usb_transport_flush(t, XZ_USB_DECK_3, &next) == XZ_USB_OK);
        assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, next, a, 256, 512) == XZ_USB_OK);
        struct contribution c2 = {.generation = next};
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (unsigned p = 0; p < 8; ++p) take_frames(t, 0, &c2, wire, 11, 0);   /* the slot after a jump: the fade */
        clock_gettime(CLOCK_MONOTONIC, &t1);
        faded += (t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec);
        take_frames(t, 0, &c2, wire, 256, 0);
    }
    printf("JUMP-FADE cost (host): a steady slot %.0f ns, the slot after a jump (fade) %.0f ns\n", plain / runs, faded / runs);
    dispose(t);
    /* Boundary jumps (0 or <64 unread old frames in queue while sounding) and mid-fade back-to-back jumps must still
       crossfade over 64 frames from the current wire level rather than snapping in 0..k samples. */
    {
        const double normal = .5 * (6.283185307179586 * 1000. / 44100.), top = 1.5707963267948966;
        float b[512];
        for (unsigned left_old = 0; left_old <= 3; left_old += 3) {
            xz_usb_transport *jb = fixture(); store32(&jb->state, XZ_USB_RUNNING); jb->fade_limit = FADE_FRAMES;
            unsigned pulled = 256 - left_old;
            sine(a, 256, top - (6.283185307179586 * 1000. / 44100.) * (pulled - 1));
            assert(xz_usb_transport_submit(jb, XZ_USB_DECK_3, 1, a, 256, 256) == XZ_USB_OK);
            memset(wire, 0, sizeof wire);
            struct contribution c1 = {.generation = 1};
            take_frames(jb, 0, &c1, wire, pulled, 0); assert(c1.frames == pulled);
            sine(b, 256, -top);
            uint32_t gen = 0;
            assert(xz_usb_transport_flush_and_submit(jb, XZ_USB_DECK_3, 1, b, 256, 512, &gen) == XZ_USB_OK && gen == 2);
            struct contribution c2 = {.generation = 2};
            take_frames(jb, 0, &c2, wire + pulled * OUT_BYTES, 200, pulled); assert(c2.frames == 200);
            int32_t prev = unpack(wire + 12); double worst = 0;
            for (unsigned i = 1; i < pulled + 200; ++i) {
                int32_t v = unpack(wire + i * OUT_BYTES + 12);
                double st = fabs((double)v - prev) / 8388608.; prev = v;
                if (st > worst) worst = st;
            }
            assert(worst <= 1.35 * normal);
            for (unsigned i = 64; i < 200; ++i) {
                int32_t want = (int32_t)lrintf(b[2 * i] * 8388608.f), got = unpack(wire + (pulled + i) * OUT_BYTES + 12);
                assert(abs(want - got) <= 2);
            }
            dispose(jb);
        }
        /* Double jump mid-fade (fade_at == 22): second jump fades cleanly from current wire level. */
        xz_usb_transport *dj = fixture(); store32(&dj->state, XZ_USB_RUNNING); dj->fade_limit = FADE_FRAMES;
        sine(a, 256, top - (6.283185307179586 * 1000. / 44100.) * 99);
        assert(xz_usb_transport_submit(dj, XZ_USB_DECK_3, 1, a, 256, 256) == XZ_USB_OK);
        memset(wire, 0, sizeof wire);
        struct contribution d1 = {.generation = 1}; take_frames(dj, 0, &d1, wire, 100, 0);
        sine(b, 256, -top); uint32_t g2 = 0, g3 = 0;
        assert(xz_usb_transport_flush_and_submit(dj, XZ_USB_DECK_3, 1, b, 256, 512, &g2) == XZ_USB_OK && g2 == 2);
        struct contribution d2 = {.generation = 2}; take_frames(dj, 0, &d2, wire + 100 * OUT_BYTES, 22, 100);
        sine(a, 256, top);
        assert(xz_usb_transport_flush_and_submit(dj, XZ_USB_DECK_3, 2, a, 256, 768, &g3) == XZ_USB_OK && g3 == 3);
        struct contribution d3 = {.generation = 3}; take_frames(dj, 0, &d3, wire + 122 * OUT_BYTES, 200, 122);
        int32_t prev = unpack(wire + 12); double worst = 0;
        for (unsigned i = 1; i < 322; ++i) {
            int32_t v = unpack(wire + i * OUT_BYTES + 12);
            double st = fabs((double)v - prev) / 8388608.; prev = v;
            if (st > worst) worst = st;
        }
        assert(worst <= 1.35 * normal);
        dispose(dj);
    }
    puts("PASS jump fade: no step at a generation switch while the old audio sounds, exact new audio after 64 frames");
}
/* Underrun: the queue runs dry while a deck sounds, and is refilled. The wire of both decks is kept as it goes out,
   in packets of 11 frames as the pump takes them. */
struct rig { xz_usb_transport *t; uint8_t wire[OUT_BYTES * 4096]; unsigned at, frames[2]; };
static struct rig rig;
static void rig_open(unsigned fade) {
    memset(&rig, 0, sizeof rig); rig.t = fixture(); store32(&rig.t->state, XZ_USB_RUNNING); rig.t->fade_limit = fade;
}
static void rig_pull(unsigned frames) {
    while (frames) {
        unsigned n = frames < 11 ? frames : 11;
        assert(rig.at + n <= 4096);
        for (unsigned d = 0; d < 2; ++d) {
            struct contribution c = {.generation = load32(&rig.t->queue[d].generation)};
            take_frames(rig.t, d, &c, rig.wire + rig.at * OUT_BYTES, n, rig.at);
            rig.frames[d] += c.frames;
        }
        rig.at += n; frames -= n;
    }
}
static int32_t rig_at(unsigned d, unsigned ch, unsigned frame) { return unpack(rig.wire + frame * OUT_BYTES + (4 + 2 * d + ch) * 3); }
static double rig_step(unsigned from, unsigned to) { /* the largest sample step on DECK 3 between two wire frames */
    double most = 0;
    for (unsigned i = from; i < to; ++i) for (unsigned ch = 0; ch < 2; ++ch) {
        double step = fabs((double)rig_at(0, ch, i) - rig_at(0, ch, i - 1)) / 8388608.;
        if (step > most) most = step;
    }
    return most;
}
#define W1K (6.283185307179586 * 1000. / 44100.)
static void rig_sine(xz_usb_deck deck, uint32_t gen, unsigned frames, double phase) {
    float pcm[512]; sine(pcm, frames, phase);
    assert(xz_usb_transport_submit(rig.t, deck, gen, pcm, frames, 1) == XZ_USB_OK);
}
static void rig_exact(unsigned at, unsigned from, unsigned frames, double phase) { /* wire frame at is frame 0 of the sine */
    float pcm[512]; sine(pcm, frames, phase); uint8_t want[3];
    for (unsigned i = from; i < frames; ++i) for (unsigned ch = 0; ch < 2; ++ch) {
        pack24(want, (int32_t)(pcm[2 * i + ch] * 8388608.f));
        assert(rig_at(0, ch, at + i) == unpack(want));
    }
}
static void test_underrun_ramp(void) {
    const double normal = .5 * W1K, top = 1.5707963267948966;
    double cut[2] = {0};
    /* The worst place for both edges: the audio stops on a crest and comes back on one. The gap begins on a packet
       boundary (nothing in hand to fade), inside a packet, and is shorter or longer than the decay. */
    static const struct { unsigned first, gap; } shape[] = {{220, 300}, {220, 1}, {256, 300}, {256, 64}, {256, 65}, {256, 5}, {256, 30}, {97, 1000}};
    for (unsigned fade = 0; fade <= FADE_FRAMES; fade += FADE_FRAMES)
    for (unsigned k = 0; k < sizeof shape / sizeof *shape; ++k) {
        unsigned first = shape[k].first, gap = shape[k].gap, back = first + gap;
        rig_open(fade);
        rig_sine(XZ_USB_DECK_3, 1, first, top - W1K * (first - 1));
        for (unsigned n = 0; n < 6; ++n) { float pcm[512]; constant(pcm, 256, .125f); assert(xz_usb_transport_submit(rig.t, XZ_USB_DECK_4, 1, pcm, 256, 1) == XZ_USB_OK); }
        rig_pull(back); assert(rig.frames[0] == first); /* the decay is not audio: it is counted as missing */
        rig_sine(XZ_USB_DECK_3, 1, 200, top); rig_pull(200); assert(rig.frames[0] == first + 200);
        double out = rig_step(first, back), in = rig_step(back, back + 70);
        rig_exact(0, 0, first, top - W1K * (first - 1)); /* the audio before the gap is untouched */
        if (!fade) {
            if (gap > 1) { if (out > cut[0]) cut[0] = out; if (in > cut[1]) cut[1] = in; }
            rig_exact(back, 0, 200, top);
        } else {
            assert(out <= normal && in <= 1.25 * normal);
            int32_t level = rig_at(0, 0, first - 1), before = level;
            for (unsigned i = first; i < back; ++i) {
                int32_t v = rig_at(0, 0, i); assert(v == rig_at(0, 1, i) && v <= before && v >= 0);
                unsigned n = i - first; assert(v == (n < 64 ? (int32_t)((int64_t)level * (64 - n) / 65) : 0));
                before = v;
            }
            rig_exact(back, 64, 200, top); /* the audio is itself again after the ramp */
        }
        for (unsigned i = 0; i < rig.at && i < 6 * 256; ++i) assert(rig_at(1, 0, i) == 1048576 && rig_at(1, 1, i) == 1048576);
        for (unsigned i = 0; i < rig.at; ++i) for (unsigned ch = 0; ch < 12; ++ch) if (ch < 4 || ch > 7) assert(!unpack(rig.wire + i * OUT_BYTES + ch * 3));
        dispose(rig.t);
    }
    assert(cut[0] > 6 * normal && cut[1] > 6 * normal); /* without the ramp both edges are clicks: the test can fail */

    /* Dry again inside the ramp back in, and dry inside a jump's fade: from where the wire is, never from old audio. */
    rig_open(FADE_FRAMES);
    rig_sine(XZ_USB_DECK_3, 1, 256, top - W1K * 255); rig_pull(256 + 20);
    rig_sine(XZ_USB_DECK_3, 1, 20, top); rig_pull(20 + 7);
    rig_sine(XZ_USB_DECK_3, 1, 100, -top); rig_pull(100);
    assert(rig_step(1, rig.at) <= 1.25 * normal);
    rig_exact(rig.at - 100, 64, 100, -top); dispose(rig.t);
    rig_open(FADE_FRAMES);
    rig_sine(XZ_USB_DECK_3, 1, 256, top - W1K * 99); rig_pull(100); uint32_t gen;
    float pcm[512]; sine(pcm, 20, -top);
    assert(xz_usb_transport_flush_and_submit(rig.t, XZ_USB_DECK_3, 1, pcm, 20, 1, &gen) == XZ_USB_OK && gen == 2);
    rig_pull(20 + 200); assert(!rig_at(0, 0, rig.at - 1) && !rig.t->queue[0].fade_frames && !rig.t->queue[0].fade_at);
    unsigned back = rig.at; rig_sine(XZ_USB_DECK_3, 2, 200, top); rig_pull(200);
    assert(rig_step(1, rig.at) <= 1.35 * normal); /* the jump's own crossfade of opposite crests is the 1.35 */
    rig_exact(back, 64, 200, top); dispose(rig.t);

    /* The queue ran dry and the deck then jumps: the first block of the new generation ends the same gap. Audio of the
       old generation that arrived too late to sound is not faded from. */
    for (unsigned late = 0; late < 2; ++late) {
        rig_open(FADE_FRAMES);
        rig_sine(XZ_USB_DECK_3, 1, 256, top - W1K * 255); rig_pull(256 + 300);
        if (late) rig_sine(XZ_USB_DECK_3, 1, 256, top);
        sine(pcm, 200, top); back = rig.at;
        assert(xz_usb_transport_flush_and_submit(rig.t, XZ_USB_DECK_3, 1, pcm, 200, 1, &gen) == XZ_USB_OK && gen == 2);
        rig_pull(200); assert(rig_step(1, rig.at) <= 1.25 * normal);
        rig_exact(back, 64, 200, top); dispose(rig.t);
    }

    /* A deck that was stopped: its last sample decays too, and PLAY from silence keeps the attack at the cue point
       sample for sample. A start inside the decay meets it without a step. */
    rig_open(FADE_FRAMES);
    rig_sine(XZ_USB_DECK_3, 1, 256, top - W1K * 99); rig_pull(100);
    assert(xz_usb_transport_flush(rig.t, XZ_USB_DECK_3, &gen) == XZ_USB_OK); rig_pull(300);
    assert(rig_step(1, rig.at) <= normal && !rig_at(0, 0, 100 + 64) && !rig_at(0, 0, rig.at - 1));
    back = rig.at; rig_sine(XZ_USB_DECK_3, gen, 200, top); rig_pull(200); rig_exact(back, 0, 200, top);
    assert(xz_usb_transport_flush(rig.t, XZ_USB_DECK_3, &gen) == XZ_USB_OK); rig_pull(12);
    back = rig.at; rig_sine(XZ_USB_DECK_3, gen, 200, top); rig_pull(200);
    assert(rig_step(back - 12, rig.at) <= 1.25 * normal); rig_exact(back, 64, 200, top); dispose(rig.t);
    rig_open(FADE_FRAMES); rig_pull(50); rig_sine(XZ_USB_DECK_3, 1, 200, top); rig_pull(200); /* the first PLAY */
    rig_exact(50, 0, 200, top); dispose(rig.t);

    /* Full scale: both limits, through a gap and back at the opposite limit, stay inside 24 bits without wrapping. */
    for (int sign = -1; sign <= 1; sign += 2) {
        rig_open(FADE_FRAMES); constant(pcm, 256, (float)sign);
        assert(xz_usb_transport_submit(rig.t, XZ_USB_DECK_3, 1, pcm, 256, 1) == XZ_USB_OK); rig_pull(256 + 3);
        constant(pcm, 256, (float)-sign);
        assert(xz_usb_transport_submit(rig.t, XZ_USB_DECK_3, 1, pcm, 256, 1) == XZ_USB_OK); rig_pull(256);
        for (unsigned i = 1; i < rig.at; ++i) assert(rig_at(0, 0, i) * sign <= rig_at(0, 0, i - 1) * sign);
        assert(rig_step(1, rig.at) <= 2.1 / 65); dispose(rig.t);
    }

    /* Through whole packet groups: the missing frames are still counted, decay included. */
    xz_usb_transport *t = fixture(); assert(setup(t, "fake") == XZ_USB_OK); step(t, 32); t->fade_limit = FADE_FRAMES;
    constant(pcm, 256, .5f); assert(xz_usb_transport_submit(t, XZ_USB_DECK_3, 1, pcm, 256, 1000) == XZ_USB_OK);
    uint64_t sent = t->live.wire_submitted_frames, missing = t->live.deck[0].underrun_frames; step(t, 16);
    assert(t->live.deck[0].staged_frames == 256 && t->live.deck[0].source_after_staged == 1000);
    assert(t->live.deck[0].underrun_frames - missing == t->live.wire_submitted_frames - sent - 256);
    dispose(t);
    printf("UNDERRUN without the ramp: step going out %.2f, coming back %.2f of full scale (the audio's own: %.3f)\n", cut[0], cut[1], normal);
    puts("PASS underrun ramp: 64-frame decay and return at every packet offset and gap length, dry inside a ramp or a jump fade, late old audio, stop/start attack exact, full scale, counters");
}
int main(void) {
    atomic_init(&hang_reap, 0);
    test_jump_fade(); test_underrun_ramp(); atomic_init(&entered_reap, 0); atomic_init(&producer_done, 0);
    test_exact_source_coordinates();
    test_longest_packets();
    test_packing_and_backpressure(); test_flush_and_future_generation(); test_cursor_wrap();
    test_setup_rollback(); test_clock_position_and_failure(); test_threaded_stream();
    test_concurrent_seek(); test_close_timeout_retains_worker();
    xz_usb_transport *t = NULL;
    assert(xz_usb_transport_open("/tmp/not-a-ram-node", &t) == XZ_USB_INVALID && !t);
    test_atomic_packing_and_first_block();test_atomic_failures_and_full();test_atomic_full_queue_retry();
    test_atomic_wrap_cancel_and_loss();test_atomic_old_generation_in_progress();test_atomic_completed_prefix_and_other_deck();test_atomic_concurrent_transitions();
    puts("PASS packing, isolation, queue pressure, generations, wrap, setup rollback, feedback, position, failures, 512000-frame stream, 2000 concurrent seeks, close timeout/retry");
    return 0;
}
