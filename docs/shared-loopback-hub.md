# Loopback cable and guest stick on one USB hub

Target setup: the main stick (loader, music, recordings) stays directly in USB 2. USB 1 takes one self-powered
USB 2.0 hub that carries the rear USB-B loopback cable and a guest stick.

## What stock does

- The kernel refuses the hub. Pioneer sets `MAX_TOPO_LEVEL` to 2 (`include/linux/usb/hcd.h:27`) and `hub_probe`
  returns `-E2BIG` at that level (`drivers/usb/core/hub.c:1589`), after a `HUBERR=1` event: E-8307. Both top ports
  already sit behind the onboard hub `2-1`, so any hub in them is at level 2. Nothing behind it enumerates.
- The udev rule is not the obstacle. `12-usb-memory-auto-mount.rules` maps `2-1.2*` to `usb1` and `2-1.1*` to
  `usb2` (docs/usb-startup-notifications.md), so `2-1.2.1` is USB 1. It mounts the stick and writes
  `/proc/udev_usb1`; the player then reads it like any other stick. No mount or browse code is needed.

Kernel line numbers refer to the source in the release's `xz-hub-source.tar.gz`.

## What the bridge adds

`xz_hub_depth` already lowered that level for a direct loopback hub and for a music hub in the opposite port. It now
also has `shared_hub=1`, and `xz-auto-bridge` selects it when a hub, but no direct cable, is in a top port. See
`source/xdj-xz-toolkit/vendor/tools/xz_quad/README.md`. Both live in RAM; nothing is written to NAND.

Sequence: bind `2-1.2`; the stick (`2-1.2.a`) mounts through stock; the cable's own hub appears as `2-1.2.b`; bind
it; its audio device `2-1.2.b.c` becomes `/dev/shm/xz-four-deck/usb-audio`. Both binds wait for decks 1 and 2 to stop.

## Release step

`orchestrator.sh` pins the MD5 of the packaged helper and module. A package with this change needs both rebuilt
(`build-module.sh`, `build_bridge.py`) and the pins and quad profile refreshed together. Until then the loader
rejects the new files.

## Check on a player

Not verified on hardware. With the hub, cable and guest stick in USB 1 and the main stick in USB 2, over telnet:

```sh
cat /dev/shm/xz-four-deck/status; cat /dev/shm/xz-four-deck/bridge.log
for d in /sys/bus/usb/devices/2-1*; do [ -f $d/idVendor ] && echo "${d##*/} $(cat $d/idVendor):$(cat $d/idProduct) class=$(cat $d/bDeviceClass) speed=$(cat $d/speed) mA=$(cat $d/bMaxPower)"; done
grep . /sys/module/xz_hub_depth/refcnt /sys/module/xz_hub_depth/parameters/*devnum /sys/module/xz_hub_depth/parameters/shared_hub
grep /media/usb /proc/mounts; dmesg | grep -iE "hub|insufficient|over-current" | tail -30
```

Expect `READY_CH3_CH4`, `2b73:002e` at `2-1.2.x`, `refcnt` 2, the main stick under `/media/usb2` and the guest under
`/media/usb1`. Then check on the player:

1. Cold boot with everything plugged in: decks 3 and 4 become ready and USB 1 lists the guest library.
2. A guest track on deck 1 or 2 shows its beat grid, cues and waveform; play an AAC file.
3. Four decks play from both sticks for 30 minutes while REC runs to USB 2; listen for dropouts on CH3 and CH4.
4. Swap the guest stick while the main stick plays. Decks 3 and 4 and the recording must not stop.
5. Pull the cable from the hub and put it back. The guest stick must stay mounted.
