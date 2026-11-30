/* The stock Link file service's shared reply cache, modelled from rbp 1.26 (FNS_tkfRpcIncomingData 0x3286c0,
 * FNS_tkfInQueue 0x329d8c, FNS_tkfDeQueue 0x329e0c, FNS_tkfCheckTransportDataCache 0x32a294), run by two service
 * threads the way the player's nfsd and mountd threads run it. Build with AddressSanitizer:
 *   cc -std=gnu11 -g -O1 -pthread -fsanitize=address -DXZ_FNS_GUARD_TEST -I. network/tests/test_fns_guard.c \
 *      network/fns_guard.c -o test_fns_guard
 *   ./test_fns_guard stock    -> ASan reports heap-use-after-free (the request freed while its handler runs)
 *   ./test_fns_guard guarded  -> exit 0 (fns_guard.c's serialiser around the same function)
 * What is modelled: 20 slots; each queue operation takes the queue's own lock (as stock: sem_wait/sem_post inside
 * InQueue, DeQueue and the cache check); a miss on a full cache dequeues the oldest request and frees it and its
 * reply; the request is queued; the handler runs (a MNT is slow, a READ quick); the reply is attached to the request
 * (request->0x28) and sent from it. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void (*xz_fns_guard_wrap_for_test(void (*stock)(void *)))(void *);
void xz_log(const char *m) { (void)m; }
int xz_hook_arm(uint32_t a, const unsigned char e[8], void *r, void **o) { (void)a; (void)e; (void)r; (void)o; return -1; }

struct td { uint32_t xid; int program; struct td *reply; unsigned char *buffer; size_t length; };
#define SLOTS 20
static struct { pthread_mutex_t lock; int head, tail; struct td *slot[SLOTS]; } q = {PTHREAD_MUTEX_INITIALIZER, 0, -1, {0}};
static volatile uint64_t sent;

static int in_queue(struct td *t)
{
    pthread_mutex_lock(&q.lock);
    if (q.head == q.tail) { pthread_mutex_unlock(&q.lock); return 0; }  /* full */
    q.slot[q.head] = t;
    if (q.head >= SLOTS - 1) q.head = 0; else { q.head++; if (q.tail == -1) q.tail = 0; }
    pthread_mutex_unlock(&q.lock);
    return 1;
}
static struct td *de_queue(void)
{
    if (q.tail < 0 || q.tail >= SLOTS) return NULL;
    pthread_mutex_lock(&q.lock);
    struct td *t = q.slot[q.tail];
    q.tail = q.tail + 1 >= SLOTS ? 0 : q.tail + 1;
    pthread_mutex_unlock(&q.lock);
    return t;
}
static struct td *cached(const struct td *t)
{
    struct td *hit = NULL;
    pthread_mutex_lock(&q.lock);
    for (int i = 0; i < SLOTS && !hit; i++)
        if (q.slot[i] && q.slot[i]->xid == t->xid && q.slot[i]->program == t->program) hit = q.slot[i];
    pthread_mutex_unlock(&q.lock);
    return hit;
}
static void free_td(struct td *t) { if (!t) return; free(t->buffer); free(t); }

static void stock_rpc_incoming(void *arg)
{
    struct td *t = arg;
    struct td *hit = cached(t);
    if (hit) {  /* retransmission: resend the cached reply */
        free_td(t);
        if (hit->reply) sent += hit->reply->buffer[0];
        return;
    }
    if (q.head == q.tail) {  /* full (read without the lock, as stock) */
        struct td *old = de_queue();
        if (old) { free_td(old->reply); free_td(old); }
    }
    in_queue(t);
    if (t->program == 5) { struct timespec d = {0, 2000000}; nanosleep(&d, NULL); }  /* MNT: builds the tree */
    struct td *reply = calloc(1, sizeof *reply);
    reply->buffer = malloc(64); reply->buffer[0] = 1; reply->length = 64;
    t->reply = reply;            /* stock: request->0x28 = reply (freed memory if the request was dequeued) */
    sent += t->buffer[0];        /* stock: TransportSendto reads the request's address and the reply */
}

static void (*serve)(void *);
static struct td *request(uint32_t xid, int program)
{
    struct td *t = calloc(1, sizeof *t);
    t->xid = xid; t->program = program; t->buffer = malloc(128); t->buffer[0] = 1; t->length = 128;
    return t;
}
static void *nfsd(void *x) { (void)x; for (uint32_t i = 0; i < 20000; i++) serve(request(0x10000000u + i, 3)); return NULL; }
static void *mountd(void *x) { (void)x; for (uint32_t i = 0; i < 300; i++) serve(request(0x20000000u + i, 5)); return NULL; }

int main(int argc, char **argv)
{
    int guarded = argc > 1 && !strcmp(argv[1], "guarded");
    serve = guarded ? xz_fns_guard_wrap_for_test(stock_rpc_incoming) : stock_rpc_incoming;
    pthread_t a, b;
    pthread_create(&a, NULL, nfsd, NULL); pthread_create(&b, NULL, mountd, NULL);
    pthread_join(a, NULL); pthread_join(b, NULL);
    printf("PASS %s: %llu replies sent, no request freed under its handler\n", guarded ? "guarded" : "stock",
           (unsigned long long)sent);
    return 0;
}
