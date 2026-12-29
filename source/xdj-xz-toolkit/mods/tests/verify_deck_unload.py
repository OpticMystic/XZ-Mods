"""UNLOAD of DECK 3/4 (extra_player.c unload_button): tests/test_deck_unload.c under AddressSanitizer +
UndefinedBehaviorSanitizer, and its threaded part under ThreadSanitizer. Source only: no firmware, no device.

    python3 mods/tests/verify_deck_unload.py [--out DIR]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ['ram/budget.c', 'ram/cache.c', 'ram/file.c', 'ram/extra.c', 'audio/stem_media.c', 'audio/stem_mp3.c',
           'audio/stem_decode.c', 'tests/ram_player_engine.c', 'key/keyshift.c', 'key/music.c', 'key/control.c',
           'deck_select.c', 'anlz_extra.c', 'shell_analysis.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c',
           'tests/test_deck_unload.c']


def reference(path):
    with wave.open(str(path), 'wb') as f:
        f.setparams((2, 2, 44100, 0, 'NONE', 'not compressed'))
        f.writeframes(b''.join(struct.pack('<hh', round(12000 * math.sin(2 * math.pi * (220 * t + 35 * t * t))),
                                           round(10000 * math.sin(2 * math.pi * 337 * t)))
                               for t in (n / 44100 for n in range(44100 * 14))))


def build(out, name, sanitizer):
    folder = out / name
    folder.mkdir(parents=True, exist_ok=True)
    flags = ['gcc', '-O1', '-g', '-std=c11', '-Wall', '-Wextra', '-Werror', '-UNDEBUG', '-Wno-misleading-indentation', '-Wno-restrict',
             '-pthread', '-fno-sanitize-recover=all', '-fsanitize=' + sanitizer, '-DXZ_XP_TEST_RENDER_HOOK', '-I' + str(ROOT / 'ram'), '-I' + str(ROOT)]
    if sanitizer == 'thread':
        flags += ['-Wno-tsan']

    def one(source):
        target = folder / (source.replace('/', '_') + '.o')
        subprocess.run([*flags, '-c', str(ROOT / source), '-o', str(target)], check=True)
        return str(target)

    with ThreadPoolExecutor(2) as pool:
        objects = list(pool.map(one, SOURCES))
    binary = folder / 'test-deck-unload'
    subprocess.run([*flags, *objects, '-lm', '-o', str(binary)], check=True)
    return binary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-deck-unload-') as temporary:
        out = (args.out or Path(temporary)).resolve()
        out.mkdir(parents=True, exist_ok=True)
        reference(out / 'reference.wav')
        for name, sanitizer, more in (('asan', 'address,undefined', []), ('tsan', 'thread', ['threads'])):
            binary = build(out, name, sanitizer)
            decks = out / name / 'decks'
            (decks / 'anlz').mkdir(parents=True, exist_ok=True)
            # ThreadSanitizer needs the classic address layout on some kernels.
            command = [*(['setarch', '-R'] if sanitizer == 'thread' else []), str(binary), str(decks), str(out / 'reference.wav'), *more]
            if subprocess.run(command, timeout=900).returncode:
                return 1
    print('PASS verify_deck_unload')
    return 0


if __name__ == '__main__':
    sys.exit(main())
