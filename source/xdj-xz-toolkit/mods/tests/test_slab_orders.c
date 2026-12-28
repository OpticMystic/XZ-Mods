/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* slab_orders.c on a copy of /sys/kernel/slab made of ordinary files. */
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <sys/stat.h>
#define XZ_SLAB_ORDERS_NO_RUNTIME
#define XZ_SLAB_ORDERS_SYS "sys"
#define XZ_SLAB_ORDERS_OFF "off"
#include "../slab_orders.c"
static unsigned lines;
static char last[256];
void xz_log(const char *text) { lines++; snprintf(last, sizeof last, "%s", text); }
static void file(const char *cache, const char *name, const char *text)
{
    char p[96];
    snprintf(p, sizeof p, "sys/%s/%s", cache, name); unlink(p);
    FILE *f = fopen(p, "w"); assert(f && fputs(text, f) >= 0 && !fclose(f));
}
static void cache(const char *name, const char *size, const char *order, const char *reserved)
{
    char p[96];
    snprintf(p, sizeof p, "sys/%s", name); mkdir(p, 0755);
    file(name, "slab_size", size); file(name, "order", order);
    if (reserved) file(name, "reserved", reserved);
}
static unsigned order(const char *name) { unsigned long v; assert(!get(name, "order", &v)); return (unsigned)v; }
int main(void)
{
    assert(!xz_slab_orders_look() && !lines); /* a kernel without these files */
    mkdir("sys", 0755);
    assert(!xz_slab_orders_look() && !lines);
    cache("names_cache", "4096\n", "3\n", "0\n");       /* the file names of open() and stat() */
    cache("kmalloc-4096", "4096\n", "3\n", "0\n");      /* the USB packet groups */
    cache("kmalloc-8192", "8192\n", "3\n", "0\n");      /* never below what one object needs: the kernel does not check */
    cache("odd", "4100\n", "2\n", "0\n");
    cache(":t-0000512", "512\n", "1\n", "0\n");
    cache("kept_back", "4096\n", "2\n", "8\n");         /* a part of the block is the kernel's */
    cache("small", "192\n", "0\n", "0\n");
    cache("no_reserved", "1000\n", "2\n", NULL);
    cache("broken", "what\n", "3\n", "0\n");
    cache("empty", "0\n", "3\n", "0\n");
    cache("strange", "512\n", "9\n", "0\n");
    assert(!symlink(":t-0000512", "sys/kmalloc-512"));   /* another name of the same cache */
    assert(!mkdir("other", 0755) && !symlink("../other", "sys/link")); /* a link is never followed */
    cache("../other", "512\n", "3\n", "0\n");
    file("small", "order", "0\n");
    assert(!mkdir("sys/without", 0755));
    FILE *off = fopen("off", "w"); assert(off && !fclose(off));
    assert(!xz_slab_orders_look() && order("names_cache") == 3 && !lines);
    assert(!unlink("off"));
    assert(xz_slab_orders_look() == 7 && lines == 1 && strstr(last, "KERNEL 7 caches") && !strstr(last, "refused"));
    assert(order("names_cache") == 0 && order("kmalloc-4096") == 0 && order(":t-0000512") == 0 && order("no_reserved") == 0);
    assert(order("kmalloc-8192") == 1 && order("odd") == 2 - 1 && order("kept_back") == 1 && order("small") == 0);
    assert(order("../other") == 3 && order("empty") == 3 && order("strange") == 9);
    assert(!xz_slab_orders_look() && lines == 1);         /* done is done, and quiet */
    cache("late", "2048\n", "3\n", "0\n");               /* a driver that comes later */
    assert(xz_slab_orders_look() == 1 && lines == 2 && order("late") == 0);
    if (geteuid()) { /* a kernel that refuses: said once */
        cache("locked", "2048\n", "3\n", "0\n"); assert(!chmod("sys/locked/order", 0444));
        for (int i = 0; i < 4; i++) assert(!xz_slab_orders_look());
        assert(lines == 3 && strstr(last, "1 refused") && order("locked") == 3);
    }
    puts("PASS every cache takes the smallest block that holds one object, once; links, unknown and refusing ones stay");
    return 0;
}
