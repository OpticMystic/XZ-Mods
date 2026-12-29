"""Locking and releasing memory in short, urgent pieces (ram/lowzone.h): the ARM branch, under qemu, on a model of the
scheduler. Broken copies must fail.

  python tests/verify_lowzone_prompt.py"""
import shutil, subprocess, sys, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
if not shutil.which('arm-linux-gnueabi-gcc') or not shutil.which('qemu-arm'):
    print('SKIPPED: needs arm-linux-gnueabi-gcc and qemu-arm')
    sys.exit(77)
text = (root / 'ram/lowzone.h').read_text(encoding='utf-8')
MOVE = '    if (p->moved) syscall(SYS_sched_setaffinity, 0, sizeof p->cores, &p->cores);\n'
LOWER = '    if (p->raised) sched_setscheduler(0, p->policy, &p->parameter);\n'
RAISE = '    p->raised = !sched_setscheduler(0, SCHED_FIFO, &prompt);\n'
GO = '    p->moved = p->raised && known && !syscall(SYS_sched_setaffinity, 0, sizeof display, &display);\n'
BROKEN = {
    'is an ordinary thread again on the core of the display': (MOVE + LOWER, LOWER + MOVE),
    'stays on the core of the display': (MOVE, ''),
    'stays urgent': (LOWER, ''),
    'goes to the core of the display as an ordinary thread': (RAISE + GO, GO.replace('p->raised && ', '') + RAISE),
    'is as urgent where it is': ('    if (p->raised && !p->moved) sched_setscheduler(0, SCHED_FIFO, &lowest);\n', '    (void)lowest;\n'),
}
with tempfile.TemporaryDirectory(prefix='xz-lowzone-') as folder:
    def run(name, source):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'ram').mkdir()
        (tree / 'ram/lowzone.h').write_text(source, encoding='utf-8')
        shutil.copy(root / 'tests/test_lowzone_prompt.c', tree / 'tests')
        subprocess.run(['arm-linux-gnueabi-gcc', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-static',
                        str(tree / 'tests/test_lowzone_prompt.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run(['qemu-arm', str(tree / 'test')], capture_output=True, text=True, timeout=60)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:] or 'failed')
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new)).returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
