"""DECK 3/4 drawn position at a frame's instant (ledger 1e): host (sanitizers) and ARM (qemu)."""
import argparse,subprocess
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--out',required=True,type=Path);a,_=p.parse_known_args();a.out.mkdir(parents=True,exist_ok=True);root=Path(__file__).resolve().parents[1]
def linux(p):
 p=str(p.resolve()).replace('\\','/');return '/mnt/'+p[0].lower()+p[2:]
def run(*args):subprocess.run(['wsl','-d','Ubuntu','--cd',linux(root),'--exec',*map(str,args)],check=True)
for arch,compiler in [('host','gcc'),('arm','arm-linux-gnueabi-gcc')]:
 binary=a.out/f'test-extra-display-position-{arch}';flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all'] if arch=='host' else []
 run(compiler,'-std=c11','-O1','-UNDEBUG','-Wall','-Wextra','-Werror',*flags,'tests/test_extra_display_position.c','-lm','-o',linux(binary))
 run(*(['qemu-arm','-L','/usr/arm-linux-gnueabi'] if arch=='arm' else []),linux(binary))
print('PASS DECK 3/4 drawing projection host/ARM')
