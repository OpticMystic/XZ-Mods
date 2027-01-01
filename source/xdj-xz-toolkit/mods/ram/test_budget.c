/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error RAM acceptance requires active assertions
#endif
#define _GNU_SOURCE
#include "budget.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static uint64_t free_bytes;
static uint64_t sample(void) { return free_bytes; }
static void empty(void) {
    struct xz_ram_usage u; xz_ram_usage(&u);
    assert(!u.original_pending && !u.original_held && !u.assets_pending && !u.assets_held);
}
static void *contend(void *context) {
    struct xz_ram_ticket *t = context;
    for (unsigned n = 0; n < 1000; ++n) {
        if (xz_ram_reserve(t, XZ_RAM_ORIGINAL, 32u << 20) == XZ_RAM_ADMITTED) {
            xz_ram_publish(t); xz_ram_return(t);
        }
    }
    return NULL;
}
int main(void) {
    xz_ram_free_sampler(sample); free_bytes = UINT64_MAX;
    struct xz_ram_ticket t[5] = {{0}};
    assert(xz_ram_reserve(t, XZ_RAM_ORIGINAL, 0) == XZ_RAM_BAD_SIZE);
    assert(xz_ram_reserve(t, XZ_RAM_ORIGINAL, UINT64_MAX) == XZ_RAM_BAD_SIZE);
    assert(xz_ram_reserve(t, XZ_RAM_ORIGINAL, XZ_RAM_TRACK_LIMIT + 1ull) == XZ_RAM_BAD_SIZE);
    assert(xz_ram_reserve(t, XZ_RAM_ORIGINAL, XZ_RAM_TRACK_LIMIT) == XZ_RAM_ADMITTED);
    assert(xz_ram_reserve(t+1, XZ_RAM_ORIGINAL, XZ_RAM_TRACK_LIMIT-1) == XZ_RAM_ADMITTED);
    assert(xz_ram_reserve(t+2, XZ_RAM_ORIGINAL, 1) == XZ_RAM_FULL);
    xz_ram_publish(t); xz_ram_publish(t+1);
    assert(xz_ram_reserve(t+2, XZ_RAM_ORIGINAL, 1) == XZ_RAM_FULL);
    xz_ram_return(t); xz_ram_return(t+1); empty();
    uint64_t page = xz_ram_round(1);
    free_bytes = XZ_RAM_RESERVE + page - 1;
    assert(xz_ram_reserve(t, XZ_RAM_ORIGINAL, 1) == XZ_RAM_LOW_MEMORY);
    ++free_bytes; assert(xz_ram_reserve(t, XZ_RAM_ORIGINAL, 1) == XZ_RAM_ADMITTED);
    assert(t->bytes == page && xz_ram_reserve(t+1, XZ_RAM_ORIGINAL, 1) == XZ_RAM_LOW_MEMORY);
    xz_ram_return(t); xz_ram_return(t); empty();
    free_bytes = XZ_RAM_RESERVE + XZ_RAM_TOTAL_LIMIT + page - 1;
    assert(xz_ram_reserve(t, XZ_RAM_ASSETS, 1) == XZ_RAM_LOW_MEMORY);
    ++free_bytes; assert(xz_ram_reserve(t, XZ_RAM_ASSETS, 1) == XZ_RAM_ADMITTED);
    assert(xz_ram_reserve(t+1, XZ_RAM_ASSETS, 1) == XZ_RAM_LOW_MEMORY);
    xz_ram_return(t);
    /* Every ordering of the four original owners shares the same allowance. */
    free_bytes = UINT64_MAX;
    for (unsigned a=0;a<4;a++) for(unsigned b=0;b<4;b++) for(unsigned c=0;c<4;c++) for(unsigned d=0;d<4;d++) {
        if(a==b||a==c||a==d||b==c||b==d||c==d)continue;
        unsigned order[]={a,b,c,d};
        for(unsigned i=0;i<4;i++)assert(xz_ram_reserve(t+order[i],XZ_RAM_ORIGINAL,32u<<20)==XZ_RAM_ADMITTED);
        assert(xz_ram_reserve(t+4,XZ_RAM_ORIGINAL,1)==XZ_RAM_FULL);
        for(unsigned i=0;i<4;i++){xz_ram_publish(t+order[i]);xz_ram_return(t+order[i]);}
        empty();
    }
    pthread_t workers[5];
    for(unsigned i=0;i<5;i++)assert(!pthread_create(workers+i,NULL,contend,t+i));
    for(unsigned i=0;i<5;i++)assert(!pthread_join(workers[i],NULL));
    empty(); xz_ram_free_sampler(NULL);
    /* Reclaimable clean Active(file) cache parsing on real XZ 3.0.101 /proc/meminfo layouts and edge cases. */
    assert(xz_ram_droppable_from_meminfo(NULL) == 0);
    assert(xz_ram_droppable_from_meminfo("") == 0);
    /* Real XZ snapshot g4_r161_before (empty decks after soaks): 290,788 kB Active(file), 29,012 kB Inactive(file),
     * 7,792 kB Mapped, 156,048 kB Shmem -> inactive 29,012 + (290,788 - 7,792)/2 = 170,510 kB (~166.5 MiB). */
    const char *xz_idle =
        "MemTotal:        1017092 kB\n"
        "MemFree:          147544 kB\n"
        "Buffers:          169032 kB\n"
        "Cached:           306816 kB\n"
        "Active(file):     290788 kB\n"
        "Inactive(file):    29012 kB\n"
        "Dirty:                 0 kB\n"
        "Writeback:             0 kB\n"
        "Mapped:             7792 kB\n"
        "Shmem:            156048 kB\n";
    assert(xz_ram_droppable_from_meminfo(xz_idle) == (29012ull + (290788ull - 7792ull) / 2ull) * 1024ull);
    /* Real XZ snapshot with two live stem stores mapped: Shmem (393,428 kB) inflates Mapped (217,740 kB) above
     * Active(file) (103,320 kB); code guard caps at 32 MiB (32,768 kB) so clean USB cache still counts. */
    const char *xz_two_stores =
        "MemFree:            9436 kB\n"
        "Active(file):     103320 kB\n"
        "Inactive(file):    99580 kB\n"
        "Dirty:                 0 kB\n"
        "Writeback:             0 kB\n"
        "Mapped:           217740 kB\n"
        "Shmem:            393428 kB\n";
    assert(xz_ram_droppable_from_meminfo(xz_two_stores) == (99580ull + (103320ull - 32768ull) / 2ull) * 1024ull);
    /* Real non-Shmem mapped files (Mapped > Shmem) stay fully protected out of Active(file). */
    const char *heavy_file_mmap =
        "Active(file):     220000 kB\n"
        "Inactive(file):    10000 kB\n"
        "Dirty:                 0 kB\n"
        "Writeback:             0 kB\n"
        "Mapped:           200000 kB\n"
        "Shmem:             10000 kB\n";
    assert(xz_ram_droppable_from_meminfo(heavy_file_mmap) == (10000ull + (220000ull - 190000ull) / 2ull) * 1024ull);
    /* Dirty + Writeback subtracted from both active and inactive; low Active(file) below Mapped adds 0. */
    const char *dirty_write =
        "Active(file):      80000 kB\n"
        "Inactive(file):    30000 kB\n"
        "Dirty:             10000 kB\n"
        "Writeback:          5000 kB\n"
        "Mapped:            20000 kB\n"
        "Shmem:                 0 kB\n";
    assert(xz_ram_droppable_from_meminfo(dirty_write) == (15000ull + (80000ull - 35000ull) / 2ull) * 1024ull);
    const char *low_active =
        "Active(file):      20000 kB\n"
        "Inactive(file):    12000 kB\n"
        "Mapped:            25000 kB\n"
        "Shmem:                 0 kB\n";
    assert(xz_ram_droppable_from_meminfo(low_active) == 12000ull * 1024ull);
    /* Substring keys must not match mid-line or confuse Inactive(file) with Active(file). */
    const char *only_inactive = "Inactive(file):    40000 kB\n";
    assert(xz_ram_droppable_from_meminfo(only_inactive) == 40000ull * 1024ull);
    /* Paused RAM copier (e.g. under remote_fetch_hold()) must not hold xz_ram_track_load_busy() true. */
    assert(!xz_ram_track_load_busy());
    xz_ram_copy_lock(0);
    assert(xz_ram_track_load_busy());
    xz_ram_copy_pause(1);
    assert(!xz_ram_track_load_busy());
    xz_ram_copy_pause(0);
    assert(xz_ram_track_load_busy());
    xz_ram_copy_pause(1);
    assert(!xz_ram_track_load_busy());
    xz_ram_copy_unlock();
    assert(!xz_ram_track_load_busy());
    /* Unlock clears copy_paused so the next copier starts unpaused. */
    xz_ram_copy_lock(0);
    assert(xz_ram_track_load_busy());
    xz_ram_copy_unlock();
    assert(!xz_ram_track_load_busy());
    /* A stock load's window ends when the load is seen to end, never before it was seen. */
    assert(!xz_ram_track_load_window());
    xz_ram_native_loads_settled();
    xz_ram_native_load_begin();
    assert(xz_ram_track_load_window());
    xz_ram_native_loads_settled();                      /* the player has not said "loading" yet */
    assert(xz_ram_track_load_window());
    xz_ram_track_loading_seen();
    assert(xz_ram_track_load_window());
    xz_ram_native_loads_settled();
    assert(!xz_ram_track_load_window() && !xz_ram_track_load_busy());
    xz_ram_track_loading_seen();                        /* loading after all (another record): the window is back */
    assert(xz_ram_track_load_window());
    xz_ram_native_loads_settled();
    assert(!xz_ram_track_load_window());
    xz_ram_native_load_begin();                         /* the other deck: a new load, not ended by the old one */
    assert(xz_ram_track_load_window());
    xz_ram_native_loads_settled();
    assert(xz_ram_track_load_window());
    xz_ram_track_loading_seen(); xz_ram_native_loads_settled();
    assert(!xz_ram_track_load_window());
    xz_ram_track_load_begin();                          /* DECK 3/4: the stock decks' state does not end it */
    xz_ram_track_loading_seen(); xz_ram_native_loads_settled();
    assert(xz_ram_track_load_window());
    xz_ram_track_load_begin();                          /* both decks */
    xz_ram_track_load_end();
    assert(xz_ram_track_load_window() && xz_ram_track_load_busy());
    xz_ram_track_load_end();                            /* over at once, not after six seconds */
    assert(!xz_ram_track_load_window() && !xz_ram_track_load_busy());
    xz_ram_track_load_end();                            /* one too many takes nothing from the next */
    xz_ram_track_load_begin();
    assert(xz_ram_track_load_window());
    xz_ram_track_load_end();
    assert(!xz_ram_track_load_window());
    /* A stock load that was seen loading only while its reader opened is over when it is over. */
    xz_ram_native_load_begin(); xz_ram_track_loading_seen(); xz_ram_native_load_opened();
    assert(xz_ram_track_load_window());
    xz_ram_native_loads_settled();
    assert(!xz_ram_track_load_window());
    xz_ram_native_load_begin(); xz_ram_native_load_opened(); xz_ram_native_loads_settled(); /* never seen: the guess */
    assert(xz_ram_track_load_window());
    /* Asking again after a refusal (budget.h). The tracks' own limit: due only once the track fits, and later looks are
       no refusals; want of memory: due after a wait that doubles. */
    {
        struct xz_ram_ticket a={0}, b={0};
        struct xz_ram_again again={0};
        assert(!xz_ram_again_due(&again));
        assert(xz_ram_reserve(&a,XZ_RAM_ORIGINAL,XZ_RAM_TRACK_LIMIT)==XZ_RAM_ADMITTED&&xz_ram_reserve(&b,XZ_RAM_ORIGINAL,XZ_RAM_TRACK_LIMIT)==XZ_RAM_ADMITTED);
        uint32_t refusals=xz_ram_track_refusals();
        xz_ram_again_refused(&again,1,4096);
        assert(!xz_ram_again_due(&again));
        for(int i=0;i<4;i++){usleep(XZ_RAM_AGAIN_MS*1500u);assert(!xz_ram_again_due(&again));}
        xz_ram_return(&b);
        usleep(XZ_RAM_AGAIN_MS*1500u);assert(xz_ram_again_due(&again));
        xz_ram_return(&a);
        assert(xz_ram_track_refusals()==refusals);
        memset(&again,0,sizeof again);
        xz_ram_again_refused(&again,0,4096);assert(again.wait==XZ_RAM_AGAIN_MS&&!xz_ram_again_due(&again));
        usleep(XZ_RAM_AGAIN_MS*1500u);assert(xz_ram_again_due(&again));
        xz_ram_again_refused(&again,0,4096);assert(again.wait==2u*XZ_RAM_AGAIN_MS);
        usleep(XZ_RAM_AGAIN_MS*1200u);assert(!xz_ram_again_due(&again));
        for(int i=0;i<20;i++)xz_ram_again_refused(&again,0,4096);
        assert(again.wait==XZ_RAM_AGAIN_MS<<8);
        xz_ram_track_refused();assert(xz_ram_track_refusals()==refusals+1u);
    }
    puts("PASS shared original/assets ledger: boundaries, page rounding, 24 deck orders, pending/held, concurrent admission, reclaimable Active(file), copy_pause");
}
