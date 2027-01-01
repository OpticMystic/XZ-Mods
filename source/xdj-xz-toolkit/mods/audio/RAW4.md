# Raw four-stem sets

A raw set is a track split into **vocal, drums, bass and inst** that add up to the track, sample for sample, stored as
lossless FLAC and mixed live on the deck. It lies beside OverCue sets (`OVERCUE.md`) and does not touch them.

| | OverCue set, 7 files | Raw set |
|---|---|---|
| Files | 3 stems, 3 pairs, full mix | 4 stems |
| Stems | vocal, drums, harmonics | vocal, drums, bass, inst |
| Size, six tracks at 44.1 kHz (23 minutes) | 38.5 MiB a minute | 19.4 MiB a minute (-49 %) |

The pairs and the full mix are what the raw set leaves out: the player mixes pairs from the stems for both kinds, and
the four stems are the full mix. An OverCue set without its pair files (`three_part: 2`) is 20.6 MiB a minute for the same
tracks, so against that one the gain is the fourth stem rather than the space.

## On the stick

```
XZ_STEMS/index.json                      the catalog
XZ_STEMS/<16 hex>/stem-vocal.s16le.pgz   and -drums, -bass, -inst
XZ_STEMS/<16 hex>/stems-<drums|harmonics|vocal>-waveform.2EX and .EXT    optional; harmonics = inst + bass
XZ_STEMS/<16 hex>/xz-raw4.json           who made it, from what (not read by the player)
```

`index.json` has OverCue's layout (`tracks` by export.pdb id, `tracks_onelibrary` by Device Library Plus content id) and the
schema `xz-raw4-index/1`. It is a file of its own so that an OverCue player or OverCue Desktop never meets an entry it does not
know. An entry:

| Key | |
|---|---|
| `bundle` | the folder: first 16 hex of SHA-256(`xz-raw4/1:` + the four PCM hashes + `:` + the four page-table hashes, joined by `:`, in the order vocal, drums, bass, inst) |
| `file_path` | `/Contents/...` as the library has it |
| `source_sha256`, `source_size` | the track file the set was made from; both required |
| `frames`, `sample_rate`, `page_bytes` | frames of every stem, 44100, 131072 |
| `vocal_sha256`, `vocal_page_table_sha256`, and the same for `drums`, `bass`, `instrumental` | the whole stem's 16-bit PCM, and the header with its page table; `instrumental` is inst |

A stem file is OverCue's page container `OVPGZ004` (`OVERCUE.md`): 32,768-frame pages, each a FLAC stream of its own with its
offset, size and SHA-256 in the table, so any page is read alone. The desktop app writes FLAC level 0: about 6 % larger
than level 5, and the cheapest to decode on the deck. The player accepts any level.

**The stems are on the track's own timeline**: frame n of every stem is frame n of the track as the decks decode it, encoder
delay included, at its own level. Where the deck reads the track at 44.1 kHz, vocal + drums + bass + inst is the deck's
audio bit for bit (16-bit sources; a 24-bit source to its 16-bit rounding). A track at another rate is resampled to 44.1 kHz
before it is separated, and the store resamples the stems back.

`builder/raw4_render.py` makes that exact: inst is the mix minus the other three in whole 16-bit steps, and where it would
not fit 16 bits the excess goes back into the other three, which always works because the mix is 16-bit.

## On the player

`overcue_file.c` looks for a raw set by the track's path, then for an OverCue set by path, then for either by the content's
SHA-256. A raw set that is damaged or belongs to another file leaves the track its OverCue set. Identity checks are OverCue's:
the size at the open, the page tables' hashes, each decoded page's hash, the track's SHA-256 once the stick is idle.
While a playing deck has under 12 s built ahead, a FLAC page is held to the checksums of its frames instead of its SHA-256.
A page whose hash does not match is read once more; if it is still wrong, that stem is silent for the page (0.7 s), the log
names it, and everything else plays on. After 32 such pages the stems end for the track, as they do when the stick no longer answers.

When a deck reads the track at a rate different from its 44.1 kHz stems, alignment compares both signals in a
common 8 kHz band. This is a symmetric worker-side FIR, with the edges of each captured run excluded; it never
filters across gaps in MASTER TEMPO captures. The 0.995 correlation threshold and competing-peak check stay in
force. This comparison's interpolation loss is not a mixing gain: raw sets keep unity gain. Equal-rate captures
keep the existing unfiltered comparison. `tests/verify_rate_align.py` checks fractional placement, wrong tracks,
ambiguity, and optional Cortex-A9 instruction counts.

The waveform workers use `xz_oc_wave_folder`: the same source, schema, table and file-geometry selection
as the audio open, in metadata-only mode. This mode reads no stem payload and allocates no decoder/page-cache
buffers. The selected set's complete waveform is tried first, then the alternate usable set's waveform. A
catalog-presence map alone cannot choose it: its preferred raw entry may name missing or truncated audio.
Both the indexed shell reader and the generic waveform reader use this order. The alternate set is looked up only when it
is needed, and the shell's reader never reads a whole track to find a set by its content: it takes the hash the audio
loader has already made (`cached_hash_only`).

`overcue_stream.c` treats it as a stream of four singles:

- **Lining up** needs the full mix, which is the sum of the four stems. The offset is then a whole frame and the level one
  by definition, so both are rounded to that: the store holds the files' own samples.
- **Store** (`overcue_flat.h`): the same 6 MiB extents of the same pool, laid out as 24 chunks x 4 singles instead of 32 x 3. An
  extent holds 8.9 s. Nothing about the pool changed: 56 extents, 336 MiB, for all decks together. Four decks with long
  tracks each hold a window of at least eight extents (71 s) around the playhead and the hot cues, which slides as they play,
  and up to fourteen when their stems are in use and the hot cues lie far apart. The
  segment after the playhead is always taken early.
- **Mix**: every level from 0 to 100 %, 128 frames from one to the next. The deck's own audio carries the level of the quietest
  stem and at most three stems are added to it (NEON `vmla.f32`, four frames a pass): the sum of four stems at their
  levels, with one term less, and the track's own bits while all four are at 100 %. No lock, allocation or file on the audio
  thread.

- **A mute with one stem decoded**: the track less the muted stem is the sum of the other three, so after a jump the store
  builds that one stem first, three seconds of it on every playing deck, and then the others. Until they are there the mix is
  made that way; as soon as they are, from the sum. At 0 and 100 % both give the same samples (16-bit lossless tracks at
  44.1 kHz). Not for a deck at another rate, nor where the muted stem's page is damaged; on decks 1/2 a lossy track waits for
  the playing deck's check of the stems' place. In between, the muted stem's place is held as before.

- **The stems a mix needs, of the whole track,** are held in memory, packed as on the stick (`keep_ahead`; a stem is 2.5 to
  6 MiB a minute packed, 10 decoded): with one stem muted that stem's file, with two muted or one alone the files that are
  heard. A jump to a part that is not built then waits for no stick, only for the decoding; nor does a deck that plays on
  while another loads. The memory is the deck's own share of the pool: extents it is granted beyond its floor of eight and
  beyond what its playhead and cues wish for, and none while its grant holds the whole track decoded
  (`verify_stem_jumps.py --only room` prints what two and four decks get). What does not fit is the far end of the file,
  read from the stick as before. Each page is held to its SHA-256 the first time it is decoded from memory; one that is
  wrong there is read from the stick. Files of the mixes before stay until the room is needed, and a mix has to last five
  seconds before anything is read or given up for it. It is read while the decks play on calmly, never within ten seconds
  of a deck without stems, and given back at the unload and at once when the grant falls. Off with
  `/dev/shm/xz-stem-ahead.off`.
- **Reads for later are not waited for.** While a deck has three seconds ahead, a page its store wants next, and a piece
  that is read ahead, is asked of the stick and read only once it is in the kernel's cache (`xz_oc_cache_has`: `mincore`
  through one fixed 256 KiB window of address space a stream). The deck's worker comes back every few milliseconds and is
  free to see a jump: before, it sat in such a read for as long as the stick took, 0.4 to 1.7 s behind another deck's track
  load. A deck under three seconds, and a page just found damaged, read and wait as before; so does everything after two
  seconds, and where no window could be had. `STEM_WAIT` names what the worker was at when its deck ran out (`doing=`,
  with wall and CPU time).
- **After a jump** the stick is asked for the pages of the next three seconds at once (`xz_oc_ask`), one page only while a
  playing deck has nothing at its playhead. A page read through the file's buffer alone is two or three reads, each of which
  waits behind whatever else the stick does.

Decks 1/2 say `XZ RAW 4` as the format and 4 as the stem count; decks 3/4 the same in the `software` part of the status
document (`stems`).

## Checks

```sh
python3 mods/audio/tests/verify_raw4.py                       # FLAC, WAV, AIFF, MP3, AAC on decks 1/2 and 3/4; --sanitizer thread; --arm
python3 mods/audio/tests/verify_stem_faults.py                # damaged pages, a stick that reads wrong, very short tracks
python3 mods/audio/tests/verify_stem_set.py --seconds 40     # a long set on four decks: loads, jumps, mutes, stick stops, no growth
python3 mods/audio/tests/verify_short_blocks.py               # MASTER TEMPO off: the mix a frame at a time, the same samples, and its cost
python3 mods/audio/tests/verify_stem_minus.py                # a mute as the track less one stem: the same samples, never the muted stem
python3 mods/audio/tests/verify_stem_dry_pool.py             # the memory for stems is all taken: the playhead's part is there all the same
python3 mods/audio/tests/verify_stem_jumps.py                 # what is built first after a jump; --bench over a slow stick
python3 mods/tests/verify_extra_stems.py                      # decks 3/4 through the real player
python3 mods/tests/verify_extra_stem_wave.py --out DIR        # the STEMS waveform of decks 3/4
python3 -m unittest builder.tests.test_raw4                   # the desktop side
```

Not measured on the player yet: four raw decks playing at once, the time a far jump takes there, and four stems of decks 3/4
mixed live.
