"""The unit goes off after its power switch even when the player does not reach the end of its switch-off (off_guard.c).
Host test with ASan/UBSan and a clock of its own; broken copies must fail. With the player's file, the instructions,
the objects' tables and the places are read from it.

  python tests/verify_off_guard.py [--firmware RBP] [--root ROOT --zig ZIG]"""
import argparse, re, shutil, struct, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--firmware', type=Path)
parser.add_argument('--root', type=Path, help='the unit\'s root file system with rbp in it: the frame is compared inside the player under qemu-arm')
parser.add_argument('--zig', default='zig')
args = parser.parse_args()
text = (root / 'off_guard.c').read_text(encoding='utf-8')
header = (root / 'off_guard.h').read_text(encoding='utf-8')
runtime = (root / 'off_guard_runtime.h').read_text(encoding='utf-8')
words = [(int(a, 16), int(w, 16)) for a, w in re.findall(r'\{(0x[0-9a-f]{6})u, (0x[0-9a-f]{8})u\}', text)]
assert len(words) == 37, len(words)
place = lambda name: int(re.search(r'#define %s (0x[0-9a-f]+)u' % name, text).group(1), 16)
if args.firmware:
    data = args.firmware.read_bytes()
    headers, count = struct.unpack_from('<I', data, 28)[0], struct.unpack_from('<H', data, 44)[0]
    loads = [struct.unpack_from('<5I', data, headers + 32 * i) for i in range(count)]

    def word_at(address):
        offset, start = next((o, v) for kind, o, v, _, size in loads if kind == 1 and v <= address < v + size)
        return struct.unpack_from('<I', data, offset + address - start)[0]
    for address, word in words:
        assert word_at(address) == word, hex(address)
    wide = lambda w: (w >> 4 & 0xf000) | (w & 0xfff)                         # movw / movt
    assert (wide(word_at(0x296498)) << 16 | wide(word_at(0x296494))) + (word_at(0x29649c) & 0xfff) == place('OBJECTS')
    assert (wide(word_at(0x29645c)) << 16 | wide(word_at(0x296458))) + (word_at(0x296460) & 0xfff) == place('OBJECTS')
    assert wide(word_at(0x2ee748)) == int(re.search(r'#define XZ_OG_KEY (0x[0-9a-f]+)u', header).group(1), 16)
    assert (wide(word_at(0x2a02d8)) << 16 | wide(word_at(0x2a02d0))) == 90000 and wide(word_at(0x29c260)) == 10000   # stock's two limits
    target = lambda address, word: address + 8 + ((word & 0xffffff ^ 0x800000) - 0x800000) * 4
    assert target(0x2532e8, word_at(0x2532e8)) == 0x2522a0                   # onKey calls prepareToStandy
    power, panel, eup = place('VT_POWER'), place('VT_PANEL'), place('VT_EUP')
    assert word_at(power + 0x28) == 0x2c9efc and word_at(power + 0x2c) == 0x2c9d7c    # slot 11: goStandby
    assert word_at(panel + 8) == 0x26b840                                    # the timer that sends 'S'
    assert word_at(eup + 8) == 0x26ca28 and word_at(eup + 12) == 0x26ca30 and word_at(eup + 16) == 0x26cad0
    assert word_at(0x479b98) == place('FN_WRITE') == word_at(0x47c408)       # slot 2 of both peers
    assert target(0x26b8a8, word_at(0x26b8a8)) == place('FN_CRC')
    assert (wide(word_at(0x26b77c)) << 16 | wide(word_at(0x26b778))) == place('MUTE_BYTE')
    kinds = re.findall(r'\{(0x[0-9a-f]+)u, XZ_OG_R_[A-Z]+, (0x[0-9a-f]+)u\}', text)
    assert len(kinds) == 5
    code = [l for l in loads if l[0] == 1 and l[2] <= 0x26b840 < l[2] + l[4]][0]
    for fn, back in kinds:                                                   # a table whose third entry it is, this far into its object
        fn, back = int(fn, 16), int(back, 16)
        slots = [code[2] + i for i in range(0, code[4] - 3, 4) if struct.unpack_from('<I', data, code[1] + i)[0] == fn]
        assert any(word_at(slot - 16) == (-back & 0xffffffff) for slot in slots), hex(fn)
        assert target(fn + 4, word_at(fn + 4)) == fn + 8 and word_at(fn) == 0xe2400000 | back     # the thunk: sub r0, #back
    print("PASS the listed instructions, tables and places are the player's; stock's limits are 90 s and 10 s")
BROKEN = {
    'acts without the key': ('        if (s->key != 1) return XZ_OG_WAIT;\n', '        if (s->key != 1 && !s->begun) return XZ_OG_WAIT;\n'),
    'a second press begins anew': ('    if (!g->armed) { /*', '    if (!g->armed || s->key == 1) { /*'),
    'taken back after stock began': ('    if (s->key == 2 && !g->begun) {', '    if (s->key == 2) {'),
    'never taken back': ('    if (s->key == 2 && !g->begun) {', '    if (0) {'),
    'stuck while a recording closes': (' && !s->rec_closing)', ')'),
    'unknown counts as standing still': ('    if (!s->main_known) { g->moves_known = 0; g->moved_ms = s->now_ms; }\n    else if', '    if (!s->main_known) g->moves_known = 1;\n    else if'),
    'stuck by the key not by standing still': ('(uint32_t)(s->now_ms - g->moved_ms) >= XZ_OG_STUCK_STILL_MS', 'since >= XZ_OG_STUCK_STILL_MS'),
    'twice': ('    if (answer != XZ_OG_WAIT) g->acted = 1;\n', ''),
    'the switch file': ('    if (s->off) { memset(g, 0, sizeof *g); return XZ_OG_WAIT; }\n', ''),
    'notes again and again': ('{ g->noted = 1; return XZ_OG_NOTE; }', '{ return XZ_OG_NOTE; }'),
    'asked counts from the key': ('(uint32_t)(s->now_ms - g->asked_ms) >= XZ_OG_ASKED_MS', 'since >= XZ_OG_ASKED_MS'),
    'begun is forgotten': ('    if (s->begun) g->begun = 1;\n', '    g->begun = s->begun;\n    if (s->key == 2) g->begun = 0;\n'),
    'a guard less': ('{0x2c9d84u, 0xe5c32050u}, ', ''),
    'any object for the power manager': ('word(read, context, out->power, &vt) || vt != VT_POWER || ', ''),
    'any object for the panel': (' || vt != VT_PANEL ||', ' ||'),
    'a panel that is not the power manager\'s': (' || panel_of_power != out->panel ||', ' ||'),
    'a receiver of another list': ('        if (out->begun && (owner != out->power || index != i)) return -1;\n', ''),
    'any number of receivers': (' || count > 8u', ''),
    'the recording is not looked at': ('        if (out->usb[at].status[0]) out->rec_closing = 1;\n', ''),
    'done without stock having begun': ('const int done = g->begun && s->sticks_done', 'const int done = s->sticks_done'),
    'done while a recording closes': ('s->sticks_done && !s->rec_closing; /*', 's->sticks_done; /*'),
    'done counted from its first time': ('    if (done && !g->done) g->done_ms = s->now_ms;\n', '    if (done && !g->done_ms) g->done_ms = s->now_ms | 1u;\n'),
    'done before asked': ('    if (g->asked) {', '    if (g->done && (uint32_t)(s->now_ms - g->done_ms) >= XZ_OG_DONE_MS) answer = XZ_OG_ACT_DONE;\n    else if (g->asked) {'),
    'the ports that wait are not counted': ('        if (out->waiting >> i & 1u) out->usbs_waiting++;\n', ''),
    'the report only once': ('const int all = r->fulls == 0 || (r->fulls == 1 && since_ms >= XZ_OG_REPORT_AGAIN_MS) || (r->fulls == 2 && since_ms >= XZ_OG_REPORT_THIRD_MS);', 'const int all = r->fulls == 0;'),
    'all of it every second': ('    if (all) { r->fulls++;', '    if (all || r->fulls < 30) { r->fulls++;'),
    'no line when stock asks for the cut': ('const int turned = (asked && !r->asked) || (done && !r->done);', 'const int turned = done && !r->done;'),
    'a line at every look': (') < XZ_OG_REPORT_LINE_MS) return XZ_OG_REPORT_NONE;', ') < XZ_OG_REPORT_LINE_MS && !asked) return XZ_OG_REPORT_NONE;'),
    'a deck that stands is said to play': ('state[1] ? "plays" : "loaded, stands"', 'state[0] ? "plays" : "loaded, stands"'),
    'any number of players': (' || range[1] - range[0] > 16u', ''),
    'the first line without the port': ('put(out, cap, n, "%s USB %d", some ? "," : "", port)', 'put(out, cap, n, "%s USB", some ? "," : "")'),
}
HEADER_BROKEN = {
    'before stock\'s own limit': ('#define XZ_OG_LATE_MS 110000u', '#define XZ_OG_LATE_MS 95000u'),
    'stuck sooner': ('#define XZ_OG_STUCK_FROM_MS 40000u', '#define XZ_OG_STUCK_FROM_MS 30000u'),
    'done at once': ('#define XZ_OG_DONE_MS 8000u', '#define XZ_OG_DONE_MS 1000u'),
    'not begun sooner': ('#define XZ_OG_NOT_BEGUN_MS 10000u', '#define XZ_OG_NOT_BEGUN_MS 5000u'),
}
with tempfile.TemporaryDirectory(prefix='xz-off-guard-') as folder:
    folder = Path(folder)
    (folder / 'words').write_text(''.join(f'{a:x} {w:x}\n' for a, w in words))

    def run(name, source, head, *extra):
        tree = folder / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'off_guard.c').write_text(source, encoding='utf-8')
        (tree / 'off_guard.h').write_text(head, encoding='utf-8')
        shutil.copy(root / 'runtime.h', tree / 'runtime.h')
        shutil.copy(root / 'recorder_state.h', tree / 'recorder_state.h')
        shutil.copy(root / 'tests/test_off_guard.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(tree), str(tree / 'tests/test_off_guard.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test'), str(folder / 'words')], capture_output=True, text=True, timeout=120)
    good = run('good', text, header)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(list(BROKEN.items()) + list(HEADER_BROKEN.items())):
        in_header = name in HEADER_BROKEN
        assert (header if in_header else text).count(old) == 1, name
        result = run(f'broken-{index}', text if in_header else text.replace(old, new), header.replace(old, new) if in_header else header, '-w')
        if result.returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN) + len(HEADER_BROKEN)} broken copies fail')
    # The part that runs in the player compiles on its own as C for the host (it is ARM's in what it does to the player).
    probe = folder / 'probe.c'
    probe.write_text('#include "off_guard.c"\nvoid xz_log(const char *t) { (void)t; }\nint xz_read_memory(uint32_t a, void *o, size_t n) { (void)a; (void)o; (void)n; return -1; }\n'
                     'int main(void) { xz_off_guard_key(0x8001u, 0u); return xz_off_guard_start() == -1 ? 0 : 1; }\n')
    for test in ((), ('-DXZ_OFF_GUARD_TEST',)):
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', *test, '-I' + str(root), str(probe), '-pthread', '-o', str(folder / 'probe')], check=True)
        subprocess.run([str(folder / 'probe')], check=True, timeout=20)   # no firmware 1.26 here: it does not start
    print('PASS the player\'s part compiles, with and without the test build\'s hold, and does not start on anything but firmware 1.26')
if args.root:
    subprocess.run([args.zig, 'cc', '-target', 'arm-linux-gnueabi.2.13', '-mcpu=cortex_a9', '-O1', '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC',
                    '-o', str(args.root / 'og.so'), str(root / 'tests/test_off_guard_stock.c'), '-I' + str(root), '-ldl', '-lpthread',
                    '-Wl,-T,' + str(root / 'xz-relocations.ld')], check=True)
    done = subprocess.run(['chroot', str(args.root), '/bin/sh', '-c', 'LD_PRELOAD=/og.so /rbp'], capture_output=True, text=True, timeout=300)
    (args.root / 'og.so').unlink()
    if done.returncode or 'PASS off guard in the player' not in done.stdout:
        raise SystemExit(done.stdout + done.stderr[-3000:])
    print(done.stdout.strip())
# The player's part on this host: as root on Linux, and only where no stick is mounted (the real thing unmounts them).
import os, platform
mounted = platform.system() == 'Linux' and any(line.split()[1].startswith('/media/usb') for line in open('/proc/mounts'))
if platform.system() == 'Linux' and os.geteuid() == 0 and not mounted:
    with tempfile.TemporaryDirectory(prefix='xz-off-guard-host-') as folder:
        stick = Path(tempfile.mkdtemp(prefix='usb9', dir='/media')) if Path('/media').is_dir() else None
        if stick is None:
            Path('/media').mkdir()
            stick = Path(tempfile.mkdtemp(prefix='usb9', dir='/media'))
        try:
            subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-format-truncation', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                            '-I' + str(root), str(root / 'tests/test_off_guard_host.c'), '-pthread', '-o', folder + '/test-off-guard-host'], check=True)
            for act in ('0', '1'):
                shutil.rmtree(stick); stick.mkdir()
                (stick / 'autoexec.bin').write_bytes(b'x')
                done = subprocess.run([folder + '/test-off-guard-host', str(stick), act], capture_output=True, text=True, timeout=120)
                if done.returncode:
                    raise SystemExit(done.stdout + done.stderr[-3000:])
            print(done.stdout.strip())
        finally:
            shutil.rmtree(stick, ignore_errors=True)
            Path('/dev/shm/xz-off-guard.txt').unlink(missing_ok=True)
            for left in Path('/dev/shm').glob('xz-off-guard-test-mounts.*'): left.unlink()
else:
    print('SKIP the player\'s part on a host: needs Linux, root and no stick below /media/usb')
# The two threads use nothing a stuck thread of the player can hold.
for banned in ('malloc(', 'calloc(', 'fopen(', 'fgets(', 'opendir(', 'pthread_mutex', 'printf("', 'getenv(', 'dlsym', 'umount(', 'umount2('):
    assert banned not in runtime, banned
assert runtime.count('SYS_umount2') == 1 and 'MNT_DETACH' not in runtime and 'MNT_FORCE' not in runtime
# No write to a partition, ever: nothing in these files names a disk, asks where a file's blocks are or writes at a place
# of a device, and the one function that opens for writing takes a file below /media/usb or in /dev/shm and nothing else.
for name in ('off_guard.c', 'off_guard.h', 'off_guard_runtime.h'):
    source = (root / name).read_text(encoding='utf-8')
    for banned in ('/dev/sd', 'FIBMAP', 'FIGETBSZ', 'pwrite64', 'pread64', 'O_SYNC', 'BLKSSZGET', 'lseek', 'linux/fs.h', 'mknod'):
        assert banned not in source, (name, banned)
    assert not re.search(r'O_DIRECT(?!ORY)', source), name
    for call in re.finditer(r'(?<![a-z_])open\(([^;]*);', source):
        if call.group(0) == 'open(path, flags | O_CLOEXEC, 0644);':   # the one inside og_open_write, after its refusal
            assert name == 'off_guard_runtime.h' and source.count(call.group(0)) == 1
            continue
        assert 'O_RDONLY' in call.group(1) and not re.search(r'O_WRONLY|O_RDWR|O_CREAT|O_TRUNC|O_APPEND', call.group(1)), call.group(0)
        assert 'source' not in call.group(1), call.group(0)
    assert not re.search(r'og_open_write\([^;]*source', source)
guard = runtime[runtime.index('static int og_open_write('):]
guard = guard[:guard.index('\n}')]
assert 'if ((strncmp(path, "/media/usb", 10) && strncmp(path, "/dev/shm/", 9)) || strstr(path, "/../")) { errno = EPERM; return -1; }' in guard
assert guard.index('errno = EPERM; return -1;') < guard.index('return open(path, flags | O_CLOEXEC, 0644);') and runtime.count('og_open_write(') == 6
assert len(re.findall(r'(?<![a-z_2])mount\(', runtime)) == 1 and 'mount(NULL, point, NULL, MS_REMOUNT | MS_RDONLY, NULL)' in runtime
assert runtime.count('pwrite(') == 2 and 'pwrite(fd, "old", 3, sizeof OG_WORDS - 1)' in runtime and 'pwrite(fd, og_page, now, 0)' in runtime
key = runtime[runtime.index('void xz_off_guard_key('):]
key = key[:key.index('\n}')]
assert key.index('if (code != XZ_OG_KEY) return;') < key.index('__atomic_store_n(&og_key_event, 1u') and 'og_say' not in key and 'open(' not in key
cut = runtime[runtime.index('static void og_cut('):]
cut = cut[:cut.index('\n}')]
assert cut.index('(stock->panel + 0x50u) = 1;') < cut.index('og_sleep(2000u);') < cut.index('og_send_cut(stock->panel)')
send = runtime[runtime.index('static int og_send_cut('):]
send = send[:send.index('\n}')]
for part in ('vt != VT_EUP', 'write_fn != FN_WRITE', 'bytes != frame + 20u', "= 'S';", '(uintptr_t)FN_CRC)', '0, 0u, 0u, 1u, (uint32_t *)(uintptr_t)bytes, 116);'):
    assert send.count(part) == 1, part
assert send.index('write_fn != FN_WRITE') < send.index("= 'S';")
watch = runtime[runtime.index('static void *og_watch('):]
watch = watch[:watch.index('\nint xz_off_guard_start')]
assert watch.index('xz_og_step(&guard, &seen)') < watch.index('__atomic_store_n(&og_job, ++job') < watch.index('og_cut(&stock);')
assert watch.count('og_cut(') == 1 and runtime.count('og_cut(&stock);') == 1 and watch.index('if (kind == OG_JOB_ACT) {') < watch.index('og_cut(&stock);')
job = runtime[runtime.index('static void og_helper_job('):]
job = job[:job.index('\n}')]
assert job.index('og_write_places(') < job.index('sync();') < job.index('og_let_go(') < job.index('og_places[i].closed = 1;') and job.count('og_write_places(') == 1
assert 'access(' not in watch.replace('access(OG_OFF, F_OK)', '') and 'og_mounts' not in watch       # the watcher touches no stick
start = runtime[runtime.index('int xz_off_guard_start(void)'):]
assert start.index('if (xz126_off_guard_check(og_read, NULL)) return -1;') < start.index('XZ_THREAD_CREATE')
# The hold is a test build's alone.
outside, inside = [], False
for line in runtime.splitlines():
    if line.startswith('#ifdef XZ_OFF_GUARD_TEST'): inside = True
    elif line.startswith('#endif') and inside: inside = False
    elif not inside: outside.append(line)
assert 'og_hold' not in '\n'.join(outside) and 'xz-off-guard.hold' not in '\n'.join(outside).replace('#define OG_HOLD "/dev/shm/xz-off-guard.hold"', '')
build = (root / 'build.py').read_text(encoding='utf-8')
assert 'str(ROOT / "off_guard.c")' in build and build.count('-DXZ_OFF_GUARD_TEST') == 1 and 'if args.off_guard_test:' in build
assert 'xz_off_guard_start && !xz_off_guard_start()' in (root / 'runtime.c').read_text(encoding='utf-8')
ui = (root / 'ui_runtime.c').read_text(encoding='utf-8')
hook = ui[ui.index('static void menu_back_key_hook(void *self,const void *input){'):]
assert hook.index('xz_off_guard_key(power_key,') < hook.index('stock_dialog_up()') and hook.index('xz_off_guard_key(power_key,') < hook.index('pthread_mutex_lock')
print('PASS no lock, no allocation and no stick in the watcher; the key is told first; the cut is asked the player\'s way before the frame is sent; linked and started')
