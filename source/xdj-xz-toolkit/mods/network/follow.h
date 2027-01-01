/* SPDX-License-Identifier: MIT */
/* Stock-following DHCP for the XZ's own LAN port (MODS DHCP at startup, setting network_dhcp).
 *
 * The stock player owns eth0's address, as on a stock unit: on each Ethernet connect rbp runs udhcpc once and,
 * without a lease, takes 169.254.<MAC[4]>.<MAC[5]> by ARP probing (rbp get_dhcp, get_ipaddr). Its Pro DJ Link,
 * database and NFS export use eth0's address and follow it when it changes (NetworkMonitor polls it each second).
 *
 * Following adds one thing stock lacks: a DHCP server that appears after the link came up. While eth0 holds only
 * the stock link-local address, a DHCP client runs; a lease replaces the link-local address (the lease is added,
 * then the link-local address removed), so the whole link moves to the router's subnet the way stock's own DHCP
 * would have put it there. When the lease is lost, the link-local address comes back first, then the lease goes.
 * Rules: never two address families on eth0 for longer than one step; never touch an address stock or the DJ set
 * that is routable (stock's own DHCP, a manual static); give up and leave stock's link-local alone if stock keeps
 * putting it back (no fight).
 *
 * xz_net_follow_decide is pure: one step for the current adapter state; the backend applies it and calls again. */
#ifndef XZ_NETWORK_FOLLOW_H
#define XZ_NETWORK_FOLLOW_H
#include "network.h"
#define XZ_NET_FOLLOW_MAX_FIGHTS 3
#define XZ_NET_FOLLOW_RETRY_MS 12000u /* stock's MSEC_DHCPCLIENT_TIMER_INTERVAL */
#define XZ_NET_FOLLOW_RETRY_MAX_MS 120000u
enum xz_net_follow_action {
    XZ_NET_FOLLOW_IDLE,
    XZ_NET_FOLLOW_START_CLIENT,
    XZ_NET_FOLLOW_STOP_CLIENT,
    XZ_NET_FOLLOW_ADD,    /* address: the lease (adopt) or the displaced link-local address (restore) */
    XZ_NET_FOLLOW_REMOVE  /* address: a link-local address to displace, or our lease to drop */
};
enum xz_net_follow_mode {
    XZ_NET_FOLLOW_WAITING,     /* no address yet, link down, or disabled and clean */
    XZ_NET_FOLLOW_STOCK,       /* stock (or the DJ) holds a routable address: nothing to do */
    XZ_NET_FOLLOW_LINK_LOCAL,  /* stock link-local only; the client is looking for a server */
    XZ_NET_FOLLOW_ADOPTED,     /* the lease is eth0's only address */
    XZ_NET_FOLLOW_GAVE_UP      /* stock kept restoring link-local; left to stock for this power-on */
};
struct xz_net_follow {
    int client_running;
    uint64_t client_token, next_client_ms;
    unsigned misses;           /* clients in a row that ended without a lease */
    int lease_valid;
    struct xz_net_address lease;
    uint64_t lease_expires_ms;
    struct xz_net_address displaced[XZ_NET_ADDRESSES];
    unsigned displaced_count;
    unsigned fights;
    int gave_up;
    enum xz_net_follow_mode mode;
};
struct xz_net_follow_step {
    enum xz_net_follow_action action;
    struct xz_net_address address;
    enum xz_net_follow_mode mode;
    const char *why;
};
int xz_net_follow_is_link_local(struct xz_net_address);
/* How long to wait before the next client after so many without a lease: 12 s twice, then twice as long each time, up
 * to two minutes. On a cable to a computer there is never a lease, and each start makes two processes, for which the
 * kernel must find four pages in a row: when memory is full of tracks it moves pages about for that, also those the
 * audio thread is using. */
unsigned xz_net_follow_retry_ms(unsigned misses);
/* adapter: eth0 from the latest inventory, or NULL when absent. */
struct xz_net_follow_step xz_net_follow_decide(const struct xz_net_adapter *adapter, const struct xz_net_follow *,
                                               int enabled, uint64_t now_ms);
/* Book-keeping after a step was applied successfully (records displaced addresses, counts fights). */
void xz_net_follow_applied(struct xz_net_follow *, const struct xz_net_follow_step *);
#endif
