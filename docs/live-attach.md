# Loading XZ Mods into a player that is already running

By default a USB plugged into an XDJ-XZ that is already on does nothing until the next power-on. `attach` is a third
choice beside that (`wait`) and the restart (`now`): the mods are loaded into the player process that runs, and
playback goes on. It is experimental, off by default, and **has not been tried on a real XDJ-XZ**: see
[What was tested](#what-was-tested).

| `live-insert` in the image | On a running player |
|---|---|
| `wait` (default) | Nothing. XZ Mods starts at the next power-on |
| `attach` | Everything but the audio path now; the audio path when both decks are stopped |
| `attach-full` | The audio path too, while tracks play |
| `now` | The player is restarted; playback stops |

The policy only decides about a running player. A USB that is in at power-on starts XZ Mods as before. Loaders made
before this change read `attach` as `wait`.

## Turning it off

- Write the USB again with **Leave it alone until it is switched on again**.
- Without a computer app: create an empty file named `XZ_NO_ATTACH` at the top of the USB. It wins over the image.
- After an attach that did not finish (the player stopped, the power went, the stick was pulled, not everything was
  armed within 180 s), `XZ_RUNTIME/live-attach-unfinished` stays on the USB and nothing is tried again from that USB.
  Delete the file to allow it.
  - The loader makes the file before it starts and removes it once every group that can be armed is armed and the
    player's audio thread has run for 15 s after that. At the `attach` level that is every group but the audio path.
  - The audio path has a file of its own, because it can come much later: the runtime makes it again right before that
    group and removes it 15 s after. If the USB is gone by then, the group is armed without it.

To get the stock player back after an attach, switch the XZ off and on without the USB. Nothing is written to the
player's own storage.

## What needs the next power-on

- DECK 3/4 over the loopback cable. The bridge and the player's patched USB audio setup are made before the player starts.
- The picture pack and the loading picture. The player opens its picture file once, at start.
- Diagnostics that watch the player open its input devices, and raw VJ touch: they need calls made while it starts.

MODS shows `XZ MODS LOADED. DECK 3/4 AND THE LOADING PICTURE NEED A RESTART`. With `attach`, until both decks are
stopped once, it shows `XZ MODS LOADED. FOR STEMS AND KEY STOP BOTH DECKS, THEN LOAD`.

A track that was loaded before the audio path was attached plays on without stems and without its key in MODS and
MODERN: both belong to the load. Load it again to get them. Everything else is there for it.

## How it works

1. `orchestrator.sh` decides, as before, that the running player must not be restarted, and reads
   `tools/live-attach.sh` from the image. That script checks the kill switches, copies the libraries to RAM, writes the
   settings a cold start passes in the environment to a file, and starts `xz-attach`. It never stops the player.
2. `xz-attach` (`mods/attach/xz_attach.c`, static, no dependency) identifies the player by the MD5 of its program file, then
   borrows one sleeping, normal-priority thread with ptrace for a few milliseconds: long enough to start one new thread
   that opens the libraries. A thread with a real-time priority is never stopped. On any doubt it refuses, puts back
   what it wrote and says why. If the attacher is killed at that moment, a small third process lets the player go on;
   bytes it left in unused space make later attaches refuse until the player restarts.
3. `libxz-mods.so`, opened without the start-up environment, stays inert until `xz_mods_attach_v1` is called. It then
   starts the same modules as a cold start, but every hook is only registered (`mods/attach_plan.c` gives each one
   a group and a place in it).
4. `mods/hot_hook.c` arms one group at a time. A hook is one aligned word, a branch to a slot in an unused page inside
   branch range; the slot and the relocated instructions are complete before the word changes. Only that one word of a
   function changes, so a thread that was interrupted further into it goes on in stock code that is still there.
   - Writing starts only when one thread of ours holds each core and the lock of the player's memory map is free, so
     that no write has to wait. Otherwise nothing is written and it is tried again.
   - Words are written for 0.3 ms at most, then the cores are let go for two audio periods and the rest follows. The
     core of the audio thread is taken last, and its holder leaves by itself after 1 ms whatever happens, below one
     audio period (1.45 ms; the buffer is two). The other cores leave after 1.3 ms, so a
     thread that was stopped there cannot keep a lock from the audio thread for a whole period.
   - So the player can run for a moment with part of a group. The order of the words makes every such part right:
     `mods/attach_plan.c` says why, pair by pair.
   - Words that were written while a core had left early are written again. After 40 failures in a row the rest is
     written without holding every core; the group then counts as armed and is marked `all_cores=0` in the log and in
     the state file.

Group order: files, database, tracks, usb, screen, keys, audio (85 words).

The mods' thread-locals are emulated (`mods/xz_emutls.c`), because a library with a thread-local segment cannot be opened
in a running player. This is so in every start, also a cold one. The block of a thread hangs on a pthread key; glibc 2.13
needs no memory for the first 32 keys, and the runtime refuses to attach with a later one (exit 3).

## Looking at it

- `XZ_RUNTIME/session.txt` on the USB: the lines `LIVE_ATTACH:` (loader and runtime) and `ATTACH:` (attacher), as they
  are when the loader has finished watching. Plug the USB in again to add what was armed since, such as the audio path.
- `/dev/shm/xz-attach/state` on the player: words armed, waiting and blocked in each group. The last line changes every
  second: the player's process, how long the runtime has been at work, how often the audio thread has gone to sleep.
- `/dev/shm/xz-mods.log`: one `LIVE_ATTACH: group=` line for each group. `audio_core_us` is the longest time the audio
  core was held; `held_us` the longest attempt as a whole, not a time a core was held; `map_waits` the attempts given
  up because of the memory map; `slept=1` would mean that a write had to wait after all.

| `xz-attach` exit | Meaning |
|---|---|
| 0 | Loaded |
| 2 | Refused; the player is as it was |
| 3 | A library did not open, the runtime refused, or the player ended |
| 4 | No answer in 60 s |

## What was tested

Emulation only (QEMU, four cores, a Cortex-A15 for Linux 6.12 and a Cortex-A9 for Linux 3.0.101): times there are not
the player's.

- `mods/attach/tests/verify_attach.py`: a stand-in player with every hooked function at its real address, called without
  pause from several threads, an audio thread at priority 99, and a fault injected at each step of the attacher. Run on
  Linux 6.12 and on Linux 3.0.101, the version the player uses.
- The XDJ-XZ 1.26 player program itself: on 6.12 with two decks playing, and on 3.0.101 without music. These rigs are
  not in the repository, because they need the player's firmware.

Not tested: a real XDJ-XZ, its audio hardware, AlphaTheta's own kernel build and its timing.
