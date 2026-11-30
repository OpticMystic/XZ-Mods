# xz-livestems

The network half of live stems on the XZ: a small process the player starts when the MODS setting LIVE STEMS is on
(or `XZ_MODS_LIVE_STEMS` is set). It
hears a stems provider on the Link, answers its probes, asks it for the stems of the track a deck has loaded,
and reads the provider's stem files page by page for the player. The player's half is `mods/live_stems.c`; the
two share one memory-mapped file, laid out in `ls_bus.h`. Off by default and not yet in a release image: it is staged by hand (`/dev/shm/xz-livestems/xz-livestems`).

What it does on the network:

- Hears the provider through a read-only packet tap on the unit's interface for UDP ports 50000 to 50002 (the
  stock player owns those ports and keeps receiving everything), and only packets addressed to the unit. The tap
  is bound to every protocol (`ETH_P_ALL`) because only such taps see the unit's own outgoing frames: the stock
  player's keep-alive names the unit's address on the Link (link-local on a network without DHCP for it, even when
  the mods gave eth0 another address) and its player numbers. The helper uses that address for everything it
  sends; the interface's own address stands in only when no keep-alive was heard for 3 s.
- Sends from one UDP socket of its own, to the provider only: requests and probe answers to the port the
  provider's control packets come from, and RPC calls (portmap, mount, NFS version 2, read-only) to the
  provider's file service.
- Sends no keep-alive and names no model. The unit's identity on the Link stays the stock player's. To an OverCue
  provider it declares the players it announces with OverCue's vendor-neutral `OVPC` version 1 announcement
  (library export.pdb at slot 3, once a second; OverCue's `PROVIDER_PROTOCOL.md`, OverCue Desktop 2.2.70 and
  later), which is what lets OverCue serve an `XDJ-XZ`.
- OverCue serves one stems index per client address, the highest-numbered player's. Every request to OverCue
  therefore names that player (2, or 4 with PRO DJ LINK DECKS 3/4) as the receiver, with the asking deck's own
  source and track. One receiver holds several jobs: both decks' tracks are listed together and both complete
  (OverCue separates one track at a time, the newest request first).
  OverCue has no cancel (action 3 is LOOKUP there): none is sent to it.
- Uses one provider at a time, known by its address and control port. A provider whose announcement carries the
  XZ Mods extension is a server set up for this unit and takes the place of one that announces as OverCue's does.

Files:

| File | |
| --- | --- |
| `ls_proto.c`, `ls_proto.h` | The wire formats, as pure functions |
| `ls_bus.h` | The shared file: one wish per deck from the player; the helper's state, each deck's session and published pages, one page slot per deck |
| `helper/xz_livestems.c` | The helper |
| `tests/` | `test_ls_proto.c`; `verify_helper.py` with `bus.py` (the real helper against the provider in `builder/live_stems_server.py`, on loopback) |

```sh
python3 build.py --zig /path/to/zig                 # host build with sanitizers, the checks, static ARM build, qemu
python3 build.py --zig /path/to/zig --tap-as-root   # also the packet tap scenario (root in WSL, loopback only)
```

Options of the helper: `--iface eth0`, `--bus PATH`, `--log PATH`, `--verbose`; for host tests `--unit-ip`,
`--control-port` (a plain UDP socket in place of the tap), `--portmap-port`, `--ask-limit`, `--silent-ms`. It
leaves when the player clears the shared file's first word or is no longer its parent. Its log is JSON lines.
