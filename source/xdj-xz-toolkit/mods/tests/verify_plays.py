"""Whether a deck plays or MASTER REC records, for work that may only be done in silence (plays.c). Host test of the answer
from its parts; broken copies must fail; and what the unit's part asks is held to the source it reads.

  python tests/verify_plays.py"""
import shutil, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
text = (root / 'plays.c').read_text(encoding='utf-8')
BROKEN = {
    'the recorder is not asked': ('if (recorder > 0 || deck1 > 0', 'if (deck1 > 0'),
    'DECK 2 is not asked': (' || deck2 > 0 || ', ' || '),
    'DECK 3/4 are not asked': (' || deck34 > 0) return 1;', ') return 1;'),
    'what cannot be read is quiet': ('return recorder < 0 || deck1 < 0 || deck2 < 0 || deck34 < 0 ? -1 : 0;', 'return 0;'),
    'what cannot be read hides one that plays': ('    if (recorder > 0 || deck1 > 0 || deck2 > 0 || deck34 > 0) return 1;\n    return recorder < 0 || deck1 < 0 || deck2 < 0 || deck34 < 0 ? -1 : 0;',
                                                 '    if (recorder < 0 || deck1 < 0 || deck2 < 0 || deck34 < 0) return -1;\n    return recorder > 0 || deck1 > 0 || deck2 > 0 || deck34 > 0;'),
}
with tempfile.TemporaryDirectory(prefix='xz-plays-') as folder:
    def run(name, source, *extra):
        tree = Path(folder) / name
        (tree / 'tests').mkdir(parents=True)
        (tree / 'plays.c').write_text(source, encoding='utf-8')
        shutil.copy(root / 'plays.h', tree / 'plays.h')
        shutil.copy(root / 'tests/test_plays.c', tree / 'tests')
        subprocess.run(['gcc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *extra, '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', str(tree / 'tests/test_plays.c'), '-o', str(tree / 'test')], check=True)
        return subprocess.run([str(tree / 'test')], capture_output=True, text=True, timeout=60)
    good = run('good', text)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr[-3000:])
    for index, (name, (old, new)) in enumerate(BROKEN.items()):
        assert text.count(old) == 1, name
        if run(f'broken-{index}', text.replace(old, new), '-w').returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print(f'PASS {len(BROKEN)} broken copies fail')
# The unit's part: the recorder's own word, both stock decks by the play flags of the clock the shell reads (layout checked
# first, a read that changed under it is no answer), DECK 3/4 by their published state.
for part in ('if (!xz_recorder_state || xz_recorder_state(&state) || !state.known) return -1;', 'return state.recording ? 1 : 0;',
             'known = xz_arcade_native_clock_valid(memory, NULL) ? 1 : -1;', 'if (known < 0) return -1;',
             'if (!(clock.observed & XZ_ARCADE_CLOCK_STATE) || (clock.observed & XZ_ARCADE_CLOCK_BOUNDARY)) return -1;',
             'return clock.requested_playing || clock.effective_playing || clock.jog_touching;', 'return clock.playing || clock.manual;',
             'plays |= decks.deck[i].playing || decks.deck[i].held_playing;', 'const int one = native(0);', 'const int two = native(1);',
             'return xz_plays_of(rec, one, two, extra());'):
    assert text.count(part) == 1, part
clock = (root / 'arcade/native_clock.c').read_text(encoding='utf-8')
assert 'out->playing=!!state[0x13]&&!state[0x40];out->manual=!!state[0x40];' in clock and 'out->observed=XZ_ARCADE_CLOCK_STATE;' in clock
assert clock.index('out->observed=XZ_ARCADE_CLOCK_STATE;') < clock.index('if(!state[2])return 0;'), 'the play state is read before a track is asked for'
assert 'out->requested_playing=!!state[0x12];out->effective_playing=!!state[0x13];out->jog_touching=!!touch;' in clock
assert '"plays.c"' in (root / 'build.py').read_text(encoding='utf-8')
first = (root / 'stick_first.c').read_text(encoding='utf-8')
assert '#define XZ_STICK_FIRST_PLAYS() (xz_plays_now ? xz_plays_now() : -1)' in first
print('PASS the unit asks the recorder, both stock decks and DECK 3/4, and the first-write search asks it')
