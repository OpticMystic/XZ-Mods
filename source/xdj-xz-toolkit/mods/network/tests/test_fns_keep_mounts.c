/* Stale file handles from another job's UMNT: a model of the stock Link file service's mount records and entry tree,
 * from rbp 1.26, with fns_guard.c's UMNT hook in front of the model's UMNT.
 *   cc -std=gnu11 -g -O1 -fsanitize=address,undefined -DXZ_FNS_GUARD_TEST -I. network/tests/test_fns_keep_mounts.c \
 *      network/fns_guard.c -o test_fns_keep_mounts && ./test_fns_keep_mounts
 * What is modelled (addresses in fns_guard.c):
 *  - MNT adds one record per (export, client address); a MNT from an address already listed adds nothing.
 *  - UMNT removes the caller address's record; when the export's list is then empty the whole entry tree is freed.
 *  - LOOKUP adds an entry (or finds it by name); its handle is the entry's address.
 *  - READ answers 70 (stale) when the export has no record or the handle's entry is not in the tree.
 * The scenario is the stems server's: job A reads a track; job B, from the same address, probes for a name that is
 * not there (MNT, LOOKUP -> NOENT, UMNT). Stock: A's next READ is stale. With the hook: it is not, the reply to B's
 * UMNT is the same, and with the pool low the hook leaves UMNT stock (frees the tree). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void (*xz_fns_keep_mounts_wrap_for_test(void (*stock)(void *), void (*reply)(void *, void *),
                                         const volatile uint32_t *pool))(void *);
int xz_fns_keep_mount(uint32_t pool_size, uint32_t pool_free);
void xz_fns_keep_mounts_switch_file_for_test(const char *path);
extern struct xz_fns_keep_counts { uint32_t kept, released, switched_off; } xz_fns_keep_counts;
void xz_log(const char *m) { (void)m; }
int xz_hook_arm(uint32_t a, const unsigned char e[8], void *r, void **o) { (void)a; (void)e; (void)r; (void)o; return -1; }

enum { NFS_OK = 0, NFSERR_NOENT = 2, NFSERR_STALE = 70 };
struct entry { char name[32]; struct entry *next; };
struct record { uint32_t ip; struct record *next; };
static struct { struct record *records; struct entry *tree; } export_c;   /* one export, as /C/ */
struct request { uint32_t ip; int replied; };
static int stock_umnt_calls;

static void mnt(uint32_t ip)
{
    for (struct record *r = export_c.records; r; r = r->next) if (r->ip == ip) return;
    struct record *r = calloc(1, sizeof *r);
    r->ip = ip; r->next = export_c.records; export_c.records = r;
}
static void free_tree(void)
{
    while (export_c.tree) { struct entry *e = export_c.tree; export_c.tree = e->next; free(e); }
}
static void model_stock_umnt(void *arg)  /* FNS_tkfMountProcedureUmnt */
{
    struct request *q = arg;
    stock_umnt_calls++;
    for (struct record **p = &export_c.records; *p; p = &(*p)->next)
        if ((*p)->ip == q->ip) { struct record *r = *p; *p = r->next; free(r); break; }
    if (!export_c.records) free_tree();  /* FNS_tkfFSUnMount */
    q->replied = 1;                      /* FNS_tkfRpcReplySuccess(request, NULL) */
}
static void model_reply_success(void *request, void *result) { (void)result; ((struct request *)request)->replied = 1; }
static int lookup(const char *name, int exists, uintptr_t *handle)
{
    if (!exists) return NFSERR_NOENT;
    for (struct entry *e = export_c.tree; e; e = e->next)
        if (!strcmp(e->name, name)) { *handle = (uintptr_t)e; return NFS_OK; }
    struct entry *e = calloc(1, sizeof *e);
    snprintf(e->name, sizeof e->name, "%s", name);
    e->next = export_c.tree; export_c.tree = e;
    *handle = (uintptr_t)e;
    return NFS_OK;
}
static int read_file(uintptr_t handle)
{
    if (!export_c.records) return NFSERR_STALE;  /* FNS_tkfLookUpMntPtEntryByfileid skips an unmounted export */
    for (struct entry *e = export_c.tree; e; e = e->next) if ((uintptr_t)e == handle) return NFS_OK;
    return NFSERR_STALE;
}

static int fails;
static void expect(int cond, const char *what)
{
    printf("%s %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) fails++;
}

/* Job A reads; job B (same address) probes a missing name and unmounts; A reads on. Returns A's READ status after. */
static int scenario(void (*umnt)(void *), int *b_replied)
{
    const uint32_t pc = 0xc0a80c75u;  /* both jobs at one address, as OverCue Desktop */
    uintptr_t track = 0, missing = 0;
    mnt(pc);                                      /* job A: MNT, LOOKUP, READ */
    if (lookup("track", 1, &track) != NFS_OK || read_file(track) != NFS_OK) return -1;
    mnt(pc);                                      /* job B: MNT (adds nothing), LOOKUP -> NOENT, UMNT */
    if (lookup("other-export.pdb", 0, &missing) != NFSERR_NOENT) return -1;
    struct request q = {pc, 0};
    umnt(&q);
    *b_replied = q.replied;
    return read_file(track);
}
static void reset(void)
{
    free_tree();
    while (export_c.records) { struct record *r = export_c.records; export_c.records = r->next; free(r); }
    stock_umnt_calls = 0;
}

int main(void)
{
    int replied = 0;
    int stock = scenario(model_stock_umnt, &replied);
    expect(stock == NFSERR_STALE && replied, "stock: another job's UMNT from the same address makes the reader's handle stale (70)");
    reset();

    volatile uint32_t pool[7] = {0, 0, 0, 6291456u, 6120692u, 8300, 98};  /* as read on the unit (pool2.sh) */
    void (*hooked)(void *) = xz_fns_keep_mounts_wrap_for_test(model_stock_umnt, model_reply_success, pool);
    int kept = scenario(hooked, &replied);
    expect(kept == NFS_OK, "hook: the reader's next READ is answered (handle kept)");
    expect(replied && stock_umnt_calls == 0, "hook: UMNT answered with stock's success reply, stock UMNT not run");
    reset();

    pool[4] = 900000u;  /* under 1 MiB free: stock behaviour frees the entries */
    int low = scenario(hooked, &replied);
    expect(low == NFSERR_STALE && stock_umnt_calls == 1 && replied, "hook, pool low: UMNT runs as stock (entries freed)");
    reset();
    pool[4] = 6120692u;

    char path[] = "/tmp/xz-fns-keep-mounts-test.XXXXXX";  /* the A/B switch file: present = stock */
    int fd = mkstemp(path);
    xz_fns_keep_mounts_switch_file_for_test(path);
    int off = scenario(hooked, &replied);
    expect(fd >= 0 && off == NFSERR_STALE && stock_umnt_calls == 1 && xz_fns_keep_counts.switched_off == 1,
           "hook, switch file present: UMNT runs as stock");
    reset();
    unlink(path);
    if (fd >= 0) close(fd);
    int on = scenario(hooked, &replied);
    expect(on == NFS_OK && stock_umnt_calls == 0 && xz_fns_keep_counts.kept == 2 && xz_fns_keep_counts.released == 1,
           "hook, switch file removed: mount kept again; counters kept 2, released 1");
    reset();

    expect(!xz_fns_keep_mount(0, 0) && !xz_fns_keep_mount(6291456u, 7000000u) && xz_fns_keep_mount(6291456u, 1u << 20) &&
           !xz_fns_keep_mount(6291456u, (1u << 20) - 1), "decision: unreadable or impossible pool words keep stock");
    return fails ? 1 : 0;
}
