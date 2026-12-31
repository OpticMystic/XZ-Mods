/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* rec_ahead.c against a recorder and a kernel of the test's own, on the tables of the drives it was made for: no cluster
   the recorder takes is searched for through table that was not read first. Built by verify_rec_ahead.py; run in an
   empty folder. */
#undef NDEBUG
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define XZ_REC_AHEAD_NO_RUNTIME
#define XZ_REC_AHEAD_TEST_READS
static long stick_reads, reads_a_piece; /* what the stick has read; how many reads a piece costs it (0: from memory) */
static unsigned preads; static size_t largest;
static long device_reads(void *context);
static ssize_t counted_pread(int fd, void *out, size_t n, off_t at) { preads++; if (n > largest) largest = n; stick_reads += reads_a_piece; return pread(fd, out, n, at); }
#define pread counted_pread
#include "../rec_ahead.c"
#undef pread
static long device_reads(void *context) { (void)context; return stick_reads; }

/* A stick: 32 KiB clusters, a table in memory and in a file as the partition has it, and the kernel's place in it. */
enum { RESERVED = 32 };
static uint32_t *table, clusters, kernel; /* kernel: the entry its next search begins at */
static struct xz_first_fat fat;
static int fd = -1;
static void stick(uint32_t count)
{
    free(table); if (fd >= 0) close(fd);
    clusters = count; table = malloc((size_t)(count + 2) * 4); assert(table);
    for (uint32_t c = 0; c < count + 2; c++) table[c] = 0x0fffffffu;
    fat = (struct xz_first_fat){.sector = 512, .reserved = RESERVED, .fat_sectors = (count + 2) * 4 / 512 + 1, .max_cluster = count + 2, .cluster_bytes = 32768, .data = 0, .has_info = 1};
}
static void room(uint32_t first, uint32_t length) { for (uint32_t c = first; c < first + length; c++) table[c] = 0xf0000000u; } /* free: the top bits are not the entry's */
static void on_disk(void)
{
    fd = open("table", O_RDWR | O_CREAT | O_TRUNC, 0644); assert(fd >= 0);
    assert(pwrite(fd, table, (size_t)(clusters + 2) * 4, RESERVED * 512) == (ssize_t)((size_t)(clusters + 2) * 4));
}
/* The kernel gives the recorder its next cluster: on from its place, round the end, to the first free entry. Returns the
   table sectors it walked that the read-ahead did not hold: what the recorder would have waited for at the stick. */
static uint32_t take(const struct xz_rec_ahead *a)
{
    uint32_t cold = 0, at = kernel, last = 0xffffffffu;
    for (uint32_t looked = 0; looked < clusters; looked++, at = at + 1 >= clusters + 2 ? 2 : at + 1) {
        const uint64_t place = ((uint64_t)at + clusters - a->origin) % clusters; /* one round in these tests */
        if ((place < a->front % clusters || place >= a->read_to - (a->front - a->front % clusters)) && at / 128 != last) { cold++; last = at / 128; }
        if (!(table[at] & 0x0fffffffu)) {
            table[at] = 0x0fffffffu;
            uint32_t entry = table[at];
            assert(pwrite(fd, &entry, 4, RESERVED * 512 + (off_t)at * 4) == 4);
            kernel = at + 1 >= clusters + 2 ? 2 : at + 1;
            return cold;
        }
    }
    assert(!"the stick is full");
    return 0;
}
/* A recording of so many seconds: each half second the recorder takes what it has written (5.4 clusters a second), then
   the read-ahead has its turn, as the unit's thread gives it. Returns the cold sectors of the whole recording. */
enum { A_SECOND = 6, WANT = 600 * A_SECOND, SOON = 45 * A_SECOND, TURN = 1 << 20, MOST = 192 << 20 };
static unsigned hurried, turns_over_budget;
static uint32_t record(struct xz_rec_ahead *a, unsigned seconds, uint32_t *worst)
{
    uint32_t cold = 0;
    *worst = 0;
    for (unsigned half = 0; half < seconds * 2; half++) {
        const uint32_t n = half % 5 == 4 ? 3 : (half % 5) % 2 ? 3 : 2; /* 27 clusters in 5 s */
        for (uint32_t i = 0; i < n; i++) { const uint32_t c = take(a); cold += c; if (c > *worst) *worst = c; }
        xz_rec_ahead_front(a, kernel, n);
        const uint64_t before = a->bytes_new + a->bytes_again;
        if (xz_rec_ahead_urgent(a, SOON)) { hurried++; assert(xz_rec_ahead_step(a, fd, MOST, SOON, MOST, NULL, NULL) >= 0); }
        else {
            assert(xz_rec_ahead_step(a, fd, TURN, WANT, MOST, NULL, NULL) >= 0);
            if (a->bytes_new + a->bytes_again - before > TURN + PIECE) turns_over_budget++;
        }
    }
    return cold;
}
/* The free clusters that really lie in what is held. */
static uint32_t truly_free(const struct xz_rec_ahead *a)
{
    uint32_t n = 0;
    for (uint64_t place = a->front; place < a->read_to; place++) n += !(table[2u + (uint32_t)(((uint64_t)(a->origin - 2u) + place) % clusters)] & 0x0fffffffu);
    return n;
}
int main(void)
{
    struct xz_rec_ahead a;
    uint32_t worst;

    /* The drive of the first fault, as its table was read on a unit: from where the kernel begins 1,827 table sectors of used
       clusters, one free, 3,966 sectors, one, 23,260, one, a used one, then room. REC pressed there with nothing prepared. */
    const uint32_t s1 = 1001 + 1827 * 128, s2 = s1 + 1 + 3966 * 128, s3 = s2 + 1 + 23260 * 128;
    stick(s3 + 2 + 200000); room(s1, 1); room(s2, 1); room(s3, 1); room(s3 + 2, 200000); on_disk();
    kernel = 1001;
    xz_rec_ahead_begin(&a, &fat, kernel);
    /* Before the recorder's first cluster (its turn comes within half a second of REC): in a hurry, through all three
       stretches, in large reads, and no further than 45 s of room. */
    assert(xz_rec_ahead_urgent(&a, SOON));
    assert(xz_rec_ahead_step(&a, fd, MOST, SOON, MOST, NULL, NULL) == 1 && a.stretches == 3 && a.longest == 23260 && largest == PIECE);
    assert(preads <= (a.bytes_new + a.bytes_again) / PIECE + 2 && a.bytes_again <= 1u << 20); /* 128 KiB a read; in a hurry nothing is read twice but a megabyte */
    assert(a.free_ahead >= SOON && a.free_ahead < SOON + PIECE / 4 && a.bytes_new < (uint64_t)(1827 + 3966 + 23260 + 600) * 512 && !a.least_lead);
    hurried = 0;
    assert(!record(&a, 20 * 60, &worst) && !a.late && !hurried && !turns_over_budget); /* twenty minutes: not one sector searched cold */
    assert(a.free_ahead >= WANT - 2 * A_SECOND && a.stretches == 3 && a.bytes_again > a.bytes_new); /* ten minutes ahead all along; what is held is read again */
    /* Without it the same recording: the recorder searches 29,053 sectors itself. */
    stick(s3 + 2 + 200000); room(s1, 1); room(s2, 1); room(s3, 1); room(s3 + 2, 200000); on_disk();
    kernel = 1001; xz_rec_ahead_begin(&a, &fat, kernel);
    { uint32_t cold = 0; for (int i = 0; i < 4; i++) cold += take(&a); assert(cold >= 1827 + 3966 + 23260 && cold <= 1827 + 3966 + 23260 + 8); } /* a sector at each end counts twice */

    /* The drive of the second fault: the first press was made good (17 lone clusters taken), the recording begins in a room of
       623 clusters, two minutes; after it a used stretch of 30,000 table sectors, then room. Nothing is in a hurry: the room is
       more than 45 s, and the stretch is read in the idle turns long before the recorder is there. */
    const uint32_t r1 = 5000, long_used = 30000 * 128, r2 = r1 + 623 + long_used;
    stick(r2 + 300000); room(r1, 623); room(r2, 300000); on_disk();
    kernel = r1; xz_rec_ahead_begin(&a, &fat, kernel);
    assert(xz_rec_ahead_step(&a, fd, MOST, SOON, MOST, NULL, NULL) == 1 && a.bytes_new <= PIECE && !a.stretches); /* its first turn: 45 s, which are at hand */
    hurried = turns_over_budget = 0;
    assert(!record(&a, 12 * 60, &worst) && !a.late && !hurried && !turns_over_budget);
    assert(a.stretches == 1 && a.longest == 30000 && a.least_lead > 80 * A_SECOND && a.least_lead <= 623); /* read to its end with over 80 s to spare */
    assert(kernel > r2 && kernel < r2 + 12 * 60 * A_SECOND);                                          /* and the recording is beyond it */
    /* A megabyte a turn is not enough when the stretch is nearer than its table is long: then it hurries, and still no sector cold. */
    stick(r1 + 300 + long_used + 300000); room(r1, 300); room(r1 + 300 + long_used, 300000); on_disk(); /* 300 clusters: 55 s; 15 MB of table: 7.5 s of turns */
    kernel = r1; xz_rec_ahead_begin(&a, &fat, kernel);
    assert(xz_rec_ahead_step(&a, fd, MOST, SOON, MOST, NULL, NULL) == 1);
    hurried = 0;
    assert(!record(&a, 3 * 60, &worst) && !a.late && a.stretches == 1 && hurried >= 1);
    /* Stock or the mods write to the same stick meanwhile and take clusters before the recorder: the count ahead is put right
       by the second reading, and nothing is searched cold. */
    stick(400000); room(1000, 390000); on_disk();
    kernel = 1000; xz_rec_ahead_begin(&a, &fat, kernel);
    assert(xz_rec_ahead_step(&a, fd, MOST, SOON, MOST, NULL, NULL) == 1 && !record(&a, 60, &worst));
    for (uint32_t c = kernel + 100; c < kernel + 1100; c++) { table[c] = 0x0fffffffu; assert(pwrite(fd, &table[c], 4, RESERVED * 512 + (off_t)c * 4) == 4); }
    assert(!record(&a, 120, &worst) && !a.late && a.free_ahead >= WANT - 2 * A_SECOND);
    for (int i = 0; i < 8; i++) assert(xz_rec_ahead_step(&a, fd, TURN, WANT, MOST, NULL, NULL) == 1); /* the recorder rests: a second reading gets through */
    assert(a.free_ahead == truly_free(&a) && a.free_ahead >= WANT);

    /* An empty stick: ten minutes of entries are read and no stretch is met. A full one: the whole table once, then nothing more. */
    stick(100000); room(2, 100000); on_disk();
    kernel = 2; xz_rec_ahead_begin(&a, &fat, kernel);
    assert(xz_rec_ahead_step(&a, fd, TURN, WANT, MOST, NULL, NULL) == 1 && !a.stretches && a.bytes_new <= PIECE && a.free_ahead >= WANT && !xz_rec_ahead_urgent(&a, SOON));
    stick(100000); on_disk();
    kernel = 500; xz_rec_ahead_begin(&a, &fat, kernel);
    assert(xz_rec_ahead_step(&a, fd, MOST, WANT, MOST, NULL, NULL) == 1 && a.all_read && a.bytes_new == 100000u * 4 && !a.free_ahead && !xz_rec_ahead_urgent(&a, SOON));
    preads = 0; assert(xz_rec_ahead_step(&a, fd, 0, WANT, MOST, NULL, NULL) == 1 && !preads);
    /* Room only before the kernel's place: round the table's end. */
    stick(100000); room(10, 50000); on_disk();
    kernel = 90000; xz_rec_ahead_begin(&a, &fat, kernel);
    assert(xz_rec_ahead_step(&a, fd, MOST, SOON, MOST, NULL, NULL) == 1 && a.free_ahead >= SOON && a.stretches == 1 && a.longest == (100002 - 90000 + 10 - 2) / 128);
    assert(!record(&a, 60, &worst) && !a.late && kernel > 10 && kernel < 1000);
    /* More table ahead than may be held: it stops there, says so, and does not hurry for what it will not read. */
    stick(400000); room(399000, 1000); on_disk();
    kernel = 2; xz_rec_ahead_begin(&a, &fat, kernel);
    assert(xz_rec_ahead_step(&a, fd, MOST, WANT, 256 << 10, NULL, NULL) == 0 && a.capped && a.read_to == (256 << 10) / 4 && !xz_rec_ahead_urgent(&a, SOON));
    /* The recorder is found beyond what was read (a search it made itself): counted, and read on from there. */
    stick(400000); room(1000, 390000); on_disk();
    kernel = 1000; xz_rec_ahead_begin(&a, &fat, kernel);
    assert(xz_rec_ahead_step(&a, fd, TURN, WANT, MOST, NULL, NULL) == 1 && !a.late);
    xz_rec_ahead_front(&a, 300000, 10);
    assert(a.late == 1 && !a.free_ahead && a.read_to == 300000 - 1000 && xz_rec_ahead_step(&a, fd, TURN, WANT, MOST, NULL, NULL) == 1 && a.free_ahead >= WANT);
    /* A piece of the second reading that the stick had to read: counted, for the line. */
    assert(!a.again_from_stick);
    reads_a_piece = 1; assert(xz_rec_ahead_step(&a, fd, PIECE, WANT, MOST, NULL, NULL) == 1 && a.again_from_stick == 1); reads_a_piece = 0;
    /* A table that cannot be read. */
    close(fd); fd = open("/dev/null", O_RDONLY);
    xz_rec_ahead_begin(&a, &fat, 1000); assert(xz_rec_ahead_step(&a, fd, TURN, WANT, MOST, NULL, NULL) == -1);
    puts("PASS no cluster of a recording is searched for through table that was not read ahead: the drives of both faults, an empty and a full one");
    return 0;
}
