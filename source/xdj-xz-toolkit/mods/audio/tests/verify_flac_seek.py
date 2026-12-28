"""Every seek of DECK 3/4 in a FLAC finds its place in a few probes, also past bytes that look like a frame header.

The file is made here: verbatim 16-bit frames without a seek table, whose samples hold false headers with another bit depth or an
impossible block size (in music a few probes in a thousand meet one). The decoder as it was must fail: it stopped at them as at
the end of the stream.

  python audio/tests/verify_flac_seek.py [--cc gcc]"""
import argparse, random, shutil, struct, subprocess, tempfile
from pathlib import Path
AUDIO = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--cc', default='gcc')
args = parser.parse_args()
BLOCK, COUNT = 1024, 700


def crc(data, polynomial, bits):
    table, top, mask = [], 1 << bits - 1, (1 << bits) - 1
    for value in range(256):
        value <<= bits - 8
        for _ in range(8):
            value = (value << 1 ^ (polynomial if value & top else 0)) & mask
        table.append(value)
    value = 0
    for byte in data:
        value = (value << 8 ^ table[value >> bits - 8 ^ byte]) & mask
    return value


def number(value):
    """FLAC's UTF-8 like frame number."""
    return bytes([value]) if value < 0x80 else bytes([0xC0 | value >> 6, 0x80 | value & 0x3F])


def flac():
    rng = random.Random(7)
    info = struct.pack('>HH', BLOCK, BLOCK) + bytes(6) + ((44100 << 44) | (1 << 41) | (15 << 36) | BLOCK * COUNT).to_bytes(8, 'big') + bytes(16)
    out = bytearray(b'fLaC' + bytes([0x80, 0, 0, len(info)]) + info)
    # sync, 1024 frames of 44.1 kHz, stereo, 8 bits instead of 16; and a block of 65536 frames
    false = (bytes.fromhex('fff8a912'), bytes.fromhex('fff8791800ffff'))
    for index in range(COUNT):
        header = bytes.fromhex('fff8a918') + number(index)
        frame = bytearray(header + bytes([crc(header, 7, 8)]))
        for _ in range(2):
            samples = bytearray(struct.pack('>%dh' % BLOCK, *(rng.randrange(-9000, 9000) for _ in range(BLOCK))))
            for at in range(rng.randrange(40, 400), len(samples) - 8, 700):
                bad = false[rng.randrange(2)]
                samples[at:at + len(bad)] = bad
            frame += b'\x02' + samples
        out += frame + struct.pack('>H', crc(frame, 0x8005, 16))
    return bytes(out)


with tempfile.TemporaryDirectory(prefix='xz-flac-seek-') as folder:
    folder = Path(folder)
    (folder / 'false-headers.flac').write_bytes(flac())

    def run(name, audio, flags=()):
        subprocess.run([args.cc, '-std=gnu11', '-O2', '-g', '-w', *flags, str(audio / 'tests/test_flac_seek.c'),
                        *(str(audio / n) for n in ('stem_media.c', 'stem_mp3.c', 'stem_decode.c')), '-Dfread=xz_test_fread',
                        '-lm', '-pthread', '-o', str(folder / name)], check=True)
        return subprocess.run([str(folder / name), str(folder / 'false-headers.flac')], capture_output=True, text=True)

    good = run('good', AUDIO, ('-fsanitize=address,undefined', '-fno-sanitize-recover=all'))
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit('FAIL ' + good.stderr[-2000:])
    shutil.copytree(AUDIO, folder / 'tree/audio', ignore=shutil.ignore_patterns('.build', '*.pyc'))
    for header in AUDIO.parent.glob('*.h'):
        shutil.copy(header, folder / 'tree')
    path = folder / 'tree/audio/vendor/dr_libs/dr_flac.h'
    text = path.read_bytes().decode()
    crc_line, depth = '        if (!drflac__read_uint8(bs, 8, &header->crc8)) {', '        if (header->bitsPerSample != streaminfoBitsPerSample) {'
    early = '        if (header->bitsPerSample != streaminfoBitsPerSample) return DRFLAC_FALSE;\n'
    assert text.count(crc_line) == 1 and text.count(depth) == 1 and text.index(crc_line) < text.index(depth)
    path.write_bytes(text.replace(crc_line, early + crc_line).encode())
    old = run('old', folder / 'tree/audio')
    print('as it was:', old.stdout.strip())
    if old.returncode == 0:
        raise SystemExit('FAIL the check of the bit depth before the CRC was not noticed')
    path.write_bytes(text.encode())
    media = folder / 'tree/audio/stem_media.c'
    near = 'if (drflac_seek_to_pcm_frame_between('
    plain = media.read_bytes().decode()
    assert plain.count(near) == 1
    media.write_bytes(plain.replace(near, 'if (0 && drflac_seek_to_pcm_frame_between(').encode())
    far = run('far', folder / 'tree/audio')
    print('searching the whole file:', far.stdout.strip())
    if far.returncode == 0:
        raise SystemExit('FAIL REV searches the whole file for every tile, and nothing noticed')
    print('PASS FLAC seeks: false frame headers are passed over, REV stays in one place of the file; both old ways fail')
