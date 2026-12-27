/* SPDX-License-Identifier: MIT */
#ifndef XZ_NETWORK_PORTS_H
#define XZ_NETWORK_PORTS_H

/* Every port XZ Mods opens, in one place.
 *
 * Pro DJ Link and rekordbox use UDP 50000-50002 and other ports in the 5000x range. Until 0.6.1, XZ Mods put
 * its own services in 50005-50010 as well, right next to them on the same network and often on the same
 * computer. XZ Mods now keeps its own services in 46705-46711 (IANA: unassigned, below the Windows ephemeral
 * range 49152-65535). The last digits stay the same, so 50005 became 46705 and so on.
 *
 * A computer that talks to a deck still running an older XZ Mods can fall back to the XZ_LEGACY_* ports. The deck
 * itself never opens them. builder/tests/test_network_ports.py fails when a 5000x port reappears in deck or app
 * code. */

#define XZ_PORT_RECEIVER    46705 /* TCP: VJFS frames, VJVP preview, VJFA, VJFT, VJTE (was 50005) */
#define XZ_PORT_DISCOVERY   46706 /* UDP: VJDISCOVER -> "VJXZ 1 <ip> <receiver port>" (was 50006) */
#define XZ_PORT_TRANSFER    46708 /* TCP: bounded developer file transfer (was 50008) */
#define XZ_PORT_UPDATE      46709 /* UDP discovery + HTTP of network updates; developer RAM packets (was 50009) */
#define XZ_PORT_SCREEN      46710 /* TCP: read-only screen observer and runtime status (was 50010) */
#define XZ_PORT_DEV_BRIDGE  46711 /* TCP: developer bridge; never opened without VJTOOLS/dev-bridge.token (dev_bridge.h) */

#define XZ_LEGACY_PORT_RECEIVER  50005
#define XZ_LEGACY_PORT_DISCOVERY 50006
#define XZ_LEGACY_PORT_UPDATE    50009
#define XZ_LEGACY_PORT_SCREEN    50010

#endif
