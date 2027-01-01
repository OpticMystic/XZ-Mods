/* Stock-following DHCP decisions (follow.h) against a simulated eth0. Pure: no OS calls.
 * Build: cc -std=c11 -Wall -Wextra -Werror -I. network/tests/test_follow.c network/follow.c -o test_follow */
#include "../follow.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct xz_net_address A(int a, int b, int c, int d, int prefix) {
    struct xz_net_address x = {.ip = {{(uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d}}, .prefix = (uint8_t)prefix};
    return x;
}
static int eq(struct xz_net_address a, struct xz_net_address b) { return a.prefix == b.prefix && !memcmp(a.ip.octet, b.ip.octet, 4); }

struct world {
    struct xz_net_adapter eth0;
    struct xz_net_follow f;
    uint64_t now;
    int enabled;
    unsigned max_addresses, steps, two_families_steps;
};
static void init(struct world *w) {
    memset(w, 0, sizeof *w);
    w->eth0.link_up = XZ_NET_YES;
    w->eth0.addresses_known = XZ_NET_YES;
    w->enabled = 1;
    w->now = 1000;
}
static void add(struct world *w, struct xz_net_address x) { assert(w->eth0.address_count < XZ_NET_ADDRESSES); w->eth0.address[w->eth0.address_count++] = x; }
static int del(struct world *w, struct xz_net_address x) {
    for (unsigned i = 0; i < w->eth0.address_count; i++)
        if (eq(w->eth0.address[i], x)) {
            memmove(w->eth0.address + i, w->eth0.address + i + 1, (w->eth0.address_count - i - 1) * sizeof x);
            w->eth0.address_count--;
            return 1;
        }
    return 0;
}
static int present(struct world *w, struct xz_net_address x) {
    for (unsigned i = 0; i < w->eth0.address_count; i++) if (eq(w->eth0.address[i], x)) return 1;
    return 0;
}
static void lease(struct world *w, struct xz_net_address x, unsigned seconds) {
    w->f.lease_valid = 1; w->f.lease = x; w->f.lease_expires_ms = w->now + seconds * 1000ull;
}
/* Run decide/apply until idle; returns the final step. */
static struct xz_net_follow_step settle(struct world *w) {
    for (unsigned n = 0; n < 20; n++) {
        struct xz_net_follow_step s = xz_net_follow_decide(&w->eth0, &w->f, w->enabled, w->now);
        if (s.action == XZ_NET_FOLLOW_IDLE) { w->f.mode = s.mode; return s; }
        w->steps++;
        if (s.action == XZ_NET_FOLLOW_ADD) { assert(!present(w, s.address)); add(w, s.address); }
        if (s.action == XZ_NET_FOLLOW_REMOVE) assert(del(w, s.address));
        xz_net_follow_applied(&w->f, &s);
        if (w->eth0.address_count > w->max_addresses) w->max_addresses = w->eth0.address_count;
        unsigned ll = 0, other = 0;
        for (unsigned i = 0; i < w->eth0.address_count; i++) xz_net_follow_is_link_local(w->eth0.address[i]) ? ll++ : other++;
        if (ll && other) w->two_families_steps++;
    }
    assert(!"follow did not settle in 20 steps");
    return xz_net_follow_decide(&w->eth0, &w->f, w->enabled, w->now);
}
static const struct xz_net_address LL = {.ip = {{169, 254, 168, 58}}, .prefix = 16}, LEASE = {.ip = {{192, 168, 12, 147}}, .prefix = 24},
                                   STOCK_LEASE = {.ip = {{192, 168, 12, 60}}, .prefix = 24};

int main(void) {
    struct world w;
    struct xz_net_follow_step s;

    /* 1. Router at boot: stock's DHCP already holds the address. Nothing to do, no client. */
    init(&w); add(&w, STOCK_LEASE);
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_STOCK && !w.f.client_running && w.steps == 0 && present(&w, STOCK_LEASE));

    /* 2. No DHCP server (cable to another player, plain switch): stock's link-local stays, a client looks. */
    init(&w); add(&w, LL);
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_LINK_LOCAL && w.f.client_running && w.eth0.address_count == 1 && present(&w, LL));

    /* 3. A DHCP server appears after boot: the link moves to the lease, link-local displaced (stock follows). */
    lease(&w, LEASE, 3600);
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_ADOPTED && w.eth0.address_count == 1 && present(&w, LEASE));
    assert(w.max_addresses == 2 && w.two_families_steps == 1); /* one step with both: add, then remove */

    /* 4. The server goes away (lease expires): link-local first, then the lease leaves. */
    w.now += 3601 * 1000ull;
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_LINK_LOCAL && w.eth0.address_count == 1 && present(&w, LL) && w.f.displaced_count == 0);

    /* 5. It comes back (new lease, other address): adopted again. */
    lease(&w, A(192, 168, 12, 148, 24), 600);
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_ADOPTED && w.eth0.address_count == 1 && present(&w, A(192, 168, 12, 148, 24)));

    /* 6. MODS DHCP switched off while adopted: stock's link-local back, client stopped. */
    w.enabled = 0;
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_WAITING && !w.f.client_running && w.eth0.address_count == 1 && present(&w, LL));

    /* 7. Stock's own DHCP arrives (reconnect to a router) while adopted: stock wins, ours leaves, client stops. */
    init(&w); add(&w, LL); settle(&w); lease(&w, LEASE, 3600); settle(&w);
    assert(present(&w, LEASE) && !present(&w, LL));
    add(&w, STOCK_LEASE);
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_STOCK && !present(&w, LEASE) && present(&w, STOCK_LEASE) && !w.f.client_running);

    /* 8. Stock keeps putting its link-local address back: no fight, the link is left to stock. */
    init(&w); add(&w, LL); settle(&w); lease(&w, LEASE, 3600); settle(&w);
    unsigned rounds = 0;
    while (!w.f.gave_up && rounds < 10) { add(&w, LL); settle(&w); rounds++; }
    assert(w.f.gave_up && rounds == XZ_NET_FOLLOW_MAX_FIGHTS && present(&w, LL) && !present(&w, LEASE) && !w.f.client_running);
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_GAVE_UP && w.eth0.address_count == 1);

    /* 9. No address yet (stock still choosing): wait, no client, nothing added. */
    init(&w);
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_WAITING && !w.f.client_running && w.eth0.address_count == 0);

    /* 10. Link down while adopted: nothing changes until stock reconnects. */
    init(&w); add(&w, LL); settle(&w); lease(&w, LEASE, 3600); settle(&w);
    w.eth0.link_up = XZ_NET_NO; unsigned before = w.steps;
    s = settle(&w);
    assert(w.steps == before && present(&w, LEASE));

    /* 11. A manual static address the DJ set (routable) beside link-local: following stays out of the way. */
    init(&w); add(&w, LL); add(&w, A(10, 0, 0, 5, 8));
    s = settle(&w);
    assert(s.mode == XZ_NET_FOLLOW_STOCK && !w.f.client_running && w.eth0.address_count == 2);

    /* 12. Client retry spacing: a stopped client restarts only after the retry time. */
    init(&w); add(&w, LL); w.f.next_client_ms = w.now + XZ_NET_FOLLOW_RETRY_MS;
    s = settle(&w); assert(!w.f.client_running);
    w.now += XZ_NET_FOLLOW_RETRY_MS; s = settle(&w); assert(w.f.client_running);

    /* 13. Without any DHCP server the clients come less often, up to two minutes apart. */
    static const unsigned waits[] = {12000, 12000, 12000, 24000, 48000, 96000, 120000, 120000};
    for (unsigned i = 0; i < 8; i++) assert(xz_net_follow_retry_ms(i) == waits[i]);
    assert(xz_net_follow_retry_ms(0xffffffffu) == 120000);

    puts("PASS follow: router at boot, no DHCP, DHCP later (one transient step), lease lost and back, off, stock DHCP wins, no fight, waiting, link down, manual static, retry spacing");
    return 0;
}
