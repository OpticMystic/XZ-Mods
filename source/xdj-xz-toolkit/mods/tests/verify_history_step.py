"""Decks 3/4 HISTORY rule (xz_shrt_history_step), host gcc and ARM under qemu, through WSL."""
import subprocess, sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]


def linux(p):
    s = p.resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:]


out = Path(sys.argv[1]) if len(sys.argv) > 1 else root / 'tests' / 'out-history-step'
out.mkdir(parents=True, exist_ok=True)
for arch, cc in [('host', 'gcc'), ('arm', 'arm-linux-gnueabi-gcc')]:
    binary = out / arch
    cmd = [cc, '-O1', '-g', '-std=c11', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
           '-I' + linux(root), linux(root / 'tests' / 'test_history_step.c'), linux(root / 'shell_runtime_core.c'),
           '-o', linux(binary)]
    r = subprocess.run(['wsl', '-d', 'Ubuntu', '--exec', *cmd], capture_output=True, text=True, timeout=120)
    if r.returncode:
        sys.exit(arch + ' build failed:\n' + r.stdout + r.stderr)
    run = (['qemu-arm', '-L', '/usr/arm-linux-gnueabi'] if arch == 'arm' else []) + [linux(binary)]
    r = subprocess.run(['wsl', '-d', 'Ubuntu', '--exec', *run], capture_output=True, text=True, timeout=60)
    print(arch, r.stdout.strip(), r.stderr.strip())
    if r.returncode:
        sys.exit(1)
