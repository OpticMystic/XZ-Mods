# SPDX-License-Identifier: MIT
"""The live stem waveform (stem_wave.c): its own model, the app's stem waveform writer, blocks and timeline.

Runs in WSL with numpy and scipy (the import environment's modules):
    python3 verify_stem_wave.py [--cc gcc] [--sanitizer address]

1. Model: stem_wave.c's band values of a test stem against a numpy model of the same steps (stem_wave.h: the
   app's filters, zero phase with rest at the block's edges, the mid and high bands' |band| peaks per column with
   their gains, the low band's Hilbert envelope taken at 750-900 Hz), pass by pass: every value within 1 of 127,
   mean under 0.05.
2. Looks like the app's: the heights the screen draws (normalized as shell_runtime_core.c does) against
   builder/stem_waveforms.analyse of the same stems (the prepared-stems waveform): within the tolerance of
   REPORT section 9, and best lined up at a shift of 0 columns.
3. Heights: the live builder (block order scattered, as a store fills from the playhead) equals the same analysis
   done in track order, byte for byte: blocks do not show at their edges.
4. Timeline: a click at a known deck frame peaks in the column that holds that frame, in every stem layer, at
   each rate; and in the same column as the app's analysis of the same audio.
Exit 0 when all pass."""
from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from scipy.signal import butter, firwin, hilbert, sosfilt, upfirdn

HERE = Path(__file__).resolve().parent
AUDIO = HERE.parent
sys.path.insert(0, str(AUDIO.parents[1]))
from builder import stem_waveforms as sw  # noqa: E402

PROFILES = {44100: ((7, 7, 1), 294 * 112), 48000: ((8, 8, 1), 320 * 52), 96000: ((16, 16, 2), 32768)}
BLOCK, CONTEXT_COLUMNS = 600, 19   # stem_wave.h
HALF = 5                           # gen_stem_wave_coeffs.py: decimation filter half length in units of q
# Drawn heights against the app's analysis (REPORT section 9): mean difference, 99th percentile, of 255.
TOLERANCE_MEAN, TOLERANCE_P99 = 6.0, 24
failures = 0


def header_gains() -> list[float]:
    text = (AUDIO / "stem_wave.h").read_text()
    gains = []
    gains.append(1.0)   # the low band: its Hilbert envelope
    for name in ("MID", "HIGH"):
        line = next(l for l in text.splitlines() if l.startswith(f"#define XZ_STEM_WAVE_GAIN_{name} "))
        gains.append(float(line.split()[2].rstrip("f")))
    return gains


def check(ok, text):
    global failures
    print(("PASS " if ok else "FAIL ") + text)
    if not ok:
        failures += 1


def music(rate: int, seconds: float, seed: int) -> np.ndarray:
    """A stem-like test signal: kicks, a bass line, chords, hats, quiet stretches; int16 stereo."""
    rng = np.random.default_rng(seed)
    n = int(rate * seconds)
    t = np.arange(n) / rate
    x = np.zeros(n)
    for beat in np.arange(0.25, seconds, 0.5):                       # kick: 55 Hz with a fast decay
        i = int(beat * rate)
        k = np.arange(min(n - i, rate // 4)) / rate
        x[i:i + len(k)] += 0.7 * np.sin(2 * np.pi * (55 + 60 * np.exp(-k * 30)) * k) * np.exp(-k * 12)
    x += 0.15 * np.sin(2 * np.pi * 82.4 * t) * (np.sin(2 * np.pi * 0.5 * t) > 0)
    for f in (440, 554, 659):
        x += 0.06 * np.sin(2 * np.pi * f * t + rng.uniform(0, 6)) * (0.5 + 0.5 * np.sin(2 * np.pi * 0.25 * t))
    hats = rng.normal(0, 1, n) * 0.05
    gate = (np.mod(t, 0.25) < 0.03).astype(float)
    x += hats * gate
    x[(t > seconds * 0.6) & (t < seconds * 0.7)] *= 0.02            # a break
    left = x + rng.normal(0, 0.002, n)
    right = x * 0.9
    pcm = np.stack([left, right], axis=1) * 12000
    return np.clip(np.rint(pcm), -32768, 32767).astype(np.int16)


def app_detail(pcm: np.ndarray, rate: int) -> np.ndarray:
    """builder/stem_waveforms.analyse (48 kHz with stem_wave_coeffs' own profile)."""
    old = dict(sw.PROFILES)
    sw.PROFILES[rate] = PROFILES[rate]
    try:
        detail, _ = sw.analyse(pcm, 1 / 65536, rate)
    finally:
        sw.PROFILES.clear()
        sw.PROFILES.update(old)
    return detail.astype(int)


def model_detail(pcm: np.ndarray, rate: int, gains) -> np.ndarray:
    """stem_wave.c's steps in numpy, pass by pass (zeros outside the track, as the store's copy gives them)."""
    decimation = PROFILES[rate][0]
    step = rate // 150
    context = step * CONTEXT_COLUMNS
    mono = pcm.astype(np.float64).sum(axis=1) / 65536
    count = -(-len(pcm) // step)
    filters = [butter(6, band, "bandpass", fs=rate / f, output="sos") for band, f in zip(sw.BAND_HZ, decimation)]
    filters[2] = butter(6, sw.BAND_HZ[2][0], "highpass", fs=rate / decimation[2], output="sos")   # the unit's high band
    out = np.zeros((count, 3), int)
    passes = BLOCK   # stem_wave.c pass_columns
    for first_col in range(0, count, passes):
        n = min(count, first_col + passes) - first_col
        first = first_col * step - context
        length = n * step + 2 * context
        x = np.zeros(length)
        lo, hi = max(first, 0), min(first + length, len(mono))
        x[lo - first:hi - first] = mono[lo:hi]
        made = {1: x}
        if 2 in decimation:   # stem_wave.c halved_at_fill: the mean of each frame pair
            made[2] = (x[0::2] + x[1::2]) * 0.5
        for factor in sorted(set(decimation) - set(made)):
            previous = max(made)
            q = factor // previous   # resample_poly's kind of filter, half length HALF q
            taps = firwin(2 * HALF * q + 1, 1.0 / q, window=("kaiser", 5.0))
            made[factor] = upfirdn(taps, made[previous], 1, q)[HALF:HALF + -(-len(made[previous]) // q)]
        for band, (sos, f) in enumerate(zip(filters, decimation)):
            m, margin, width = length // f, context // f, step // f
            y = sosfilt(sos, made[f][:m])
            y = sosfilt(sos, y[::-1])[::-1]
            if band == 0:   # every sub-th sample, Hilbert zero padded to a power of two
                sub = width // 6 if width % 6 == 0 else width // 5
                y = y[::sub]
                y = np.abs(hilbert(y, 1 << int(np.ceil(np.log2(len(y))))))[:len(y)]
                margin, width = margin // sub, width // sub
            else:
                y = np.abs(y)
            for c in range(n):
                seg = y[margin + c * width:margin + (c + 1) * width]
                out[first_col + c, band] = min(127, max(0, int(np.rint(seg.max() * gains[band] * 127))))
    return out


def drawn(heights: np.ndarray) -> np.ndarray:
    """shell_runtime_core.c: the 99.5th percentile of each column's highest stem is full height."""
    m = heights.max(axis=1)
    target = (len(m) * 995 + 999) // 1000
    peak = int(np.searchsorted(np.cumsum(np.bincount(m, minlength=256)), target)) or 1
    return np.minimum(255, heights.astype(int) * 255 // peak)


def lined_up(a: np.ndarray, b: np.ndarray):
    best = None
    for lag in range(-4, 5):
        lo, hi = max(0, lag), min(len(a), len(b) + lag)
        d = np.abs(a[lo:hi] - b[lo - lag:hi - lag])
        if best is None or d.mean() < best[1].mean():
            best = (lag, d)
    return best


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc", default="gcc", help='the C compiler, e.g. gcc or "zig cc" (split on spaces)')
    ap.add_argument("--sanitizer", choices=["address"])
    a = ap.parse_args()
    gains = header_gains()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        exe = tmp / ("stem_wave_cli.exe" if sys.platform == "win32" else "stem_wave_cli")
        flags = ["-O2"] if not a.sanitizer else ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
        subprocess.run([*a.cc.split(), "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror", *flags, str(AUDIO / "stem_wave.c"),
                        str(HERE / "stem_wave_cli.c"), "-lm", "-o", str(exe)], check=True)
        outward = subprocess.run([str(exe), "--outward"], capture_output=True, text=True)
        check(outward.returncode == 0, f"playhead-outward block order and jump/partial state ({outward.returncode})")
        for rate in (44100, 48000, 96000):
            stems = [music(rate, 21.3, seed) for seed in (1, 2, 3)]
            paths = []
            for i, s in enumerate(stems):
                p = tmp / f"s{i}.raw"
                s.tofile(p)
                paths.append(p)
            # 1. the C analysis against its model
            out = tmp / "detail.bin"
            run = subprocess.run([str(exe), "--detail", str(rate), str(out), str(paths[0])], capture_output=True, text=True)
            check(run.returncode == 0, f"{rate}: C analysis ran ({run.stderr.strip()})")
            c = np.fromfile(out, np.uint8).reshape(-1, 3).astype(int)
            model = model_detail(stems[0], rate, gains)
            check(c.shape == model.shape, f"{rate}: same columns ({c.shape[0]} and {model.shape[0]})")
            diff = np.abs(c - model)
            check(diff.max() <= 1 and diff.mean() < 0.05,
                  f"{rate}: band values as the model within 1 of 127 (max {diff.max()}, mean {diff.mean():.3f}, "
                  f"{(diff > 0).mean() * 100:.2f}% of values differ at all)")
            # 3. the live builder, blocks scattered, against track order
            out3 = tmp / "live.bin"
            run = subprocess.run([str(exe), str(rate), str(out3), *map(str, paths)], capture_output=True, text=True)
            check(run.returncode == 0, f"{rate}: live builder ran ({run.stderr.strip()})")
            live = np.fromfile(out3, np.uint8).reshape(-1, 3).astype(int)
            ordered = []
            for p in paths:
                subprocess.run([str(exe), "--detail", str(rate), str(out), str(p)], check=True, capture_output=True)
                ordered.append(np.minimum(255, np.fromfile(out, np.uint8).reshape(-1, 3).astype(int).sum(axis=1)))
            ordered = np.stack(ordered, axis=1)
            check(np.array_equal(live, ordered), f"{rate}: block order changes nothing (identical bytes)")
            # 2. drawn as the screen draws it, against the app's analysis of the same stems
            app = np.stack([np.minimum(255, app_detail(s, rate).sum(axis=1)) for s in stems], axis=1)
            lag, d = lined_up(drawn(app), drawn(live))
            p99 = float(np.percentile(d, 99))
            check(lag == 0 and d.mean() <= TOLERANCE_MEAN and p99 <= TOLERANCE_P99,
                  f"{rate}: drawn like the app's waveform: best shift {lag} columns, mean difference {d.mean():.2f}, "
                  f"99th percentile {p99:.0f}, max {d.max()} of 255 (tolerance mean {TOLERANCE_MEAN}, p99 {TOLERANCE_P99})")
            # 4. timeline: one click at a frame in the middle of a column, nothing else
            step = rate // 150
            kick_frame = 1000 * step + step // 2 + 7
            silent = np.zeros((rate * 12, 2), np.int16)
            click = np.zeros(64)
            click[:8] = [0, 12000, 24000, 30000, 24000, 12000, 4000, 0]
            for i in range(3):
                s = silent.copy()
                s[kick_frame:kick_frame + len(click), 0] = click.astype(np.int16)
                s[kick_frame:kick_frame + len(click), 1] = click.astype(np.int16)
                s.tofile(paths[i])
            subprocess.run([str(exe), str(rate), str(out3), *map(str, paths)], check=True, capture_output=True)
            live = np.fromfile(out3, np.uint8).reshape(-1, 3).astype(int)
            peak_cols = [int(np.argmax(live[:, s])) for s in range(3)]
            want = kick_frame // step
            app3 = app_detail(np.fromfile(paths[0], np.int16).reshape(-1, 2), rate)
            app_col = int(np.argmax(app3.sum(axis=1)))
            check(all(p == want for p in peak_cols) and app_col == want,
                  f"{rate}: a click at frame {kick_frame} peaks in column {want} in every layer ({peak_cols}), the app's analysis too ({app_col})")
    print("FAILED" if failures else "PASS stem waveform: model, the app's look, blocks and timeline")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
