#!/usr/bin/env python3
"""Finding a track's stems on a stick with 3,764 sets: what is read, and how soon a superseded lookup ends.

    python3 mods/audio/tests/verify_stem_lookup.py [--cc gcc] [--no-mutants]

Builds test_stem_lookup.c (AddressSanitizer + UndefinedBehaviorSanitizer, and plain) and
tests/test_layered_superseded.c against the real sources. The index is written by builder/overcue_writer.py, so the
writer's format and the player's reader are checked together. Then each fix is taken out of a copy of the sources, one at
a time, and the tests must fail. Needs a Linux host (GNU ld --wrap).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

MODS = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(MODS.parent), str(MODS / 'audio/tests')]
from builder import overcue_writer as writer  # noqa: E402
from verify_foreign_stems import rx3_package, signals  # noqa: E402

STEMS = 3764
TRACK = 3 * 1024 * 1024
HUGE = 512 * 1024 * 1024  # sparse: about 3 minutes from a stick
AUDIO = ['overcue_file.c', 'overcue_stream.c', 'foreign_stems.c', 'stem_decode.c', 'stem_pool.c', 'stem_media.c', 'stem_mp3.c',
         'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c']
FLAGS = ['-std=c11', '-g', '-O2', '-U_FORTIFY_SOURCE', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
         '-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS', '-pthread']
ASAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']

# (file, the fix, what was there before): the tests must fail with each.
LOOKUP_MUTANTS = [
    ('audio/overcue_file.c', 'e->source_size < 0 || e->source_size == file_size) return 1;', 'e->source_size < 0 || 1) return 1;'),
    ('audio/overcue_file.c', 'oc_index_source_entry(index,track,source,bundle,options,NULL)', 'oc_index_source_entry(index,track,source,bundle,NULL,NULL)'),
    ('audio/overcue_file.c', '#define XZ_OC_DOCUMENT_MAX (16*1024*1024)', '#define XZ_OC_DOCUMENT_MAX (4*1024*1024)'),
    ('audio/overcue_stream.c', 'deck_frames,error,capacity,&failure,cancelled,context);', 'deck_frames,error,capacity,&failure,NULL,NULL);'),
    ('audio/foreign_stems.c', 'hashed=xz_oc_file_hash(source,source_digest,o)', 'hashed=xz_oc_file_hash(source,source_digest,NULL)'),
    ('audio/foreign_stems.c', 'int hashed=0;', 'int hashed=xz_oc_file_hash(source,source_digest,o);'),
    ('audio/foreign_stems.c', 'size-=n;if(superseded(o))return -1;}', 'size-=n;}'),
    ('extra_stems.c', 'error, sizeof error, open_outdated, &watch);', 'error, sizeof error, NULL, NULL);'),
]
LAYERED_MUTANTS = [
    ('ui/layered_wave_runtime.c', '&p->load,load_superseded,&watch);', '&p->load,NULL,NULL);'),
    ('ui/layered_wave_runtime.c', 'if(rc&&load_superseded(&watch))return -2;', ''),
    ('ui/layered_wave_runtime.c', 'if(lrc==-2){prepared_free(next);return;}', ''),
]


def entry(number, file_path, digest, size, bundle=None):
    """An index entry with every field overcue_writer.py writes."""
    sha = lambda text: hashlib.sha256(f'{number}{text}'.encode()).hexdigest()
    out = {'bundle': bundle or sha('bundle')[:16], 'file_path': file_path, 'frames': 12345678, 'three_part': 1,
           'page_bytes': writer.PAGE_BYTES, 'page_codec': 'flac-44k1', **writer.PROFILES[44100]['entry']}
    for role in writer.ROLES:
        key = role.replace('-', '_')
        out[key + '_sha256'], out[key + '_page_table_sha256'] = sha(role), sha(role + 'table')
    return {**out, 'source_sha256': digest, 'source_size': size, 'separation': 'model'}


def stick(root):
    """A stick whose last entry names listed.mp3; copy.mp3 holds the same bytes under a path no entry names."""
    contents = root / 'Contents'
    contents.mkdir(parents=True)
    listed = os.urandom(TRACK)
    for name in ('listed.mp3', 'copy.mp3', 'copy2.mp3'):
        (contents / name).write_bytes(listed)
    (contents / 'same-size.mp3').write_bytes(os.urandom(TRACK))
    (contents / 'plain.mp3').write_bytes(os.urandom(TRACK + 1000))
    with (contents / 'huge.wav').open('wb') as huge:
        huge.truncate(HUGE)
    tracks = {str(n): entry(n, f'/Contents/Some Artist/Some Album/{n:05d} Some Track (Original Mix).mp3',
                            hashlib.sha256(str(n).encode()).hexdigest(), 9000000 + n) for n in range(1, STEMS)}
    tracks[str(STEMS)] = entry(STEMS, '/Contents/listed.mp3', hashlib.sha256(listed).hexdigest(), TRACK, '00000000000000aa')
    (root / 'CDJMODS').mkdir()
    save(root, {'schema': writer.INDEX_SCHEMA, 'keyed_by': 'export.pdb', 'tracks': tracks, 'tracks_onelibrary': {}})


def save(root, index):
    path = root / 'CDJMODS/index.json'
    writer._write_json(path, index, compact=True, limit=writer.MAX_INDEX_JSON)
    assert path.stat().st_size > 4 * 1024 * 1024
    assert len(writer.read_index(path.parent)[0]['tracks']) == STEMS


def without_sizes(root):
    index = writer.read_index(root / 'CDJMODS')[0]
    del index['tracks'][str(STEMS)]['source_size']  # one entry of an earlier version is enough
    save(root, index)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default='gcc')
    parser.add_argument('--no-mutants', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(args.cc)
    with tempfile.TemporaryDirectory(prefix='xz-stem-lookup-') as folder:
        work = Path(folder)
        sticks = [work / name for name in ('sized', 'old', 'foreign')]
        for root in sticks:
            stick(root)
        without_sizes(sticks[1])
        without_sizes(sticks[2])
        (sticks[1] / 'RX3_STEMS').mkdir()
        rx3_package(*signals(sticks[2]))

        def lookup(mods, name, extra=()):
            binary = work / name
            subprocess.run([*compiler, *FLAGS, *extra, '-Wl,--wrap=fread', *(str(mods / 'audio' / s) for s in AUDIO),
                            str(mods / 'extra_stems.c'), str(mods / 'audio/tests/test_stem_lookup.c'), '-lm', '-o', str(binary)], check=True)
            return subprocess.run([str(binary), *map(str, sticks)], capture_output=True, text=True, timeout=300)

        def layered(mods, name, extra=()):
            binary = work / name
            subprocess.run([*compiler, *FLAGS, '-Wno-unused-function', *extra, str(mods / 'ui/layered_wave.c'),
                            str(mods / 'tests/test_layered_superseded.c'), '-lm', '-o', str(binary)], check=True)
            return subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)

        for test in (lookup, layered):
            for label, extra in (('plain', ()), ('AddressSanitizer + UndefinedBehaviorSanitizer', ASAN)):
                ran = test(MODS, f'{test.__name__}-{len(extra)}', extra)
                print(f'--- {test.__name__}, {label}\n{(ran.stdout + ran.stderr).strip()}')
                if ran.returncode:
                    sys.exit(f'FAIL {test.__name__}, {label}: exit {ran.returncode}')
        if args.no_mutants:
            return
        copy = work / 'mods'
        shutil.copytree(MODS, copy, ignore=shutil.ignore_patterns('__pycache__', '*.png', '*.bin', '*.zip'))
        for number, (test, (name, new, old)) in enumerate([(lookup, m) for m in LOOKUP_MUTANTS] + [(layered, m) for m in LAYERED_MUTANTS]):
            target = copy / name
            original = target.read_bytes()
            if original.count(new.encode()) != 1:
                sys.exit(f'FAIL mutant {number}: {name} no longer has one {new!r}')
            target.write_bytes(original.replace(new.encode(), old.encode()))
            ran = test(copy, f'mutant{number}', ('-Wno-error',))
            target.write_bytes(original)
            if not ran.returncode:
                sys.exit(f'FAIL the tests pass without the fix: {name}: {new}')
            why = (ran.stderr.strip().splitlines() or ['?'])[-1]
            print(f'RED as it must be: {name}: {new[:70]} -> {why[:150]}')
    print('PASS')


if __name__ == '__main__':
    main()
