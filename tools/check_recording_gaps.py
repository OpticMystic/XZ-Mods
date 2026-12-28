"""Finds dropouts of decks 1 and 2 in a MASTER REC file.

    python3 tools/check_recording_gaps.py REC001.WAV [...]

When the player's audio thread stands still, its sound hardware goes on playing and recording the same 128 frames.
The recording then repeats itself, sample for sample, 128 frames apart. Music does not. A repeat of a few frames counts when it
starts at a 64-frame block edge, as most do. One of 90 frames or more counts anywhere: after a stall of 5 ms and of 25 ms the repeats
began between two edges (2026-12-29), and this check had called both recordings clean.
Prints each place and how long it lasted. "At a memory page" marks the ones that start where the recorder's memory enters a
new 4 KiB page in the first 22.7 seconds: page faults, see source/xdj-xz-toolkit/mods/recorder_ring.c. Reads only."""
import array
import struct
import sys

RING, BLOCK, LOOP, PAGE = 1000000, 64, 128, 512
SURE = 90  # equal frames in a row that need no block edge


def frames(path):
    data = open(path, "rb").read()
    at = data.find(b"data")
    if data[:4] != b"RIFF" or at < 0 or struct.unpack("<H", data[22:24])[0] != 2 or struct.unpack("<H", data[34:36])[0] != 16:
        sys.exit(path + ": not a 16-bit stereo WAV file")
    pcm = array.array("h")
    pcm.frombytes(data[at + 8:at + 8 + (len(data) - at - 8) // 4 * 4])
    if sys.byteorder == "big":
        pcm.byteswap()
    return pcm


def gaps(pcm):
    """(first frame after the stall, frames until the sound goes on) of each."""
    found, run, loud, exact = [], 0, 0, 0
    back = 2 * LOOP
    for n in range(LOOP, len(pcm) // 2 + 1):
        i = 2 * n
        if n < len(pcm) // 2 and -3 < pcm[i] - pcm[i - back] < 3 and -3 < pcm[i + 1] - pcm[i + 1 - back] < 3:
            run += 1
            exact += pcm[i] == pcm[i - back] and pcm[i + 1] == pcm[i + 1 - back] and pcm[i:i + 2] != pcm[i - 2:i]
            loud = max(loud, abs(pcm[i]), abs(pcm[i + 1]))
            continue
        if run >= 24 and loud > 600:
            start = n - run
            sure = start % BLOCK == 0 or exact >= SURE
            if found and start - found[-1][1] <= LOOP + 2:
                found[-1][1] = n
                found[-1][2] |= sure and exact >= SURE
            else:
                found.append([start, n, sure])
        run = loud = exact = 0
    return [(start - LOOP, end - start + LOOP) for start, end, sure in found if sure]


def main(paths):
    for path in paths:
        pcm = frames(path)
        all_gaps = gaps(pcm)
        paged = sum(1 for start, _ in all_gaps if start % PAGE == 0 and start <= RING)
        print(f"{path}: {len(pcm) / 88200:.1f} s, {len(all_gaps)} dropouts, {paged} of them at a memory page")
        for start, length in all_gaps:
            print(f"  {start / 44100:9.3f} s  {length / 44.1:6.1f} ms" + ("  at a memory page" if start % PAGE == 0 and start <= RING else ""))
    return 0


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1:]))
