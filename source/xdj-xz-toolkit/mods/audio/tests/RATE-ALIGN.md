# Cross-rate stem alignment

`verify_rate_align.py --out OUT --arm --before OLD_OVER_CUE_STREAM_C` compares the production
worker estimator with the supplied original source. Without `--before`, it makes a red build
by removing only the common-band comparison. It pins no repository revision. Outputs, including
before/after logs and instruction receipts, stay under OUT. NumPy and SciPy generate fixtures;
no model, track download or hardware is involved.

The 98 cases cover 44.1, 48, 88.2 and 96 kHz captures against 44.1 kHz PCM, whole and fragmented
captures, fractional offsets, large offsets, independent wrong tracks, near-periodic carriers
and ambiguous periodic carriers. Spectra are broadband noise, a bass/chord/percussion signal with little energy above
9.5 kHz, and noise almost entirely in 5.5–14.5 kHz. FFT shifts give independent fractional-frame
ground truth. The desktop resampler's Kaiser/polyphase filter generates the stems. Every required
match must be within 0.1 native frame; an accepted optional near-periodic case must also be placed
correctly. The 0.995 correlation threshold and 0.003 competing-peak margin are unchanged. Tests
also check that the band comparison does not become a mixing gain, and compare equal-rate result
bits with the original estimator.

For rates that differ, the reference's linear interpolation changes its top octave and creates
images. Both captures and interpolated references pass the same symmetric 8 kHz Blackman-windowed
FIR before correlation. Run edges are excluded and gaps are never treated as adjacent audio.
The filter has 65 taps at 48 kHz and 129 at 96 kHz, with NEON stereo pairs. Raw sets retain their
defined unity gain: the interpolation's band attenuation is not a gain for the mixed audio.
Everything runs on the stem worker. The audio thread and its allocation/I/O contract are unchanged.
Equal rates use the original unfiltered comparison and allocate no new buffers; caching the
stream's immutable source rate removes repeated loads around the worker's reader callback.

Measured with GCC -O2, Cortex-A9, ARM softfp/NEON, static libc, QEMU 7.2's instruction-count plugin.
Counts are the difference between two and one warm estimates, including bounded in-memory PCM
reads, allocation, filtering and correlation. They measure instructions, not cycles or device
latency. A supplied old source is necessary for a historical cost comparison.

| Native rate | Search | Before | After |
|---|---|---:|---:|
| 44.1 kHz | ±64 frames | 1,557,371 | 1,557,365 |
| 44.1 kHz | full, offset 5021 | 27,765,914 | 27,765,906 |
| 48 kHz | ±64 frames | 5,054,871 | 8,339,726 |
| 48 kHz | full, offset 5021.2 | 28,194,430 | 30,838,234 |
| 96 kHz | ±64 frames | 3,437,976 | 9,775,067 |
| 96 kHz | full, offset 5021.2 | 26,594,877 | 14,689,886 |

The FIR adds work on different-rate estimates. For broadband 96 kHz full searches, removing
irrelevant bands lets the existing coarse search do less correlation work. Equal-rate results
remain bit-identical, and instruction cost does not increase. The counter plugin uses QEMU API
v1 and one guest thread; it does not require a QEMU development package.

Decks 3/4 pass the track's native media rate to their stem stream, so a 48/88.2/96 kHz track with
44.1 kHz stems uses this path. On decks 1/2, `native_reader.c` obtains the reader's output rate
from its converter, and `runtime.c` opens the stream at that rate. A 48 kHz file behind a 44.1 kHz
output reader cannot use the file-based estimate: `file_align_step` refuses the media/output-rate
mismatch and waits for actual played audio. Its 44.1 kHz capture against 44.1 kHz stems then uses
the equal-rate path, without the new FIR. `test_rate_align ... native TRACK_48K.wav` checks this
file-alignment decision. A native reader actually running at 48 kHz uses the common-band path.
This is a code-path and host-test finding; no assertion about the unit's converter implementation
was made by contacting hardware.
