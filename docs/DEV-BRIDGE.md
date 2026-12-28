# Developer bridge

Tests a real XDJ-XZ over its Ethernet port: see its screen, press its controls, read its logs and recordings, and
restart it with a new build, without carrying a USB stick back and forth. For developers and their agents.

**It is off on every unit.** It exists only while the player runs from a stick that holds a token file you made.

On 2026-12-27 it ran on a real unit for the first time: screen, buttons, logs, recordings and the upload work.
`ota-reload` did not: see [Reload](#reload). The fix is checked against the unit's own C library and BusyBox on a
computer, not on a unit yet.

## Turn it on

```
python3 tools/xz_hw_test.py new-token /Volumes/DEVSTICK
```

writes a random token to `VJTOOLS/dev-bridge.token` on that stick and to `~/.config/xz-mods/dev-bridge.token` on your
computer. Start the unit from the stick, connect both to the same network, and:

```
export XZ_HOST=192.168.1.40
python3 tools/xz_hw_test.py self-test
python3 tools/xz_hil_suite.py
```

`tools/xz_hil_suite.py` runs the repeatable six-stage hardware-in-the-loop suite in one command (bridge self-test, OTA
reload & Decks 3/4 handoff check, MODERN Super Fast Track Search v2 on a playing deck with `LOAD LOCK = ON`,
`QA-FORMAT-MATRIX` / 4-deck playback check, live `MASTER REC` WAV download & DSP dropout/hole/click check, and `800 x 480`
screenshot capture) and prints a `PASS`/`FAIL` summary table (`--json` for CI).

Delete the file from the stick to turn the bridge off: the port closes within about two seconds, and the next start never
opens it. **Never put a token on a stick you play with, lend or hand out.** Whoever has the token and is on the unit's
network can run any code on the player.

## Commands

| Command | What it does |
|---|---|
| `status` | Player PID, whether the interface answers, whether a deck plays, the last reload, the runtime's own status |
| `screenshot [FILE]` | The 800 x 480 screen as PNG, or raw RGB565 for a `.raw` or `.rgb565` file |
| `press BUTTON --deck 1\|2` (or `button`) | A press through the stock key path. `--hold MS`, `--shift`, `--times N`. `press --help` lists the names |
| `turn STEPS` | Turns the rotary selector |
| `jog --deck 1\|2 --delta N --ms N` | Turns a platter. `--touch` puts a hand on it |
| `tap X Y` | Touches the screen. `--hold MS` |
| `op NUMBER ARGS --deck 0..4` | Any operation of `mods/bench_keys.h` and `mods/bench_adapter.h`: load a track, read a deck's state |
| `logs [NAME]` | `session`, `mods-log`, `crash-log`, `player-log`, `reload-log` |
| `download-rec [NAME] --check` | The newest recording, or one by name; `--check` looks for faults, exit code 1 when it finds one. Newest is the highest number: the unit's clock starts again at every power-on. A `RECnnn.xztel` beside a recording comes by name only. `xz_hw_test.py` alone is enough, also as a copy in `~/.local/bin` |
| `check-rec FILE...` | The same check on files you have |
| `ota-reload FILE` | Uploads `libxz-mods.so` or `autoexec.bin` and restarts the player with it |
| `stage-stems FOLDER` | Copies raw four-stem sets (a folder `XZ_STEMS`) to the stick in USB 2, or to `--stick usbN/PARTITION`. New files only: a file that is there is left alone, and so is everything outside `XZ_STEMS`. Refused while a deck plays or MASTER REC records. The player reads the index when it starts, so restart it afterwards |
| `self-test` | Connection, wrong token refused, interface, screen, logs. Presses nothing |

`--json` makes every result machine readable. Exit codes: 0 done, 1 refused or a check failed, 2 wrong use, 3 no
connection.

`--deck 1` and `2` are the left and right side of the player, as your hands are. A press reaches the deck that side drives:
with SHIFT pressed twice that is DECK 3 or 4.

A `--delta` is counts per tick of the interface thread; 6480 counts are one turn. How fast the platter seems to turn
depends on that thread's rate, which has to be measured on a unit.

The recording check reports three things: *repeats*, where the audio thread stood still and the hardware played 128 frames
again (`tools/check_recording_gaps.py`); *holes*, digital silence of 1 ms to 1 s in the middle of sound; and *clicks*, one
step far above all others around it. Music with hard edited cuts can have the last one by itself: compare with a recording
of the same track you trust.

## Reload

`ota-reload libxz-mods-development.so` replaces the library in RAM. A power cycle returns to the one on the stick, so a
bad build can never keep a unit from starting. DECK 3/4 lose their CH3/CH4 loopback until the next full start: the
four-deck bridge accepts only the library it was built with (`vendor/tools/xz_quad/contract.h`). To test those decks,
reload an image.

`ota-reload autoexec.bin` replaces the image on the stick and starts it through its own loader. The one before stays beside
it as `autoexec.bin.xzdev-prev`.

What happens, in order:

1. The file arrives, its SHA-256 is compared, and it is read back from where it was written and compared again. A library
   must be an ARM shared object, an image whole 512-byte blocks. Anything wrong ends here, with the player untouched.
2. `ota-reload` is refused while a deck plays, while MASTER REC records, or when the player cannot say. `--force` overrides.
3. A supervisor (`mods/dev_bridge_reload.sh.in`) starts as a process of its own. Only when its script has shown that it
   runs does `ota-reload` say yes; otherwise the command fails with the reason, and the player goes on. The supervisor
   stops the player, puts the file in place with one rename and starts the player as the loader does.
4. The new player must open its port and its interface thread must answer, within 60 s for a library and 90 s for an image,
   and then live 10 s more.
5. If it does not, the supervisor puts the previous file back and starts that. The command prints `rolled-back` and exits 1.
   Should even that fail, the player starts without mods until the next power cycle.
6. The part of the supervisor that does all this runs in a process of its own. If it is cut off, the other part writes that
   down and, when no player runs, restores the previous file and starts it. If both are killed, the bridge of the player
   that runs writes it down.

The build you upload needs the bridge in it and the token must stay on the stick; otherwise nothing can say it is well, and
it is rolled back. `logs reload-log` shows each step, also in `session.txt` as `DEV_RELOAD`; a failed `ota-reload` prints it.

**The first build with the bridge (17ca62f0) cannot reload over the network, not even to a build that can.** It asked
`posix_spawn` to reset every signal in a `sigfillset`. The unit's glibc 2.13 then also resets signal number 65, which does
not exist, and ends the child with status 127 before the shell starts, while the call returns 0 and a PID. So the bridge
reported a supervisor that never ran a line: no log, no restart. Put a newer `autoexec.bin` on the stick by hand once.

## How it stays off

`xz_dev_bridge_start` (`mods/dev_bridge_runtime.c`) runs once, when the player starts. It looks for one path,
`VJTOOLS/dev-bridge.token` on the stick the mods were loaded from (`/media/usb1/...` or `/media/usb2/...`). It returns at
once unless that is a regular file with 16 to 128 printable characters without spaces. Before that point there is no
`socket()`, no thread, no timer and no allocation, and afterwards nothing calls it again: a token added later has no effect
until the next start. No environment variable, setting or screen turns it on, and the player's build has no test switch.

With the token:

- One thread, at normal priority with nice 10, on cores 0 and 2. No new lock, condition variable or real-time thread.
- TCP 46711, tied to `eth0` with `SO_BINDTODEVICE`. If the kernel refuses that tie there is no port. Clients outside
  `eth0`'s own subnet are dropped before a byte is read.
- The token is checked first, in constant time, for every request. A wrong one gets one error without a reason, and each
  further one waits 250 ms longer, up to 2 s.
- The token file is looked at again every two seconds and before every request. When it, or its stick, is gone or changed,
  the port closes and the thread ends.

What it does not protect against: the token travels in clear text, so anyone who can listen on that network can read it.
Use a direct cable or a network of your own.

## Protocol

Version 1. Integers are little endian. One client at a time; a connection carries any number of requests in turn.

Request, 152 bytes and then the payload:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `XZDV` |
| 4 | 2 | version, 1 |
| 6 | 2 | command |
| 8 | 4 | request number, returned in the reply |
| 12 | 4 | flags, 0 |
| 16 | 8 | payload length |
| 24 | 128 | token, padded with zeros |

Reply, 24 bytes, then the payload and, when there is one, its 32-byte SHA-256:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `XZDR` |
| 4 | 2 | version, 1 |
| 6 | 2 | command |
| 8 | 4 | request number |
| 12 | 4 | status: 0, or a negative Linux errno with the reason in words as payload |
| 16 | 8 | payload length |

| Command | Request payload | Reply payload |
|---|---|---|
| 1 status | none | JSON |
| 2 screen | none | 768000 bytes RGB565 |
| 3 operation | u32 op, u32 deck, i32 args[4] | i32 status, i32 args[4] |
| 4 tap | u16 x, u16 y, u32 hold in ms (1 to 3000) | none |
| 5 files | none | JSON: `rec:usbN/<partition>/RECnnn.WAV` or `.xztel`, size, time |
| 6 get | a name: a log's, or one from `files`; up to 255 bytes | the file, as long as it was when asked |
| 7 upload | u32 kind (1 library, 2 image), u32 0, SHA-256, the file | none |
| 8 apply | u32 kind, u32 flags (1 force), SHA-256 | JSON: reload number |

Limits: a header must arrive within 3 s, a payload must not stall for 10 s, a connection may be idle for 15 s. A library
may have 48 MiB, an image 512 MiB, every other payload its exact size or 255 bytes. A request with a wrong magic or
version is dropped without an answer. `get` knows only the names above: no path, and never the token.

## How presses get in

- **Keys, platters, selector**: `uif::IKeyManager::sendKey`, the call the panel readers make for a finger, from the bench
  operations in `mods/bench_keys.c`. They run on the interface thread, which looks at the queue with a try-lock and never
  waits for it. A request it did not take in 1.5 s is withdrawn and never runs late.
- **Taps**: the mods' touch hook, as `TouchPanel::commRxDataProc` calls it, on the bridge's thread. Refused while a finger
  is on the screen or the panel is being calibrated.
- **Screen**: `/dev/fb0`, mapped read only.

## Tests

`python3 source/xdj-xz-toolkit/mods/tests/verify_dev_bridge.py` (Linux, needs gcc; about a minute) runs the bridge's own C
in a stand-in player against the real client: no `socket()` and no thread without a valid token, wrong tokens on every
command, the other interfaces and subnets, every command, real restarts and rollbacks, ASan, UBSan and TSan. It then breaks
each guard and each feature in a copy and fails unless the test for it notices. The stand-in's `posix_spawn` and
`sigfillset` behave as the unit's glibc 2.13, not as the computer's. Root in a container needs `--cap-add
NET_ADMIN --cap-add SYS_NICE` for two of the checks; without them they say so.

## Still to be checked on a unit

- `SO_BINDTODEVICE` and the subnet check on the 3.0 kernel's `eth0`, with DHCP and with a link-local address.
- A tap on both interfaces, and the TouchPanel object it uses (`UiObjectManager` +0x74, read from firmware 1.26's code).
- The platter's rate for a given `--delta`.
- Reload and rollback of a library and of an image: sound, decks, sticks in both ports and Pro DJ Link browsing afterwards.
- Whether a screenshot, a download or an upload can be heard on four playing decks.
