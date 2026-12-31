"""A drive that turns read-only is in the player's log with the time, and so are the kernel's lines about USB, disks, FAT
and I/O errors (drive_watch.c, kernel_lines.c). Host test with ASan/UBSan on a copy of /proc/mounts and a kernel buffer of
the test's own; broken copies must fail.

  python tests/verify_drive_watch.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
SOURCES = ('kernel_lines.c', 'drive_watch.c', 'drive_watch.h', 'stock_dialog.h')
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
    'says it each second': ('drive_watch.c', '            known[at].read_only = read_only;\n            if (why) *why |= XZ_KERNEL_LINES_READ_ONLY;\n            if (read_only && written)', '            if (why) *why |= XZ_KERNEL_LINES_READ_ONLY;\n            if (read_only && written)'),
    'does not ask for the kernel\'s lines': ('drive_watch.c', '            known[at].read_only = read_only;\n            if (why) *why |= XZ_KERNEL_LINES_READ_ONLY;', '            known[at].read_only = read_only;'),
    'the DJ is not told when a drive turns read-only': ('drive_watch.c', '            if (read_only && written) turned |= xz_drive_port(mount);\n', ''),
    'the DJ is told when a drive is writable again': ('drive_watch.c', '            if (read_only && written) turned |= xz_drive_port(mount);', '            if (written) turned |= xz_drive_port(mount);'),
    'the DJ is not told of a drive that comes read-only': ('drive_watch.c', '                if (looked && written) turned |= xz_drive_port(mount);\n', ''),
    'the DJ is told more often than the log': ('drive_watch.c', '            if (read_only && written) turned |= xz_drive_port(mount);', '            if (read_only) turned |= xz_drive_port(mount);'),
    'the notice is not in the log': ('drive_watch.c', '    snprintf(line, sizeof line, "DRIVE notice: %s", text);\n    xz_log(line);\n', ''),
    'MODERN is not told': ('drive_watch.c', '    if (xz_shell_runtime_notice) xz_shell_runtime_notice(text);\n', ''),
    'CLASSIC is not told': ('drive_watch.c', '    if (xz_ui_runtime_notice) xz_ui_runtime_notice(text);\n', ''),
    'every refused REC is called read-only': ('drive_watch.c', 'void xz_drive_watch_rec_refused(void) { if (xz_drive_watch_read_only() & XZ_DRIVE_USB2) tell(', 'void xz_drive_watch_rec_refused(void) { if (1) tell('),
    'a refused REC says nothing': ('drive_watch.c', 'void xz_drive_watch_rec_refused(void) { if (xz_drive_watch_read_only() & XZ_DRIVE_USB2) tell(', 'void xz_drive_watch_rec_refused(void) { if (0) tell('),
    'a refused REC blames USB 1': ('drive_watch.c', 'void xz_drive_watch_rec_refused(void) { if (xz_drive_watch_read_only() & XZ_DRIVE_USB2) tell(', 'void xz_drive_watch_rec_refused(void) { if (xz_drive_watch_read_only()) tell('),
    'the ports are not published': ('drive_watch.c', '    __atomic_store_n(&read_only_ports, ports, __ATOMIC_RELEASE);\n', ''),
    'a port stays read-only': ('drive_watch.c', '    __atomic_store_n(&read_only_ports, ports, __ATOMIC_RELEASE);', '    __atomic_fetch_or(&read_only_ports, ports, __ATOMIC_RELEASE);'),
    'USB 1 before the recorder\'s drive': ('drive_watch.h', 'return ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : ports & XZ_DRIVE_USB1 ? XZ_DRIVE_READ_ONLY_SAVE : NULL;', 'return ports & XZ_DRIVE_USB1 ? XZ_DRIVE_READ_ONLY_SAVE : ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : NULL;'),
    'any folder is a port': ('drive_watch.h', "    if (media[i] || (mount[i] != '1' && mount[i] != '2') || mount[i + 1] != '/') return 0;", "    if (media[i] || (mount[i] != '1' && mount[i] != '2')) return 0;"),
    'REC ERROR stays REC ERROR': ('drive_watch.h', 'return refuses_rec && read_only_ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : window;', 'return window;'),
    'every window is called read-only': ('drive_watch.h', 'return refuses_rec && read_only_ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : window;', 'return read_only_ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : window;'),
    'USB FULL is called read-only on a writable drive': ('drive_watch.h', 'return refuses_rec && read_only_ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : window;', 'return refuses_rec ? XZ_DRIVE_READ_ONLY_REC : window;'),
    'a read-only USB 1 is blamed for REC': ('drive_watch.h', 'return refuses_rec && read_only_ports & XZ_DRIVE_USB2 ? XZ_DRIVE_READ_ONLY_REC : window;', 'return refuses_rec && read_only_ports ? XZ_DRIVE_READ_ONLY_REC : window;'),
    'USB FULL is not a refused recording': ('stock_dialog.h', 'static const char *const words[]={"REC ERROR","USB FULL"};', 'static const char *const words[]={"REC ERROR","USB FULLY"};'),
    'REC ERROR is not a refused recording': ('stock_dialog.h', 'static const char *const words[]={"REC ERROR","USB FULL"};', 'static const char *const words[]={"REC ERRORS","USB FULL"};'),
    'no time of the look before': ('drive_watch.c', '    looked_at = seconds;\n', ''),
    'takes a drive that came back for the one that went': ('drive_watch.c', ' && !strcmp(known[i].device, name)) at = i;', ') at = i;'),
    'a drive mounted read-only is not said': ('drive_watch.c', '            if (read_only) {\n                const int written = say(', '            if (0) {\n                const int written = say('),
    'a writable drive at the start is said': ('drive_watch.c', '            if (read_only) {\n                const int written = say(', '            if (1) {\n                const int written = say('),
    'a drive that went is not said': ('drive_watch.c', '        if (known[i].seen || !known[i].mount[0]) continue;', '        if (1) continue;'),
    'a drive that went stays': ('drive_watch.c', '        known[i].mount[0] = 0;\n', ''),
    'watches every mount': ('drive_watch.c', 'if (strncmp(mount, XZ_DRIVE_WATCH_MEDIA, strlen(XZ_DRIVE_WATCH_MEDIA)) || ', 'if ('),
    'lines without end': ('drive_watch.c', '    if (said++ >= SAID_MOST) return 0;\n', '    said++;\n'),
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
for source in SOURCES[:2]:
    for word in ('malloc(', 'calloc(', 'realloc(', 'pthread_mutex', 'SYS_syslog, 2', 'SYS_syslog, 4', 'O_WRONLY', 'O_RDWR', 'O_CREAT'):
        assert word not in text[source], (source, word)
assert '"drive_watch.c"' in (root / 'build.py').read_text(encoding='utf-8') and '"kernel_lines.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_drive_watch_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
assert 'xz_kernel_lines_ask(XZ_KERNEL_LINES_LOOPBACK);' in (root / 'extra_decks.c').read_text(encoding='utf-8')
assert 'if(changed&&refused&&xz_kernel_lines_ask)xz_kernel_lines_ask(XZ_KERNEL_LINES_REC);' in (root / 'stock_dialog.c').read_text(encoding='utf-8')
dialog = (root / 'stock_dialog.c').read_text(encoding='utf-8')
assert 'xz_drive_window_truth(t,refused,xz_drive_watch_read_only?xz_drive_watch_read_only():0u)' in dialog and 'if(truth!=t)snprintf(t,sizeof t,"%s",truth);' in dialog
assert dialog.index('xz_drive_window_truth(t,refused') < dialog.index('int changed=strcmp(window_text,t)!=0;')  # what is shown, not only what is logged
assert 'if (why & XZ_KERNEL_LINES_REC) xz_drive_watch_rec_refused();' in text['drive_watch.c']
chapter = (root.parents[2] / 'manual/chapters/troubleshooting.md')
if chapter.is_file():  # the manual travels with the repository, not with a copy of mods/
    manual = chapter.read_text(encoding='utf-8')
    for words in ('USB2 IS READ-ONLY: CANNOT RECORD, CHECK IT ON A COMPUTER', 'USB1 IS READ-ONLY: NOTHING IS SAVED, CHECK IT ON A COMPUTER'):
        assert words in text['drive_watch.h'] and words in manual, words
print('PASS linked, started and asked by the route and by a refused recording; the notice is what the windows show and the manual has it')
