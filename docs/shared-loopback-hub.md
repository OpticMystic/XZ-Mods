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

## Several guest sticks on the hub

Up to five sticks per port, in either or both ports. The kernel module is unchanged; what is new is in the mods and the
bridge.

- **Gate** (`mods/shell_media.h`): the mods read `xz_hub_depth`'s parameters. `shared_hub=1` gives USB 1's hub in
  `shared_hub_devnum` and USB 2's in `music_hub_devnum`; with a direct cable the hub is in the port opposite
  `loopback_port`. Each port has its own five drive slots, and a drive keeps its slot while it is mounted.
- **Stock's stick** (`mods/usb_stock.h`): stock works from one stick per port. The mods read which one from its
  `UsbMountManager`, firmware 1.26 only, and never write there. Decks 1 and 2, the CLASSIC browser, HISTORY and LINK
  follow that stick; a deck 1/2 LOAD from another one is refused before stock hears of it. Decks 3 and 4 play from all.
- **A pulled stick** (`mods/usb_release.h`): only that stick's mounts are hidden and only its tracks are let go. USB STOP
  still takes the whole port, as in stock.
- **Hand-over**: stock does not look for another stick after a pull; it waits for a mount notice. When it has let go of
  the pulled one, the mods write one `mount <path>` to `/proc/udev_usbN` for the first library still on stock's list.
  Stock chooses nothing from a list of more than four partitions, the notice included, so with four or more left nothing
  is sent until one goes. The notice node queues each write as one record (`fs/proc/udev_usb.c` in the kernel source).
- **EJECT** in the list of sticks: releases, syncs and unmounts one stick that is not stock's, and takes it off stock's
  list with `umount <path>`.
- **Bridge**: 16 mounted partitions instead of 8. With `shared_hub=1` a guest partition of an unsupported kind is left
  out of the check and named in `bridge.log` (`SKIPPED_GUEST_PARTITION sdd2 UNSUPPORTED_MUSIC_MOUNT`); the main stick's
  still blocks.

A guest stick with an XZ Mods loader of its own runs that loader on insert (the stock udev rule). Loaders with
the live-insert change (#14) leave a running player alone; an older one can restart it.

## Release step

`orchestrator.sh` pins the MD5 of the packaged helper and module. A package with this change needs both rebuilt
(`build-module.sh`, `build_bridge.py`) and the pins and quad profile refreshed together. Until then the loader
rejects the new files. The bridge changed again here (several sticks), the module did not. The pins in this branch are
the old ones on purpose.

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

With several sticks on the hub (cable and guests A, B, C in USB 1, main stick in USB 2):

6. All three are in the USB 1 list in SOURCE, one marked DECKS 1/2. `grep SHELL_USB` in the mods log names the same one.
7. Decks 3 and 4 play tracks from B and C with grid, cues, waveform and jog display. A deck 1 or 2 load from them is refused.
8. Pull a stick that is not marked while decks 3 and 4 play from the others: no dropout on any deck, the list drops it.
9. Pull the marked one while B plays on deck 3: deck 3 and REC go on, decks 1 and 2 empty (or play on from RAM), and
   within a few seconds USB 1 shows another stick in the CLASSIC browser. The log has one `SHELL_USB_HANDOVER` line.
10. EJECT B from the list while C plays: SAFE TO REMOVE, `grep sdX /proc/mounts` is empty, C plays on. Then USB STOP on
    USB 1 stops the rest.
11. Free memory with four full libraries open (`/proc/meminfo`), and 30 minutes on four decks from three sticks with REC.

## Dropouts when REC starts

**All decks crackle, from the moment REC is pressed, with one stick too.** Found in the recordings of a unit (all-17,
2026-12-26, FAT32 stick): stock's audio thread copies the master into the recorder's 8 MB of memory, and stood still for up to
about 60 ms where that copy entered a new 4 KiB page. 47 of 48 stalls are at such a place, and all of them are in the first
22.7 seconds, the first pass through that memory. The pages were write-protected, which is what a fork of the player leaves
behind (`mods/xz_spawn.h`). What forked it on that unit is not known. `mods/recorder_ring.c` now writes those pages from
a worker before REC needs them and keeps them out of any later fork.

Check it with a recording; no telnet is needed. Restart the unit, play decks 1 and 2, press MASTER REC while they play, let
it run for 30 seconds, stop, and on a computer:

```sh
python3 tools/check_recording_gaps.py "PIONEER REC/REC007.WAV"     # expect: 0 dropouts
```

- `0 dropouts` and no crackle: fixed.
- Dropouts `at a memory page`: the memory was not ready. The mods log must have `MASTER REC memory ready: N page faults taken
  here`; without that line the mods did not find the recorder.
- Dropouts at other places, or after 22.7 seconds: the audio thread waits for something else.
- `0 dropouts` but a crackle: not decks 1 and 2. For decks 3 and 4, see below.

In the mods log (`/dev/shm/xz-mods.log`), `N` above 0 says the pages were indeed protected. `DECK 1/2 AUDIO GAP ... late on
card1/pcm0p, REC on for 3.4 s` (`mods/stock_gap.c`) names a dropout of decks 1 and 2 within a second; it also comes with
`REC off`. By hand: `cat /proc/asound/card1/pcm0p/sub0/status`; an `avail_max` above the `buffer_size` in `hw_params` is one.

**Decks 3 and 4 only.** An exFAT stick is read through a helper process of its own (`mount.exfat-fuse`), which stock pins to
core 0, where REC's writer also runs. The mods used to let one of those helpers use core 2 too; `mods/stick_cores.c` covers
every stick. FAT32 sticks have no helper. Not verified on hardware:

```sh
grep /media/usb /proc/mounts                      # fuseblk = exFAT (has a helper), vfat = FAT32 (has none)
for p in $(pidof mount.exfat-fuse); do echo $p $(grep Cpus_allowed_list /proc/$p/status); done    # expect 0,2 for each
grep -E "STICK helper|OUTPUT GAP|GAP CAUSE|CORE STALL" /dev/shm/xz-mods.log
```

- `OUTPUT GAP ... track in USB, REC on`: a read of the stick waited. Repeat with `touch /dev/shm/xz-stick-cores.off`
  (stock's placement, within two seconds) and without it: the gaps must follow the file.
- `track in RAM, REC on`: not the stick. The `CORE STALL` and `CORE USE` lines name what held core 2.
