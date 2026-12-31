"""Room for a recording is looked for after a stick's mount, not by the first recording (stick_first.c). Host test with
ASan/UBSan on the free runs of the drive it was found on, and on FAT32 images and folders of its own; broken copies must
fail. No device is opened.

  python tests/verify_stick_first.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'stick_first.c').read_text(encoding='utf-8')
BROKEN = {
    'the hint itself, not the entry after it': ('return previous + 1u >= fat->max_cluster ? 2u : previous + 1u;', 'return previous;'),
    'no remainder': ('fat->has_info ? fat->hint % fat->max_cluster : 2u', 'fat->has_info ? fat->hint : 2u'),
    'the field without its signatures': ('fat->has_info ? fat->hint % fat->max_cluster : 2u', 'fat->hint % fat->max_cluster'),
    'not round the end': ('        if (at >= fat->max_cluster) at = 2u;\n', '        if (at >= fat->max_cluster) break;\n'),
    'the top four bits count': (' & 0x0fffffffu)) {', ' & 0xffffffffu)) {'),
    'a sector a read': ('uint32_t n = sizeof piece / 4u;', 'uint32_t n = fat->sector / 4u;'),
    'a load is not asked for': ('        if (stop && stop(context)) { *entries = looked; return XZ_FIRST_STOPPED; }\n', ''),
    'a long run is read to its end': ('if (++run >= plan->need) { decided = xz_first_plan_run(plan, run_walk, run_cluster, run); run = 0; }', 'run++;'),
    'FAT16 too': ('if (fat16 || !fat_sectors', 'if (!fat_sectors'),
    'any stick': ('        if (!is_file(path)) return 1; /* neither: not a stick of ours, and it is not opened */\n', ''),
    'a folder named like the loader': ('return !stat(path, &s) && S_ISREG(s.st_mode); }', 'return !stat(path, &s); }'),
    'any file system': ('strcmp(type, "vfat") || ', ''),
    'any mount': (' || strncmp(mount, XZ_STICK_FIRST_MEDIA, strlen(XZ_STICK_FIRST_MEDIA))', ''),
    'read-only mounts': ('        if (strncmp(options, "rw", 2) || (options[2] && options[2] != \',\')) continue; /* mounted read-only */\n', ''),
    'only the first free cluster, as the first try did': ('take = plan.cost + 1u;', 'take = 1u;'),
    'the clusters before the room but not its first': ('take = plan.cost + 1u;', 'take = plan.cost;'),
    'any used stretch is room': ('if (plan->open && walk - plan->last_end > plan->gap) plan_close(plan);', ''),
    'every free cluster is a place': ('if (plan->open && walk - plan->last_end > plan->gap) plan_close(plan);', 'plan_close(plan);'),
    'no bound on what is taken': ('        if (plan->free_seen > plan->most) { plan->over = 1; return 1; }\n', ''),
    'a later place that is as good': ('if (plan->have && plan->seg_room <= plan->room) return;', 'if (plan->have && plan->seg_room < plan->room) return;'),
    'always a write': ('    else if (to_place <= NEAR_SECTORS)\n', '    else if (0)\n'),
    'never a write': ('    else if (to_place <= NEAR_SECTORS)\n', '    else if (1)\n'),
    'from a stick with little free': ('    else if (free_known ? fat.free_count / 8u < take : plan.room / 8u < take)\n', '    else if (0)\n'),
    'a write where a folder may grow': ('    } else if (!xz_first_room(folder))\n', '    } else if (0)\n'),
    'room without the name itself': ('(taken + 1u) * 32u <= ', 'taken * 32u <= '),
    'long names count as one entry': ('taken += (strlen(e->d_name) + 12u) / 13u + 1u;', 'taken += 1u;'),
    'the write in the idle class': ('    read_idle(0);\n', ''),
    'the table in the ordinary class': ('    read_idle(1);\n', ''),
    'the file stays': ('    if (unlink(path) && !failed) failed = errno;\n', ''),
    'a left file stays where the room is near': ('< sizeof path && is_file(path)) (void)unlink(path);', '< sizeof path && 0) (void)unlink(path);'),
    'goes on though the kernel reads the stick': ('        if (t->first_sectors > 64u && t->first_reads > t->first_sectors / 2u) { t->from_stick = 1; return 1; }\n', ''),
    'any read of the stick ends it': ('t->first_reads > t->first_sectors / 2u', 't->first_reads > 0u'),
    'goes on beside a load': ('    if (wanted_elsewhere(NULL)) { t->gave_way = 1; return 1; }\n', ''),
    'taken beside something that began': ('    else if (wanted_elsewhere(NULL)) {\n        done = 0; waits = 1;', '    else if (0) {\n        done = 0; waits = 1;'),
    'a deck that plays is not asked for': ('{ plays = XZ_STICK_FIRST_PLAYS() != 0; asked_ms', '{ plays = 0; asked_ms'),
    'an answer that cannot be had is quiet': ('plays = XZ_STICK_FIRST_PLAYS() != 0;', 'plays = XZ_STICK_FIRST_PLAYS() > 0;'),
    'done with a stick that was interrupted': ('        done = 0; waits = 1;\n        snprintf(line, sizeof line, "STICK %.31s first write: the look', '        done = 1; waits = 1;\n        snprintf(line, sizeof line, "STICK %.31s first write: the look'),
    'done with a stick whose taking was interrupted': ('            done = 0; /* what was taken has moved the search on', '            done = 1; /* what was taken has moved the search on'),
    'that it waits is said every time': ('    if (!waits || !*said) xz_log(line);', '    xz_log(line);'),
    'all given back in one call': ('pieces[i][1] - done < DROP_BYTES ? pieces[i][1] - done : DROP_BYTES;', 'pieces[i][1] - done;'),
    'given back only at the end': ('    if (written <= t->plan->free_walks) { drop(t->fd, t->fat, t->dropped, t->plan->free_walk[written - 1u]); t->dropped = t->plan->free_walk[written - 1u]; }\n', ''),
    'kept when it is ended': ('    drop(fd, &fat, dropped, entries);\n', ''),
    'clusters though the dry file is there': ('    else if (dry)\n', '    else if (0)\n'),
    'begun beside a load': ('if (wanted_elsewhere(NULL) || (known[at].tries && ', 'if ((known[at].tries && '),
    'every second': ('        if (known[at].done) continue;\n', ''),
    'no switch': ('known[at].done = off; /* mounted while it was off: not looked at later either */', 'known[at].done = 0;'),
    'a stick that came back is the old one': ('        if (!known[i].seen) known[i].mount[0] = 0;', '        ;'),
}
with tempfile.TemporaryDirectory(prefix='xz-stick-first-') as folder:
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'stick_first.c').write_text(source, encoding='utf-8')
        for file in ('stick_first.h', 'runtime.h', 'xz_thread.h', 'clock_compat.h'):
            shutil.copy(root / file, tree / file)
        shutil.copy(root / 'tests/test_stick_first.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(root), str(tree / 'tests/test_stick_first.c'), '-o', str(tree / 'test')], check=True)
        work = tree / 'work'
        work.mkdir()
        return subprocess.run([str(tree / 'test')], cwd=work, capture_output=True, text=True, timeout=120)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
assert 'sscanf(' not in text, 'sscanf of C11 is a newer symbol than the build allows'
assert 'O_RDONLY | O_CLOEXEC);\n    struct xz_first_fat fat;' in text, 'the partition is opened for reading only'
assert text.count('O_WRONLY') == 1 and text.count('O_RDWR') == 0 and 'pwrite' not in text
assert '"stick_first.c"' in (root / 'build.py').read_text(encoding='utf-8')
service = (root / 'network/service.c').read_text(encoding='utf-8')
assert 'if(xz_stick_first_service)xz_stick_first_service();' in service and 'extern void xz_stick_first_service(void) __attribute__((weak));' in service
print('PASS the partition is only read; linked and started')
