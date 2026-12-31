"""A jump of DECK 3/4 to another part of a FLAC waits for the drive once or twice, not four to six times.

After a jump the deck's real-time thread reads and decodes the new place itself, with its output queue flushed. test_flac_jump_reads.c
counts how often such a read has to wait for a drive that has nothing of the file in memory: the reader runs on a real C library
stream over a model of the player's kernel (page cache and read-ahead of Linux 3.0, a drive answering 64 KiB requests in order).
300 jumps of more than six seconds each, in a track with a seek table (one point every ten seconds, as libFLAC writes it) and in
the same track without one (as FFmpeg writes it), with the stream's buffer at 4 KiB and at a FAT32 cluster of 32 KiB.

The reader as it was must fail every one of them, and must have asked the drive for more.

  python audio/tests/verify_flac_jump_reads.py [--cc gcc]"""
import argparse, re, shutil, struct, subprocess, tempfile
from pathlib import Path
AUDIO = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--cc', default='gcc')
args = parser.parse_args()
RATE, SECONDS, BLOCK = 44100, 240, 4096


def crc8(data):
    value = 0
    for byte in data:
        value ^= byte
        for _ in range(8):
            value = (value << 1 ^ 7) & 255 if value & 128 else value << 1
    return value


def frame_number(index):
    """FLAC's UTF-8 like frame number."""
    if index < 0x80:
        return bytes([index])
    if index < 0x800:
        return bytes([0xC0 | index >> 6, 0x80 | index & 0x3F])
    return bytes([0xE0 | index >> 12, 0x80 | index >> 6 & 0x3F, 0x80 | index & 0x3F])


def with_seek_table(flac):
    """The file with a SEEKTABLE after STREAMINFO: a point every ten seconds at the frame that holds it."""
    assert flac[:4] == b'fLaC' and flac[4] & 127 == 0
    at = 4
    while True:
        last, size = flac[at] & 128, int.from_bytes(flac[at + 1:at + 4], 'big')
        at += 4 + size
        if last:
            break
    first, points = at, b''
    for second in range(0, SECONDS, 10):
        index = second * RATE // BLOCK
        tail, found = frame_number(index), -1
        while True:
            found = flac.find(b'\xff\xf8', found + 1)
            assert found >= 0, 'frame %d not found' % index
            header = flac[found:found + 4 + len(tail)]
            if found >= first and header[4:] == tail and flac[found + len(header)] == crc8(header):
                break
        points += struct.pack('>QQH', index * BLOCK, found - first, BLOCK)
    info = bytes([flac[4] & 127]) + flac[5:42]
    return flac[:4] + info + bytes([3]) + len(points).to_bytes(3, 'big') + points + flac[42:]


with tempfile.TemporaryDirectory(prefix='xz-flac-jump-') as folder:
    folder = Path(folder)
    # Music-like for the encoder: a bass note, and noise whose level changes with the part of the track, so that a second of it
    # takes 30 to 170 KiB of the file.
    level = '(0.004+0.3*lt(mod(t\\,53)\\,29)*abs(sin(t/11))+0.2*gt(sin(t/3.1)\\,0.6))'
    channel = '0.3*sin(2*PI*55*t)+(random(%d)-0.5)*' + level
    subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-f', 'lavfi', '-i',
                    'aevalsrc=%s|%s:s=%d:d=%d' % (channel % 0, channel % 1, RATE, SECONDS), '-c:a', 'flac', '-sample_fmt', 's16',
                    '-frame_size', str(BLOCK), '-bitexact', str(folder / 'plain.flac')], check=True)
    plain = (folder / 'plain.flac').read_bytes()
    (folder / 'table.flac').write_bytes(with_seek_table(plain))

    def build(name, audio, flags=()):
        subprocess.run([args.cc, '-std=gnu11', '-O2', '-g', '-w', *flags, str(audio / 'tests/test_flac_jump_reads.c'),
                        *(str(audio / n) for n in ('stem_mp3.c', 'stem_decode.c')), '-lm', '-pthread', '-o', str(folder / name)],
                       check=True)

    def run(name, file, buffer, most, mean):
        result = subprocess.run([str(folder / name), str(folder / file), str(buffer), str(most), str(mean)], capture_output=True, text=True)
        found = re.search(r'mean ([0-9.]+), most (\d+) .*fetched: mean (\d+) KiB', result.stdout)
        if not found or ' 0 failed, 0 wrong' not in result.stdout:
            raise SystemExit('FAIL %s %s: %s %s' % (name, file, result.stdout[-500:], result.stderr[-2000:]))
        return result.returncode, float(found[1]), int(found[2]), int(found[3]), result.stdout.strip()

    build('new', AUDIO, ('-fsanitize=address,undefined', '-fno-sanitize-recover=all'))
    shutil.copytree(AUDIO, folder / 'tree/audio', ignore=shutil.ignore_patterns('.build', '*.pyc'))
    for header in AUDIO.parent.glob('*.h'):
        shutil.copy(header, folder / 'tree')
    media = folder / 'tree/audio/stem_media.c'
    text, jump = media.read_bytes().decode(), 'return flac_jump(m, target) || '
    assert text.count(jump) == 1
    media.write_bytes(text.replace(jump, 'return (0 && flac_jump(m, target)) || ').encode())
    build('old', folder / 'tree/audio')
    # file, the most waits of one jump, the mean: with a seek table a second guess is seldom needed; without one the first
    # jumps into a part of the file find it in up to three.
    for file, most, mean in (('table.flac', 3, 1.6), ('plain.flac', 4, 2.0)):
        for buffer in (4096, 32768):
            code, new_mean, new_most, new_fetched, line = run('new', file, buffer, most, mean)
            print(file, line)
            if code:
                raise SystemExit('FAIL %s with a stream buffer of %d: a jump waits for the drive too often' % (file, buffer))
            code, old_mean, old_most, old_fetched, line = run('old', file, buffer, most, mean)
            print(file, 'as it was:', line)
            if code == 0 or old_mean < 4:
                raise SystemExit('FAIL the reader as it was passed: the test counts nothing')
            if new_fetched > old_fetched:
                raise SystemExit('FAIL a jump asks the drive for more than it did: %d KiB, was %d KiB' % (new_fetched, old_fetched))
    print('PASS FLAC jumps: one or two waits for the drive, where the reader as it was waited four times and more')
