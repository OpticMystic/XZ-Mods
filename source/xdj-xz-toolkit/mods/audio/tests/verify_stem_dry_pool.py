#!/usr/bin/env python3
"""A deck gets the stems at its playhead although the stem pool has nothing left (audio/overcue_flat.h).

    python3 mods/audio/tests/verify_stem_dry_pool.py [--cc gcc]

Four decks with stems share one pool. When the shares move, a deck may be owed memory that another has not given back yet: it
then uses its own farthest segment instead of waiting, and a deck that stands back gives up what is beyond its share. Built with
ASan/UBSan and with TSan; broken copies of the code have to fail. Linux host.
"""
import argparse
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
AUDIO = HERE.parent
FLAGS = ['-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-unused-function',
         '-fno-omit-frame-pointer', '-fno-sanitize-recover=all']
STILL = ['setarch', platform.machine(), '-R'] if shutil.which('setarch') else []  # see RUN_PREFIX in verify_stem_pool.py
BROKEN = {  # what is wrong with the copy: text, instead
    'the playhead waits for the other deck': ('extent = xz_oc_flat_clear(f, worst);\n        if (extent) {', 'extent = NULL;\n        if (extent) {'),
    'any segment is worth a swap': ('if (!extent && f->place[best_missing] < 2u && ', 'if (!extent && '),
    'the old marks stay with the memory': ('cleared += (f->ready[c] & f->all) == f->all; __atomic_store_n(&f->ready[c], 0, __ATOMIC_RELAXED);', 'cleared += 0;'),
    'standing back keeps what is beyond the share': ('while (__atomic_load_n(&f->held, __ATOMIC_RELAXED) > grant) {', 'while (0) {'),
    'standing back goes by the ranking of the last pass': ('    xz_oc_flat_rank(f, near, reverse, f->anchor, f->anchors, f->rank, f->place);\n    while', '    (void)near; (void)reverse;\n    while'),
}


def build(cc, audio, output, sanitizer):
    subprocess.run([*shlex.split(cc), *FLAGS, f'-fsanitize={sanitizer}', str(audio / 'stem_pool.c'),
                    str(audio / 'tests/test_stem_dry_pool.c'), '-pthread', '-lm', '-o', str(output)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'gcc'))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-stem-dry-') as name:
        root = Path(name)
        build(args.cc, AUDIO, root / 'address', 'address,undefined')
        build(args.cc, AUDIO, root / 'thread', 'thread')
        subprocess.run([str(root / 'address'), 'swap'], check=True, timeout=600)
        subprocess.run([str(root / 'address'), 'race', '400'], check=True, timeout=600)
        subprocess.run([*STILL, str(root / 'thread'), 'race', '150'], check=True, timeout=900)
        for number, (title, (text, instead)) in enumerate(BROKEN.items()):
            copy = root / f'broken-{number}' / 'mods'
            for path in ('audio/overcue_flat.h', 'audio/stem_pool.h', 'audio/stem_arbiter.h', 'audio/stem_pool.c',
                         'audio/tests/test_stem_dry_pool.c', 'ram/lowzone.h', 'xz_mutex.h', 'clock_compat.h', 'xz_wake.h', 'xz_thread.h'):
                (copy / path).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(AUDIO.parent / path, copy / path)
            header = (copy / 'audio/overcue_flat.h').read_text()
            assert header.count(text) == 1, title
            (copy / 'audio/overcue_flat.h').write_text(header.replace(text, instead))
            build(args.cc, copy / 'audio', root / f'test-{number}', 'address,undefined')
            result = subprocess.run([str(root / f'test-{number}'), 'swap'], capture_output=True, text=True, timeout=600)
            if not result.returncode:
                raise SystemExit(f'FAIL: the test passed although {title}')
            line = next((x for x in result.stderr.splitlines() if 'Assertion' in x or 'ERROR' in x), result.stderr[:200])
            print(f'fails as it must when {title}: {line[-110:]}')
        # test_stem_pool.c has the pool's side: the limit of a full RAM disk.
        text = 'if (stem_pool.refusal_why == 2 && !pool_disk_room()) stem_pool.refusal_since = now;'
        pool = copy / 'audio/stem_pool.c'
        source = (AUDIO / 'stem_pool.c').read_text()
        assert source.count(text) == 1
        for title, code in (('as it is', source), ('the limit goes up every 5 s to see', source.replace(text, 'if (0) {}'))):
            pool.write_text(code)
            subprocess.run([*shlex.split(args.cc), *FLAGS, '-fsanitize=address,undefined', str(pool), str(HERE / 'test_stem_pool.c'),
                            '-pthread', '-o', str(root / 'pool')], check=True)
            result = subprocess.run([str(root / 'pool')], capture_output=True, text=True, timeout=600)
            assert (result.returncode == 0) == (code is source), (title, result.stderr[-400:])
        print('fails as it must when the limit goes up every 5 s although the RAM disk is full')
    print('PASS verify_stem_dry_pool')


if __name__ == '__main__':
    main()
