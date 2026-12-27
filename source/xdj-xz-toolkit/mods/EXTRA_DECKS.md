# Software decks 3 and 4: completion candidate

This candidate extends the four-deck runtime from `6dc3230`. It supplies two
independent software players to the existing USB audio transport. Native decks
1 and 2 keep their existing players. The bridge and standalone POC application
must not own the audio interface at the same time as this runtime.

The changes have host and emulated ARM coverage. They still require an isolated
load check and a controller trial for this exact binary. Earlier clean CH3/CH4
tone tests on both USB ports qualify the transport, not these player features.

## Controls

The following controls apply when a side is assigned to software deck 3 or 4.
Existing native routing remains in use when that side selects deck 1 or 2.

| Control | Software-player behavior |
| --- | --- |
| SHIFT twice / existing deck selector | Switch the side between its native and software player; tempo pickup prevents an immediate fader jump. |
| LOAD | Existing Classic or FLAGSHIP browser path loads the selected track into the assigned software player. |
| PLAY / CUE | Existing independent transport, back cue and cue audition. PLAY starts at full speed at once. In VINYL mode PAUSE brakes to a stop at the VINYL SPEED ADJUST rate (manual p.45); PLAY during a brake returns to full speed at once. |
| HOT CUE / BEAT LOOP / SLIP LOOP / BEAT JUMP | Set the software deck's pad mode; the native deck's mode is unchanged. SHIFT + HOT CUE (CALL) makes the pads inert. |
| Pads, HOT CUE mode | Store, play and (SHIFT) clear hot cues. Set during loop playback, the pad stores the loop; calling it loops, and loop edits update the pad (p.53). rekordbox loop hot cues load as loops. With SLIP on, a held hot cue plays from the cue; its release, or four beats (p.59), returns to the background position. |
| Pads, BEAT LOOP mode | 1/4, 1/2, 1, 2 / 4, 8, 16, 32 beats from the press (p.56). The running loop's pad exits it; another pad resizes it from the same IN. |
| Pads, SLIP LOOP mode | 1/16, 1/8, 1/4, 1/2 / 1, 2, 1/3, 3/4 beats while held; release continues from the background position (p.62). |
| Pads, BEAT JUMP mode | A/B back/forward 1 beat, C/D 2, E/F 4, G/H 8 (pp.56-57). With a loop set the loop moves. The pair layout is assumed from Pioneer's usual order; confirm on a stock deck. |
| DIRECTION REV | Toggle reverse playback at the same rate; it stops at the track start (p.42). With SLIP on, held: reverse while down, then the background position on release or after eight beats (p.59). |
| SLIP | Toggle slip; a load turns it off (p.60). With VINYL on, PAUSE keeps playback running in the background and PLAY resumes from there (pp.58-59). Beat/slip loops, manual loops and held hot cues then continue in the background; RELOOP/EXIT returns to the background position (p.61). |
| VINYL SPEED ADJUST | Captured code `0x4123`, operation 5, value 0..1. Controls the pause brake from 30 ms counterclockwise to 3 s clockwise, about 300 ms at centre. PLAY remains instant. The timing curve still needs comparison with a stock deck. |
| TEMPO RANGE | Cycle ±6%, ±10%, ±16%, WIDE. WIDE covers stopped speed through +100%. The fader moves in the stock steps: 0.02 % (±6), 0.05 % (±10, ±16), 0.5 % (WIDE). |
| TEMPO RESET | Toggle original speed; retain the fader setting for release from reset. |
| SYNC | As on stock decks 1/2 (owner-observed, `stock-sync-spec.md` S1-S8). A press takes the master's tempo at once and the lamp lights steady; with QUANTIZE on it also snaps to the nearest beat and holds it. A side nudge on this deck, or on the master, leaves a beat offset that SYNC keeps: the tempo stays matched, the trim holds the offset instead of closing it, master tempo changes keep it, and the SYNC lamp (and jog SYNC indicator) flash while it lasts (S4, S7, S8). A nudge on a master bends only its own playback; followers, and what a DECK 3/4 master publishes to native followers, keep the tempo setting (S8). SYNC off keeps the phase and the synced tempo; the trim fades out over 250 ms, and the tempo fader picks up from there (S2). SYNC on again snaps to the nearest beat (S3, S5). A pause, jump, load, master change, clock gap, platter-top scratch here or hold on the master's platter top finds the beat again on its own (re-snapping at most once a second) and ends a kept offset; stock behaviour for these is unobserved. The follower's tempo fader is locked while synced. A press toggles once; held 1 s (stock's hold notification) it also runs Instant Doubles (below). |
| Instant Doubles | SYNC held 1 s, or LOAD twice within 500 ms (stock's key input sends the second press as operation 1). As stock does (Sentinel, firmware 1.26 0xae324), the deck takes the sync master's track, position and play state: DECK 1/2 when a stock deck is the master, with its tempo, forward and without its loop; the other software deck otherwise (master or not), with its loop. A DECK 1/2 side takes a DECK 3/4 master's track the same way: LOAD by id, stock's seek 300 ms ahead of the master so the stick has been read there, then PLAY without the vinyl spin-up and a seek to the master's place of that moment; SYNC is lent to the deck until it has the master's tempo and goes back to what it was; SYNC, if on, then holds the beat. Both ways the copy is aimed at where the master will be when the copy is heard, as stock's own duplicate is (0x4ed78): a deck 3/4 sounds one USB queue (about 33 ms on the unit) after it is told to, and the first read at the copy's place is done before the aim is taken (`tests/test_doubles_landing.c`: within 1 ms; it was 33.5 ms late, more with a slow stick). |
| MASTER | Make this deck the master; it takes master at once and the MASTER lamps show it when it commits (no pending notice, M1). Stock confirming its own master is not a DJ choice and does not cancel the request. With no master yet, the first deck to play an analysed track becomes master, DECK 3/4 included (p.64). When the master pauses, master passes at once to the next playing deck: a playing deck with SYNC on first, then in order (from 3: 4, then the native decks; from 4: native, then 3) (M2). In VINYL mode it passes at the pause press, while the deck brakes. A paused native master hands over to a playing DECK 3/4 at once, unless the other native deck plays: then the firmware's own 1/2 handoff gets 300 ms to act. Holding the master's platter top (VINYL, native or DECK 3/4) for 300 ms hands master to the other synced, playing deck (M4). Loading a track on the master (a DECK 3/4, or a native master whose track changes) hands master to the other playing deck; the loader keeps SYNC and follows at the shared tempo (M5). A handoff never changes the tempo: while a loaded DECK 3/4 stays the chosen master (a seek, beat jump, reload, VINYL pause or hold renewing its lease), the engine names no master meanwhile instead of the old native one (M6). A LINK (external) master is never taken. Channel-fader-down handoff (M3) needs fader positions this runtime cannot read yet. Native decks 1/2 cannot follow a software master. |
| SEARCH | Paused: each press moves the position half a frame (CUE then sets it, p.45). During LOOP IN/OUT adjust: each press moves that edge half a frame (pp.47-48). Playing: held, scans forward or back at 4x (provisional; the manual gives no speed). Held while the jog turns (Super Fast Search, p.41): scans in the jog's direction at 4x to 8x by how fast it turns (8x per turn a second, provisional); a jog still for 150 ms returns to normal play; the release ends it. |
| CUE/LOOP CALL | During loop playback: loop 1/2X and 2X. Otherwise: call the track's stored memory point before or after the position; the deck pauses there, and a memory loop is set so PLAY loops (p.51). |
| TRACK SEARCH | Back: the point the track cued to at load, play state kept; twice within 500 ms (provisional): the previous track in the browsed order (p.40). Forward: the next track, at its load cue. Held while the jog turns (Super Fast Track Search, p.41): one track per eighth of a turn through the browsed order; the deck loads the track it stops on after 400 ms still, or at once when TRACK SEARCH is released (step size and wait provisional). |
| HOT CUE AUTO LOAD | UTILITY HOT CUE AUTO LOAD, read as on the stock decks (p.55; rekordbox SETTING, the stock default, until a value is read): rekordbox SETTING loads a track's hot cues only when rekordbox flagged it, and not on a track search; ON on every load and track search; OFF never. Hot cues not loaded stay in the HOT CUE CALL bank. |
| AUTO PLAY MODE | UTILITY AUTO PLAY MODE, as read while MODERN runs (CLASSIC keeps the last value read): ON, a track played to its end loads the next track of the browsed order and plays it from its start (p.120); OFF, after the last track, or a jog to the end, the deck stays at the end. |
| TIME MODE / AUTO CUE | A short press switches elapsed/remaining time for every deck, held 1 s it switches AUTO CUE; with SHIFT only the side's deck. Stock still gets the key for the native decks. AUTO CUE off: a load lands at the track start, and loading while playing keeps playing. |
| QUANTIZE | DECK QUANTIZE switches quantize for every deck, the native decks through stock as before; SHIFT + DECK QUANTIZE switches only the deck of that side (manual, Quantize). With QUANTIZE off, SYNC follows tempo only. With QUANTIZE on, cue, LOOP IN/OUT, hot cue and beat/slip loop points land on the beat grid (1-beat value; QUANTIZE BEAT VALUE is not readable), and a hot cue played mid-beat keeps the beat position. |
| MASTER TEMPO | Preserve pitch while changing playback speed using stereo WSOLA. |
| LOOP IN / OUT | Set loop boundaries; LOOP OUT on its own takes the cue point as IN (p.47). During a loop, enter boundary adjustment and move the selected edge with the jog or SEARCH; press again or wait ten seconds to leave adjustment. |
| Hold LOOP IN | After one second while playing, a four-beat loop from the press (on the beat with QUANTIZE). Beat length from the grid, else the track BPM, else 120 BPM. |
| SHIFT + LOOP IN | Retrigger the active loop. |
| RELOOP / EXIT | Exit the active loop or return to its stored boundaries. |
| VINYL | On at start, as the stock decks. Enables touch hold and bidirectional scratching. In CDJ mode, jog touch is ignored and the existing jog bend remains. |

Loop adjustment uses half a CD frame per jog tick. IN adjustment is bounded to
thirty CD frames around the entry point. While an edge moves the loop plays on: the
audio already queued for the wire is kept, and only an edge that cuts it (OUT pulled
before what is heard, or before queued audio with no wrap ahead of it) restarts play
from what is heard, inside the loop. A loop under adjustment stays at least half a
frame long, the stock engine's minimum (LoopAdjust::MIN_LOOP_WIDTH, 294 samples at
44.1 kHz); `tests/verify_loop_adjust_jog.py` measures what the turn sounds like. Loop wrapping does not flush the USB
queue on every wrap. Cue jumps cancel the active loop but retain its boundaries
for RELOOP.

Vinyl hold submits no new audio until the jog moves. Forward and reverse motion
produce actual PCM; release restores the preceding playing or paused state.
Direction changes flush once to the heard position. One platter revolution moves
1.8 seconds of audio; the hardware build uses 6480 counts per revolution, the
stock deck's own scale (`playengine::JogPulse`: 1.8 s per rotation at 12.25
samples per pulse, `JOG_MAX_COUNT` 6480; `build.py --jog-counts-per-rev`) and
host fixtures use 360.

A platter released while turning (a backspin) keeps control until its counts
stop for `XZ_XP_COAST_QUIET_MS`, then play resumes where it came to rest. Speed
samples do not end the spin while counts still arrive. When playback falls behind
the platter (faster than `XZ_XP_SCRATCH_RATE_MAX`, or a stalled worker pass), a
full motion ring extends its newest same-direction leg instead of dropping the
rest of the gesture. The side nudge follows the stock deck's law (firmware 1.26,
`Player::controlPitchbend`): with the platter speed v in normal speeds (one turn
per 1.8 s), the bend is 0.12 x (|v| - 0.5) above half a normal speed and nothing
below, held within 42 %, and a turn against reverse playback slows it. The speed
is estimated from the counts, per revolution, not per count.
`tests/verify_jog_feel.py` checks both through the production decoder. Scratch
latency still needs physical acceptance.

## Additional stock controls

- MEMORY stores the current cue or loop. DELETE removes the called memory point. Hot-cue edits and loop-hot-cue boundary edits also request a save.
- The deck snapshot publishes the working memory points, and FLAGSHIP maps them to its existing waveform markers.
- Software-deck cues persist in `xzmods-cues-TRACK_ID.bin` in that track's ANLZ directory. Rekordbox's DAT, EXT and database files remain unchanged; native decks and rekordbox do not read this sidecar. A fresh software-deck load restores the saved cues after reading the export.
- A separate writer thread serializes edits from both decks. The audio workers enqueue changes into a fixed 16-job queue and perform no filesystem writes. Each job rechecks the selected USB's media generation, opens the ANLZ directory through the allowed USB root, writes a bounded temporary file, then renames it. Concurrent edits merge per pad or memory point rather than replacing another deck's changes.
- `XZ_MODS_SETTINGS_READONLY=1` prevents every save request. Edits still work for the session. A full queue or failed save is reported without discarding the session cue. Saved files have a version, track identity, duration, bounds and checksum checks. Invalid saved data leaves the rekordbox export available.

- The dedicated 4/8BEAT button uses captured code `0x4118`. Press starts a four-beat loop, hold extends it to eight beats, and a press during loop playback halves the loop. SHIFT doubles the loop.
- Press HOT CUE again while already in Hot Cue mode to enter CALL. Choosing a saved pad recalls it without moving playback. Press HOT CUE again to finish; pads not selected are cleared from the working bank. The source export remains unchanged.
- Rekordbox active loops engage when forward playback reaches the stored start. The DAT PCPT status must explicitly be 4. The public [crate-digger ANLZ schema](https://github.com/Deep-Symmetry/crate-digger/blob/main/src/main/kaitai/rekordbox_anlz.ksy) documents this field. Malformed or out-of-track loop boundaries are rejected.
- Hold SYNC or double-press LOAD to duplicate the other software deck's track, current position, tempo, direction and loop. Native-deck sources are not supported by this path.
- Emergency Loop replays the last four beats of accepted PCM from RAM when the track cannot be read any more: after a read failure, and when the stick of a playing deck is pulled (one stick of a hub, the hub itself, or a stick in a port). It requires a full four-beat history in the current generation and uses an eight-second cache per deck, about 2.7 MiB each. Scratch, reverse, scan and braking audio are excluded. The four beats are counted at the deck's tempo, without a side nudge or SYNC trim of that moment. The loop follows the last accepted sample without a flush, so the beat goes on.
  - A pull reaches the decks through `usb_release.c` (`xz_usb_release_stick_gone`, or the port's unmount when no device of the port is left: `xz_ur_all_pulled`), `extra_decks.c` `decks_let_go` and `xz_xp_stick_pulled`. The deck closes every file it had on the stick and answers LOOPED. A complete RAM copy comes first: that deck plays the track itself on (KEPT).
  - USB STOP and EJECT are deliberate and still unload a deck without a RAM copy. A deck that already loops keeps its loop through them.
  - Without sufficient history nothing changed: a read failure pauses with TRACK CANNOT BE READ, a pull unloads the deck. A deck that is paused, scratching, in reverse or braking when its stick is pulled is unloaded too.
  - PLAY and CUE pause the loop, PLAY goes on where it stopped, LOAD (from another stick, also one already under way at the pull) replaces it. Other deck controls are ignored. Putting the stick back does not resume the track: load it again.
  - MODERN shows the red EMERGENCY LOOP banner with CHOOSE TRACK on the lane for as long as the deck holds the loop; CLASSIC names the deck in its top bar (`ui/play_notice.h`).
  - `tests/verify_emergency_unplug.py` checks it sample for sample. What the unit does when a stick is really pulled still needs physical acceptance.

## Display behavior

FLAGSHIP receives software tempo range, Master Tempo and vinyl state through the
existing deck model. Classic displays four waveform lanes, range/MT/V readouts,
loop tint and short notices for loop edits and transport problems. Notices remain
visible briefly after the audio route disappears.

The preview harness renders the actual C drawing code. Classic previews are
composites over a retained controller screenshot; they are not new device
captures. The two-deck shell fixtures remain pixel-identical to the baseline.

The candidate also integrates the separately reviewed 260-byte shell-proof
reader correction. Its offline fixtures check the exported ABI, exact ELF hash,
mapping and process identity. A read is explicitly non-atomic; stable routing
fields are compared while rendering counters may advance.

## Audio and formats

The existing WAV, FLAC, MP3 and Vorbis decoder paths remain. AIFF adds stereo PCM
8/16/24/32-bit and AIFF-C `NONE`, `twos`, `sowt`, `fl32` and `FL32`, at integer
sample rates from 32 to 96 kHz. Unsupported compression, malformed chunks,
non-finite float samples and invalid bounds are rejected.

The MP3 reader now seeks in logical, encoder-delay-trimmed PCM coordinates.
Forward seeks discard the required logical delta. Backward seeks restart the
decoder and discard to the target. Tests compare arbitrary reads, including
near EOF, with a sequential PCM reference. This fixes positioning but does not
provide an MP3 seek index; backward cue/scratch latency on long MP3 tracks needs
hardware qualification.

Master Tempo uses a worker-owned fixed-memory WSOLA implementation with one
alignment for both stereo channels. A source cache retains overlap and appends
the missing tail, avoiding repeated backward decoder seeks during ordinary
forward playback. It resets on load, jumps and mode changes. Scratch rendering
bypasses the stretch processor.

The method follows Roelands and Verhelst,
[Eurospeech 1993](https://www.isca-archive.org/eurospeech_1993/roelands93_eurospeech.html).
The AIFF parser follows Apple's
[AIFF/AIFF-C format specification](https://www.mmsp.ece.mcgill.ca/Documents/AudioFormats/AIFF/Docs/MacOS_Sound-extract.pdf).
Control behavior was checked against the public XDJ-XZ operating instructions,
pages 47–50, retained locally as `E:/Claude/xz-ui-manuals/XDJ-XZ_DRI1625B_manual.txt`.
No new native hooks, firmware analysis, vendor decoder changes or downloads were
used for these additions.

## Reproduce the offline checks

From this directory, substitute the local Zig path and fresh output directories:

```powershell
python verify_extra_player.py --zig <zig.exe>
python verify_extra_features.py --zig <zig.exe> --output <features-output>
python verify_deck_select.py --zig <zig.exe>
python verify_shell_runtime.py --zig <zig.exe>
python -m unittest discover -s . -p test_read_shell_proof.py
python verify_extra_arm.py --zig <zig.exe> --build <runtime-build> --output <arm-output>
python ui/preview_four_deck.py --zig <zig.exe> --screen <retained-screen.png> --output <preview-output>
```

The player suite runs assertions, a deliberately broken back-cue mutation,
UBSan, ASan, TSan, route-connector checks and the unchanged USB transport tests.
TSan retries only its startup address-mapping collision, at most three times;
an actual race fails immediately and failure to start is not reported as a pass.

The feature suite checks pitch, duration, stereo independence, reset/silence,
bounded reads, AIFF malformed inputs, notice geometry and MP3 seek parity.
It uses an already installed FFmpeg only to generate the test MP3.

The ARM verifier uses QEMU with the actual VFP player/media objects from the
runtime build. Its receipt labels execution as emulated and hardware performance
as unverified. Synthetic pitch tests do not establish subjective music quality.

## Remaining acceptance and scope

- Run the exact runtime's isolated device smoke check, then prepare a new trial
  image and kit version. `private_usb.py` requires that device receipt. Do not
  substitute an emulation receipt or overwrite frozen v2.
- Under the hardware-session owner's lease, verify the current PID, exact
  runtime, stopped decks, selected removable media and rollback before loading.
  A changed PID or USB volume invalidates an older acceptance session.
- Reproduce the owner-reported native physical LOAD issue separately. There is
  no new native LOAD fix in this candidate.
- Test four real tracks together, both interfaces, deck switching, pickup,
  loops, Master Tempo, scratch, queue underruns and CPU headroom. Start with
  PCM WAV/AIFF, then test long compressed tracks and repeated backward seeks.
- Qualify reconnect and route loss, including Classic notices. The independent
  POC application must remain closed while the runtime owns the interface.
- AAC-LC in MP4/M4A plays through `audio/aac_reader.h` and the vendored FAAD3
  decoder (`audio/vendor/faad3/UPSTREAM.md`), on the stock player's untrimmed
  timeline. ALAC, HE-AAC, protected and raw ADTS files are refused by name.
  Prepared stems work on an M4A as on a FLAC (`audio/OVERCUE.md`): mutes, levels,
  BYPASS, Instant Doubles and the emergency loop, sample for sample.
  Emulated and host-tested only: play the same M4A on a stock deck and on
  deck 3 and 4, check the beat grids line up and listen for dropouts with all
  four decks on AAC.
- Lamps follow the manual's states (`xz_extra_lamp`, ui/native_led.c): PLAY lit
  while playing and flashing when paused or while CUE is held; CUE lit while playing
  or at the cue, flashing elsewhere; LOOP IN/OUT lit, flashing in a loop, with the
  adjusted end flashing and the other off (pp.47-48). These four lamps are wired to the
  jog frame (`jog_display.md`), with stock's flash rates. RELOOP/EXIT, REV, SLIP, VINYL, SYNC
  (while on), MASTER, MASTER TEMPO, TEMPO RESET and the pad-mode buttons. Two
  limits remain. The hook only edits records the native packet already carries.
  Flashing alternates the qualified ON/OFF states every 250 ms; physical cadence
  remains unverified. `read_feedback_capture.py` reads the native
  status records, the native pad colours per pad page and the code table that
  qualifies both and finds the VINYL SPEED ADJUST code.
- Beat-loop/slip-loop pad colours are provisional (`XZ_EXTRA_PAD_*_RGB`) until
  the pad probe captures the stock values. Uncoloured rekordbox hot cues light
  green, loops orange (p.54).
- Jog-display output remains with the root thread. The stopped jog-display
  analysis has not been resumed here.
- Not yet stock: native/rekordbox visibility of software cue edits;
  waveform needle search
  is refused while playing (stock NEEDLE LOCK default) because the UTILITY setting is not readable.
- Touch deceleration in VINYL mode and slip during scratching belong to the
  jog-coast work. Quantize, memory-point recall and software following of native
  tempo and phase are covered by the offline checks. Physical acceptance remains open.

`audio/usb_transport` remains byte-identical to its recorded upstream source.
The player and new stretch module retain GPL-2.0-only notices; the AIFF reader
is MIT. The existing distribution/license question remains open. This is a
private development candidate, with no public push, release or firmware/storage
write.
