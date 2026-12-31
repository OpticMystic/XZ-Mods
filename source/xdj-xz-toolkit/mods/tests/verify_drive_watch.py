"""A drive that turns read-only is in the player's log with the time, and so are the kernel's lines about USB, disks, FAT
and I/O errors (drive_watch.c, kernel_lines.c). Host test with ASan/UBSan on a copy of /proc/mounts and a kernel buffer of
the test's own; broken copies must fail.

  python tests/verify_drive_watch.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
SOURCES = ('kernel_lines.c', 'drive_watch.c')
text = {name: (root / name).read_text(encoding='utf-8') for name in SOURCES}
BROKEN = {
    'takes no line of the kernel': ('kernel_lines.c', '    return disk(line, n);\n}', '    return 0 * disk(line, n);\n}'),
    'does not know a disk by its name': ('kernel_lines.c', '    return disk(line, n);\n}', '    return 0;\n}'),
    'takes "sd" inside any word': ('kernel_lines.c', ' || (i && (lower(line[i - 1]) || digit(line[i - 1]) || line[i - 1] == \'_\'))', ''),
    'takes every line': ('kernel_lines.c', '    if (!line || !n) return 0;', '    if (!line || !n) return 0;\n    if (n) return 1;'),
    'writes every line at every look': ('kernel_lines.c', '    if (!tail_n) return 0;', '    return 0;'),
    'takes the first place of the last look': ('kernel_lines.c', 'for (size_t at = n - tail_n + 1; at-- > 0;)', 'for (size_t at = 0; at + tail_n <= n; at++)'),
    'does not say that lines are missing': ('kernel_lines.c', '    if (round) *round = 1;\n', ''),
    'writes half a line': ('kernel_lines.c', "    while (n && now[n - 1] != '\\n') n--;", ''),
    'keeps the level': ('kernel_lines.c', "&& now[text + 2] == '>') text += 3;", "&& now[text + 2] == '>') text += 0;"),
    'no time with a line': ('kernel_lines.c', '"KERNEL %lu s: ", seconds);\n    if (n > CUT)', '"KERNEL: ");\n    (void)seconds;\n    if (n > CUT)'),
    'all of the boot at a start': ('kernel_lines.c', '    if (first && give > XZ_KERNEL_LINES_AGAIN) give = XZ_KERNEL_LINES_AGAIN;\n', ''),
    'nothing for who asks': ('kernel_lines.c', '    if (why && give < XZ_KERNEL_LINES_AGAIN) {', '    if (0 && why) {'),
    'does not say who asked': ('kernel_lines.c', '    if (why) {\n        snprintf(line, sizeof line, "KERNEL %lu s: asked for after', '    if (0) {\n        snprintf(line, sizeof line, "KERNEL %lu s: asked for after'),
    'no budget': ('kernel_lines.c', '        if (window_lines >= XZ_KERNEL_LINES_BUDGET) { window_left++; continue; }\n', ''),
    'does not say what the budget left out': ('kernel_lines.c', '        if (window_left) {', '        if (0) {'),
    'does not say what a look left out': ('kernel_lines.c', '    if (!first && fresh > give) {', '    if (0) {'),
    'says each second that it cannot read': ('kernel_lines.c', '        refused = 1;\n', ''),
    'an ask is lost': ('kernel_lines.c', '__atomic_fetch_or(&asked, why, __ATOMIC_RELEASE);', '__atomic_store_n(&asked, why, __ATOMIC_RELEASE);'),
    'an ask stays': ('kernel_lines.c', 'return __atomic_exchange_n(&asked, 0u, __ATOMIC_ACQ_REL);', 'return __atomic_load_n(&asked, __ATOMIC_ACQUIRE);'),
    'does not see read-only': ('drive_watch.c', "const int read_only = !strncmp(options, \"ro\", 2) && (!options[2] || options[2] == ',');", 'const int read_only = 0;'),
    'takes "rodir" for read-only': ('drive_watch.c', " && (!options[2] || options[2] == ',');", ';'),
    'says nothing when a drive turns read-only': ('drive_watch.c', '        } else if (known[at].read_only != read_only) {', '        } else if (0) {'),
    'says it each second': ('drive_watch.c', '            known[at].read_only = read_only;\n            if (why) *why |= XZ_KERNEL_LINES_READ_ONLY;\n            changed++;\n        }\n        known[at].seen', '            if (why) *why |= XZ_KERNEL_LINES_READ_ONLY;\n            changed++;\n        }\n        known[at].seen'),
    'does not ask for the kernel\'s lines': ('drive_watch.c', '            known[at].read_only = read_only;\n            if (why) *why |= XZ_KERNEL_LINES_READ_ONLY;', '            known[at].read_only = read_only;'),
    'no time of the look before': ('drive_watch.c', '    looked_at = seconds;\n', ''),
    'takes a drive that came back for the one that went': ('drive_watch.c', ' && !strcmp(known[i].device, name)) at = i;', ') at = i;'),
    'a drive mounted read-only is not said': ('drive_watch.c', '            if (read_only) {\n                say(', '            if (0) {\n                say('),
    'a writable drive at the start is said': ('drive_watch.c', '            if (read_only) {\n                say(', '            if (1) {\n                say('),
    'a drive that went is not said': ('drive_watch.c', '        if (known[i].seen || !known[i].mount[0]) continue;', '        if (1) continue;'),
    'a drive that went stays': ('drive_watch.c', '        known[i].mount[0] = 0;\n', ''),
    'watches every mount': ('drive_watch.c', 'if (strncmp(mount, XZ_DRIVE_WATCH_MEDIA, strlen(XZ_DRIVE_WATCH_MEDIA)) || ', 'if ('),
    'lines without end': ('drive_watch.c', '    if (said++ >= SAID_MOST) return;\n', '    said++;\n'),
    'never a line again': ('drive_watch.c', '    if (seconds - window_from >= 600ul) { window_from = seconds; said = 0; }\n', ''),
}
with tempfile.TemporaryDirectory(prefix='xz-drive-watch-') as folder:
    def run(name, changed, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        for source in SOURCES:
            (tree / source).write_text(changed.get(source, text[source]), encoding='utf-8')
        shutil.copy(root / 'tests/test_drive_watch.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(tree), '-I' + str(root), str(tree / 'tests/test_drive_watch.c'), '-o', str(tree / 'test')], check=True)
        work = tree / 'work'
        work.mkdir()
        return subprocess.run([str(tree / 'test')], cwd=work, capture_output=True, text=True, timeout=60)
    good = run('good', {})
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (source, old, new)) in enumerate(BROKEN.items()):
        assert text[source].count(old) == 1, name
        if run(f'broken-{index}', {source: text[source].replace(old, new)}, '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
# No allocation and no lock in what a real-time thread calls, and none in the reader either.
ask = text['kernel_lines.c'].split('void xz_kernel_lines_ask(unsigned why)')[1].split('\n')[0]
assert '__atomic_fetch_or' in ask and 'xz_log' not in ask
for source in SOURCES:
    for word in ('malloc(', 'calloc(', 'realloc(', 'pthread_mutex', 'SYS_syslog, 2', 'SYS_syslog, 4', 'O_WRONLY', 'O_RDWR', 'O_CREAT'):
        assert word not in text[source], (source, word)
assert '"drive_watch.c"' in (root / 'build.py').read_text(encoding='utf-8') and '"kernel_lines.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_drive_watch_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
assert 'xz_kernel_lines_ask(XZ_KERNEL_LINES_LOOPBACK);' in (root / 'extra_decks.c').read_text(encoding='utf-8')
assert 'xz_stock_window_refuses_rec(t)&&xz_kernel_lines_ask)xz_kernel_lines_ask(XZ_KERNEL_LINES_REC);' in (root / 'stock_dialog.c').read_text(encoding='utf-8')
print('PASS linked, started and asked by the route and by a refused recording')
