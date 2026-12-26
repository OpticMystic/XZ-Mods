#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the loader's live-attach.sh with a made-up player, USB and attacher. Nothing here is an XDJ-XZ."""
import hashlib
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest

RUNTIME = Path(__file__).resolve().parents[1] / 'source/xdj-xz-toolkit/vendor/tools/xz_runtime'
LOADER = RUNTIME / 'orchestrator.sh'
ATTACH = RUNTIME / 'live-attach.sh'
BASH = shutil.which('bash')
BB120 = os.environ.get('XZ_BUSYBOX_120_DIR')

ATTACHER = '''#!/bin/sh
echo "ATTACHER RAN $*"
[ ! -e "$LA_TEST/dies" ] || rm -f "$LA_TEST/alive"
( # the runtime in the player: a state a second
    second=0
    while second=$((second + 1)); [ $second -lt 12 ] && [ -e "$LA_TEST/alive" ]; do
        [ ! -e "$LA_TEST/state.$second" ] || state="$LA_TEST/state.$second"
        sed "s/SECONDS/$second/;s/PERIODS/${second}00/" "$state" > "${0%/*}/state.next" && mv -f "${0%/*}/state.next" "${0%/*}/state"
        [ ! -e "$LA_TEST/note" ] || cp "$LA_TEST/note" "$(cat "$LA_TEST/usb-path")/XZ_RUNTIME/live-attach-unfinished"
        sleep 1
    done
) >/dev/null 2>&1 &
exit "$(cat "$LA_TEST/status")"
'''


def state(waiting, audio=10, level='staged', alive='alive pid=42 seconds=SECONDS audio_periods=PERIODS'):
    """The runtime's state file with some words waiting before the audio group (mods/attach_runtime.c)."""
    armed = 85 - waiting - audio
    return (f'files armed={4 - min(waiting, 4)} waiting={min(waiting, 4)} blocked=0\naudio armed={10 - audio} waiting={audio} blocked=0\n'
            f'total armed={armed} waiting={waiting + audio} blocked=0 level={level}\n{alive}\n')


def md5_line(data, name):
    return f'{hashlib.md5(data).hexdigest()}  {name}\n'


@unittest.skipUnless(BASH and os.name != 'nt', 'needs a POSIX shell')
class LiveAttachLoaderTest(unittest.TestCase):
    SHELL = [BASH]
    PATH = os.environ.get('PATH', '')

    def attach(self, policy='attach\n', status=0, maps='00008000-004ad000 r-xp /root/pdj/rbp\n', pids='42', files=(),
               damaged=False, dies=False, read_only=False, mode='experimental', states=(state(0),), note='', limit=20, old_state='',
               mark=''):
        temp = tempfile.TemporaryDirectory(prefix='xz-live-attach-')
        self.addCleanup(temp.cleanup)
        root = Path(temp.name).resolve()
        usb, payload, proc, shm = root / 'usb', root / 'payload', root / 'proc', root / 'shm'
        for folder in (usb / 'XZ_RUNTIME', payload / 'tools', proc / '42', shm):
            folder.mkdir(parents=True)
        (proc / '42/maps').write_text(maps)
        (payload / 'live-insert').write_text(policy)
        (payload / 'mods-mode').write_text(mode + '\n')
        for name, data in (('xz-attach', ATTACHER.encode()), ('libxz-mods.so', b'mods'), ('libxz-directfb-hook.so', b'hook')):
            (payload / 'tools' / name).write_bytes(data)
            (payload / 'tools' / (name + '.md5')).write_text(md5_line(data, name))
        if damaged:
            (payload / 'tools/xz-attach').write_text('#!/bin/sh\nexit 0\n')
        for name in files:
            (usb / name).write_text(mark if name.endswith('unfinished') else '')
        for second, text in enumerate(states, 1):
            (root / f'state.{second}').write_text(text)
        if note:
            (root / 'note').write_text(note)
        (root / 'usb-path').write_text(str(usb))
        if old_state:
            (shm / 'xz-attach').mkdir()
            (shm / 'xz-attach/state').write_text(old_state)
        (root / 'status').write_text(f'{status}\n')
        (root / 'alive').write_text('')
        (shm / 'xz-mods.log').write_text('other line\nLIVE_ATTACH: group=files armed words=4\n')
        if dies:
            (root / 'dies').write_text('')
        if read_only:
            shutil.rmtree(usb / 'XZ_RUNTIME')
        loader = LOADER.read_text()
        assets = loader.split('\nstage_optional_assets() {', 1)[1].split('\n}\n', 1)[0]
        source = ATTACH.read_text().replace('/proc/$1/maps', proc.as_posix() + '/$1/maps').replace('/dev/shm', shm.as_posix())
        (payload / 'tools/live-attach.sh').write_text(source, newline='\n')
        log = root / 'session.txt'
        script = root / 'run.sh'
        script.write_text(f'''
LA_TEST="{root}"; export LA_TEST; XZ_LIVE_ATTACH_WATCH=2; XZ_LIVE_ATTACH_LIMIT={limit}
USB="{usb}"; OUT="$USB/XZ_RUNTIME"; LOG="{log}"; PAYLOAD_ROOT="{payload}"
SOURCE_HOOK="$PAYLOAD_ROOT/tools/libxz-directfb-hook.so"; EXPECTED_HOOK_MD5_FILE="$SOURCE_HOOK.md5"; HOOK_RAM="{shm}/libxz-directfb-hook.so"
SOURCE_MODS="$PAYLOAD_ROOT/tools/libxz-mods.so"; MODS_RAM="{shm}/libxz-mods.so"; MODS_MODE=""
SOURCE_FB_TOOL=/nonexistent; SOURCE_GUI=/nonexistent; GUI_TARGET="{root}/picture-pack-was-touched"
log() {{ printf '%s\\n' "$*" >> "$LOG"; }}
file_md5() {{ "{shutil.which('python3')}" -c 'import hashlib,sys;print(hashlib.md5(open(sys.argv[1],"rb").read()).hexdigest())' "$1"; }}
pidof() {{ [ -e "$LA_TEST/alive" ] && printf '%s\\n' "{pids}"; }}
live_player() {{ [ -e "$LA_TEST/alive" ]; }}
killall() {{ log KILLALL; }}
stage_network_tools() {{ :; }}
stage_djlink_helper() {{ :; }}
stage_link_helper() {{ :; }}
stage_livestems_helper() {{ :; }}
stage_optional_assets() {{{assets}
}}
. "$PAYLOAD_ROOT/tools/live-attach.sh"
wait
''', newline='\n')
        env = {**os.environ, 'PATH': self.PATH}
        result = subprocess.run([*self.SHELL, script.as_posix()], text=True, capture_output=True, timeout=30, env=env)
        deadline = time.monotonic() + 15
        unfinished = usb / 'XZ_RUNTIME/live-attach-unfinished'
        text = log.read_text() if log.exists() else ''
        while 'loading XZ Mods' in text and not any(end in text for end in ('LIVE_ATTACH: done', 'stays off for this USB', 'untouched')) \
                and time.monotonic() < deadline:
            time.sleep(0.05)
            text = log.read_text()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn('KILLALL', text)
        self.root, self.shm = root, shm
        return text + result.stdout + result.stderr, unfinished.exists()

    def settings(self):
        return dict(line.split('=', 1) for line in (self.shm / 'xz-attach/settings').read_text().splitlines())

    def test_attach_runs_the_attacher_and_clears_its_mark(self):
        out, unfinished = self.attach()
        self.assertIn('ATTACHER RAN --pid 42', out)
        self.assertIn('LIVE_ATTACH: done', out)
        self.assertIn('group=files armed', out)  # the runtime's own lines reach the stick
        self.assertNotIn('other line', out)
        self.assertFalse(unfinished)
        settings = self.settings()
        self.assertEqual(settings['LEVEL'], 'staged')
        self.assertEqual(settings['XZ_MODS_BOOT_RUNTIME'], hashlib.md5(b'mods').hexdigest() + ':experimental')

    def test_full_level(self):
        self.attach('attach-full\n')
        self.assertEqual(self.settings()['LEVEL'], 'full')

    def test_settings_are_what_a_cold_start_exports(self):
        self.attach()
        launch = LOADER.read_text().split('launch_runtime_rbp() {', 1)[1].split('\n}\n', 1)[0]
        exported = {word.split('=', 1)[0] for word in launch.replace('\\\n', ' ').split() if word.startswith('XZ_MODS_') and '=' in word}
        exported |= {'XZ_MODS_USB', 'XZ_MODS_DECK_INPUT_TRACE'}  # exported at the top of the loader
        self.assertEqual(exported, set(self.settings()) - {'LEVEL', 'XZ_MODS_ATTACH_NOTE'})
        self.assertEqual(self.settings()['XZ_MODS_UI'], '1')

    def test_observer_mode(self):
        self.attach(mode='observer')
        settings = self.settings()
        self.assertEqual((settings['XZ_MODS_OBSERVER'], settings['XZ_MODS_UI'], settings['XZ_MODS_SHELL']), ('1', '0', '0'))

    def test_every_other_policy_does_nothing(self):
        for policy in ('wait\n', '', 'now\n', 'attachfull\n', 'attach me\n'):
            with self.subTest(policy=policy):
                out, unfinished = self.attach(policy)
                self.assertEqual((out, unfinished), ('', False))

    def test_the_picture_pack_is_left_alone(self):
        self.attach()
        self.assertFalse((self.shm / 'xz_imagedata.dat').exists())

    def test_owner_switch(self):
        out, unfinished = self.attach(files=('XZ_NO_ATTACH',))
        self.assertIn('XZ_NO_ATTACH', out)
        self.assertNotIn('ATTACHER RAN', out)
        self.assertFalse(unfinished)

    def test_an_unfinished_attach_is_not_tried_again(self):
        out, unfinished = self.attach(files=('XZ_RUNTIME/live-attach-unfinished',))
        self.assertNotIn('ATTACHER RAN', out)
        self.assertTrue(unfinished)

    def test_the_mark_stays_until_everything_is_armed(self):
        out, unfinished = self.attach(states=(state(68), state(68), state(12), state(0)))
        self.assertIn('done, 75 words armed', out)
        # Armed in the 4th second, then watched for 2. A busy computer takes longer, never less.
        self.assertGreaterEqual(int(re.findall(r'seconds=(\d+)', out)[-1]), 6)
        self.assertFalse(unfinished)

    def test_groups_that_never_get_armed_leave_the_mark(self):
        for policy, states in (('attach\n', (state(68),)), ('attach-full\n', (state(0, level='full'),)), ('attach\n', ('',))):
            with self.subTest(policy=policy, states=states):
                out, unfinished = self.attach(policy, states=states, limit=2)
                self.assertIn('not finished after 2 s', out)
                self.assertNotIn('done', out)
                self.assertTrue(unfinished)

    def test_the_audio_group_counts_at_the_full_level(self):
        out, unfinished = self.attach('attach-full\n', states=(state(0, level='full'), state(0, 0, 'full')))
        self.assertIn('done, 85 words armed', out)
        self.assertFalse(unfinished)

    def test_a_player_without_a_sign_of_life_leaves_the_mark(self):
        for alive in ('alive pid=42 seconds=7 audio_periods=PERIODS', 'alive pid=42 seconds=SECONDS audio_periods=700'):
            with self.subTest(alive=alive):
                out, unfinished = self.attach(states=(state(0, alive=alive),))
                self.assertIn('no sign of life', out)
                self.assertNotIn('done', out)
                self.assertTrue(unfinished)

    def test_the_state_of_an_earlier_player_does_not_count(self):
        out, unfinished = self.attach(states=(state(0, alive='alive pid=41 seconds=SECONDS audio_periods=PERIODS'),), limit=2)
        self.assertNotIn('done', out)
        self.assertTrue(unfinished)

    def test_the_note_of_the_runtime_is_left_to_it(self):
        out, unfinished = self.attach(note='audio 42 100\n')
        self.assertIn('done', out)
        self.assertTrue(unfinished)
        self.assertEqual(self.settings()['XZ_MODS_ATTACH_NOTE'], f'{self.root}/usb/XZ_RUNTIME/live-attach-unfinished')

    def plugged_again(self, old_state, mark=''):
        out, unfinished = self.attach(maps='b0000000-b0001000 r-xp /dev/shm/libxz-mods.so\n', files=('XZ_RUNTIME/live-attach-unfinished',),
                                      old_state=old_state, mark=mark)
        self.assertIn('already has XZ Mods', out)
        self.assertIn('group=files armed', out)
        self.assertNotIn('ATTACHER RAN', out)
        self.assertEqual('stays off for this USB' in out, unfinished)
        return unfinished

    def test_plugged_again_after_a_complete_attach_clears_the_mark(self):
        self.assertFalse(self.plugged_again(state(0)))
        self.assertFalse(self.plugged_again(state(0, 0)))
        self.assertFalse(self.plugged_again(state(0, 0), mark='audio 42 100\n'))

    def test_plugged_again_after_a_failed_attach_keeps_the_mark(self):
        for old_state in ('', state(75), state(68), state(0, level='full'), state(0, alive='alive pid=41 seconds=9 audio_periods=9')):
            with self.subTest(old_state=old_state):
                self.assertTrue(self.plugged_again(old_state))
        self.assertTrue(self.plugged_again(state(0), mark='audio 42 100\n'))  # the audio group is about to be armed

    def test_a_player_that_has_xz_mods_is_left_alone(self):
        for library in ('/dev/shm/libxz-mods.so', '/dev/shm/libxz-directfb-hook.so (deleted)'):
            with self.subTest(library=library):
                out, unfinished = self.attach(maps=f'b0000000-b0001000 r-xp {library}\n')
                self.assertIn('already has XZ Mods', out)
                self.assertNotIn('ATTACHER RAN', out)
                self.assertFalse(unfinished)

    def test_a_refusal_leaves_no_mark(self):
        out, unfinished = self.attach(status=2)
        self.assertIn('refused, the player is untouched', out)
        self.assertFalse(unfinished)

    def test_a_library_that_does_not_load_turns_attach_off(self):
        for status in (3, 4):
            with self.subTest(status=status):
                out, unfinished = self.attach(status=status)
                self.assertIn('not loaded', out)
                self.assertTrue(unfinished)

    def test_a_player_that_stops_turns_attach_off(self):
        out, unfinished = self.attach(dies=True)
        self.assertIn('the player stopped after the attach', out)
        self.assertTrue(unfinished)

    def test_damaged_attacher_never_runs(self):
        out, unfinished = self.attach(damaged=True)
        self.assertIn('missing or damaged', out)
        self.assertNotIn('ATTACHER RAN', out)
        self.assertFalse(unfinished)

    def test_two_players_or_none(self):
        for pids in ('42 43', ''):
            with self.subTest(pids=pids):
                self.assertNotIn('ATTACHER RAN', self.attach(pids=pids)[0])

    def test_unwritable_usb(self):
        out, _ = self.attach(read_only=True)
        self.assertIn('cannot be written', out)
        self.assertNotIn('ATTACHER RAN', out)

    def test_the_loader_reads_it_only_after_deferring(self):
        main = LOADER.read_text().split('=== XDJ-XZ Diagnostic Native Loader v3', 1)[1]
        defer = main.index('if live_insert_should_defer')
        end = main.index('\nfi\n', defer)
        self.assertEqual(main.count('live-attach.sh'), 2)
        self.assertTrue(defer < main.index('live-attach.sh') < end)
        for word in ('killall', 'kill -9', 'launch_runtime_rbp\n', 'mount --bind'):
            self.assertNotIn(word, ATTACH.read_text())


@unittest.skipUnless(BB120 and os.name != 'nt', 'set XZ_BUSYBOX_120_DIR to a busybox 1.20.2 applet directory')
class LiveAttachLoaderBusybox120Test(LiveAttachLoaderTest):
    SHELL = [os.path.join(BB120 or '', 'sh')]
    PATH = (BB120 or '') + ':/usr/sbin:/usr/bin:/sbin:/bin'


if __name__ == '__main__':
    unittest.main(verbosity=2)
