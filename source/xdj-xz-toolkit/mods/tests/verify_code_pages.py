"""The audio thread takes no page fault on code it runs for the first time (code_pages.c). Host test on real page faults;
copies that skip pages, lock nothing or leave out a library must fail.

  python tests/verify_code_pages.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'code_pages.c').read_text(encoding='utf-8')
step = 'i += PAGE - ('
assert text.count(step) == 1
with tempfile.TemporaryDirectory(prefix='xz-code-pages-') as folder:
    def without(old, new):
        assert text.count(old) == 1, old
        return text.replace(old, new)

    for name, source, passes in (('good', text, True), ('skips', without(step, 'i += 64u * PAGE - ('), False),
                                 ('locks nothing', without('if (mlock((const void *)at,', 'if (0 && mlock((const void *)at,'), False),
                                 ('the service locks nothing', without('(failed = xz_code_pages_lock(from, part->p_filesz))', '(failed = 0)'), False),
                                 ('no C library', without('"/libc.", ', ''), False),
                                 ('leaves out the last page', without('last + PAGE - begin)) kept', 'last - begin)) kept'), False),
                                 ('fills every hole', without('HOLE = 16', 'HOLE = 1600'), False),
                                 ('no memory of no file', without('size_t now = xz_code_pages_pin((const void *)start, stop - start)', 'size_t now = 0'), False),
                                 ('files as well', without(" && !strchr(line, '/')", ''), False),
                                 ('what is only read as well', without('!strncmp(next, " rw", 3)', '!strncmp(next, " r", 2)'), False),
                                 ('not what may be executed', without('!strncmp(next, " rw", 3)', '!strncmp(next, " rw-", 4)'), False),
                                 ('locks all of it again', without('if (xz_code_pages_locked(pagemap, pageflags, (const void *)start, stop - start))', 'if (0)'), False),
                                 ('takes any page for a locked one', without('(flags >> 18 & 1u) != 0', '1'), False),
                                 ('looks past the end', without('pages - i < AT_ONCE ? (size_t)(pages - i) : AT_ONCE', 'AT_ONCE'), False),
                                 ('pages may move', without('"1000\\n"', '"0500\\n"'), False)):
        tree = Path(folder) / name.replace(' ', '-')
        (tree / 'tests').mkdir(parents=True)
        (tree / 'code_pages.c').write_text(source, encoding='utf-8')
        for file in ('code_pages.h', 'runtime.h', 'xz_thread.h'):
            shutil.copy(root / file, tree / file)
        (tree / 'ram').mkdir()
        shutil.copy(root / 'ram/lowzone.h', tree / 'ram')
        shutil.copy(root / 'tests/test_code_pages.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-I' + str(root), str(tree / 'tests/test_code_pages.c'),
                        '-DXZ_CODE_PAGES_MOVES="/tmp/xz-no-such-switch"',
                        f'-DXZ_CODE_PAGES_MAP="{tree}/pagemap"', f'-DXZ_CODE_PAGES_FLAGS="{tree}/pageflags"', '-pthread', '-o', str(tree / 'test')], check=True)
        done = subprocess.run([str(tree / 'test')], capture_output=True, text=True, cwd=tree)
        if (done.returncode == 0) != passes:
            raise SystemExit(f'{name}: {done.stdout}{done.stderr}')
        print(done.stdout.strip() or f'PASS the broken copy "{name}" fails')
assert '"code_pages.c"' in (root / 'build.py').read_text(encoding='utf-8')
assert 'xz_code_pages_service();' in (root / 'network/service.c').read_text(encoding='utf-8')
print('PASS linked and served')
