#!/usr/bin/env python3
"""Waveform selection uses the same validated sets as audio; a missing layer tries the other set.

python3 verify_wave_sets.py --out OUT [--expect-failure]
Synthetic FLAC, no device. Both the generic and indexed shell readers are exercised under ASan/UBSan.
"""
import argparse
import array
import concurrent.futures
import functools
import json
from pathlib import Path
import random
import shutil
import struct
import subprocess
import sys

HERE=Path(__file__).resolve().parent; AUDIO=HERE.parent; MODS=AUDIO.parent
sys.path[:0]=[str(HERE),str(MODS/'tests')]
import raw4_fixture as raw4
from verify_extra_stems import bundle as old_bundle
raw4.ThreadPoolExecutor=lambda _:concurrent.futures.ThreadPoolExecutor(max_workers=4)
raw4.flac_page=functools.lru_cache(maxsize=16)(raw4.flac_page)


def wave(folder,value):
    for r,stem in enumerate(('drums','harmonics','vocal')):
        data=bytes([value+r,0,0])*8
        (folder/f'stems-{stem}-waveform.2EX').write_bytes(b'PMAI'+struct.pack('>II',28,52+len(data))+bytes(16)+
             b'PWV7'+struct.pack('>IIIII',24,24+len(data),3,8,0)+data)


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--out',required=True,type=Path)
    p.add_argument('--expect-failure',action='store_true');args=p.parse_args()
    out=args.out.resolve();out.mkdir(parents=True,exist_ok=False);base=out/'base'
    rng=random.Random(721);parts=[]
    for _ in range(3):
        pcm=array.array('h');pcm.frombytes(rng.randbytes(44100*4*2));parts.append(array.array('h',(n//8 for n in pcm)))
    old=old_bundle(base,parts);full=array.array('h');full.frombytes((base/'Contents/a/full.wav').read_bytes()[44:])
    raw=raw4.bundle(base,raw4.split(full));wave(old,90);wave(raw,30)
    units=['audio/tests/test_wave_sets.c','audio/overcue_file.c','audio/stem_decode.c','audio/stem_media.c','audio/stem_mp3.c',
           'audio/vendor/miniz/miniz_tinfl.c','audio/vendor/sha256/sha256.c','shell_analysis.c','ui/layered_wave.c','ui/layered_wave_source.c']
    binary=out/'test'
    subprocess.run(['gcc','-std=c11','-O1','-g','-UNDEBUG','-Wall','-Wextra','-Werror','-Wno-misleading-indentation',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-ffunction-sections','-fdata-sections',
                    *(str(MODS/u) for u in units),'-Wl,--gc-sections','-Wl,--wrap=malloc','-Wl,--wrap=calloc','-Wl,--wrap=fread','-pthread','-lm','-o',str(binary)],check=True)
    cases={
        'both':(4,30),'raw-folder-missing':(3,90),'raw-file-missing':(3,90),'raw-file-truncated':(3,90),
        'raw-no-wave':(4,90),'raw-partial-wave':(4,90),'raw-broken-wave':(4,90),
        'old-only':(3,90),'raw-only':(4,30),'neither-wave':(4,-1),
        'raw-wrong-source':(3,90),'neither-audio':(0,-1),'raw-by-hash':(3,90),'raw-by-hash-backup':(3,30),'raw-only-by-hash':(4,30)}
    failed=[]
    for name,(roles,value) in cases.items():
        root=out/name;shutil.copytree(base,root)
        raw=root/'XZ_STEMS/00112233445566aa';old=root/'CDJMODS/stems/0123456789abcdef'
        if name=='raw-folder-missing':shutil.rmtree(raw)
        if name=='raw-file-missing':(raw/'stem-bass.s16le.pgz').unlink()
        if name=='neither-audio':
            (raw/'stem-bass.s16le.pgz').unlink();(old/'stems-sidecar-vocal.s16le.pgz').unlink()
        if name in ('raw-wrong-source','raw-by-hash','raw-by-hash-backup','raw-only-by-hash'):
            index=root/'XZ_STEMS/index.json';doc=json.loads(index.read_text())
            doc['tracks']['1'].update({'source_sha256':'0'*64} if name=='raw-wrong-source' else {'file_path':'/Contents/a/moved.wav'})
            index.write_text(json.dumps(doc))
            if name=='raw-by-hash-backup':
                for file in old.glob('*.2EX'):file.unlink()

        if name=='raw-file-truncated':
            path=raw/'stem-bass.s16le.pgz';path.write_bytes(path.read_bytes()[:-7])
        if name in ('raw-no-wave','neither-wave'):
            for file in raw.glob('*.2EX'):file.unlink()
        if name=='neither-wave':
            for file in old.glob('*.2EX'):file.unlink()
        if name=='raw-partial-wave':(raw/'stems-vocal-waveform.2EX').unlink()
        if name=='raw-broken-wave':(raw/'stems-drums-waveform.2EX').write_bytes(b'broken')
        if name=='old-only':shutil.rmtree(root/'XZ_STEMS')
        if name in ('raw-only','raw-only-by-hash'):shutil.rmtree(root/'CDJMODS')
        r=subprocess.run([str(binary),str(root/'Contents/a/full.wav'),str(roles),str(value)],capture_output=True,text=True)
        (out/f'{name}.log').write_text(r.stdout+r.stderr)
        print(name,'PASS' if not r.returncode else 'FAIL',r.stdout.strip(),flush=True)
        if r.returncode:failed.append(name)
    if args.expect_failure:assert 'raw-file-missing' in failed and 'raw-no-wave' in failed,failed
    else:assert not failed,failed
    print('PASS red proof' if args.expect_failure else 'PASS waveform set selection',flush=True)


if __name__=='__main__':main()
