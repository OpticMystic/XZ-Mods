# Stock parity: XDJ-XZ controls and functions under XZ Mods 0.6.0

Audit of every control and function in the XDJ-XZ operating instructions (DRI1625B, "the manual") against
XZ Mods as released in 0.6.0 (`7235e9c0`), with the gaps found and what this branch
(`fix/stock-parity-060`) did about them. Written 2026-11-23 from source, tests and pass reports. Nobody
had the unit: every "works" on decks 1/2 means "the mods do not touch it", never "seen working".

## How to read it

Three columns per function:

- **Decks 1/2**: the stock decks, with the mods loaded and the side driving its stock deck.
- **Decks 3/4**: the mods' software decks (loopback cable, SHIFT pressed twice).
- **Screen**: the MODERN interface (the FLAGSHIP shell, the default since 0.5: `settings.c:19`
  `.ui_interface=XZ_INTERFACE_MODERN`), which replaces the stock play, browse, tag list, search, info,
  SHORTCUT and UTILITY screens. CLASSIC keeps the stock screens with overlays; where CLASSIC differs it says so.

Status words: **works**, **partly**, **missing**, **broken** (by a mod: stock had it, the mods take it away),
**n/a** (not applicable: the function is mixer or hardware only, or has no deck 3/4 meaning).
**Sure** is how certain the row is: **H** read in code and covered by a test or a pass report, **M** read in
code, **L** inferred (no code path found, or depends on stock behaviour nobody observed).

"Diagnosis pending" marks a user report that the two diagnosis passes (`C:\xzb\fb1123\controls`,
`C:\xzb\fb1123\timing`) own; this audit lists it but does not rediagnose it.

## 1. What the mods intercept on decks 1/2

Hardware functions on decks 1/2 count as working only where no mod takes the input or replaces the screen.
Every input path was checked:

| # | Interception | Where | Effect on stock |
|---|---|---|---|
| I1 | Deck keys on a side driving its stock deck | `deck_select.c:7-12`, `runtime.c:619-665` | Pass to stock unchanged (SHIFT is only observed for the double press). |
| I2 | **HOT CUE pads A-D become stem mutes** while the STEMS feature is on (default on, `settings.c:19` `.stems=1`, stem page 0 = HOT CUE, bank A-D) | `ui_runtime.c:2908-2956`, `ui/stem_pads.c:23`, pad lights `ui_runtime.c:3020` | In 0.6.0 pads A-D in HOT CUE mode muted stems and lit in stem colours **on every track, with or without stems** (`stem_controls_active` was global, not per track), so stock hot cues A-D could not be set, played or shown on decks 1/2. Documented as a feature for stem tracks (`manual/chapters/hardware.md:146-176`). **Implemented, unit check pending:** only a track with stems turns A-D into stem pads; any other track keeps stock hot cues. |
| I3 | BEAT JUMP pads take the mods' own jump sizes (MY SIZES on by default, `ui/beat_jump.h:9`) and SHIFT + BEAT JUMP opens a second page | `ui_runtime.c:2950-2966` | Stock beat-jump pads replaced by `xz_runtime_beat_jump`. Smoothness: diagnosis pending (timing). |
| I4 | SHIFT + SYNC = KEY SYNC | `ui_runtime.c:2925-2945` | No stock meaning in the manual; plain SYNC and SYNC held (Instant Doubles) still reach stock. |
| I5 | SHIFT + a pad-mode button with the stem engine present | `ui/stem_pads.c:8-27` | Picks the stem pad page; no stock meaning in the manual. |
| I6 | MASTER TEMPO while KEY SYNC is engaged | `ui_runtime.c:1340-1360` | That one press ends KEY SYNC instead of toggling Master Tempo; otherwise stock. |
| I7 | Gate cue / smart cue | `runtime.c:654`, `cue/` | Off by default (`runtime.c:691`). |
| I8 | MODERN shell: every browse-section key, the rotary selector and the whole touch screen | `shell_runtime_core.c:16-37`, `shell_runtime.c:3553` | See section 5. LOAD on the play screen is inert (`shell/shell.c:445`). |
| I9 | TRACK SEARCH (GLOBAL key path) | `deck_select.c:400-406` | On a stock side it goes to MODERN's list for a track MODERN loaded from one (`ui_runtime.c` key hook, `xz_shell_runtime_track_search`), else to stock. Super Fast Track Search: cause found and fixed, unit check pending (D6). |
| I10 | REKORDBOX button | `settings.c:19` `.rekordbox_press=XZ_REKORDBOX_INTERFACE`, `shell_runtime_core.c:94-104` | Press switches MODERN/CLASSIC by default; the stock action (rekordbox EXPORT library over LINK Export) is on SHIFT + REKORDBOX (`.rekordbox_shift=XZ_REKORDBOX_STOCK`). |
| I11 | Native hooks that keep stock behaviour | USB STOP / unload / record-complete (`ram/removal.c:148-156`), load and track info from RAM (`ram/presentation.c:163-173`), stem audio (`audio/runtime.c:1023-1025`), CLASSIC skins (`ui/native_skin_runtime.c:506-513`), lamps (`ui/native_led.c:382`), jog LCD (`jog_display_runtime.c:881`), SYNC with decks 3/4 (`sync_link_runtime.c:1040-1055`) | Each keeps the stock result for decks 1/2 by design; covered by the passes that built them. |

## 2. Deck section (manual pp.32-65)

| # | Stock control / function | Page | Decks 1/2 | Decks 3/4 | Screen | Evidence | Sure |
|---|---|---|---|---|---|---|---|
| D1 | PLAY/PAUSE | 40 | works | works | works | I1; `extra_player.c:3241-3266` | H |
| D2 | Pause in VINYL brakes at VINYL SPEED ADJUST | 45 | works | works | n/a | `extra_player.c:3249-3260` | H |
| D3 | SEARCH scan held | 40 | works | works (4x, speed provisional) | n/a | `extra_player.c:3274-3291`, EXTRA_DECKS.md | M |
| D4 | **Super Fast Search** (SEARCH held + jog) | 41 | works (untouched) | implemented, unit check pending: the jog scans in its own direction at 4x to 8x by its speed; a still jog returns to normal play; SEARCH released ends it (was: the jog bent the speed) | n/a | `extra_player.c` `fast_search_turn`, `test_extra_player.c` `test_super_fast_search` | H |
| D5 | TRACK SEARCH: next track / start of track / twice: previous | 40 | works | works (twice window 500 ms provisional) | n/a | `extra_player.c:3099-3137` | H |
| D6 | **Super Fast Track Search** (TRACK SEARCH held + jog) | 41 | implemented, unit check pending (was: broken after a MODERN load, and stayed on the same track on a playing deck with LOAD LOCK on). A load by id (message 0x40e) gives stock no list position and runs `Total_Main_CheckLoadLock` (0xbf0e4 -> 0xbddd4), whereas stock's own track search (0x4b1) never checks LOAD LOCK. The mods step MODERN's list, release stock's held TRACK SEARCH back on the first jog turn, swallow platter-top touch (0x4306) begun during the hold so VINYL mode does not brake, and pass a one-shot TRACK SEARCH ticket to `classic_load.c`'s `Total_MainLoadMessageProc` / `Total_Main_CheckLoadLock` hook so TRACK SEARCH 0x40e loads work on a playing deck under LOAD LOCK while ordinary LOAD stays locked. After a CLASSIC load stock's own works | implemented, unit check pending: the jog steps through the saved order (including top-platter spin in VINYL mode and playing decks under LOAD LOCK, matching `Player::touchJog` 0x6bef0 and 0x4b1) and the deck loads the track it stops on, or the one reached when TRACK SEARCH is released | n/a | decks 1/2: `shell_runtime.c` `xz_shell_runtime_track_search`, `ts_stock_busy`, `classic_load.c` `xz_classic_load_track_search`, `shell_runtime_core.c` `xz_shrt_ts_jog`, `ui_runtime.c` `stock_track_back_up`, `tests/verify_track_search.py`; decks 3/4: `extra_player.c` `track_search_turn`, `scratch_touch`, `deck_select.c:404-412`, `test_extra_player.c` `test_super_fast_track_search` | H |
| D7 | Tempo slider, 0.02/0.05/0.5 % steps | 41-42 | works | works | works | EXTRA_DECKS.md TEMPO RANGE | H |
| D8 | TEMPO range ±6/10/16/WIDE; WIDE -100 % stops | 42 | works | works | works | `extra_player.c:3152-3163` | H |
| D9 | MASTER TEMPO; kept after power off | 42 | works (I6) | partly: works, not kept after power off | works | `extra_player.c:3221-3234`; no persistence found | M |
| D10 | DIRECTION REV | 42 | works | works | n/a | EXTRA_DECKS.md | H |
| D11 | JOG MODE (VINYL) / normal | 43 | works | works | n/a | `extra_player.c:3168-3170` | H |
| D12 | Scratch | 43 | works | works | n/a | `extra_player.c:1744-1804` | H |
| D13 | Pitch bend (outer ring) | 44 | works | works (gain provisional) | n/a | `extra_player.c:1806-1811` | H |
| D14 | Frame search (paused jog, 1.8 s per turn) | 44 | works | works | n/a | `extra_player.c:1812-1815` | H |
| D15 | JOG ADJUST knob | 44 | n/a (mechanical) | n/a | n/a | | H |
| D16 | VINYL SPEED ADJUST knob; UTILITY TOUCH&RELEASE / TOUCH / RELEASE | 45 | works | partly: pause brake only; touch deceleration and the UTILITY mode are not followed | n/a | EXTRA_DECKS.md (jog-coast work) | M |
| D17 | Set cue point (CUE while paused) | 45 | works | works | n/a | EXTRA_DECKS.md | H |
| D18 | Adjust cue point (SEARCH at cue, 0.5 frame) | 45-46 | works | works | n/a | `extra_player.c:3282-3287` | H |
| D19 | Back Cue | 46 | works | works | n/a | | H |
| D20 | Cue Sampler (hold CUE) | 46 | works | works | n/a | EXTRA_DECKS.md PLAY / CUE | H |
| D21 | Real Time Cue (LOOP IN while playing) | 46 | works | works | n/a | EXTRA_DECKS.md LOOP IN / OUT | M |
| D22 | Manual loop IN / OUT | 47 | works | works | works (loop shown) | | H |
| D23 | Loop In / Out Adjust (jog or SEARCH, ±30 frames, 10 s timeout) | 47-48 | works | works | works (edge shown, 0.6.0) | EXTRA_DECKS.md loop adjustment | H |
| D24 | RELOOP / EXIT | 48 | works | works | n/a | | H |
| D25 | 4-beat loop (4/8BEAT, or LOOP IN held 1 s); 120 BPM fallback | 49 | works | works | n/a | EXTRA_DECKS.md Hold LOOP IN, 4/8BEAT | H |
| D26 | 8-beat loop (4/8BEAT held) | 49 | works | works | n/a | | H |
| D27 | Loop Cutter / Loop Double (CALL keys, 4/8BEAT, SHIFT + 4/8BEAT) | 49 | works | works | n/a | | H |
| D28 | Re-trigger loop (SHIFT + LOOP IN) | 50 | works | works | n/a | | H |
| D29 | Active loop | 50 | works | works | works | EXTRA_DECKS.md active loops | H |
| D30 | Emergency loop | 50 | works | works (needs 4 beats of history), on a failed read and when the playing deck's stick is pulled; pull implemented, unit check pending (was: a pulled stick unloaded the deck into silence) | partly: works on decks 3/4 (MODERN's banner is fed from the deck and stays while it loops, CLASSIC names the deck in the top bar ; was: nothing fed the banner); decks 1/2 in MODERN: no emergency-loop feed found | EXTRA_DECKS.md additional controls; `extra_player.c` `emergency_loop`, `loops_on`; `shell_runtime_core.c` `map_deck`; `tests/verify_emergency_unplug.py` | H |
| D31 | MEMORY store | 51 | works | partly: stored in a sidecar file the stock decks and rekordbox do not read (N14; unit) | n/a | EXTRA_DECKS.md additional controls | H |
| D32 | CUE/LOOP CALL recall | 51 | works | works | n/a | | H |
| D33 | Memory point comment shown on call | 51 | works (CLASSIC); MODERN: see S7 | missing | partly | no comment path in `extra_player.c` | M |
| D34 | DELETE stored point | 52 | works | works (sidecar) | n/a | | H |
| D35 | Hot cue set / play (8 pads, loop hot cues) | 52-53 | implemented, unit check pending: stock on tracks without stems; on a track with stems A-D stay stem pads by design (I2) | works | n/a | I2; EXTRA_DECKS.md pads | H |
| D36 | Pad colours, HOT CUE COLOR ON/OFF | 54 | implemented, unit check pending: stock colours on tracks without stems (I2) | implemented, unit check pending: HOT CUE COLOR OFF (the stock default, read while MODERN runs) lights cues green and loops orange as stock does; ON keeps each hot cue's own colour (was: own colours always) | n/a | `ui_runtime.c:3020`; EXTRA_DECKS.md | M |
| D37 | Hot cue CALL mode | 54 | implemented, unit check pending: stock on tracks without stems (I2) | works | n/a | `extra_player.c:3172-3179` | H |
| D38 | HOT CUE AUTO LOAD (ON / rekordbox SETTING / OFF), also on track search | 55 | partly: user report "hot cues do not load onto the pads". Causes in order of likelihood: I2 (fixed here, lights were stem colours); stock's default rekordbox SETTING loads hot cues only for flagged tracks; the MODERN load path (0x40e) may skip stock's cue-bank request (controls report, unit check) | implemented, unit check pending: follows UTILITY HOT CUE AUTO LOAD as decks 1/2 do (owner, 2026-11-23): rekordbox SETTING, the stock default and the value until one is read, loads hot cues only for tracks rekordbox flagged (export string 7 "ON") and not on a track search; ON loads them on every load and track search; OFF loads none. HOT CUE CALL still reaches the stored cues (was: always loaded, as ON) | partly: A. HOT CUE lamp kind exists | `extra_player.c` `hot_cue_auto_load`, `pdb/pdb.c`, `test_extra_player.c` `test_hot_cue_auto_load`, `pdb/test_pdb.c` | M |
| D39 | Delete hot cue (SHIFT + pad) | 55 | implemented, unit check pending: stock on tracks without stems (I2) | works | n/a | | H |
| D40 | Beat Loop pads 1/4-32 beats | 56 | works | works | n/a | | H |
| D41 | Beat Jump pads 1/2/4/8 beats; loop move | 56-57 | partly: replaced by the mods' jump sizes calling the stock jump (I3); with stems, a jump in the first ~15-21 s after a load (longer with 96 kHz stems) can blip a muted stem until the RAM stem store covers the target (timing report, read in code, needs the unit) | implemented, unit check pending: a playing deck's jump is aimed from where it will be when the jump sounds (about 32 ms of USB audio in flight plus one 1.5 ms pump turn); in 0.6.0 every jump landed ~33.5 ms late (timing report, proven by host test). No crossfade at the cut (see U-T3) | n/a | timing report; `extra_player.c` `landing_now`, `tests/test_jump_landing.c` | H |
| D42 | Slip mode, background position line | 58 | works | works | works | `shell.h` F_SLIP_POSITION | H |
| D43 | Slip pause / scratch / hot cue (4 beats) / reverse (8 beats) | 58-60 | works | works | n/a | `extra_player.c:2575-2692` | H |
| D44 | Slip loop (manual, BEAT LOOP, SLIP LOOP pads; 8 s limit) | 61-62 | works | works | n/a | `extra_player.c:2583` | H |
| D45 | SLIP canceled by a load | 60 | works | works | n/a | EXTRA_DECKS.md SLIP | H |
| D46 | Needle search; NEEDLE LOCK LOCK/UNLOCK | 63 | implemented, unit check pending: MODERN's overview touch goes to stock's own key handler (0x4128, `onKey_NeedleSearch` 0x28cce0), which applies NEEDLE LOCK. With LOCK it also searches a playing deck held or turned by the platter in VINYL mode, as stock does; CLASSIC is stock | implemented, unit check pending: follows UTILITY LOCK/UNLOCK (was refused while playing whatever the setting) | see S13 | `bench_keys.c` `run_needle`, `shell_runtime_core.c` `xz_shrt_extra_caps` / `xz_shrt_extra_action`, `shell/shell_play.c` `sh_needle_locked`, `test_shell_runtime.c`, `shell/test_parity.c` | H |
| D47 | SYNC (tempo and beat); off restores via fader | 64 | works (with decks 3/4: `sync_link_runtime.c`) | partly: after a jump, hot cue, loop exit or SLIP return a synced deck 3/4 now lands on the beat in one jump (implemented, unit check pending; was 33.5 ms off, then a second jump or a 1 % trim for ~3 s); open: U-T1 loopback latency, U-T2 quantum | works | timing report, `tests/test_jump_landing.c` | M |
| D48 | MASTER | 64 | works | works | works | EXTRA_DECKS.md MASTER | H |
| D49 | Instant Doubles: SYNC held 1 s | 65 | works; from a DECK 3/4 master too, in time with it and at its tempo with SYNC off as well, unit check pending | works: from the sync master, DECK 1/2 included (stock's rule); the copy started one USB queue late (33.5 ms at normal speed, reported on a unit as out of sync), now aimed at where the master is when the copy is heard; unit check pending | n/a | `extra_player.c` `doubles_*`, `shell_runtime.c` `doubles_step`, `tests/verify_doubles.py` | H |
| D50 | Instant Doubles: LOAD pressed twice | 65 | works: broken in MODERN in 0.6.0 (a second press reloaded the highlighted row), fixed in 0.6.2 (`XZ_SHRT_CMD_DUPLICATE`); from a DECK 3/4 master too, unit check pending | works, as D49; until then the second press, which stock sends as operation 1, doubled onto the stock deck of that side | works | `deck_select.c` `xz_deck_select_global_key`, `shell_runtime.c` `dup_wait_locked` | H |
| D51 | TEMPO RESET | 35 | works | works | works | | H |
| D52 | Loading while another deck plays starts at the playing track's position / with SYNC on | 113 | **broken** (user reports; diagnosis pending: controls) | | | | L |
| D53 | AUTO CUE (TIME MODE held 1 s; SHIFT: one deck) | 116 | works | works | works (A. CUE) | EXTRA_DECKS.md TIME MODE / AUTO CUE | H |
| D54 | AUTO CUE LEVEL -36..-78 dB / MEMORY | 117 | works | partly: MEMORY behaviour only (first memory cue, else track start); the dB levels are not followed | n/a | `extra_player.c:1573` | M |
| D55 | DECK QUANTIZE (SHIFT: one deck) | 116 | works | works | works | | H |
| D56 | QUANTIZE BEAT VALUE | 72, 123 | works | works (grid denominator published, `shell_runtime.c:2852-2866`) | works | | M |
| D57 | AUTO PLAY MODE (play the next track in the folder at the end) | 40, 120 | works | implemented, unit check pending: with UTILITY AUTO PLAY MODE ON (read while MODERN runs) a track played to its end loads the next track of the browsed order and plays it from its start; OFF, after the last track or a jog to the end it stays at the end (was: missing) | works (lamp) | `extra_player.c` `auto_play_step`, `shell_runtime.c` `util_auto_play`, `test_extra_player.c` `test_auto_play` | M |
| D58 | LOAD LOCK | 123 | works | works (0.6.0) | works | `shell_runtime.c:921-923` | H |
| D59 | Playing history (track played ~1 min joins HISTORY) | 83 | works | **missing**: deck 3/4 tracks never reach the stick's history; stock's path traced, unit capture needed (N11) | partly: PLAYED marks for this session only | section 5c N11 | M |
| D60 | Jog display SIMPLE / INFO / ARTWORK / AUTO | 36-39 | works | implemented, unit check pending: sends what a stock deck in the same state sends, byte for byte in 39 recorded states (layout, cover, time, cue, loop, hot cue and memory cue marks, loop beats, SLIP, VINYL, SYNC, MASTER, ON AIR). Left: memory cue colours (`jog_display.md`) | n/a | `jog_display.c`, `jog_display_runtime.c`, `tests/test_jog_stock_parity.c`, `tests/stock_jog_vectors.py` | M |
| D61 | Jog ring illumination; JOG RING INDICATOR end flash | 33, 124 | works | implemented, unit check pending: lit, and with the setting on it flashes over the last 30 and 15 seconds (was: dark for decks 3/4) | n/a | `jog_display.c`, `tests/test_jog_stock_parity.c` | M |
| D62 | Lamps (PLAY, CUE, loop, pads, SYNC, MASTER ...) | 32-35 | works | partly: provisional pad colours; one known MASTER/SYNC lamp case. PLAY, CUE and LOOP IN/OUT follow stock's rules and flash rates (implemented, unit check pending; was: PLAY and CUE exchanged, the loop lamps off while paused and steady in a loop) | n/a | release notes 0.6.0 known issues | M |
| D63 | SLIP FLASHING setting | 123 | works | implemented, unit check pending: follows UTILITY SLIP FLASHING (read while MODERN runs; ON, the stock default, until read): OFF keeps the SLIP lamp lit instead of flashing (was: always flashed) | n/a | `ui/native_led.c`, `ui/test_native_led.c` | M |

## 3. USB and recording (manual pp.30-31, 111-112)

| # | Stock control / function | Page | Decks 1/2 | Decks 3/4 | Screen | Evidence | Sure |
|---|---|---|---|---|---|---|---|
| U1 | USB 1/2 STOP (2 s) | 30, 112 | works (hooked, stick left clean) | works (RAM track keeps playing; else hard stop) | n/a | `ram/removal.c`, 0.6.0 notes | H |
| U2 | USB indicators | 30 | works | n/a | n/a | | H |
| U3 | MASTER REC to USB 2, REC***.WAV | 31 | works | works (records the master mix) | works (REC mark) | recorder passes | H |
| U4 | TRACK MARK split | 31 | works | n/a | works | | M |
| U5 | WAKE UP / auto standby | 30, 120 | works (untouched) | n/a | n/a | | M |

## 4. Mixer and effects (manual pp.92-110)

The mixer, BEAT FX, SOUND COLOR FX, MIC, AUX, booth and headphones run on the mixer MCU and the DSP; no mod
reads or changes those controls. CH3/CH4 carry decks 3/4 when the input selectors are on USB.

| # | Stock control / function | Page | Status | Evidence | Sure |
|---|---|---|---|---|---|
| X1 | MIC on/off, LEVEL, EQ, TALK OVER, FEEDBACK REDUCER | 92-93, 99, 121 | works (untouched) | no hook | H |
| X2 | HEADPHONES LEVEL / MIX, CUE buttons, MONO SPLIT/STEREO | 93, 98 | works | | H |
| X3 | Channel TRIM, EQ/ISO, COLOR, faders, curves, crossfader assign, crossfader | 94-99 | works; decks 3/4 sound on CH3/CH4 only with the input selector on USB | `docs/four-deck-headroom.md` | H |
| X4 | SOUND COLOR FX + PARAMETER | 94, 108-110 | works | | H |
| X5 | BEAT FX selector, channel, BEAT ◀▶, TIME, LEVEL/DEPTH, ON/OFF, X-PAD, FREQUENCY | 95-107 | works (sound) | | H |
| X6 | AUTO/TAP, TAP, FX QUANTIZE | 95, 101, 116 | works (sound) | | H |
| X7 | BEAT FX readout on the main display (effect, channel, parameter, BPM AUTO/TAP, FX QUANTIZE) | 72-73 | partly: MODERN draws its own readout in the top bar. REVERB and PITCH parameter: implemented, unit check pending: shown in percent where the others show their time (0.6.0 showed the name only, by design: controls report). Encoding from the stock UI's own path (`E:/Claude/xz-fx-research-20261018/contracts.md`, confidence P); the range across all knobs is unverified. Since 0.6.0 notices also borrow this slot for a few seconds | `shell_model.c` `fx_fields`, `shell/shell_play.c`, `test_shell_model.c`, `shell/test_play.c` | M |
| X8 | MASTER LEVEL, master meter, master EQ, BOOTH LEVEL, attenuators, PEAK LIMITER | 96-97, 125 | works | | H |
| X9 | AUX selector / TRIM, CH3/CH4 input selectors | 94, 99, 115 | works | | H |

## 5. Browse section and main display (manual pp.66-91, 112-119)

| # | Stock control / function | Page | Decks 1/2 | Decks 3/4 | Screen (MODERN) | Evidence | Sure |
|---|---|---|---|---|---|---|---|
| S1 | USB 1 / USB 2 buttons | 66, 112 | | | works | `shell_runtime_core.c:22-23` | H |
| S2 | LINK button: linked players' media, CONTROL MODE | 67, 114, 128-129 | | | partly: SOURCE with LINK highlighted, a second press hands off to the stock screen | `shell_runtime_core.c:26-32` | H |
| S3 | rekordbox button (rekordbox library over LINK Export) | 67, 113 | | | partly: on SHIFT + REKORDBOX by default (I10) | | H |
| S4 | BROWSE; held: SEARCH | 67, 74, 79 | | | works | | H |
| S5 | TAG LIST | 67, 85-89 | | | partly: MODERN keeps its own tag list in a sidecar on the stick, not the stock tag list (N13; unit) | `shell_runtime.c:414`, `1644-1673` | M |
| S6 | INFO (track details; touch DECK1/DECK2; linked players 3/4) | 67, 90-91 | | | works | `shell/shell_info.c:83-88` | M |
| S7 | Track rating edit (rotary held, then turn) | 91 | | | **broken** (user report; SET_RATING is refused by the runtime, `shell_runtime.c:2485`; diagnosis pending: controls) | | H |
| S8 | MENU (sort menu on track lists); held: UTILITY | 67, 78, 119 | | | works | `shell_runtime_core.c:79-83` | H |
| S9 | BACK; held: top level; top level shows space and library counts | 68, 77 | | | works | `shell/shell_source.c:217` | M |
| S10 | TAG TRACK/REMOVE (track, folder, playlist, loaded track; held removes) | 68, 86-88 | | | partly: works on lists (sidecar, S5); on PLAY it hands off to the stock screen with DECK 1/2 active; with DECK 3/4 active it is kept from stock (stock would tag its own deck's track) and the top bar says so, until deck 3/4 tracks can reach stock's TAG LIST (N12) | `shell_runtime_core.c` `xz_shrt_key_verdict`, `test_shell_runtime.c` | M |
| S11 | Rotary selector: select, push, Letter Jump / Page Jump (held) | 76, 80 | | | works | `shell/shell_browse.c:758` | M |
| S12 | Track menu (LOAD TO DECK1/2, CUE/LOOP LIST, CANCEL) | 81-82 | | | partly: LOAD TO DECK works; **CUE/LOOP LIST never appears**: `XZ_SHELL_CAP_CUE_LIST` is never set on the unit | `shell/shell_browse.c:965`, `shell_runtime.c:934-940` | H |
| S13 | Needle search on the waveform; NEEDLE LOCK | 63 | | | implemented for decks 1/2, unit check pending: `XZ_SHELL_CAP_SEEK` is on when stock's handler matches firmware 1.26, and `XZ_SHRT_CMD_NEEDLE` runs it on UiMain. No unit capture of key 0x4128 was needed: the handler and its key record were read in the 1.26 `rbp`. MODERN refuses only what stock refuses: running `onKey_NeedleSearch` for every play, lock and jog state gives a refusal only with LOCK on a playing deck whose jog state (player +0xec4) is not 1, 2 or 3 | `shell_runtime.c`, `arcade/native_clock.c` `platter_getters` | H |
| S14 | SHORTCUT (TRACK, PLAYLIST, SEARCH, MATCHING, settings, DECK SELECT, MY SETTINGS) | 68, 129 | | | works | `shell/shell_settings.c` | M |
| S15 | TRACK FILTER; held: conditions; MASTER DECK import | 68, 79 | | | implemented, unit check pending: pressed, the filter on or off with its conditions kept; held 1 s, the conditions (FILTER panel); either closes the open panel. Read in the 1.26 `rbp` (`UiKey_Filter` 0xdde8c, `BrwsFltr_IsMatchFilterCondition` 0x19d458, `UpdateFilterSetting_*` 0x21164c-0x2119d8): KEY can be any chosen key and keeps it, its relative and both neighbours; RATING keeps exactly that many stars; COLOR any ticked colour; the MASTER DECK's BPM and key are taken again when the filter is turned on and when the conditions open. MODERN does the same (was: master key only, rating only "at least", a press over the open panel switched the filter, a master on DECK 3/4 was not seen). It differs on purpose: rating "at least" stays the default, and BPM is ± BPM or a from-to range where stock takes a BPM ± percent. Left: stock ignores a short press outside its browser, MODERN opens BROWSE and switches the filter | `shell/shell.c` `track_filter`, `shell/shell_browse.c` `filter_items`, `shell_runtime_core.c` `xz_shrt_filter_request`, `shell_library.c` `keep`; `shell/test_panels.c`, `test_shell_runtime.c` `test_filter_request` | M |
| S16 | Key match (green key icon) | 79 | | | works: MODERN lights the whole row of a track in the master's key, one step on the key wheel or its relative key, against a master on any deck 1-4; amber key text when the master is over 25 cents off. CLASSIC keeps stock's own green, with the mods' playing key as the master. KEY MATCH COLOURS turns it off | `shell/shell_wave.c` `sh_key_ink`, `shell/shell_browse.c` `render_row`, `shell_runtime_core.c` `xz_shrt_key_master`; CLASSIC `key/traffic.c` | H |
| S17 | Information Jump (INFO, select an item) | 81 | | | works | `shell_runtime.c:2386` | M |
| S18 | HISTORY lists; delete / delete all; mark played / unplayed | 83-84 | | | partly: edits go to the sidecar, not the stick's history (N13; unit) | `shell_runtime.c:1660-1673` | M |
| S19 | LOAD 1 / LOAD 2 | 68, 113 | works (MODERN loads the highlighted row) | works | works | `shell/shell_browse.c:2168-2174` | H |
| S20 | Folder browsing on a stick without a library | 73, 112 | | | not checked against the backlog item (`shell/BACKLOG.md` audit item 6) | | L |
| S21 | Play screen: deck info, key, beat countdown, track colour, ON AIR, track number, memory marks, A. CUE, A. HOT CUE, REMAIN, time, playing address with 30/15 s flash, waveform colours, tempo, loop, BPM, QUANTIZE and its beat value, range, AUTO PLAY | 69-73 | | | works | `shell/shell.h:69-86`, `shell/shell_play.c:806,950` | M |
| S22 | Touch DECK to switch the active deck | 69 | | | works | `shell.h` ACT_ACTIVE_DECK | M |
| S23 | ZOOM (rotary held toggles ZOOM / GRID ADJUST) | 72 | | | works (zoom) | `shell_runtime.c:2426` | H |
| S24 | **GRID ADJUST** (turn; MENU: RESET, SNAP GRID (CUE), SHIFT GRID) | 72 | | | **broken** (stock screen replaced): `XZ_SHELL_CAP_GRID` / `GRID_EDIT` never set on the unit; works in CLASSIC | `shell/shell_play.c:881-908`, `shell_runtime.c:2485` | H |
| S25 | MY SETTINGS load / save, BACKGROUND COLOR, WAVEFORM COLOR | 118-119 | | | works | `shell_runtime.c` MY_SETTINGS | M |
| S26 | UTILITY: every DECK, MIXER and GENERAL item | 123-127 | | | works (stock getters/setters, 35 rows) | `shell_utility_table.h:77-111` | H |
| S27 | TOUCH DISPLAY CALIBRATION | 122 | | | works (hands off to stock) | `shell_utility_table.h:72` | M |
| S28 | SCREEN SAVER | 126 | | | broken in MODERN (stock screen replaced, no screen saver drawn) | no code found | L |
| S29 | LANGUAGE (track names in local code pages) | 122 | | | partly: non-Latin names listed as open in `shell/BACKLOG.md` | | L |
| S30 | Error messages E-8302 etc. | 131 | | | partly: alert kinds exist, feed not checked | `shell/shell.h:93-97` | L |
| S31 | DJ software: CONTROL MODE, SHIFT twice toggles 1/3 and 2/4 | 128-129 | partly: SHIFT pressed twice is also the mods' DECK 3/4 switch while the loopback route is up | n/a | hands off to stock | `deck_select.c` | L |

## 5b. Open items that need the unit (timing report)

Listed, not implemented: each needs a measurement on an XZ or an owner decision first.

| # | Item | What to do on the unit |
|---|---|---|
| U-T1 | Loopback latency: decks 3/4 reach the mixer over USB, decks 1/2 over I2S; `output_latency_us` is always 0, so a locked deck 3/4 can sit a constant, unseen offset from the stock master | Deck 1 and deck 3 on the same track, SYNC locked, both faders up: any flam with nothing touched is this offset. Measure it with `fable_usb_capture.py <name> 3000` and set `output_latency_us` from it |
| U-T2 | SYNC on decks 3/4 aligns to the QUANTIZE BEAT VALUE quantum, not the whole beat (only matters below 1 beat) | Set QUANTIZE BEAT VALUE 1/4, put a stock deck a quarter beat off its master and press SYNC: does stock pull it to the beat? Then decide the deck 3/4 rule |
| U-T3 | No crossfade on deck 3/4 jumps: a jump is a hard cut at a packet boundary (stock has a crossfade class; whether it runs at every beat jump is not known) | Listen for clicks on deck 3/4 beat jumps with the landing fix; add a short fade only if they click |
| U-T4 | Decks 1/2 with stems right after a load: a jump outside the 2 s window, before the RAM stem store covers it, played the full mix for a moment. **Fixed, unit check pending:** the muted share is held until the part is decoded (it was given up after 1.5 s), and a mute not heard yet is in force from the jump on (`audio/overcue_stream.c`, `verify_stem_jump.py`). The deck is quiet instead for as long as the stick needs | Load a stem track, mute one stem, jump 4 beats at once and again after 30 s: the muted stem must not be heard either time. Note how long the deck is quiet the first time; the log line `STEM_STARVE` gives it in ms |

## 5c. Decks 3/4 and stock's own settings, lists and logs

Owner rule (2026-11-23): decks 3 and 4 must feel native. They follow stock's settings and defaults and write to
the stick's own lists, never to settings, lists or logs of their own. This is every place the branch found where
decks 3/4 (or MODERN for all decks) kept something apart from stock, and where each stands.

| # | What | Stock's own | Decks 3/4 in 0.6.0 | On this branch / what the unit must show |
|---|---|---|---|---|
| N1 | HOT CUE AUTO LOAD | UTILITY item, default rekordbox SETTING, per-track rekordbox flag | always loaded (as ON) | **follows stock**, default included (D38). |
| N2 | HOT CUE COLOR | UTILITY, default OFF | rekordbox colours always | **follows stock** (D36). |
| N3 | AUTO PLAY MODE | UTILITY, default OFF | not followed | **follows stock** (D57). |
| N4 | NEEDLE LOCK | UTILITY, default LOCK | always LOCK | **follows stock** (D46). |
| N5 | SLIP FLASHING | UTILITY, default ON | SLIP lamp always flashed | **follows stock** (D63). |
| N6 | QUANTIZE BEAT VALUE, LOAD LOCK | UTILITY | followed since 0.6.0 | follows stock. |
| N7 | How decks 3/4 read these | stock reads its settings set | | Stock's UTILITY getters are read on the owner tick (stock's UI thread), every 250 ms while MODERN is on screen and every 2 s otherwise, and handed to decks 3/4. **Correction (fix/060-native, 2026-11-25):** the earlier note that CLASSIC never runs this poll is out of date: `ui_runtime.c` `shell_follow_interface_locked` starts the shell runtime in either interface (`xz_shell_runtime_follow_interface`: "the shared control worker must keep media incarnations current in CLASSIC too"), and `xz_shell_runtime_owner_tick` runs `poll_utility` and `native_quantize_refresh` with no interface check, so in CLASSIC decks 3/4 follow these settings within 2 s. Read in code; unit check: `tools/s3_settings.py` of the native stream (AUTO PLAY MODE in both interfaces). |
| N8 | AUTO CUE LEVEL | UTILITY, default MEMORY | MEMORY behaviour only | **left as is** (owner: undecided). |
| N9 | VINYL SPEED ADJUST mode (TOUCH&RELEASE / TOUCH / RELEASE) | UTILITY | knob read, mode not followed | not followed: decks 3/4 have only the pause brake; touch deceleration is the jog-coast work (D16). |
| N10 | JOG DISPLAY MODE | UTILITY, default AUTO | jog LCD forced to the INFO layout every frame, no cover | **follows stock** (host tests, unit check pending). The jog MCU draws every layout; the player sends two mode bits and the cover file. Stock's own frame already carries its choice, so decks 3/4 show the layout decks 1/2 show, AUTO included. **AUTO is stock's** (decided 2026-12-25): SIMPLE or INFO by the BROWSE screen (manual p.36), not "ARTWORK when there is a cover". In the 1.26 `rbp` (`JogCpuCom::setJogDispMode` 0x258bf4, run in an emulator over every state) AUTO is SIMPLE, and INFO while stock's BROWSE has a text keyboard open. MODERN's own keyboard is not stock's, so AUTO stays SIMPLE there, on all four decks. `XZ_JD_AUTO_PREFERS_ARTWORK` in `jog_display.h` switches to ARTWORK-if-available; `xz_jd_layout_for` is the only place that decides. **Deliberate change to INFO:** it shows the cover, as stock's does (manual p.37 item 1). ARTWORK without a cover keeps the ARTWORK layout, as stock's (owner, 2026-12-26: 1:1; was INFO). Cue, loop, hot cue and memory cue marks are sent in every layout, as stock's. Brightness settings stay stock's. |
| N11 | **HISTORY** | stock records a play in its own database, which it writes to the stick: `ui::HistoryRegisterer` (one per deck channel) starts a 60 000 ms timer when its deck plays a track, restarts it after a pause and forgets it on a new track (`notifyPlayStat`, 0x2c9cb8); the timer calls `ui::DbProxy::reqRegHistory(channel, music_id)` (0x2af84c), then `db::DbIF::play_history(deck 0/1, music_id, 1)` (0xfcc10). That checks the stock deck's own play status (`CmnFunc_CmnInfo_GetLocalNowPlayPlayStatus`, status 5 refuses) and sends message 0x426 {music id, deck} to the database task (`DBSMain_OnHistoryCmd` 0x10b35c, `djeplInsertSong2History` 0x11648c); the stick's lists are written by `rbm_history_change` (0x14c9ec). Read in the 1.26 `rbp`; nothing observed on a unit. | never recorded | **Built on fix/060-native (`9e5b123f`, `aa88dd46`); measured on the unit 2026-11-25 with r87:** deck 3 (track 40) and deck 1 (track 41, same side) played 70 s; the stick's export.pdb gained session HISTORY 078 = [41, 40] at once (no USB STOP needed); `SHELL_HISTORY ... stock_status=2 jailbreak=0`, not skipped. The owner tick steps stock's rule for DECK 3 and 4 (`xz_shrt_history_step`: a minute of unbroken play, once per load, a pause restarts the minute; read from `HistoryRegisterer::notifyPlayStat` 0x2c9cb8 and `timerCallback` 0x2c9c14, which calls `reqRegHistory(channel byte, music_id in r1:r2)`) and calls `DbProxy::reqRegHistory` with the side's channel and `{0, kind 2/3, 1, 0, id}`. No separate list. Stock's own gate stays: `play_history` skips the entry when the stock deck on that side has play status 5 or the jailbreak flag (both read before the call and logged in `SHELL_HISTORY`; `reqRegHistory` still answers "posted"). Unit check: native stream `tools/s2_history.py` (deck 3 and deck 1 for 70 s, then USB STOP and `tools/pdbhist` on the copied export.pdb). |
| N12 | **TAG LIST** | stock's TAG TRACK key sends a UI message (`TagTrack` 0xcc914: command word 0x13, `UiCom_SndR232c(0xa, 0x3e1634)`); stock then picks the track from its own browse cursor or its own active deck (1 or 2) and its database task updates the tag list (`DBSMain_OnOtherClientCmd`, `Dsql_*Taglist`, written to the stick by `rbm_taglist_change` 0x14c8f8). No call that takes a track id was found. | a deck 3/4 track cannot be tagged | **Not built; needs the unit.** On this branch TAG TRACK on MODERN's play screen with DECK 3 or 4 active no longer hands off to stock (which tagged the stock deck's track instead) and says so in the top bar. Capture: with the input trace on, press TAG TRACK on a loaded stock deck, and record the database request it causes (the `req_LocalDBServer` client FIFO traffic; never glob `/tmp`, see the device hazards). That request with a deck 3/4 track id is the path to build. |
 Found on fix/060-native: stock's tag list is the database's "prepare" list (`cTagListTblName` is read by `Dsql_GetPrepareList`, `Dsql_DeleteTagTrack`, `Dsql_IsTaggedTrack`; updates go through `UpdatePrepare`, reached only from `DBSMain_OnOtherClientCmd`); no UI-side function takes a track id (`db::DbTest::tag_track` is a stub). The bench can now press TAG TRACK and TAG LIST (op 21 keys 5 and 6) for the capture: native stream `tools/s4_tag_capture.py`. |
| N13 | MODERN's TAG LIST, HISTORY edits and playlist edits | stock's tag list, history and playlists on the stick | MODERN keeps all three in its own sidecar on the stick for every deck (S5, S18) | **Not changed; needs the unit.** These are separate lists by the owner's rule. Moving them onto stock's means stock's database requests: the TAG TRACK capture in N12, the history delete and played/unplayed requests (stock MENU on HISTORY and PLAYLIST), and CREATE PLAYLIST from the tag list. Until then the sidecar stays, so nothing already saved is lost. |
| N14 | Cue points set on decks 3/4 (MEMORY, DELETE, hot cues) | stock stores cues set on the unit on the stick (manual pp.51-53); where (export database, ANLZ files or another file) was not traced | written to `xzmods-cues-<id>.bin` in the track's ANLZ folder; stock decks and rekordbox never read it (D31) | **Not changed; needs the unit.** Show: set a MEMORY cue and a hot cue on deck 1, USB STOP, then diff the stick: which files changed and how. Decks 3/4 should write the same place; the sidecar stays until then, so saved cues are not lost. |
 Found on fix/060-native: stock saves a cue set on the unit with `DbProxy::reqSaveCue` / `reqDeleteCue` (0x2afbc0 / 0x2afcac) to `db::DbIF::request_SaveCue` (0xfd038). That path belongs to the stock deck of the side: it refuses while that deck slips or is saving, and converts the cue's beat fields with that deck's loaded beat grid, so it cannot carry a deck 3/4 track's cue as it is. |
| N15 | AUTO CUE, MASTER TEMPO kept after power off | stock keeps them per deck (pp.42, 117) | decks 3/4 start from their defaults each time | not changed: stock has no deck 3/4 slot to keep them in. Owner: keep separate per-deck memory (against the rule), follow the stock deck on the same side, or start at stock's defaults as now. |
| N16 | MODS settings that overlap stock ones | | | Not deck 3/4 settings, listed for completeness: MODS language (`controller_locale`) beside UTILITY LANGUAGE; MODERN waveform colour (`modern_wave_color`) beside MY SETTINGS WAVEFORM COLOR. The MODS setting `pro_dj_link_decks` has no stock counterpart (stock has no decks 3/4). |
| N17 | Logs | | | RECORDING TRACKLIST (off by default) is the mods' own file beside a recording; stock has none, so it is an addition, not a duplicate. Diagnostic logs in `/dev/shm` are not user lists. |

## 6. Counts

Rows: 63 deck, 5 USB, 9 mixer, 31 screen (108). A row counts once by its worst column that applies
(broken, then missing, partly, works). "Implemented, unit check pending" counts as works on this branch.
A stock function that a MODERN screen replaced and left out counts as broken by a mod (CLASSIC still has it).

| Status | 0.6.0 as released | This branch | Rows on this branch |
|---|---|---|---|
| works | 67 | 78 | |
| partly | 21 | 20 | |
| missing | 4 | 2 | D33, D59 |
| broken | 13 | 5 | D6 (decks 1/2), D52, S7, S24, S28 |
| not checked | 2 | 2 | D61, S20 |
| n/a | 1 | 1 | D15 |

Released broken rows were D6, D35-D39 (hot cues A-D, I2), D46, D50, D52, S7, S13, S24, S28; missing were D4,
D33, D57, D59. D47 counts as partly in both (deck 3/4 SYNC after jumps in 0.6.0; the open unit items U-T1 and
U-T2 on this branch). D38 moved from broken to partly: the stem-pad cause is fixed, the load-path cause needs the
unit.

## 7. Gaps ranked by how much a DJ misses them in a set

Status after this branch in brackets. "Unit" means it waits for a check or capture on an XZ; "owner" means it
waits for a decision.

1. **Hot cues A-D on decks 1/2 taken by stem pads** on every track (I2, D35-D39). [Implemented: stock hot cues
   on tracks without stems. Owner: whether a stem track should keep stem pads on HOT CUE A-D by default.]
2. **Loading while another deck plays** starts at the playing position, playing, with SYNC (D52). [Unit: the
   controls report traces it to MODERN loading decks 1/2 with message 0x40e (stock's duplicate load); its unit
   check separates the causes. The same root may skip stock's hot-cue bank request (D38). Super Fast Track Search
   on decks 1/2 (D6) had its own cause, see 5.]
3. **Needle search on decks 1/2 in MODERN** (D46, S13). [Implemented: MODERN's SEEK runs stock's own
   0x4128 handler. Decks 3/4 follow LOCK/UNLOCK. Unit: touch the overview with LOCK while a playing deck's platter is
   held in VINYL mode, and let go of the screen before the platter.]
4. **Beat jump and deck 3/4 SYNC** (D41, D47). [Implemented: deck 3/4 jumps land on the beat. Unit: U-T1 to U-T4.]
5. **Super Fast Track Search** (D6). [Implemented on all four decks. Unit: on decks 1/2 after a MODERN load, hold
   TRACK SEARCH back and turn the jog, stop with the key still held, then again and let go; the same with TRACK
   SEARCH forward, with the deck paused and playing.]
6. **HOT CUE AUTO LOAD** (D38). [Decks 3/4 follow it, stock default included (owner, 2026-11-23): implemented.
   Decks 1/2: the stem-pad cause is fixed; the load-path check needs the unit.]
7. **Track rating edit in MODERN** (S7). [Unit: needs stock's rating writer (`RatingEditEnter` / `RatingParamEnter`)
   called or the INFO screen handed to stock; neither can be checked without the unit. CLASSIC edits ratings.]
8. **Super Fast Search on decks 3/4** (D4). [Implemented.]
9. **AUTO PLAY MODE on decks 3/4** (D57). [Implemented.]
10. **REVERB / PITCH parameter in the BEAT FX readout** (X7). [Implemented.]
11. **GRID ADJUST in MODERN** (S24). [Unit: needs stock's grid-edit calls for decks 1/2; decks 3/4 have no grid
    edit. CLASSIC has it.]
12. **Instant Doubles by LOAD pressed twice in MODERN** (D50). [Implemented in 0.6.2 on decks 1/2; doubles between
    decks 1/2 and 3/4 (D49, D50) implemented after 0.8.0. Unit: how closely the copy starts on the beat with SYNC off.]
13. **CUE/LOOP LIST in the track menu** (S12). [Unit for decks 1/2 (loading at a memory point needs a stock call);
    decks 3/4 would need a new "call memory point" event; how stock leaves the deck (paused, loop set) is
    unobserved.]
14. **AUTO CUE LEVEL dB levels on decks 3/4** (D54). [Owner: needs a silence scan of each track's start at load,
    new work on the deck worker, which runs at real-time priority.]
15. **Playing history for decks 3/4** (D59). [Owner: stock's own HISTORY only. Unit: stock's path is traced to
    `DbProxy::reqRegHistory`; the four checks in N11 come first.]
16. **TAG LIST and HISTORY edits in a sidecar** instead of the stick's own lists (S5, S18, N13), and **the deck 3/4
    cue file** (D31, N14). [Owner: stock's own lists only. Unit: capture stock's database requests (N12, N13) and
    where stock writes cues set on the unit (N14).]
17. Smaller: HOT CUE COLOR and SLIP FLASHING on decks 3/4 (D36, D63) [implemented]; AUTO CUE and Master Tempo
    kept after power off on decks 3/4 (D9, N15) [owner]; memory comment on call (D33), SCREEN SAVER in MODERN
    (S28), VINYL SPEED ADJUST UTILITY mode on decks 3/4 (D16) [not done: small value, or tied to the jog-coast work];
    JOG DISPLAY MODE on decks 3/4 (N10) [implemented].

## 8. Implemented on this branch

Each line was added with its commit. "Unit check pending" means host tests pass and nobody has tried it on an XZ
yet. What to try on the unit for each: `C:\xzb\fb1123\parity-REPORT.md`.

| Gap | Status | Commit |
|---|---|---|
| NEEDLE LOCK on decks 3/4 follows UTILITY (D46) | implemented, unit check pending | `72e7a9ac` |
| Super Fast Search on decks 3/4 (D4) | implemented, unit check pending | `3fe39a4e` |
| Super Fast Track Search on decks 3/4 (D6) | implemented, unit check pending | `3fe39a4e` |
| Super Fast Track Search on decks 1/2 after a MODERN load (D6) | implemented, unit check pending | `fix/modern-super-fast-search` |
| Hot cues A-D on decks 1/2 for tracks without stems (I2, D35-D39) | implemented, unit check pending | `895ddb41` |
| Deck 3/4 jump landing: BEAT JUMP, hot cue recall, loop exit, RELOOP/EXIT, SLIP return keep the beat (D41, D47; timing report's patch) | implemented, unit check pending | `2d3fefaf` |
| AUTO PLAY MODE on decks 3/4 (D57) | implemented, unit check pending | `e884071f` |
| REVERB / PITCH parameter in MODERN's BEAT FX readout (X7) | implemented, unit check pending | `042cfed8` |
| HOT CUE COLOR on the deck 3/4 pads (D36) | implemented, unit check pending | `80cf16ae` |
| HOT CUE AUTO LOAD on decks 3/4, the stock default included (D38; owner decision) | implemented, unit check pending | `3b74fe42` |
| SLIP FLASHING on the deck 3/4 SLIP lamp (D63) | implemented, unit check pending | `32879aaa` |
| TAG TRACK on MODERN's play screen no longer tags the stock deck's track when DECK 3/4 is active (S10, N12) | implemented, unit check pending | `8d36b3aa` |
| HISTORY for decks 3/4 through stock's own `DbProxy::reqRegHistory` (N11, D59) | implemented, measured on the unit (r87) | `9e5b123f`, `aa88dd46` |
| AUTO CUE LEVEL dB levels on decks 3/4 (D54), calibrated to stock on the unit | implemented, measured (r100: 12 of 15 within 3 ms) | `044bdc72`, `c6d11c3a` |
| Super Fast Search on decks 3/4 at stock's measured speed (D4) | implemented, measured (r105: within 3% of stock at speed 1.0 and 4.0) | `eba52b24`, `a56de09b` |
| AUTO CUE and MASTER TEMPO on decks 3/4 from the same-side stock deck (N15, owner decision) | implemented, seen in the unit log | `8cb7e4a5` |
| Needle search on decks 1/2 in MODERN through stock's own key handler (D46, S13) | implemented, unit check pending | `88a81e90` |
| NEEDLE LOCK on decks 1/2 in MODERN lets a playing deck held in VINYL mode search, as stock does (D46, S13) | implemented, unit check pending | `fix/modern-needle-search` |
| Emergency Loop on decks 3/4 when the playing deck's stick is pulled, and its banner (D30) | implemented, unit check pending | `feat/emergency-usb-loop` |
