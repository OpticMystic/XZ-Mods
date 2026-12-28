# Overcue prepared stems on the XDJ-XZ

The adapter reads the user's `CDJMODS/index.json` and prepared four-file and legacy seven-file bundles.
It does not use private Overcue source or CDJ-3000 firmware.

The XZ Mods four-stem sets (`XZ_STEMS/`) share the page reader, the store and the mixer described here; what differs is
in [RAW4.md](RAW4.md).

OverCue Desktop 2.2.26 and later write four files per track: vocal, drums,
harmonics and full mix. Older bundles add three pair files (instrumental,
vocals-drums, vocals-harmonics). The adapter opens, verifies and pins only the
four required files for both layouts. Every pair is mixed from the singles, as
OverCue firmware 0.13.1 does, so "Remove unused stem files" changes nothing here.
The [published format](https://github.com/OverCue-gg/overcue-stems-format/blob/54a52b8dfeed287af1d79cbf13480ffd3286e11f/FORMAT.md)
now documents four-file banks as `three_part: 2`; `three_part` and the pair hashes
stay optional here. The four required hashes, frame count and page size gate
playback. `index.json` may be up to 16 MiB on the XZ, both for playback and for the
browser's stem map, because OverCue Desktop 2.2.40 can grow it past the 4 MiB that
older OverCue firmware reads. Desktop keeps `index.json` the complete inventory.
The desktop builder writes up to the same 16 MiB: an entry takes about 1.8 KB, so that is
about 9,000 stem sets. Past 4 MiB (about 2,250 sets) a CDJ-3000 needs OverCue firmware
0.14.0 and `index-v2`. The layout is `overcue-index/1` at any size, and every older index
is read as before.
The XZ looks tracks up there by exported path, which the format allows, and does not
read the bounded binary `index-v2` that OverCue firmware 0.14.0 uses: that index is
keyed by Rekordbox ID and only speeds up lookup. An index entry without
`sample_rate` is the 96 kHz profile, so 44.1 kHz `OVPGZ004` pages behind it are
refused. The experimental CDJ-2000 WAV profile (`.s16le.wav` roles) is not read;
those tracks play the normal full mix.

When an OverCue-upgraded USB already has `index-v2`, the desktop builder publishes a
new `index-v2` generation with every `index.json` change, so CDJ-3000s on OverCue
firmware 0.14 see the same stems.

`overcue_file.c` first matches the exported path, then falls back to an
unambiguous SHA-256 match of the loaded source when the path is absent.
Different IDs or duplicate export filenames do not require rewriting OverCue
mappings. An invalid exact-path binding is never bypassed. The reader
validates each PGZ page table, and checks every decoded page. Both `OVPGZ003`
lossless FLAC pages and legacy `OVPGZ001` zlib pages decode to the same 96 kHz
stereo signed-16-bit PCM. Each file's magic selects its decoder; `.pgz` filenames
and advisory codec labels do not. Indexed frame counts and hashes are authoritative.
The optional `overcue-manifest.json` remains compatible with older exports and
normalization gains. The desktop checker also verifies complete role hashes.
PWV3 analysis data supplies separate stem waveform amplitudes.

An entry's optional `source_size` is the length in bytes of the file `source_sha256` was
taken from. It only rules a file out. A track that no entry names by path is hashed
whole (5 to 30 s from a stick) only when an entry with a `source_sha256` has the same
size or no size; the SHA-256 alone decides a match. So one entry without a size makes
every track without stems be read whole once per session. The desktop builder
writes the size, and when it next publishes a set it adds the size to its own older
entries where that is certain without reading the track: the bundle's manifest names
the same SHA-256, and the file was not modified after the manifest. It leaves OverCue's
entries alone (Desktop writes `source_size` itself). An entry whose track is no longer
on the stick stays without one.

The hash can be ended. Every lookup takes `cancelled` (`xz_oc_open_options`), asked for each
32 KiB: a deck that moves on, on decks 1 to 4 and in their waveforms, frees the stick
within one read. A finished hash is shared by all lookups of that file (`xz_oc_file_hash`),
the RX3 one included, and an ended one is not kept.

Repacked OverCue Desktop 2.2 exports work without converting or rewriting the USB.
The published format defines both codecs and the unchanged `overcue-index/1` layout. Unknown container
versions, invalid FLAC STREAMINFO, corrupt audio and conflicting indexed identities
are rejected. All decoding remains on the existing background worker, so the
audio callback's ownership, timeline alignment and safe fallback stay unchanged.

`overcue_stream.c` keeps two bounded PCM windows. File reads, decompression,
hashing, and alignment run on its worker. The audio callback does not allocate,
read files, lock a mutex, or wait. Unchanged full-mix playback retains the native
samples. A pending new selection keeps a covered previous mix or native
audio until its cache is ready. Once a mute is applied, a cache miss cannot
restore that stem. If all matching cache coverage is lost, the remaining
native-source contribution is retained and prepared contributions wait for data,
however long the stick takes: with a stem fully muted the deck is quiet until its
part is decoded, and it never plays the full mix instead. A jump of 16,384 frames
or more to a part that is not decoded puts a still pending selection in force the
same way (a loop's wrap does not count). The full mix comes back by itself only when
the stems end for the track, or after 1.5 s while a RAM copy of the stem files is
refused. `tests/verify_stem_jump.py` holds these rules.
Any selection reads at most two singles, because the quietest stem is carried by
the native source. Windows follow the playing direction. Four consecutive backward
blocks place new windows behind the playhead, so reverse playback refills about as
often as forward playback. A changed selection while reversing waits for prepared
audio behind the playhead, not ahead of it.
Only the owned background workers use CPUs 1-2; native audio affinity is unchanged.
Two additional two-second PCM windows retain the current and pending mix
around the native loop start. A mix change does not evict the previous loop audio.
Each cache slot has reader/writer ownership; callbacks only read a pinned slot
and never wait for disk or the worker. This allows immediate loop returns while
the forward windows refill. A loop changed or recalled without preparation time
can still require buffering; the hardware acceptance must check for audible gaps.

## How the stem worker waits

Each stream has one worker. What it acts on wakes it (`struct xz_wake` in the stream): a jump, other levels, a loop, the
anchors, a full capture, a stick that goes, the close. What moves on by itself, the playhead towards the edge of the
store or the pool's grant, it looks at in steps that double from 1 to 20 ms. It used to look every millisecond while the
store did not hold the whole track, 750 to 820 times a second for each deck. `tests/verify_mp3_stems.py` counts.

## What a load waits for

A deck's stems open as soon as its track is loaded: the stock player's load record says so (`ram/budget.h`
`xz_ram_native_loads_settled`), or six seconds have passed when nobody read it. A load on decks 3 and 4 says itself when
it has the stick and when it is done with it (`xz_ram_track_load_begin` and `_end`), on the loader's thread too. A set the catalog names by the track's
own path then needs only its four page tables, and the RAM copies of the decks' own files stand back until the store
is two seconds ahead (`xz_oc_stems_opening`, `xz_oc_stems_urgent`). Each deck has its own preparation worker, and the
decks share one read of the catalog. A second deck does not wait until the first has its twelve seconds of store: at
its cue point it waits only while a playing deck has less than three, and a playing deck without a store counts as
short itself.

The whole-file SHA-256 of such a track is not waited for. A size in the catalog that differs refuses the set at once;
otherwise the stream hashes the file in pieces once it has nothing left to build and nobody waits for the stick
(`xz_oc_source_check`), and ends the stems if the file is not the one they were made from. Until then nothing is
weaker than the alignment: no stem is heard before the full mix has matched the track's own audio at two places. A
track found by content, not by path, is still hashed first, behind the RAM copies.

`audio/tests/verify_stem_load.py` holds these rules, and `--bench` times a load against a model of the unit's stick.

## Stem store and the shared pool

Next to the windows, each stream builds a store (`overcue_flat.h`): the three singles as 16-bit PCM at the deck's
reader rate with the measured alignment applied, so the audio callback mixes by deck frame with no decode and no
wait. A track is cut into segments of 32 chunks of 16,384 frames (11.9 s at 44.1 kHz). The memory behind a segment
is one 6 MiB extent of a single stem pool shared by both decks (`stem_pool.c`): at most 56 extents, the stem part of
the address zone, each a RAM-disk file written before it is mapped. `XZ_MODS_STEM_POOL_EXTENTS=<n>` lowers the limit.

The pool's arbiter (`stem_arbiter.h`, a pure function) shares the extents. A stream is PRELOAD once aligned, and
ENGAGED while any stem level of its deck is off unity and for 120 s after the levels return to unity. Each asks for
a floor of 8 extents (95 s); an engaged deck whose track fits is held whole, the one that engaged first keeps it;
an engaged deck may first ask for more, up to 14, for the places the DJ jumps to (`wish`: its anchors' segments and four
around the playhead), before another is held whole; what is left raises the smallest grants first. Two five-and-a-half-minute tracks are 28 extents each; a premix gets
what the other deck's track leaves. A store granted less than its track holds a bubble: the playhead's segment
and the next one in the playing direction, the segment behind it, the anchors, then segments ahead at cost d and behind
at 3d. The anchors are, in this order, the start of the loop that plays, the cue point, the track's active loop, hot cues
A to H, the track start and the memory points on either side of the playhead. Decks 1 and 2 read them from the stock
player's own tables ten times a second (`runtime.c` `tell_anchors`, `native_reader.h` `xz126_deck_cues_read`), so they are
what the pads play now on every screen; decks 3 and 4 know their own (`extra_player.c` `stem_hint`). A segment is built
from the playhead on; once six seconds lie ahead, and every other playing deck has its twelve and no track loads, the first three seconds at every anchor come next, of the stems the
deck plays now, and only then the rest: a jump to a hot cue finds its stems there. The bubble slides one segment per worker pass. A grant below
two segments is no store, unless the track has only one segment. Where the bubble does not reach, the windows play.

The store's reader protocol: the audio callback counts itself in the store's busy count for the whole block and
reads only through chunk bases it loaded inside. The worker clears a segment's pointer, waits until it sees busy at
zero (at most 200 ms, else it keeps the segment and tries later), clears the segment's ready flags and only then
gives the extent back. `tests/test_stem_protocol.c` reads through recycled extents under ThreadSanitizer, and fails
when that wait is removed.

Tracks first: a refused track RAM copy lowers the pool's limit 8 extents below what is mapped for 30 s, and the
stores give back their least wanted segments. A store whose grant falls below two segments gives up everything, but
keeps the playhead's segment and the next one until the windows hold the playhead, so a deck with stems in use plays
on from the windows instead of waiting for a refill. A refused extent (RAM ledger, RAM-disk space or file, address zone)
holds the limit at what is mapped for 5 s and is logged once per reason as `STEMS store refused`. With store first
(the default on the unit) the store builds from the stem files on the stick; if the pool grants too little for a
store for 30 s, the stem files are copied to RAM and the windows play from the copy while the store keeps asking.
The stem files stay open when the store is complete, because a segment given back is decoded again; a RAM copy,
once made, stays for the same reason (it replaced the stick file).

Status per deck (`xz_mods_stem_status_json_v1`): `flat:[built,chunks,ms]` and
`store:{held,grant,need,class,lead_ms,behind_ms}`, with lead and behind the built audio ahead of and behind the
playhead in the playing direction; `stems_ram` counts the RAM copy and the held extents. The RAM card says the
prepared stems are in RAM only when nothing more is read from the stick for them.

Prepared files are not assumed to align from metadata alone. The worker compares
native source samples with the prepared full mix over a bounded search. It
requires correlation above 0.995, an unambiguous peak, and a consistent result in
two separate sections. Fractional sample offsets are retained. Until then,
native audio continues and the UI reports alignment pending.

OverCue's MP3 timing corrections (`source_timing_policy: native-mp3-header/1` in
Desktop 2.2.5/2.2.6, and the FFmpeg-encoded MP3 realignment in 2.2.40/2.2.41) move
the prepared timeline by an MP3 metadata frame and encoder delay. That is tens of
milliseconds, well inside the measured search of 8,192 native frames each way.
Old, regenerated and realigned bundles therefore all align without reading the
policy field. The stream test checks a 2,257-frame offset at 44.1 kHz.

AAC (M4A) tracks have an encoder delay in front (1,024 frames in FFmpeg's files, 2,112 in Apple's). All four decks play
it: the stock player and `aac_reader.h` ignore the MP4 edit list. The desktop app decodes with that same reader and
trims nothing, so its sets start at offset 0 and are as long as the track. Such a set is looked for at offset 0 first,
as for a lossless track; a track that repeats within the search has no other way to be placed. A set made from a
trimmed decode is shorter, and the full search finds it 1,024 or 2,112 frames early. HE-AAC, Apple Lossless and raw ADTS
files are not read: such a track on decks 1 and 2 can still use a set from another tool, lined up from the playing deck.
`tests/verify_aac_stems.py` covers decks 1 and 2, `../tests/verify_extra_stems.py` decks 3 and 4.

The desktop app writes `source_size` in each catalog entry. The player refuses a set whose size differs before it
opens a stem, and does not hash a track that no entry can match by size. Sets prepared by earlier versions have no
size; preparing such a track again adds it.

The native playback strip uses the qualified 536x268 waveform window. Both
scrolling waveforms retain their cue bands; a 64-row strip adds deck selection,
bypass, three toggles, levels, and prepared waveform overviews. Native waveform
touches use the inverse coordinate mapping. Captured strip gestures cannot leak
into stock controls, and a track change resets gains and cancels old gestures.

The STEMS button next to MODS toggles strip visibility without changing audio or
pad ownership. With stems enabled, HOT CUE A/B/C toggle Vocal/Harmonics/Drums,
and D toggles bypass on that physical deck. The configured additional pad page
also works. Either deck remains independent of panel visibility and displayed
deck. Turning the audio STEMS setting off restores normal cue dispatch.
The strip follows the native active deck after prepared stems become available;
manual selection lasts until native focus or the focused track changes.

The native draw hook has an observation mode, `XZ_MODS_INLINE=observe`. Verify
its exact caller, scene, dimensions, pitch, and lifecycle on hardware before
claiming the inline screen works. `xz_inline_proof_v1` and
`xz_prepared_proof_v1` expose bounded read-only diagnostic counters.

## Decks 3 and 4

The software decks (`extra_player.c`) decode their own track, so the frame every output sample comes from is known.
Their stems (`extra_stems.c`) use the same stream and store as above through `xz_oc_stream_open_owned`:

- The stream lines up from the track file, opened with the deck's own reader mode, when the track loads. No played audio
  is needed and none checks it later. A lossless track is tried at offset 0 first, and so is an M4A whose
  set is as long as the track; an MP3 gets the full search.
  An MP3 is not read through again for this: the stream uses the length and the seek table of the deck's own reader
  (`stem_media.c` `index_find`).
- Store only: no windows and no RAM copy of the files, so a loaded deck costs its pool share and no 12 MiB of windows.
  Its claim is ENGAGED while a level is off unity and for two minutes after, as on decks 1 and 2, and the first deck to
  engage keeps its store. (Until 2026-12-27 it stayed PRELOAD, and a deck 1 or 2 that began to use its stems took
  segments from a deck 3 or 4 in the middle of a mix.)
- With no windows, a block the store does not hold is played with the levels
  held (quiet, with a stem fully muted) until its part is built, as on decks 1 and 2. Only on a track that is not lined up
  yet, or when the pool has no room for its store, does the whole track follow after 1.5 s. So the store takes the segment after the
  playhead without the slide margin (`overcue_flat.h` `xz_oc_flat_slide_limit`), on every deck: with the margin a deck reached the last segment of
  a track longer than its grant before the store had taken it. `tests/verify_extra_stems.py` plays a muted deck across
  every segment edge of such a track, forward and in reverse.
- The mix happens at the deck's source frames, below tempo, scratch, reverse, loops and Master Tempo, in runs of at
  most 128 frames inside one render block. A level change moves over 128 frames as they play, in either direction; with
  Master Tempo the stretcher mixes its cached source again and crossfades into it, without reading the file again.
- Deck workers only call `commit`, `begin`, `hint`, `mix` and `end`: atomics, one futex wake at a load, a jump or a
  level change, no lock, allocation, file or wait. `tests/verify_extra_stems.py` counts any such call, and compares a deck with its vocals
  muted sample for sample with a file that has none through seeks, loops, cues, tempo, scratch and reverse.
- Prepared OverCue sets and four-stem sets ([RAW4.md](RAW4.md)) only: no live stems, no RX3 or AZ sets. The STEMS waveform of a set
  is read by the shell's wave worker (`shell_runtime.c` `extra_stem_step`), as decks 1 and 2 have it.

## Live stems (off by default, not in a release)

With `XZ_MODS_LIVE_STEMS=1` (or `auto`) a track that has no prepared set on its stick can get stems from a
computer on the Link that separates it while it plays: the XZ Mods app's live stems server, or any provider that
speaks the same protocol and lists `XDJ-XZ`. The `xz-livestems` helper (`helpers/livestems`) does all network
work; `mods/live_stems.c` is the player's half and `mods/live_stems.h` describes its threads. For the stem engine
a live track is a stream whose four stem files have no file behind them: a page comes from a page source
(`struct xz_oc_page_source`), which may answer "not published yet". Such a stream is store only: no windows and
no RAM copy. Where the store does not cover the block the deck plays its own audio, and stems switch in only
with `XZ_OC_LIVE_LEAD_S` seconds built ahead. A prepared set on the stick always wins: live stems are offered a
track only after no prepared set was found for it. With the switch unset nothing of this exists at run time.

```sh
python3 helpers/livestems/build.py --zig /path/to/zig            # the helper: host checks, ARM build, qemu
python3 mods/audio/tests/verify_live_stems.py --cc gcc --sanitizer address --chain helpers/livestems/out/xz-livestems-asan
python3 mods/audio/tests/live_served.py helpers/livestems/out/xz-livestems-asan --app <the app's xdj-xz-toolkit>
```

Bench operation 23 asks, cancels and reads a deck's live session (`mods/bench_adapter.h`); the stem status
document has a `live` object.

## Verification

```powershell
python mods/audio/tests/verify_overcue.py --zig C:\path\to\zig.exe
```

On Linux:

```sh
python3 mods/audio/tests/verify_overcue.py --cc gcc --sanitizer address
python3 mods/audio/tests/verify_overcue.py --cc 'gcc -fno-pie -no-pie' --sanitizer thread
python3 mods/audio/tests/verify_runtime.py
python3 mods/audio/tests/verify_stem_pool.py --cc gcc
python3 mods/audio/tests/verify_aac_stems.py --cc gcc --arm
python3 mods/ui/verify_runtime_controls.py
```

The prepared audio is a development adapter. Portable tests and isolated ARM
tests do not establish real-song alignment, audible stem separation, seek
continuity, or physical inline-display acceptance. Record those separately.

The optional spare-channel EQ mode uses local mixer ADC reports and the same stem gain path. It follows the USB source and external-channel lockouts described in `../ui/README.md`.
