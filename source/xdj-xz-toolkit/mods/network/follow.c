/* SPDX-License-Identifier: MIT. Pure decision logic for stock-following DHCP (follow.h). */
#include "follow.h"
#include <string.h>

int xz_net_follow_is_link_local(struct xz_net_address a) { return a.ip.octet[0] == 169 && a.ip.octet[1] == 254; }

unsigned xz_net_follow_retry_ms(unsigned misses) {
    unsigned wait = XZ_NET_FOLLOW_RETRY_MS;
    while (misses-- > 2 && wait < XZ_NET_FOLLOW_RETRY_MAX_MS) wait *= 2;
    return wait < XZ_NET_FOLLOW_RETRY_MAX_MS ? wait : XZ_NET_FOLLOW_RETRY_MAX_MS;
}
static int same(struct xz_net_address a, struct xz_net_address b) {
    return a.prefix == b.prefix && !memcmp(a.ip.octet, b.ip.octet, 4);
}
static int has(const struct xz_net_adapter *a, struct xz_net_address x) {
    for (unsigned i = 0; a && i < a->address_count; i++) if (same(a->address[i], x)) return 1;
    return 0;
}
static int displaced(const struct xz_net_follow *f, struct xz_net_address x) {
    for (unsigned i = 0; i < f->displaced_count; i++) if (same(f->displaced[i], x)) return 1;
    return 0;
}
static struct xz_net_follow_step step(enum xz_net_follow_action a, struct xz_net_address x, enum xz_net_follow_mode m,
                                      const char *why) {
    struct xz_net_follow_step s = {a, x, m, why};
    return s;
}
static struct xz_net_follow_step idle(enum xz_net_follow_mode m, const char *why) {
    struct xz_net_address none = {0};
    return step(XZ_NET_FOLLOW_IDLE, none, m, why);
}

/* Undo what following did, in the safe order: link-local back first, then the lease away. */
static struct xz_net_follow_step unwind(const struct xz_net_adapter *a, const struct xz_net_follow *f, int ours,
                                        enum xz_net_follow_mode done, const char *why) {
    if (ours) {
        for (unsigned i = 0; i < f->displaced_count; i++)
            if (!has(a, f->displaced[i])) return step(XZ_NET_FOLLOW_ADD, f->displaced[i], XZ_NET_FOLLOW_ADOPTED, "restore the link-local address first");
        return step(XZ_NET_FOLLOW_REMOVE, f->lease, XZ_NET_FOLLOW_LINK_LOCAL, why);
    }
    if (f->client_running) return step(XZ_NET_FOLLOW_STOP_CLIENT, f->lease, done, why);
    return idle(done, why);
}

struct xz_net_follow_step xz_net_follow_decide(const struct xz_net_adapter *a, const struct xz_net_follow *f,
                                               int enabled, uint64_t now) {
    int lease_ok = f->lease_valid && now < f->lease_expires_ms;
    int ours = f->lease_valid || f->displaced_count ? has(a, f->lease) : 0;
    unsigned link_local = 0, other = 0;
    struct xz_net_address first_ll = {0};
    for (unsigned i = 0; a && i < a->address_count; i++) {
        struct xz_net_address x = a->address[i];
        if ((f->lease_valid || f->displaced_count) && same(x, f->lease)) continue;
        if (xz_net_follow_is_link_local(x)) { if (!link_local++) first_ll = x; }
        else other++;
    }
    if (!enabled) return unwind(a, f, ours, XZ_NET_FOLLOW_WAITING, "MODS DHCP is off: the address is stock's");
    if (!a || a->link_up == XZ_NET_NO || a->addresses_known != XZ_NET_YES || a->addresses_truncated)
        return idle(f->mode == XZ_NET_FOLLOW_ADOPTED && ours ? XZ_NET_FOLLOW_ADOPTED : XZ_NET_FOLLOW_WAITING,
                    "no link or no complete address list: stock decides on reconnect");
    /* Stock's own DHCP lease, or an address the DJ set: the link is already on a routable subnet. */
    if (other) return unwind(a, f, ours, XZ_NET_FOLLOW_STOCK, "a routable address is stock's or the DJ's: nothing to follow");
    if (f->gave_up) return unwind(a, f, ours, XZ_NET_FOLLOW_GAVE_UP, "stock keeps its link-local address: left alone");
    if (!link_local && !ours) return idle(XZ_NET_FOLLOW_WAITING, "no address yet: stock is still choosing one");
    if (!f->client_running && now >= f->next_client_ms)
        return step(XZ_NET_FOLLOW_START_CLIENT, first_ll, XZ_NET_FOLLOW_LINK_LOCAL, "link-local only: ask the network for a lease");
    if (lease_ok) {
        if (!ours) return step(XZ_NET_FOLLOW_ADD, f->lease, XZ_NET_FOLLOW_LINK_LOCAL, "lease bound: add it beside the link-local address");
        if (link_local) {
            if (displaced(f, first_ll) && f->fights + 1 >= XZ_NET_FOLLOW_MAX_FIGHTS)
                return step(XZ_NET_FOLLOW_REMOVE, f->lease, XZ_NET_FOLLOW_GAVE_UP, "stock restored its link-local address again: give the link back");
            return step(XZ_NET_FOLLOW_REMOVE, first_ll, XZ_NET_FOLLOW_ADOPTED, "then remove the link-local address: the link moves to the lease");
        }
        return idle(XZ_NET_FOLLOW_ADOPTED, "the lease is the link's address");
    }
    if (ours) return unwind(a, f, ours, XZ_NET_FOLLOW_LINK_LOCAL, "lease lost: back to the link-local address");
    return idle(XZ_NET_FOLLOW_LINK_LOCAL, "link-local only: waiting for a DHCP server");
}

void xz_net_follow_applied(struct xz_net_follow *f, const struct xz_net_follow_step *s) {
    f->mode = s->mode;
    switch (s->action) {
    case XZ_NET_FOLLOW_REMOVE:
        if (xz_net_follow_is_link_local(s->address)) {
            if (displaced(f, s->address)) f->fights++;
            else if (f->displaced_count < XZ_NET_ADDRESSES) f->displaced[f->displaced_count++] = s->address;
        } else if (s->mode == XZ_NET_FOLLOW_GAVE_UP) {
            f->gave_up = 1;
        } else if (!f->lease_valid || s->mode != XZ_NET_FOLLOW_ADOPTED) {
            /* Our lease left eth0 and the link-local address is back: nothing displaced any more. */
            f->displaced_count = 0;
        }
        break;
    case XZ_NET_FOLLOW_ADD:
        break;
    case XZ_NET_FOLLOW_START_CLIENT:
        f->client_running = 1;
        f->next_client_ms = 0;
        break;
    case XZ_NET_FOLLOW_STOP_CLIENT:
        f->client_running = 0;
        f->lease_valid = 0;
        break;
    case XZ_NET_FOLLOW_IDLE:
        break;
    }
}
