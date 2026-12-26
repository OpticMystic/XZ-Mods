# Jog display packet adapter

`jog_display.c` is the packet and state module; `jog_display_runtime.c` hooks it
into the player. The rest of this page was written for the module as an offline
candidate; the next section is newer and wins where they differ.

## Layouts and covers (JOG DISPLAY MODE)

The jog MCU draws INFO, SIMPLE and ARTWORK itself, with the round mask, rings and
position hand. The player sends it two things:

- **The layout**, bits 4-5 of frame byte 7: 0 INFO, 1 SIMPLE, 2 ARTWORK. Stock
  resolves UTILITY JOG DISPLAY MODE, AUTO included, on every frame
  (`JogCpuCom::setJogDispMode`, 0x258bf4), so the native frame already holds the
  answer. `xz_jd_layout_for` takes it from there and is the only place that
  decides. Stock decks keep their own bits, also while their pictures are restored.
- **The cover**, as the original JPEG file in command 0x33 packets of 58 bytes. The
  first starts with the file's length in 24 bits, so a file may have at most
  4784 * 58 - 3 = 277469 bytes (`Ui_SetJogArtworkData`, 0xed8d0).
  `xz_jd_art_packet` was compared with that function in an emulator: 22618 packets
  over 11 sizes and both sides, all identical.

The cue marks, the waveform and the cover travel in that order in the gaps between
INFO packets, so INFO keeps its rate. The layout is the setting's from the first
frame on, also while the cover is on its way and for a track without one, as on a
stock deck.

## Parity with stock

For the same deck state DECK 3 and 4 send what DECK 1 and 2 send, byte for byte
(only the deck number in frame byte 0x53 differs). `tests/stock_jog_vectors.py` runs
the stock player's own code (firmware 1.26) in an emulator for 39 deck states and
records its packets, lamp bits and layout bits in `tests/jog_stock_vectors.h`;
`tests/test_jog_stock_parity.c` puts the same states through this module.

INFO, command 0x21 (`setControllerDisplayData`, 0xf0a30), times as minutes, seconds,
milliseconds:

| Byte | Content |
| --- | --- |
| 2 | 0x08, plus 1 SLIP on, 2 paused, 4 paused at the cue. A platter held while the deck plays still counts as playing |
| 3 | 2 ON AIR (flashing, 250 ms), 4 AUTO CUE, 8 remaining time, 0x10 platter touched while not slipping |
| 4 | 4 MASTER TEMPO, bits 4-6 tempo range |
| 5 | 1 VINYL, 8 SLIP, 0x10 SYNC, 0x20 SYNC with a beat offset, 0x80 MASTER, 0x40 unless master with a beat grid |
| 6 | 8 QUANTIZE on, bits 4-7 its beat value: 1, 3, 5, 7 for 1, 1/2, 1/4, 1/8, one more without a beat grid; bits 0-1 1: no cue countdown |
| 10 | loop length: 12 is one beat, 13 two, 11 three quarters ... (`xz_jd_loop_size`), 1 no beat size, 0x80 no loop |
| 11-14, 15-18 | time, track length. While a loop point is adjusted the time is that point |
| 21-22, 38-39, 47-48 | BPM twice, the track's own BPM ten times finer, all rounded to a tenth |
| 25-27, 28-30 | loop IN and OUT in ms; bit 23 of IN: not looping. A left loop stays until RELOOP has nothing to return to; without one IN is the cue and OUT 0xffffff |
| 31-33 | current cue in ms, 0xffffff none |
| 34-37 | where the background plays while slipping, else the time |
| 60 | key |

Cue marks, one packet each, sent when they change and after a clear. Bytes 6-9 are the
track length:

| Command | Marks | Entry |
| --- | --- | --- |
| 0x2d (`setCuePointDisplay`, 0xef280) | the first ten memory cues, count in byte 10 | colour, time |
| 0x3f (`setCurrentHotCuePointDisplay`, 0xef018) | hot cues A-H | 1 cue or 2 loop, colour, time |
| 0x30 (`setMemoryHotCuePointDisplay`, 0xeed38) | hot cues stored on the USB | the same |

A colour is its number in stock's table of 64 (`xz_jd_color`).

Lamps and rings (`Player::checkLedStat`, 0x27f074; `JogCpuCom::assemble`, 0x2591e0).
Frame byte 5 bits 0-3 are the PLAY, CUE, LOOP IN and LOOP OUT lamps: this frame is their
only wire, the panel protocol has no such rows. Byte 4 bits 0-2 are JOG RING, VINYL and
SLIP on the display. A flash starts lit when its state begins: PLAY 500 ms, CUE 250 ms,
both loop lamps 300 ms in a loop and the adjusted one 150 ms, the ring 450 ms over the
last 30 seconds and 100 ms over the last 15 with JOG RING INDICATOR on.

The needle: stock sends its fields (byte 0, byte 3 bit 1, 0x5d and 0x5e) as "off", and the
display turns the needle from INFO's time. While SEARCH scans stock sets them, 1/255 of a
turn a step, and turns the needle by the clock at one of five rates (`scan_needle`).

Not the same as stock:

- Memory cues have no colour: the player does not keep rekordbox's colour number of a
  memory point. A memory loop marked active is not flagged.
- The cue countdown (bytes 43-44) stays empty. The display does not show it.

Who does what:

| Step | Thread |
| --- | --- |
| Notice a load, find the cover's path (`jog_art_tick`, every 250 ms) | stock's UI thread; no file access |
| Read, check and test-decode the file (`xz_shart_file`) | artwork worker, normal priority |
| Copy it into an allocation of its exact size, swap it in, free the old one | artwork worker |
| Copy one 58-byte piece into the frame | jog serializer: one bounded try, no wait, allocation or file access |

The worker takes rekordbox's 240x240 `_m.jpg` beside the listed file, as stock does
(`DBSMain_GetDBImgPath`, 0x111364), else the listed file. It applies stock's own
test (`DBSA_imgfile_size_chk`, 0x1a9238: at most 800x800, not CMYK) and refuses a
file without an end marker. The bytes are tagged with the load, the stick and the
stick's generation, and the serializer compares all three on every frame. They are
freed on the next load, on unload, on USB STOP and when the runtime stops.
This works for every drive slot (`shell_media.h`), so also for each stick on a hub.

When the cover does not come at once:

- A read that failed says nothing about the file: the worker tries again, 250 ms later
  and then at doubling intervals, eight times in about 25 seconds. The same happens when the
  display kept the slot busy. A newer load takes the lane from a waiting retry. The
  browse thumbnails work the same way for as long as they are drawn.
- A file still being read when its stick goes is dropped (`slot_epoch`): the next stick
  mounts at the same path and names its files alike.
- A track the library did not know, or knew without a cover, is looked up once more when
  a newer library of that stick is installed (Device Library Plus is read after the
  export).

Memory: one file per deck; the 99 covers of one rekordbox export were 7 to 66 KB.

The cover is sent once per load, so no frame of the stock deck may reach the display
while a side shows DECK 3 or 4: the display would drop the picture, and the adapter
would still count it as sent. Every deck key (PLAY, CUE, pads, jog) holds the
selector's lock for a moment, and the serializer never waits for it. When the lock is
busy it keeps the selection it last read, for at most 250 ms (`side_selection`). If a
stock frame does get out (selection unknown for longer, a real change at the final
fence, a computer owning the display), the next DECK 3/4 frame starts again with the
clears, INFO, waveform and cover (`native_frame_escaped`). That the display drops the
picture on such a frame is inferred from the unit's behaviour, not read from its MCU.

Check: `python tests/verify_jog_artwork.py --mutants` and
`python tests/verify_shell_artwork.py --host-linux`, and
`python tests/verify_hub_artwork.py --mutants` for several sticks; with the stock player at hand also
`python tests/stock_jog_vectors.py RBP --check`. Not checked on a unit yet: that the MCU
draws the marks, the ring and the lamps from these bytes for DECK 3 and 4 as it does for
DECK 1 and 2, including with the loopback cable.

## The module

It performs no
device I/O, address patching, allocation, locking, network access or file I/O.
It has host sanitizer and ARMv7 QEMU behavioral proof against actual native
ARM packet-producer fixtures. Physical MCU rendering remains untested.

## Supported minimum

One state and629248-byte caller-owned storage arena per physical side.
Only the native communications thread for that side may call its API.
Channel1 remains the left physical transport and channel2 remains right.
Selection3/4 changes display identity and content only.

Extra ownership requires a nonzero authoritative native media epoch and
complete retained native batches for INFO, cue, hot cue, memory hot cue,
waveform and artwork. Missing or oversized families reject entry. Never
invent a native clear batch to satisfy readiness. Initialize before native
startup updates, or prime from complete known-current native producer buffers.

`xz_jd_step` receives the original native148-byte assembled frame, before any
override and before native memcmp/copy/transmission. It observes fresh native
local64-byte packets, maintains double-buffered complete family batches, then
selects the output. A native image update starts at packet1 and commits only
after all packets arrive in order. Native artwork producer caps images at4784
packets; wave capacity is bounded at128 and larger inputs refuse readiness.

On extra selection or software media-generation change, five exact native
clear commands precede fresh INFO. INFO supports software elapsed position,
length, ordinary playing/paused, explicit signed native-wire tempo rate,
tempo range and supplied vinyl/master-tempo facts. `tempo_known=1` is required;
the caller must derive wire units correctly from actual software state. Zero
is the tested neutral wire value;10000 is not assumed unity. Range0 disables
the range indication. It claims no native track number, BPM,
cue, loop, slip, sync, artwork or waveform. Stored user settings are untouched.

On telemetry expiry, future timestamps, missing snapshots or invalid timing,
the selected extra deck remains3/4. Five clears precede native source-invalid
INFO with no stale time or track content. `XZ_JD_STALE` lets the central UI
state that display telemetry is unavailable. It must not silently change
physical input selection. Fresh coherent telemetry restarts clearing and INFO.

Only explicit native1/2 selection starts restoration. Five physical-side
clears precede retained INFO and complete cue/wave/art batches. Paused native
content restores without another playhead update. INFO is interleaved every
eight replay steps so moving native time can update without starving image
replay. Native display mode resumes after replay. If a native media epoch is
invalidated during replay, source-invalid native INFO replaces stale data
until complete current batches are captured.

The native local sequence counter is observed separately from the emitted
sequence. After ownership begins, the adapter maintains a coherent output
sequence when replaying and later passing through native packets. CRC16 is
recomputed using the native 32-bit-word reversal and upper-halfword layout.

## Ring/status proof

`prove_outer.py` runs the full native `JogCpuCom::assemble` against34 LED
rows. All changing native LED fields collapse through the adapter's quiet
mask to the exact native LED-off/ring-disabled result, except JOG RING, which
stays lit. The software deck's own lamps are added after it.
Native ring-disabled position fields at frame0x5d/0x5e are0x7f, not0.
Unknown fields, physical routing, screensaver/calibration controls and
brightness configuration remain native. PC/HID or calibration ownership
returns `XZ_JD_UNSUPPORTED` without modifying the frame.

## Integration gates

1. Fingerprint the exact ELF before any future hook. Evidence input SHA256 is
   `3a7c6c507ea67b2484d0cbc58136a495374c8ede5eeef1ffdffcfe86c7a3dae3`.
2. Keep all adapter calls in each side's existing native serializer thread.
   Snapshot publishers must supply a coherent immutable copy via their own
   existing synchronization. Never mutate this state from UI/player threads.
3. Native media epoch must come from actual native media identity, not track
   number or duration. Assign that epoch only at a proven native queue reset
   or producer-generation boundary. Old queued packets must not be tagged as
   a new media epoch. The packet bytes cannot independently prove identity.
4. Retained native cache priming must finish before enabling3/4. Current code
   deliberately refuses ownership if boot capture or current-image priming
   is incomplete. Source buffers are not read by address in this module.
5. Coordinate selection with the existing input/deck owner. Feed fresh
   software generation, monotonic capture time, elapsed milliseconds,
   length, paused flag and known tempo/mode facts; handle `STALE`, `NOT_READY` and `UNSUPPORTED`
   visibly in the main UI.
6. Separately qualify MCU logical3/4 command-header acceptance, clear command
   rendering, timing cadence and physical return-to-native behavior. Host,
   ARM and QEMU checks do not establish physical acceptance.

These gates are explicit hook integration work. This packet/state module is
complete as an offline candidate; it does not make the physical feature ready.

## Reproduce

From the monorepo run
`python tools/xz-four-deck-lab/jog-display/test_c_adapter.py MODS EVIDENCE`.
MODS is this directory; EVIDENCE is
`E:/Codex/xz-jog-offline-20261021/display`.
The runner uses independently emitted ARM JSON fixtures, GCC C11 with
`-Wall -Wextra -Werror`, host ASan/UBSan, then static ARMv7 GCC and QEMU.
It writes exact source, fixture and binary hashes to
`EVIDENCE/c-adapter/receipt.json`.
