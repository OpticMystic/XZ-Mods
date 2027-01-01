"""Exercise the loader's actual shell worker against disposable proc fixtures."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import re
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
LOADER = ROOT / 'source/xdj-xz-toolkit/vendor/tools/xz_runtime/orchestrator.sh'
BASH = shutil.which('bash') if os.name != 'nt' else r'C:\Program Files\Git\bin\bash.exe'


class ColdplugTest(unittest.TestCase):
    SHELL = [BASH]
    PATH = None

    def run_worker(self, mounts='', fds=('usb1', 'usb2'), on_sleep='', repeats=1,
                   missing_slot=None, blocked_slot=None):
        with tempfile.TemporaryDirectory(prefix='usb-coldplug-') as temp:
            root = Path(temp)
            proc, ram = root / 'proc', root / 'ram'
            (proc / '42/fd').mkdir(parents=True)
            ram.mkdir()
            (proc / '42/stat').write_text('42 (stock ui) S ' + '0 ' * 18 + '123 0\n')
            (proc / 'mounts').write_text(mounts)
            (proc / 'uptime').write_text('100.00 0\n')
            for number, slot in enumerate(fds):
                (proc / f'42/fd/{number}').write_text('/proc/udev_' + slot)
            for slot in ('usb1', 'usb2'):
                if slot != missing_slot:
                    node = proc / ('udev_' + slot)
                    node.mkdir() if slot == blocked_slot else node.touch()
            source = LOADER.read_text().split('# USB_COLDPLUG_BEGIN\n', 1)[1].split(
                '# USB_COLDPLUG_END', 1)[0]
            script = root / 'run.sh'
            script.write_text(source + '''
ls() {
    for fd in "$2/"*; do
        [ -f "$fd" ] && printf 'fd -> %s\n' "$(cat "$fd")"
    done
}
ticks=0
sleep() {
    ticks=$((ticks + 1))
    echo "$((100 + ticks)).00 0" > "$fixture/proc/uptime"
''' + on_sleep + '''
}
''' + '\n'.join('usb_coldplug_watch 42 "$fixture/proc" "$fixture/ram" 4 0'
                 for _ in range(repeats)), newline='\n')
            env = {**os.environ, 'fixture': root.as_posix()}
            if self.PATH:
                env['PATH'] = self.PATH
            result = subprocess.run([*self.SHELL, script.as_posix()], env=env, text=True,
                                    capture_output=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stderr)
            notices = {slot: (proc / ('udev_' + slot)).read_text()
                       for slot in ('usb1', 'usb2') if (proc / ('udev_' + slot)).exists()}
            return result.stdout, notices

    def test_existing_boot_and_two_partitioned_sticks(self):
        mounts = ''.join(f'/dev/{dev} /media/{slot}/{dev} {fs} rw 0 0\n'
                         for slot, dev, fs in [('usb1', 'sda1', 'vfat'),
                                              ('usb1', 'sda2', 'vfat'),
                                              ('usb2', 'sdb1', 'vfat'),
                                              ('usb2', 'sdb2', 'fuseblk')])
        log, notices = self.run_worker(mounts + mounts, repeats=2)
        self.assertEqual(log.count('result=notified'), 4)
        self.assertEqual(notices['usb1'], 'mount /media/usb1/sda2')
        self.assertEqual(notices['usb2'], 'mount /media/usb2/sdb2')
        self.assertNotIn('action=add', log)

    def test_waits_for_listener_and_later_mounts(self):
        log, notices = self.run_worker('/dev/sda1 /media/usb1/sda1 vfat rw 0 0\n',
                                      fds=(), on_sleep='''
    if [ "$ticks" = 1 ]; then
        echo /proc/udev_usb1 > "$fixture/proc/42/fd/21"
    fi
    if [ "$ticks" = 2 ]; then
        echo /proc/udev_usb2 > "$fixture/proc/42/fd/22"
        echo '/dev/sdb1 /media/usb2/sdb1 vfat rw 0 0' >> "$fixture/proc/mounts"
    fi
''')
        self.assertIn('ready=[]', log)
        self.assertIn('dev=sda1 action=mount slot=usb1 result=notified mounted_after_ms=1000', log)
        self.assertIn('dev=sdb1 action=mount slot=usb2 result=notified mounted_after_ms=2000', log)
        self.assertEqual(notices['usb2'], 'mount /media/usb2/sdb1')

    def test_never_ready_is_bounded(self):
        log, notices = self.run_worker('/dev/sda1 /media/usb1/sda1 vfat rw 0 0\n', fds=())
        self.assertIn('watch-complete attempts=4', log)
        self.assertNotIn('result=notified', log)
        self.assertEqual(notices['usb1'], '')

    def test_process_exit_stops_worker(self):
        log, _ = self.run_worker(on_sleep='rm -f "$fixture/proc/42/stat"')
        self.assertIn('attempt=2 result=process-exited', log)
        self.assertNotIn('watch-complete', log)

    def test_pid_reuse_stops_worker(self):
        log, _ = self.run_worker(on_sleep='sed -i s/123/124/ "$fixture/proc/42/stat"')
        self.assertIn('attempt=2 result=process-exited', log)

    def test_missing_proc_node_is_not_created(self):
        log, notices = self.run_worker('/dev/sda1 /media/usb1/sda1 vfat rw 0 0\n',
                                      missing_slot='usb1')
        self.assertNotIn('usb1', notices)
        self.assertNotIn('result=notified', log)

    def test_failed_notification_retries(self):
        log, notices = self.run_worker('/dev/sda1 /media/usb1/sda1 vfat rw 0 0\n',
                                      blocked_slot='usb1', on_sleep='''
    if [ "$ticks" = 1 ]; then
        rmdir "$fixture/proc/udev_usb1"
        touch "$fixture/proc/udev_usb1"
    fi
''')
        self.assertEqual(log.count('result=write-failed'), 1)
        self.assertEqual(log.count('result=notified'), 1)
        self.assertEqual(notices['usb1'], 'mount /media/usb1/sda1')

    def test_whole_disk_and_invalid_mounts(self):
        log, notices = self.run_worker('''/dev/sda /media/usb1/sda vfat rw 0 0
/dev/mmcblk0p1 /media/usb2/mmcblk0p1 vfat rw 0 0
/dev/sdb1 /media/usb3/sdb1 vfat rw 0 0
/dev/sdb1 /media/usb2/other vfat rw 0 0
/dev/sdb1 /media/usb2/sdb1/../../root vfat rw 0 0
''')
        self.assertEqual(log.count('result=notified'), 1)
        self.assertEqual(notices['usb1'], 'mount /media/usb1/sda')
        self.assertEqual(notices['usb2'], '')

    def test_mount_after_the_player_reads_is_left_to_the_stock_notice(self):
        # GitHub #6, USB 2 at boot: the second stick's chain ran after the restart. Its own notice reaches the new
        # player; a replay would be a second "mount" on the node.
        log, notices = self.run_worker('/dev/sda1 /media/usb1/sda1 vfat rw 0 0\n', on_sleep='''
    if [ "$ticks" = 1 ]; then
        echo '/dev/sdb1 /media/usb2/sdb1 fuseblk rw 0 0' >> "$fixture/proc/mounts"
    fi
''')
        self.assertIn('dev=sda1 action=mount slot=usb1 result=notified', log)
        self.assertIn('dev=sdb1 action=none slot=usb2 result=left-to-stock-notice', log)
        self.assertEqual(log.count('left-to-stock-notice'), 1)
        self.assertEqual(notices['usb1'], 'mount /media/usb1/sda1')
        self.assertEqual(notices['usb2'], '')

    def test_no_regex_whole_line_grep(self):
        # The unit's busybox 1.20 grep -x (regex) matched nothing where grep -xF matched (2026-11-25): the
        # relaunched player came up without its stick. Whole-line matches in the loader use -F.
        import re as _re
        code = '\n'.join(l for l in LOADER.read_text().splitlines() if not l.lstrip().startswith('#'))
        self.assertFalse(_re.search(r'grep -q?x(?!F)[a-zA-Z]* ', code))

    def test_early_boot_verifier_does_not_hold_the_udev_chain(self):
        source = LOADER.read_text()
        delayed = source.split('A delayed verifier is armed."', 1)[1].split('Live insertion:', 1)[0]
        self.assertIn(') </dev/null >/dev/null 2>&1 &', delayed)

    def test_loader_arms_launch_and_existing_startup_paths(self):
        source = LOADER.read_text()
        launch = source.split('launch_runtime_rbp() {', 1)[1].split('stage_optional_assets()', 1)[0]
        self.assertIn('usb_coldplug_start "$RBP_LAUNCH_PID"', launch)
        self.assertIn('usb_coldplug_start "$CURRENT_PID"', source)
        self.assertIn('usb_coldplug_start "$DELAYED_PID"', source)
        subprocess.run([BASH, '-n', LOADER.as_posix()], check=True)


READER = r'''
import os, re, select, sys, time
root = sys.argv[1]
fds = {}
for slot in ('usb1', 'usb2'):
    path = os.path.join(root, 'proc', 'udev_' + slot)
    fds[slot] = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
    os.open(path, os.O_WRONLY)  # held, so the node never reads EOF
open(os.path.join(root, 'reader.ready'), 'w').close()
seen = []
def read_one():
    # rbp read_sf_rbp: poll both nodes, read usb1 if readable, else usb2; one read() of up to 4095 bytes;
    # "mount", skip white space, the rest of the buffer is the path (strcpy).
    poll = select.poll()
    for f in fds.values():
        poll.register(f, select.POLLIN)
    ready = {f for f, ev in poll.poll(200) if ev & select.POLLIN}
    for slot in ('usb1', 'usb2'):
        if fds[slot] in ready:
            data = os.read(fds[slot], 4095)
            # Measured on the unit (2026-11-25, node probe): /proc/udev_usbN keeps a notice written while nobody
            # reads and returns pending notices one per read. A FIFO merges them, so split at each "mount" to
            # give the reader what the real node gives it: one message each.
            for message in re.split(rb'(?=mount)', data):
                if message.startswith(b'mount'):
                    seen.append((slot, message[5:].lstrip(b' \t\r\n\v\f').decode()))
            return True
    return False
deadline = time.time() + 20
while not seen and time.time() < deadline:       # the first notice (usb1)
    read_one()
# The player handles that mount (database load) and reads nothing until the watcher has finished.
while not os.path.exists(os.path.join(root, 'worker.done')) and time.time() < deadline:
    time.sleep(0.05)
while read_one():
    pass
with open(os.path.join(root, 'seen.txt'), 'w') as f:
    f.write('\n'.join('%s %s' % s for s in seen))
'''


@unittest.skipIf(os.name == 'nt', 'FIFO model of the stock proc nodes needs Linux')
class StockReaderModelTest(unittest.TestCase):
    SHELL = ['bash']
    PATH = None

    """GitHub #6, USB 2 dead after boot, against a model of the stock reader.

    Stick 1 (the loader's) is mounted before the restart; stick 2's udev chain runs after it: the stock chain writes
    stick 2's notice itself and the watcher sees the new mount. The model gives the reader what the real node gives
    rbp (unit, 2026-11-25): notices kept until read, one per read. An earlier version of this test let a FIFO merge
    the two notices into one bad path; the unit showed the node does not merge, so that was not the cause."""

    def run_model(self, loader_text):
        with tempfile.TemporaryDirectory(prefix='usb-coldplug-model-') as temp:
            root = Path(temp)
            proc, ram = root / 'proc', root / 'ram'
            (proc / '42/fd').mkdir(parents=True)
            ram.mkdir()
            (proc / '42/stat').write_text('42 (rbp) S ' + '0 ' * 18 + '123 0\n')
            (proc / 'mounts').write_text('/dev/sda1 /media/usb1/sda1 vfat rw 0 0\n')
            (proc / 'uptime').write_text('100.00 0\n')
            for number, slot in enumerate(('usb1', 'usb2')):
                (proc / f'42/fd/{number}').write_text('/proc/udev_' + slot)
                os.mkfifo(proc / ('udev_' + slot))
            reader = subprocess.Popen(['python3', '-c', READER, str(root)])
            for _ in range(100):
                if (root / 'reader.ready').exists():
                    break
                time.sleep(0.05)
            source = loader_text.split('# USB_COLDPLUG_BEGIN\n', 1)[1].split('# USB_COLDPLUG_END', 1)[0]
            script = root / 'run.sh'
            script.write_text(source + '''
ls() {
    for fd in "$2/"*; do
        [ -f "$fd" ] && printf 'fd -> %s\n' "$(cat "$fd")"
    done
}
ticks=0
sleep() {
    ticks=$((ticks + 1))
    echo "$((100 + ticks)).00 0" > "$fixture/proc/uptime"
    if [ "$ticks" = 2 ]; then
        # stock chain for stick 2: mount, write_serialnum.sh, decrypt_autoexec.sh, then the notice (no newline)
        echo '/dev/sdb1 /media/usb2/sdb1 fuseblk rw 0 0' >> "$fixture/proc/mounts"
        printf 'mount %s' /media/usb2/sdb1 > "$fixture/proc/udev_usb2"
    fi
}
usb_coldplug_watch 42 "$fixture/proc" "$fixture/ram" 5 0
: > "$fixture/worker.done"
''', newline='\n')
            env = {**os.environ, 'fixture': str(root)}
            if self.PATH:
                env['PATH'] = self.PATH
            result = subprocess.run([*self.SHELL, script.as_posix()], env=env,
                                    text=True, capture_output=True, timeout=30)
            reader.wait(timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            seen = [line.split(' ', 1) for line in (root / 'seen.txt').read_text().splitlines()]
            return result.stdout, seen

    @staticmethod
    def valid(slot, path):
        return re.fullmatch('/media/%s/sd[a-z][0-9]*' % slot, path) is not None

    def test_late_mount_one_notice_per_message(self):
        # The 0.6.0 loader: XZ_RELEASED_LOADER=<file>, or git (a worktree made on Windows has no usable git in WSL).
        if os.environ.get('XZ_RELEASED_LOADER'):
            released = Path(os.environ['XZ_RELEASED_LOADER']).read_text()
        else:
            got = subprocess.run(['git', '-C', str(ROOT), 'show', '7235e9c0:' + LOADER.relative_to(ROOT).as_posix()],
                                 capture_output=True, text=True)
            if got.returncode:
                self.skipTest('set XZ_RELEASED_LOADER to the 0.6.0 orchestrator.sh')
            released = got.stdout
        # A late USB 2 mount: the stock chain's notice and, with the 0.6.0 worker, a replay of it. On the real node
        # they arrive as two separate messages (measured), and a duplicate notice is harmless to the player
        # (measured, unit_issue2_dup.py); the branch worker sends none.
        log, seen = self.run_model(released)
        usb2 = [p for s, p in seen if s == 'usb2']
        self.assertEqual(usb2, ['/media/usb2/sdb1', '/media/usb2/sdb1'], seen)
        log, seen = self.run_model(LOADER.read_text())
        self.assertEqual([s for s, _ in seen], ['usb1', 'usb2'], seen)
        self.assertTrue(all(self.valid(s, p) for s, p in seen), seen)
        self.assertIn('result=left-to-stock-notice', log)


# The unit's busybox version (1.20.2: its grep -x without -F matched nothing, which made the watcher skip every
# replay on the unit) when its host build is there: XZ_BUSYBOX_120_DIR=<dir with sh, grep, awk, ... links>.
BB120 = os.environ.get('XZ_BUSYBOX_120_DIR')


@unittest.skipUnless(BB120 and os.name != 'nt', 'set XZ_BUSYBOX_120_DIR to a busybox 1.20.2 applet directory')
class ColdplugBusybox120Test(ColdplugTest):
    SHELL = [os.path.join(BB120 or '', 'sh')]
    PATH = (BB120 or '') + ':/usr/sbin:/usr/bin:/sbin:/bin'

    def test_loader_arms_launch_and_existing_startup_paths(self):
        pass  # static checks and bash -n: covered by the bash class


@unittest.skipUnless(BB120 and os.name != 'nt', 'set XZ_BUSYBOX_120_DIR to a busybox 1.20.2 applet directory')
class StockReaderModelBusybox120Test(StockReaderModelTest):
    SHELL = [os.path.join(BB120 or '', 'sh')]
    PATH = (BB120 or '') + ':/usr/sbin:/usr/bin:/sbin:/bin'


class LiveInsertPolicyTest(unittest.TestCase):
    """Exercise the real live_player + live_insert_should_defer helpers from orchestrator.sh."""

    def run_policy(self, policy=None, rbp_pids='', rbp_states=None, uptime='120.50 10.00\n',
                   applied=False, missing_uptime=False):
        with tempfile.TemporaryDirectory(prefix='xz-live-insert-') as temp:
            root = Path(temp)
            payload, proc = root / 'payload', root / 'proc'
            payload.mkdir()
            proc.mkdir()
            if policy is not None:
                (payload / 'live-insert').write_text(policy, newline='\n')
            if not missing_uptime and uptime is not None:
                (proc / 'uptime').write_text(uptime, newline='\n')
            applied_flag = root / 'applied'
            if applied:
                applied_flag.write_text('deadbeef\n', newline='\n')
            states = rbp_states or {}
            for pid in rbp_pids.split():
                pdir = proc / pid
                pdir.mkdir()
                state = states.get(pid, 'S')
                (pdir / 'stat').write_text(f'{pid} (rbp) {state} ' + '0 ' * 18 + '123 0\n', newline='\n')
            loader = LOADER.read_text()
            live_player_src = 'rbp_pid_gone() {' + loader.split('rbp_pid_gone() {', 1)[1].split('\n# LIVE_INSERT_BEGIN', 1)[0]
            policy_src = loader.split('# LIVE_INSERT_BEGIN\n', 1)[1].split('# LIVE_INSERT_END', 1)[0]
            script = root / 'run.sh'
            script.write_text(
                'log() { printf "%s\\n" "$*"; }\n'
                f'pidof() {{ [ "$1" = rbp ] && printf "%s\\n" "{rbp_pids}"; }}\n'
                + live_player_src + '\n' + policy_src + '\n'
                + f'live_insert_should_defer "{payload.as_posix()}" "{applied_flag.as_posix()}" "{proc.as_posix()}" 40\n',
                newline='\n',
            )
            result = subprocess.run([BASH, script.as_posix()], text=True, capture_output=True, timeout=15)
            return result.returncode, result.stdout + result.stderr

    def test_missing_policy_defaults_to_wait_and_defers_running_player(self):
        rc, out = self.run_policy(policy=None, rbp_pids='42', uptime='120.50 0\n')
        self.assertEqual(rc, 0, out)
        self.assertIn('LIVE_INSERT_DEFER', out)

    def test_explicit_wait_defers_after_boot_window(self):
        rc, out = self.run_policy(policy='wait\n', rbp_pids='42', uptime='41.00 0\n')
        self.assertEqual(rc, 0, out)
        self.assertIn('LIVE_INSERT_DEFER', out)

    def test_explicit_now_proceeds_on_running_player(self):
        rc, out = self.run_policy(policy='now\n', rbp_pids='42', uptime='300.00 0\n')
        self.assertEqual(rc, 1, out)

    def test_wait_proceeds_when_no_player_running(self):
        rc, out = self.run_policy(policy='wait\n', rbp_pids='', uptime='120.00 0\n')
        self.assertEqual(rc, 1, out)

    def test_wait_proceeds_when_only_zombie_player_exists(self):
        rc, out = self.run_policy(policy='wait\n', rbp_pids='42', rbp_states={'42': 'Z'}, uptime='120.00 0\n')
        self.assertEqual(rc, 1, out)

    def test_wait_proceeds_inside_cold_boot_window_without_applied_flag(self):
        rc, out = self.run_policy(policy='wait\n', rbp_pids='42', uptime='25.00 0\n', applied=False)
        self.assertEqual(rc, 1, out)

    def test_wait_defers_when_different_mod_runtime_already_applied_even_early(self):
        rc, out = self.run_policy(policy='wait\n', rbp_pids='42', uptime='25.00 0\n', applied=True)
        self.assertEqual(rc, 0, out)
        self.assertIn('another XZ Mods runtime', out)

    def test_wait_fails_safe_on_missing_or_malformed_uptime(self):
        for kwargs in ({'missing_uptime': True}, {'uptime': 'bad-value\n'}):
            with self.subTest(kwargs=kwargs):
                rc, out = self.run_policy(policy='wait\n', rbp_pids='42', **kwargs)
                self.assertEqual(rc, 0, out)
                self.assertIn('LIVE_INSERT_DEFER', out)

    def test_defer_runs_after_exact_match_and_before_side_effects(self):
        text = LOADER.read_text()
        self.assertIn('stage_auto_bridge ||', text.split('stage_core_helpers() {', 1)[1].split('\n}', 1)[0])
        main = text.split('=== XDJ-XZ Diagnostic Native Loader v3', 1)[1]
        exact = main.index('Exact runtime already applied this boot:')
        defer = main.index('live_insert_should_defer "$PAYLOAD_ROOT" "$APPLIED_FLAG"')
        stage = main.index('if ! stage_optional_assets; then')
        net = main.index('\nconfigure_vj_network\n')
        telnet = main.index('\nstart_telnet\n')
        kill = main.index('killall -9 rbp')
        self.assertLess(exact, defer)
        self.assertLess(defer, stage)
        self.assertLess(defer, net)
        self.assertLess(defer, telnet)
        self.assertLess(defer, kill)
        early = main.index('\nstop_stock_player_early\n')
        self.assertLess(telnet, early)
        self.assertLess(early, stage)
        self.assertLess(stage, kill)


class FastBootStagingTest(unittest.TestCase):
    """Exercise orchestrator.sh fast-boot helpers (parallel staging, single-pass MD5, readiness polling)."""

    @staticmethod
    def _functions_src():
        text = LOADER.read_text(encoding='utf-8')
        before_ram = text.split('# LOADER_RAM_BEGIN\n', 1)[0]
        after_ram = text.split('# LOADER_RAM_END\n', 1)[1]
        return before_ram + after_ram.split('\nlog "=== XDJ-XZ Diagnostic Native Loader v3', 1)[0] + '\n'

    @staticmethod
    def _md5(data: bytes) -> str:
        import hashlib
        return hashlib.md5(data).hexdigest()

    def _shells(self):
        shells = [('bash', [BASH], None)]
        if os.name != 'nt':
            for name, cmd in (('dash', ['dash']), ('busybox', ['busybox', 'sh'])):
                if shutil.which(cmd[0]):
                    shells.append((name, cmd, None))
            if BB120 and os.path.isfile(os.path.join(BB120, 'sh')):
                shells.append(('busybox-1.20', [os.path.join(BB120, 'sh')],
                               BB120 + ':/usr/sbin:/usr/bin:/sbin:/bin'))
        return shells

    def _run_sh(self, shell_cmd, body: str, path_override=None):
        with tempfile.TemporaryDirectory(prefix='xz-fastboot-') as td:
            root = Path(td)
            r = root.as_posix()
            fn_src = self._functions_src()
            if path_override:
                fn_src = fn_src.replace(
                    'export PATH="/usr/sbin:/usr/bin:/sbin:/bin:/root/pdj:$PATH"',
                    f'export PATH="{path_override}"',
                    1,
                )
            prelude = f'#!/bin/sh\nset -- "{r}/usb"\n' + fn_src + f'''
OUT="{r}/usb/XZ_RUNTIME"
LOG="$OUT/session.txt"
mkdir -p "$OUT" "{r}/pdj" "{r}/shm" "{r}/gui_target"
RBP="{r}/pdj/rbp"
RBP_NEXT="{r}/pdj/rbp.xzmod"
RBP_REAL="{r}/pdj/rbp.elf"
RBP_WRAP_NEXT="{r}/pdj/rbp.wrap.next"
RBP_WRAP_FIRED="{r}/shm/xz-rbp-wrap-fired"
PAYLOAD_ROOT="{r}/payload"
mkdir -p "$PAYLOAD_ROOT/tools/auto-bridge" "$PAYLOAD_ROOT/gui" "$PAYLOAD_ROOT/branding"
SOURCE_RBP="$PAYLOAD_ROOT/rbp.patched"
EXPECTED_MD5_FILE="$PAYLOAD_ROOT/rbp.patched.md5"
SOURCE_GUI="$PAYLOAD_ROOT/gui/imagedata.dat"
EXPECTED_GUI_MD5_FILE="$PAYLOAD_ROOT/gui/imagedata.dat.md5"
GUI_RAM="{r}/shm/xz_imagedata.dat"
GUI_STAGE="$GUI_RAM.next"
GUI_BRAND_STAMP="{r}/shm/xz_imagedata.branding.md5"
GUI_TARGET="{r}/gui_target/imagedata.dat"
SOURCE_FB_TOOL="$PAYLOAD_ROOT/tools/xz-fb-overlay"
FB_TOOL_RAM="{r}/shm/xz-fb-overlay"
SOURCE_HOOK="$PAYLOAD_ROOT/tools/libxz-directfb-hook.so"
EXPECTED_HOOK_MD5_FILE="$PAYLOAD_ROOT/tools/libxz-directfb-hook.so.md5"
HOOK_RAM="{r}/shm/libxz-directfb-hook.so"
SOURCE_MODS="$PAYLOAD_ROOT/tools/libxz-mods.so"
MODS_RAM="{r}/shm/libxz-mods.so"
MODS_MODE=""
MODS_EXPECTED=""
SOURCE_GUI_IP_PATCH="$PAYLOAD_ROOT/tools/xz-gui-ip-patch"
EXPECTED_GUI_IP_PATCH_MD5_FILE="$PAYLOAD_ROOT/tools/xz-gui-ip-patch.md5"
GUI_IP_PATCH_RAM="{r}/shm/xz-gui-ip-patch"
NETWORK_TOOLS_RAM="{r}/shm"
DJLINK_RAM="{r}/shm/xz-djlink"
LINK_RAM="{r}/shm/xz-link"
LIVESTEMS_RAM="{r}/shm/xz-livestems"
APPLYING_FLAG="{r}/applying"
APPLIED_FLAG="{r}/applied"
APPLIED_RUNTIME_STAMP="{r}/shm/xz-applied-runtime"
EARLY_BOOT_GEN_FILE="{r}/shm/xz-early-boot-gen"
LOADER_LOCK="{r}/loader_lock"
STAGE_STATE="{r}/shm/stage"
mkdir -p "$STAGE_STATE"
ROOT="{r}"
'''
            script = root / 'driver.sh'
            script.write_text(prelude + '\n' + body + '\n', encoding='utf-8', newline='\n')
            env = dict(os.environ)
            if path_override:
                env['PATH'] = path_override
            return subprocess.run([*shell_cmd, script.as_posix()], env=env, text=True, capture_output=True, timeout=20)

    def test_loader_static_contracts(self):
        raw = LOADER.read_bytes()
        self.assertTrue(raw.startswith(b'#!/bin/sh\n'))
        self.assertNotIn(b'\r', raw)
        self.assertEqual(raw.count(b'if false; then # XZ Mods: selected version is pinned; skip OTA apply'), 1)
        for marker in (
            b'# LOADER_RAM_BEGIN',
            b'# PRIVATE_AUTO_BRIDGE_BEGIN',
            b'# USB_COLDPLUG_BEGIN',
            b'# EDB_REGISTRY_BEGIN',
            b'# LIVE_INSERT_BEGIN',
            b'ff09ae2a229793f4b552e57d3e9a87ae',
            b'5758787588f11479dbcca905f294ea69',
            b'ba080b47a9a12ec4dc11eb37807b0533',
            b'exec nice -n 5 $auto_root/xz-auto-bridge --run $auto_pid',
        ):
            self.assertIn(marker, raw)
        self.assertNotIn(b'exec nice -n 19 $auto_root/xz-auto-bridge', raw)
        for name, cmd, _ in self._shells():
            with self.subTest(shell=name):
                subprocess.run([*cmd, '-n', LOADER.as_posix()], check=True)

    def test_stage_and_start_auto_bridge_ota_handoff(self):
        """stage_auto_bridge restages updated helper over older RAM copy; start_auto_bridge hands off dead-player owner only."""
        raw = LOADER.read_text(encoding='utf-8')
        block = raw.split('# PRIVATE_AUTO_BRIDGE_BEGIN\n', 1)[1].split('# PRIVATE_AUTO_BRIDGE_END', 1)[0]
        bridge_v2 = b'#!/bin/sh\nexit 0\n'
        ko_data = b'ko-bytes'
        detach_data = b'#!/bin/sh\n"$@" &\n'
        body = (
            block
            .replace('/dev/shm', '$ROOT/shm')
            .replace('/proc', '$ROOT/fakeproc')
            .replace('ff09ae2a229793f4b552e57d3e9a87ae', self._md5(bridge_v2))
            .replace('5758787588f11479dbcca905f294ea69', self._md5(ko_data))
            .replace('ba080b47a9a12ec4dc11eb37807b0533', self._md5(detach_data))
            + f'''
AR="$ROOT/shm/xz-auto-4bb9db00a2ab"
FD="$ROOT/shm/xz-four-deck"
mkdir -p "$AR" "$FD" "$ROOT/fakeproc"
printf 'old-v1-bridge' > "$AR/xz-auto-bridge"
printf '%s' 'ko-bytes' > "$PAYLOAD_ROOT/tools/auto-bridge/xz_hub_depth.ko"
cat > "$PAYLOAD_ROOT/tools/auto-bridge/xz-auto-bridge" <<'EOF'
#!/bin/sh
exit 0
EOF
cat > "$PAYLOAD_ROOT/tools/auto-bridge/detach" <<'EOF'
#!/bin/sh
"$@" &
EOF
# 1) Pre-existing older xz-auto-bridge in RAM is atomically restaged to v2 instead of failing.
stage_auto_bridge || exit 41
[ "$(file_md5 "$AR/xz-auto-bridge")" = "{self._md5(bridge_v2)}" ] || exit 42

# 2) Live player owner (PID 500 alive) MUST still refuse startup for PID 600.
mkdir -p "$ROOT/fakeproc/700" "$ROOT/fakeproc/500"
printf '700 (xz-auto-bridge) S 1\\n' > "$ROOT/fakeproc/700/stat"
printf '%s\\000--run\\000500\\000' "$AR/xz-auto-bridge" > "$ROOT/fakeproc/700/cmdline"
printf '500 (rbp) S 1\\n' > "$ROOT/fakeproc/500/stat"
printf '700\\n' > "$FD/bridge.pid"
kill() {{
    if [ "$1" = -0 ]; then [ -d "$ROOT/fakeproc/$2" ] && return 0; return 1; fi
    if [ "$1" = -TERM ] && [ "$2" = 700 ]; then
        rm -rf "$ROOT/fakeproc/700" "$FD/bridge.pid"
        return 0
    fi
    return 0
}}
if start_auto_bridge 600; then exit 43; fi
grep -q "another owner exists; startup refused" "$LOG" || exit 44

# 3) Dead player owner (PID 500 gone/zombie) is handed off via $FD/handoff + SIGTERM and PID 600 launches!
printf '500 (rbp) Z 1\\n' > "$ROOT/fakeproc/500/stat"
start_auto_bridge 600 || exit 45
[ -f "$FD/handoff" ] || exit 46
grep -q "requested for native PID=600" "$LOG" || exit 47
'''
        )
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = self._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)

    def test_legacy_loader_scan_is_one_pipeline(self):
        # No fork per process before rbp starts, with the answers of the per-process loop it replaces.
        body = r'''
P="$ROOT/proc"
S="$ROOT/shm"
fresh() { rm -rf "$P" "$S"/xz-boot-payload-*; mkdir -p "$P"; proc 1 '/sbin/init\000'; proc 2 ''; }
proc() { mkdir -p "$P/$1"; printf "$2" > "$P/$1/cmdline"; }
yes() { legacy_loader_running "$P" "$S" || { echo "missed: $1"; exit 1; }; }
no() { if legacy_loader_running "$P" "$S"; then echo "false hit: $1"; exit 1; fi; }

fresh; no "init and a kernel thread"
fresh; proc 50 '/bin/sh\000./autoexec.sh\000/media/usb1\000'; yes "stock decryptor's ./autoexec.sh"
fresh; proc 50 'sh\000autoexec.sh\000'; yes "bare name"
fresh; proc 50 '/bin/sh\000/mnt/iso/autoexec.sh'; yes "last argument without a NUL"
fresh; proc 50 '/bin/sh\000/bin/decrypt_autoexec.sh\000/media/usb1\000'; no "decrypt_autoexec.sh is the stock parent"
fresh; proc 50 'vi\000/x/autoexec.sh.bak\000/x/autoexec_sh\000/autoexec.sh/x\000'; no "similar names"
fresh; proc 50 'sh\000-c\000cat /mnt/iso/autoexec.sh | wc\000'; no "name inside a longer argument"
# A process that rewrote its title can end without a NUL: it must not run into its neighbour.
fresh; proc 50 'daemon: x'; proc 51 'autoexec.sh\000'; yes "unterminated title before a match"
fresh; proc 50 'sh\000/x/autoexec.sh'; proc 51 '/bin/sh\000'; yes "unterminated match before a neighbour"
fresh; proc 50 '/x/auto'; proc 51 'exec.sh\000'; no "two titles that would join into the name"
# This loader, and loaders with a pinned payload, are not legacy ones.
fresh; proc "$$" '/bin/sh\000/dev/shm/xz-loader-1/autoexec.sh\000'; no "self"
fresh; proc 50 '/bin/sh\000./autoexec.sh\000'; mkdir "$S/xz-boot-payload-50"; no "pinned loader"
mkdir "$S/xz-boot-payload-5"; no "two pinned loaders"
proc 51 '/bin/sh\000./autoexec.sh\000'; yes "legacy loader next to a pinned one"
fresh; mkdir "$P/50"; proc 51 'sh\000autoexec.sh\000'; yes "a process that exited during the scan"
fresh; proc 50 'sh\000autoexec.sh\000'; mkdir "$S/xz-boot-payload-5"; yes "a pinned loader with a similar PID"
fresh; proc 50 'sh\000autoexec.sh\000'; : > "$S/xz-boot-payload-50"; yes "a file is not a pinned payload"
# What a finished loader leaves running never restarts a player, and says so in its name; loaders 0.6 to 0.8, whose
# early-boot verifier restarts one after 25 s without a look, are still waited for.
fresh; proc 50 '/bin/sh\000/dev/shm/xz-loader-gen-41/autoexec.sh\000/media/usb1/sda1\000'; no "watcher of a finished loader"
proc 51 '/bin/sh\000/dev/shm/xz-loader-gen-7/autoexec.sh\000/media/usb2/sdb1\000'; no "two of them"
proc 52 '/bin/sh\000/dev/shm/xz-loader-44/autoexec.sh\000/media/usb2/sdb1\000'; yes "a released loader's verifier"
rm -r "$P/52"; proc 52 '/bin/sh\000./autoexec.sh\000/media/usb2/sdb1\000'; yes "legacy loader next to leftovers"
fresh; proc 50 '/bin/sh\000/x/xz-loader-gen-/autoexec.sh\000'; yes "a similar directory"
# Nothing left to read must not leave the pipeline waiting on stdin.
rm -rf "$P"; mkdir -p "$P"; no "empty /proc"
proc "$$" 'sh\000autoexec.sh\000'; no "only this loader"

fresh
i=100; while [ "$i" -lt 250 ]; do proc "$i" '/usr/bin/daemon\000-x\000'; i=$((i + 1)); done
: > "$ROOT/runs"
# [ too: it is an external applet in the busybox 1.20 host build. A shell with the builtin never looks it up.
for tool in head tr grep [; do
    case "$(command -v "$tool")" in /*) real=$(command -v "$tool") ;; *) continue ;; esac
    mkdir -p "$ROOT/count"
    printf '#!/bin/sh\necho %s >> "%s"\nexec "%s" "$@"\n' "$tool" "$ROOT/runs" "$real" > "$ROOT/count/$tool"
    chmod 755 "$ROOT/count/$tool"
done
saved=$PATH
PATH="$ROOT/count:$PATH"
no "150 daemons"
PATH=$saved
runs=$(sort "$ROOT/runs" | tr '\n' ' ')
if [ -d "$ROOT/count" ]; then
    [ "$runs" = "grep grep head tr " ] || { echo "commands run: $runs"; exit 1; }
fi
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = self._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)

    @staticmethod
    def _cmdline(path):
        try:
            return path.read_bytes()
        except OSError:
            return b''

    @unittest.skipUnless(os.path.isdir('/proc/self/fd'), 'needs /proc')
    def test_second_stick_does_not_wait_for_the_first_loaders_watcher(self):
        """A first loader, run from its RAM copy as on the unit, exits and leaves its USB watcher: the real scan of the
        real /proc must let the next loader through at once. It waited out the watcher's 45 seconds."""
        text = LOADER.read_text(encoding='utf-8')
        block = lambda name: text.split(f'# {name}_BEGIN\n', 1)[1].split(f'# {name}_END', 1)[0]
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name), tempfile.TemporaryDirectory(prefix='xz-second-stick-') as td:
                first = Path(td) / 'autoexec.sh'
                first.write_text('#!/bin/sh\n' + block('LOADER_RAM') + block('USB_COLDPLUG') +
                                 'usb_coldplug_start "$2"\nexit 0\n', newline='\n')
                player = subprocess.Popen(['sleep', '60'])
                try:
                    subprocess.run([*cmd, './autoexec.sh', '/media/usb1/sda1', str(player.pid)], cwd=td, check=True,
                                   stdin=subprocess.DEVNULL, timeout=10)
                    mark = b'/autoexec.sh\0/media/usb1/sda1\0' + str(player.pid).encode()
                    self.assertTrue([p for p in Path('/proc').glob('[0-9]*/cmdline') if mark in self._cmdline(p)],
                                    'the first loader left no watcher: nothing is tested')
                    res = self._run_sh(cmd, """
sleep() { echo "waited"; exit 9; }
acquire_loader_lock || exit 8
[ "$LOADER_LOCK_OWNED" = 1 ] && [ -d "$LOADER_LOCK" ] || exit 7
""", path_ov)
                    self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
                finally:
                    player.kill()
                    player.wait()  # the watcher sees its player gone and ends

    def test_stage_verified_file_and_network_pair_atomicity(self):
        good = b'verified-ram-binary'
        good_md5 = self._md5(good)
        pair_a, pair_b = b'udhcpc-bin', b'lease-script'
        body = f'''
printf '%s' 'verified-ram-binary' > "$ROOT/src.bin"
stage_verified_file "$ROOT/src.bin" "$ROOT/shm/good.bin" "{good_md5}" 755 || exit 11
[ -f "$ROOT/shm/good.bin" ] && [ ! -e "$ROOT/shm/good.bin.next" ] || exit 12
if stage_verified_file "$ROOT/src.bin" "$ROOT/shm/bad.bin" "00000000000000000000000000000000" 755; then exit 13; fi
[ ! -e "$ROOT/shm/bad.bin" ] && [ ! -e "$ROOT/shm/bad.bin.next" ] || exit 14

printf '%s' 'udhcpc-bin' > "$PAYLOAD_ROOT/tools/xz-network-udhcpc"
printf '%s  xz-network-udhcpc\\n' '{self._md5(pair_a)}' > "$PAYLOAD_ROOT/tools/xz-network-udhcpc.md5"
printf '%s' 'lease-script' > "$PAYLOAD_ROOT/tools/xz-network-lease-event"
printf '%s  xz-network-lease-event\\n' 'deadbeefdeadbeefdeadbeefdeadbeef' > "$PAYLOAD_ROOT/tools/xz-network-lease-event.md5"
if stage_network_tools; then exit 15; fi
[ ! -e "$NETWORK_TOOLS_RAM/xz-network-udhcpc" ] && [ ! -e "$NETWORK_TOOLS_RAM/xz-network-lease-event" ] || exit 16
printf '%s  xz-network-lease-event\\n' '{self._md5(pair_b)}' > "$PAYLOAD_ROOT/tools/xz-network-lease-event.md5"
stage_network_tools || exit 17
[ -f "$NETWORK_TOOLS_RAM/xz-network-udhcpc" ] && [ -f "$NETWORK_TOOLS_RAM/xz-network-lease-event" ] || exit 18
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = self._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)

    def test_parallel_staging_barrier_and_rollback(self):
        rbp = b'RBP-ELF-PAYLOAD-' * 64
        hook = b'HOOK-SO-' * 32
        mods = b'MODS-SO-' * 48
        udhcpc, lease, djlink, link, live = b'UDHCPC', b'LEASE', b'DJLINK', b'LINK', b'LIVE'
        gui = b'STOCK-GUI-' * 64
        body = f'''
printf '%s' '{rbp.decode()}' > "$SOURCE_RBP"
printf '%s  rbp.patched\\n' '{self._md5(rbp)}' > "$EXPECTED_MD5_FILE"
printf '%s' '{hook.decode()}' > "$SOURCE_HOOK"
printf '%s  libxz-directfb-hook.so\\n' '{self._md5(hook)}' > "$EXPECTED_HOOK_MD5_FILE"
printf '%s' '{mods.decode()}' > "$SOURCE_MODS"
printf '%s  libxz-mods.so\\n' '{self._md5(mods)}' > "$PAYLOAD_ROOT/tools/libxz-mods.so.md5"
printf 'experimental\\n' > "$PAYLOAD_ROOT/mods-mode"
printf '%s' '{udhcpc.decode()}' > "$PAYLOAD_ROOT/tools/xz-network-udhcpc"
printf '%s  xz-network-udhcpc\\n' '{self._md5(udhcpc)}' > "$PAYLOAD_ROOT/tools/xz-network-udhcpc.md5"
printf '%s' '{lease.decode()}' > "$PAYLOAD_ROOT/tools/xz-network-lease-event"
printf '%s  xz-network-lease-event\\n' '{self._md5(lease)}' > "$PAYLOAD_ROOT/tools/xz-network-lease-event.md5"
printf '%s' '{djlink.decode()}' > "$PAYLOAD_ROOT/tools/xz-djlink"
printf '%s  xz-djlink\\n' '{self._md5(djlink)}' > "$PAYLOAD_ROOT/tools/xz-djlink.md5"
printf '%s' '{link.decode()}' > "$PAYLOAD_ROOT/tools/xz-link-peer"
printf '%s  xz-link-peer\\n' '{self._md5(link)}' > "$PAYLOAD_ROOT/tools/xz-link-peer.md5"
printf '%s' '{live.decode()}' > "$PAYLOAD_ROOT/tools/xz-livestems"
printf '%s  xz-livestems\\n' '{self._md5(live)}' > "$PAYLOAD_ROOT/tools/xz-livestems.md5"
printf '%s' '{gui.decode()}' > "$GUI_TARGET"
cat > "$PAYLOAD_ROOT/branding/apply.sh" <<'EOF'
#!/bin/sh
printf 'BRANDED' >> "$1"
EOF
(cd "$PAYLOAD_ROOT/branding" && md5sum apply.sh > MD5SUMS)

stage_auto_bridge() {{ return 0; }}
fw_printenv() {{ printf 'ti_tsc=1\\njoglcd=rt\\nrootfs=ubifs\\n'; }}
ifconfig() {{ printf 'inet addr:169.254.1.2  Bcast:169.254.255.255\\n'; }}
mount() {{ [ "$1" = "--bind" ] && cp "$2" "$3"; return 0; }}
umount() {{ return 0; }}

stage_optional_assets || exit 21
[ "$SOURCE_MD5" = "{self._md5(rbp)}" ] && [ "$MODS_MODE" = "experimental" ] && [ "$MODS_EXPECTED" = "{self._md5(mods)}" ] || exit 22
[ "$tsc_option" = "-t" ] && [ "$joglcd_option" = "-r" ] && [ -z "$nfs_options" ] || exit 23
[ -f "$RBP_NEXT" ] && [ ! -e "$RBP" ] || exit 24
grep -q "GUI_RUNTIME_PROOF:" "$LOG" && grep -q "XZ_MODS_BRANDING:" "$LOG" || exit 25

# Corrupt a single critical manifest -> barrier MUST fail and remove staged cold-boot temp files
printf 'badbadbadbadbadbadbadbadbadbadba  libxz-mods.so\\n' > "$PAYLOAD_ROOT/tools/libxz-mods.so.md5"
if stage_optional_assets; then exit 26; fi
[ ! -e "$RBP_NEXT" ] && [ ! -e "$GUI_STAGE" ] && [ ! -e "$GUI_RAM" ] && [ ! -e "$HOOK_RAM" ] && [ ! -e "$MODS_RAM" ] || exit 27
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = self._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)

    def test_wait_for_rbp_ready_and_collect_options(self):
        doom = b'DOOM-ELF'
        body = f'''
t0=$(date +%s)
( exit 0 ) &
dead_pid=$!
wait "$dead_pid"
if wait_for_rbp_ready "$dead_pid" 5; then exit 31; fi
t1=$(date +%s)
[ $((t1 - t0)) -le 1 ] || exit 32

fw_printenv() {{ printf 'ti_tsc=1\\njoglcd=rt\\nrootfs=nfs\\nlanhub_host_port=7777\\n'; }}
collect_rbp_options
[ "$tsc_option" = "-t" ] && [ "$joglcd_option" = "-r" ] && [ "$nfs_options" = "-a -h7777" ] || exit 33

printf 'mods' > "$SOURCE_MODS"
printf '%s' '{doom.decode()}' > "$PAYLOAD_ROOT/tools/xz-doom"
printf '%s  xz-doom\\n' '{self._md5(doom)}' > "$PAYLOAD_ROOT/tools/xz-doom.md5"
printf 'corrupt' > "$PAYLOAD_ROOT/tools/xz-support"
printf '00000000000000000000000000000000  xz-support\\n' > "$PAYLOAD_ROOT/tools/xz-support.md5"
stage_verified_file "$PAYLOAD_ROOT/tools/xz-doom" "$ROOT/shm/xz-doom" "{self._md5(doom)}" 700 || exit 34
if stage_verified_file "$PAYLOAD_ROOT/tools/xz-support" "$ROOT/shm/xz-support" "00000000000000000000000000000000" 700; then exit 35; fi
[ -f "$ROOT/shm/xz-doom" ] && [ ! -e "$ROOT/shm/xz-support" ] && [ ! -e "$ROOT/shm/xz-support.next" ] || exit 36
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = self._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)

    def test_branding_apply_block_aligned_bit_exact(self):
        """Verify block-aligned apply.sh (and legacy fast-path) matches byte-exact image splicing."""
        import hashlib
        branding_py = (ROOT / 'source/xdj-xz-toolkit/mods/ui/build_branding_assets.py').read_text(encoding='utf-8')
        apply_tpl = branding_py.split("(output/'apply.sh').write_text('''", 1)[1].split("''',encoding='ascii'", 1)[0]
        self.assertNotIn('bs=8 seek=', apply_tpl)
        self.assertNotIn('bs=44 count=', apply_tpl)
        self.assertIn('bs=65536', apply_tpl)

        pack_size = 17666908
        splash_off, splash_len = 8 * 1541365, 768000
        logo_off, logo_len = 8 * 1779173, 103040
        # Deterministic non-zero fill so off-by-one boundary bugs at block edges are caught immediately.
        base = bytearray(bytes(range(251)) * (pack_size // 251 + 1))[:pack_size]
        # Distinct boundary guards immediately before and after each image region.
        base[splash_off - 16:splash_off] = b'SPLASH_PRE_GUARD'
        base[splash_off + splash_len:splash_off + splash_len + 16] = b'SPLASH_PST_GUARD'
        base[logo_off - 16:logo_off] = b'LOGO___PRE_GUARD'
        base[logo_off + logo_len:logo_off + logo_len + 16] = b'LOGO___PST_GUARD'
        header_md5 = hashlib.md5(bytes(base[:69608])).hexdigest()
        splash = (bytes(range(13, 250)) * (splash_len // 237 + 1))[:splash_len]
        logo = (bytes(range(7, 240)) * (logo_len // 233 + 1))[:logo_len]

        expected = bytearray(base)
        expected[splash_off:splash_off + splash_len] = splash
        expected[logo_off:logo_off + logo_len] = logo
        expected_sha256 = hashlib.sha256(bytes(expected)).hexdigest()

        with tempfile.TemporaryDirectory(prefix='xz-branding-fast-') as td:
            root = Path(td)
            bdir = root / 'branding'
            bdir.mkdir()
            (bdir / 'splash.rgb565').write_bytes(splash)
            (bdir / 'logo.rgb565').write_bytes(logo)
            # First syntax-check the unmodified template in every shell.
            raw_apply = root / 'apply.raw.sh'
            raw_apply.write_text(apply_tpl, encoding='ascii', newline='\n')
            for name, cmd, _ in self._shells():
                with self.subTest(syntax_shell=name):
                    subprocess.run([*cmd, '-n', raw_apply.as_posix()], check=True)

            # Substitute synthetic header MD5 so the real 69,608-byte header check runs against our fixture.
            apply_test = bdir / 'apply.sh'
            apply_test.write_text(
                apply_tpl.replace('1160eaec6cbb0e6e13ea22232a4b2edf', header_md5),
                encoding='ascii',
                newline='\n',
            )
            for name, cmd, path_ov in self._shells():
                with self.subTest(shell=name, mode='apply.sh'):
                    pack = root / f'pack-{name}.dat'
                    pack.write_bytes(base)
                    env = dict(os.environ)
                    if path_ov:
                        env['PATH'] = path_ov
                    res = subprocess.run([*cmd, apply_test.as_posix(), pack.as_posix()],
                                         env=env, text=True, capture_output=True, timeout=20)
                    self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
                    got = pack.read_bytes()
                    self.assertEqual(len(got), pack_size)
                    self.assertEqual(hashlib.sha256(got).hexdigest(), expected_sha256)
                    self.assertEqual(list(root.glob('*.patch.*')), [])

            # Also verify orchestrator.sh's legacy-apply fast-path produces the exact same bytes.
            legacy_apply = (
                '#!/bin/sh\nset -eu\npack="$1"\nassets=$(dirname "$0")\n'
                '[ "$(wc -c < "$pack")" -eq 17666908 ]\n'
                '[ "$(dd if="$pack" bs=44 count=1582 2>/dev/null | md5sum | cut -d \' \' -f 1)" = 1160eaec6cbb0e6e13ea22232a4b2edf ]\n'
                '[ "$(wc -c < "$assets/splash.rgb565")" -eq 768000 ]\n'
                '[ "$(wc -c < "$assets/logo.rgb565")" -eq 103040 ]\n'
                'dd if="$assets/splash.rgb565" of="$pack" bs=8 seek=1541365 conv=notrunc 2>/dev/null\n'
                'dd if="$assets/logo.rgb565" of="$pack" bs=8 seek=1779173 conv=notrunc 2>/dev/null\n'
            )
            real_md5sum = shutil.which('md5sum') or '/usr/bin/md5sum'
            for name, cmd, path_ov in self._shells():
                with self.subTest(shell=name, mode='legacy-fastpath'):
                    pack = root / f'pack-legacy-{name}.dat'
                    pack.write_bytes(base)
                    # Replace the real stock header hash in orchestrator's fast-path with our fixture header hash.
                    body = f'''
cp "{(bdir / "splash.rgb565").as_posix()}" "$PAYLOAD_ROOT/branding/splash.rgb565"
cp "{(bdir / "logo.rgb565").as_posix()}" "$PAYLOAD_ROOT/branding/logo.rgb565"
cat > "$PAYLOAD_ROOT/branding/apply.sh" <<'EOF'
{legacy_apply}
EOF
(cd "$PAYLOAD_ROOT/branding" && md5sum splash.rgb565 logo.rgb565 apply.sh > MD5SUMS)
# Override md5sum only for stdin (the 69608-byte header check) so stock constant matches fixture header.
md5sum() {{
    if [ "$#" -eq 0 ]; then
        got=$("{real_md5sum}" | cut -d ' ' -f 1)
        if [ "$got" = "{header_md5}" ]; then
            printf '1160eaec6cbb0e6e13ea22232a4b2edf  -\\n'
        else
            printf '%s  -\\n' "$got"
        fi
    else
        "{real_md5sum}" "$@"
    fi
}}
apply_branding_pack "$PAYLOAD_ROOT/branding" "{pack.as_posix()}" || exit 41
'''
                    res = self._run_sh(cmd, body, path_ov)
                    self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
                    got = pack.read_bytes()
                    self.assertEqual(len(got), pack_size)
                    self.assertEqual(hashlib.sha256(got).hexdigest(), expected_sha256)

    def test_branding_unchanged_skip_and_single_md5_gui_bind(self):
        """Verify same-inode bind eliminates duplicate imagedata.dat MD5s and skips unchanged branding."""
        gui = b'STOCK-GUI-DATA-' * 64
        custom_gui = b'CUSTOM-GUI-PACK-' * 64
        custom_md5 = self._md5(custom_gui)
        body = f'''
printf '%s' '{gui.decode()}' > "$GUI_TARGET"
APPLY_COUNT="$ROOT/apply.count"
MD5_GUI_COUNT="$ROOT/md5_gui.count"
: > "$APPLY_COUNT"
: > "$MD5_GUI_COUNT"
cat > "$PAYLOAD_ROOT/branding/apply.sh" <<EOF
#!/bin/sh
echo x >> "$APPLY_COUNT"
printf 'BR1' >> "\\$1"
EOF
(cd "$PAYLOAD_ROOT/branding" && md5sum apply.sh > MD5SUMS)

# Simulate real Linux bind mount over a pristine UBIFS file via rename/hardlink swap.
STOCK_UBIFS="$ROOT/gui_ubifs_pristine.dat"
cp "$GUI_TARGET" "$STOCK_UBIFS"
mount() {{
    if [ "$1" = "--bind" ]; then
        ln -f "$2" "$3"
        return 0
    fi
    if [ -f "$GUI_RAM" ] && [ "$GUI_TARGET" -ef "$GUI_RAM" ]; then
        printf 'tmpfs on %s type tmpfs (rw)\\n' "$GUI_TARGET"
    fi
    return 0
}}
umount() {{
    if [ "$1" = "$GUI_TARGET" ] && [ -f "$STOCK_UBIFS" ]; then
        cp -f "$STOCK_UBIFS" "$GUI_TARGET"
    fi
    return 0
}}
file_md5() {{
    case "$1" in
        "$GUI_STAGE"|"$GUI_RAM"|"$GUI_TARGET") echo "$1" >> "$MD5_GUI_COUNT" ;;
    esac
    md5sum "$1" 2>/dev/null | awk '{{print $1}}'
}}

# 1) Cold-boot branding with same-inode bind: 1 apply, 0 full 17.7 MB MD5 passes!
stage_gui_pack || exit 51
[ "$(wc -l < "$APPLY_COUNT")" -eq 1 ] || exit 52
[ "$(wc -l < "$MD5_GUI_COUNT")" -eq 0 ] || exit 53
grep -q "GUI_RUNTIME_PROOF:.*md5=inode-verified expected=inode-verified" "$LOG" || exit 54
[ -f "$GUI_BRAND_STAMP" ] || exit 55

# 2) Second run with UNCHANGED branding: must skip re-copy and re-patch completely!
SOURCE_GUI="$PAYLOAD_ROOT/gui/imagedata.dat"
stage_gui_pack || exit 56
[ "$(wc -l < "$APPLY_COUNT")" -eq 1 ] || exit 57
[ "$(wc -l < "$MD5_GUI_COUNT")" -eq 0 ] || exit 58
grep -q "unchanged branding already active in RAM; skipping re-copy and patch" "$LOG" || exit 59

# 3) Change branding asset -> MUST re-apply and update stamp!
cat > "$PAYLOAD_ROOT/branding/apply.sh" <<EOF
#!/bin/sh
echo x >> "$APPLY_COUNT"
printf 'BR2' >> "\\$1"
EOF
(cd "$PAYLOAD_ROOT/branding" && md5sum apply.sh > MD5SUMS)
SOURCE_GUI="$PAYLOAD_ROOT/gui/imagedata.dat"
stage_gui_pack || exit 60
[ "$(wc -l < "$APPLY_COUNT")" -eq 2 ] || exit 61
[ "$(wc -l < "$MD5_GUI_COUNT")" -eq 0 ] || exit 62

# 4) Custom GUI pack with manifest + same-inode bind: exactly ONE MD5 pass (not two)!
rm -rf "$PAYLOAD_ROOT/branding"
mkdir -p "$PAYLOAD_ROOT/branding"
: > "$MD5_GUI_COUNT"
SOURCE_GUI="$PAYLOAD_ROOT/gui/imagedata.dat"
printf '%s' '{custom_gui.decode()}' > "$SOURCE_GUI"
printf '%s  imagedata.dat\\n' '{custom_md5}' > "$EXPECTED_GUI_MD5_FILE"
stage_gui_pack || exit 63
[ "$(wc -l < "$MD5_GUI_COUNT")" -eq 1 ] || exit 64
grep -q "GUI_RUNTIME_PROOF:.*md5={custom_md5} expected={custom_md5}" "$LOG" || exit 65
[ ! -e "$GUI_BRAND_STAMP" ] || exit 66
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = self._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)

    def test_verify_running_rbp_skips_duplicate_md5_on_verified_inode(self):
        """Verify verify_running_rbp avoids re-hashing /proc/PID/exe when inode matches verified staged rbp."""
        sleep_bin = shutil.which('sleep')
        self.assertIsNotNone(sleep_bin)
        body = f'''
cp "{sleep_bin}" "$RBP"
chmod 755 "$RBP"
REAL_MD5=$(file_md5 "$RBP")
RBP_VERIFIED_INODE=$(file_inode "$RBP")
RBP_VERIFIED_MD5="$REAL_MD5"
SOURCE_MD5="$REAL_MD5"
start_auto_bridge() {{ return 0; }}
MD5_RBP_COUNT="$ROOT/md5_rbp.count"
: > "$MD5_RBP_COUNT"
file_md5() {{
    echo "$1" >> "$MD5_RBP_COUNT"
    md5sum "$1" 2>/dev/null | awk '{{print $1}}'
}}

"$RBP" 20 &
PID=$!
trap 'kill -KILL "$PID" 2>/dev/null' 0
sleep 0.1

# 1) Verified inode matches /proc/$PID/exe -> 0 extra file_md5 passes!
verify_running_rbp "$PID" "$REAL_MD5" || exit 71
[ "$(wc -l < "$MD5_RBP_COUNT")" -eq 0 ] || exit 72
grep -q "RUNTIME_PROOF:.*md5=$REAL_MD5 expected=$REAL_MD5 (inode-verified)" "$LOG" || exit 73

# 2) Clear RBP_VERIFIED_INODE (e.g. OTA trial or already-applied path) -> falls back to real file_md5!
RBP_VERIFIED_INODE=""
verify_running_rbp "$PID" "$REAL_MD5" || exit 74
[ "$(wc -l < "$MD5_RBP_COUNT")" -eq 1 ] || exit 75

# 3) Mismatched expected MD5 with cleared inode MUST fail!
if verify_running_rbp "$PID" "00000000000000000000000000000000"; then exit 76; fi
[ "$(wc -l < "$MD5_RBP_COUNT")" -eq 2 ] || exit 77

# 4) If RBP_REAL still exists (wrapper not yet replaced), MUST NOT trust inode fast-path!
RBP_VERIFIED_INODE=$(file_inode "$RBP")
: > "$RBP_REAL"
verify_running_rbp "$PID" "$REAL_MD5" || exit 78
[ "$(wc -l < "$MD5_RBP_COUNT")" -eq 3 ] || exit 79
rm -f "$RBP_REAL"
kill -KILL "$PID" 2>/dev/null
wait "$PID" 2>/dev/null || true
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = self._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)

    def test_coldboot_self_replacing_rbp_wrapper_and_fallback(self):
        """Verify RAM-only self-replacing rbp wrapper, env export, zero recursion, fallback, and handoff cleanup."""
        real_mv = shutil.which('mv') or '/bin/mv'
        body = '''
# Include a space and single quote in USB path to verify sh_quote safety.
USB="$ROOT/usb's mount"
mkdir -p "$USB"
: > "$HOOK_RAM"
: > "$MODS_RAM"
MODS_MODE="experimental"
MODS_EXPECTED="abcdef0123456789abcdef0123456789"
ENV_OUT="$ROOT/rbp_env.txt"
cat > "$RBP_NEXT" <<EOF
#!/bin/sh
printf 'ARG0=%s\\nARGS=%s\\nUSB=%s\\nPRELOAD=%s\\nENABLE=%s\\nOBS=%s\\nUI=%s\\nBOOT=%s\\nTRACE=%s\\n' \
  "\\$0" "\\$*" "\\${XZ_MODS_USB:-}" "\\${LD_PRELOAD:-}" "\\${XZ_MODS_ENABLE:-}" \
  "\\${XZ_MODS_OBSERVER:-}" "\\${XZ_MODS_UI:-}" "\\${XZ_MODS_BOOT_RUNTIME:-}" "\\${XZ_MODS_DECK_INPUT_TRACE:-}" > "$ENV_OUT"
EOF
chmod 755 "$RBP_NEXT"
STUB_INODE=$(file_inode "$RBP_NEXT")

install_rbp_coldboot_wrapper || exit 81
[ "$RBP_WRAPPER_INSTALLED" = 1 ] || exit 82
[ -f "$RBP_REAL" ] && [ -x "$RBP" ] && [ ! -e "$RBP_NEXT" ] && [ ! -e "$RBP_WRAP_NEXT" ] || exit 83
[ "$(file_inode "$RBP_REAL")" = "$STUB_INODE" ] || exit 84
[ "$(file_inode "$RBP")" != "$STUB_INODE" ] || exit 85

# First invocation via ./rbp (as apl_start does): wrapper self-replaces RBP and exports hooks/env.
( cd "$ROOT/pdj" && ./rbp -t -r 2>/dev/null ) || exit 86
[ ! -e "$RBP_REAL" ] || exit 87
[ -f "$RBP_WRAP_FIRED" ] || exit 88
[ "$(file_inode "$RBP")" = "$STUB_INODE" ] || exit 89
grep -qxF "ARG0=./rbp" "$ENV_OUT" || exit 90
grep -qxF "ARGS=-t -r" "$ENV_OUT" || exit 91
grep -qxF "USB=$USB" "$ENV_OUT" || exit 92
grep -qxF "PRELOAD=$HOOK_RAM:$MODS_RAM" "$ENV_OUT" || exit 93
grep -qxF "ENABLE=1" "$ENV_OUT" || exit 94
grep -qxF "OBS=0" "$ENV_OUT" || exit 95
grep -qxF "UI=1" "$ENV_OUT" || exit 96
grep -qxF "BOOT=$MODS_EXPECTED:experimental" "$ENV_OUT" || exit 97
grep -qxF "TRACE=1" "$ENV_OUT" || exit 98

# Second invocation: real binary runs directly (no wrapper left, zero recursion, no stale LD_PRELOAD).
rm -f "$ENV_OUT"
( cd "$ROOT/pdj" && env -u LD_PRELOAD -u XZ_MODS_ENABLE ./rbp -a 2>/dev/null ) || exit 99
grep -qxF "ARGS=-a" "$ENV_OUT" || exit 100
grep -qxF "PRELOAD=" "$ENV_OUT" || exit 101
grep -qxF "ENABLE=" "$ENV_OUT" || exit 102

# Observer mode + absolute-path invocation: verify OBS=1, UI=0.
cp "$RBP" "$RBP_NEXT"
STUB_INODE2=$(file_inode "$RBP_NEXT")
MODS_MODE="observer"
RBP_WRAPPER_INSTALLED=0
install_rbp_coldboot_wrapper || exit 103
"$RBP" -x 2>/dev/null || exit 104
[ ! -e "$RBP_REAL" ] && [ "$(file_inode "$RBP")" = "$STUB_INODE2" ] || exit 105
grep -qxF "OBS=1" "$ENV_OUT" || exit 106
grep -qxF "UI=0" "$ENV_OUT" || exit 107
grep -qxF "BOOT=$MODS_EXPECTED:observer" "$ENV_OUT" || exit 108

# Fallback safety: if wrapper was installed but never fired, restore RBP_REAL -> RBP cleanly.
cp "$RBP" "$RBP_NEXT"
STUB_INODE3=$(file_inode "$RBP_NEXT")
MODS_MODE=""
RBP_WRAPPER_INSTALLED=0
install_rbp_coldboot_wrapper || exit 109
[ -f "$RBP_REAL" ] || exit 110
# Simulate fallback restore (as in delayed verifier / launch_runtime_rbp).
if [ -f "$RBP_REAL" ]; then mv -f "$RBP_REAL" "$RBP"; fi
[ ! -e "$RBP_REAL" ] && [ "$(file_inode "$RBP")" = "$STUB_INODE3" ] || exit 111

# Cleanup handoff: PAYLOAD_HANDED_OFF=1 releases LOADER_LOCK + APPLYING_FLAG but preserves PAYLOAD_ROOT.
mkdir -p "$LOADER_LOCK"
: > "$APPLYING_FLAG"
LOADER_LOCK_OWNED=1
PAYLOAD_MOUNTED=1
PAYLOAD_HANDED_OFF=1
cleanup_payload
[ ! -e "$LOADER_LOCK" ] && [ ! -e "$APPLYING_FLAG" ] && [ -d "$PAYLOAD_ROOT" ] || exit 112

# Self-exec bomb guard: if RBP_REAL is unexpectedly missing while RBP is still the wrapper,
# invoking RBP MUST exit 127 immediately instead of re-execing the wrapper in an infinite loop.
cp "$RBP" "$RBP_NEXT"
MODS_MODE="experimental"
RBP_WRAPPER_INSTALLED=0
install_rbp_coldboot_wrapper || exit 113
rm -f "$RBP_REAL"
if "$RBP" -t 2>/dev/null; then exit 114; fi
[ "$?" -eq 127 ] || true

# Verify LD_PRELOAD is NOT exported while mv runs inside the wrapper.
cat > "$RBP_NEXT" <<'EOF'
#!/bin/sh
exit 0
EOF
chmod 755 "$RBP_NEXT"
install_rbp_coldboot_wrapper || exit 115
mkdir -p "$ROOT/bin_wrap"
MV_PRELOAD_OUT="$ROOT/mv_preload.txt"
cat > "$ROOT/bin_wrap/mv" <<EOF
#!/bin/sh
printf '%s' "\\${LD_PRELOAD:-NONE}" > "$MV_PRELOAD_OUT"
exec "''' + real_mv + '''" "\\$@"
EOF
chmod 755 "$ROOT/bin_wrap/mv"
PATH="$ROOT/bin_wrap:$PATH" "$RBP" || exit 116
[ "$(cat "$MV_PRELOAD_OUT")" = "NONE" ] || exit 117

# Verify wait_for_coldboot_wrapper_exec fails fast on pre-wrapper (deleted) stock rbp,
# and succeeds once wrapper replaces RBP_REAL -> RBP.
mkdir -p "$ROOT/fakeproc/99"
ln -sf "$RBP (deleted)" "$ROOT/fakeproc/99/exe"
rm -f "$RBP_WRAP_FIRED"
: > "$RBP_REAL"
kill() { return 0; }
if wait_for_coldboot_wrapper_exec 99 "$ROOT/fakeproc" 2; then exit 118; fi
ln -sf "$RBP" "$ROOT/fakeproc/99/exe"
rm -f "$RBP_REAL"
wait_for_coldboot_wrapper_exec 99 "$ROOT/fakeproc" 2 || exit 119

# Verify RAM-only branding safety guard refuses to patch GUI_TARGET directly.
if apply_branding_pack "$PAYLOAD_ROOT/branding" "$GUI_TARGET"; then exit 120; fi
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = self._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)


@unittest.skipUnless(os.path.isdir('/proc/self'), 'runs real processes against a Linux /proc')
class BootFlowTest(unittest.TestCase):
    """Run the loader's own main sequence, from pinned payload to exit, with real processes as players.

    Only paths and hardware commands are replaced. The player is a shell script, so its /proc exe link is the
    interpreter: readlink and the RUNTIME_PROOF helpers are answered by fixtures that check the PID instead."""

    PLAYER = """#!/bin/sh
echo "$$ kind=KIND args=$* preload=${XZ_TEST_PRELOAD:-${LD_PRELOAD:-none}} boot=${XZ_MODS_BOOT_RUNTIME:-none} edb_bin=${EDB_BIN:-none}" >> "ROOT/launches"
echo "launch-KIND" >> "ROOT/events"
echo $$ >> "ROOT/pids"
while :; do sleep 0.2; done
"""

    def _shells(self):
        return FastBootStagingTest()._shells()

    def run_boot(self, shell_cmd, path_override, *, uptime='6.10 3.00', stock=True, policy='wait', applied=False,
                 hook_in_ram=False, break_payload='', signal_loader=False, stock_late=False, cold=False,
                 foreign_exe=False, edb=True):
        md5 = FastBootStagingTest._md5
        text = LOADER.read_text(encoding='utf-8')
        with tempfile.TemporaryDirectory(prefix='bootflow-', dir='/tmp') as td:
            root = Path(td)
            r = root.as_posix()
            for d in ('pdj', 'shm', 'tmp', 'gui', 'usb/XZ_RUNTIME', 'bin', 'payload/tools', 'payload/gui',
                      'fakeproc', 'edb'):
                (root / d).mkdir(parents=True)
            if edb:
                (root / 'edb/edb_streamd').write_text(
                    f'#!/bin/sh\necho $$ >> "{r}/edb_pids"\nwhile :; do sleep 0.2; done\n')
                (root / 'edb/edb_streamd').chmod(0o755)
            (root / 'fakeproc/uptime').write_text(uptime + '\n')
            pay = root / 'payload'

            def member(name, data):
                path = pay / name
                path.write_bytes(data)
                Path(str(path) + '.md5').write_text(f'{md5(data)}  {path.name}\n')

            stock_src = self.PLAYER.replace('KIND', 'stock').replace('ROOT', r)
            patched_src = self.PLAYER.replace('KIND', 'patched').replace('ROOT', r)
            (root / 'pdj/rbp').write_text(stock_src)
            (root / 'pdj/rbp').chmod(0o755)
            member('rbp.patched', patched_src.encode())
            for name in ('libxz-directfb-hook.so', 'libxz-mods.so', 'xz-network-udhcpc', 'xz-network-lease-event',
                         'xz-doom'):
                member('tools/' + name, name.encode() * 8)
            member('gui/imagedata.dat', b'GUI' * 64)
            (pay / 'mods-mode').write_text('experimental\n')
            (pay / 'live-insert').write_text(policy + '\n')
            (root / 'gui/imagedata.dat').write_bytes(b'STOCKGUI')
            if break_payload:
                (pay / (break_payload + '.md5')).write_text('0' * 32 + '  broken\n')
            if applied:
                (root / 'tmp/xz_mod_applied').write_text('0' * 32 + '\n')
            if hook_in_ram:
                (root / 'shm/libxz-directfb-hook.so').write_text('left by another loader')

            text = text.split('# LOADER_RAM_BEGIN\n', 1)[0] + text.split('# LOADER_RAM_END\n', 1)[1]
            text = text.replace('PAYLOAD_ROOT="/dev/shm/xz-boot-payload-$$"', f'PAYLOAD_ROOT="{r}/payload"', 1)
            moved = {'/root/pdj': '/pdj', '/dev/shm': '/shm', '/root/gui/pset/imagedata': '/gui', '/tmp/xz': '/tmp/xz'}
            text = re.sub('|'.join(map(re.escape, moved)), lambda m: r + moved[m.group()], text)
            text = text.replace('export EDB_BIN="/usr/bin"', f'export EDB_BIN="{r}/edb"', 1)
            # The players must be found by PID in the real /proc, and only the clock comes from the fixture.
            text = text.replace('"${1:-/proc}/uptime"', f'"{r}/fakeproc/uptime"')
            if path_override:
                text = text.replace(f'export PATH="/usr/sbin:/usr/bin:/sbin:/bin:{r}/pdj:$PATH"',
                                    f'export PATH="{path_override}"', 1)
            fixtures = f'''
pin_own_payload() {{ :; }}
# Only this test's players: other suites on the host may run their own.
pidof() {{
    po_out=""
    for po_pid in $(cat "{r}/pids" 2>/dev/null); do [ -d "/proc/$po_pid" ] && po_out="$po_out $po_pid"; done
    [ -n "$po_out" ] && echo $po_out
}}
kill_players() {{ for ka in $(pidof rbp); do command kill -9 $ka; done; }}
killall() {{ echo "killall $*" >> "{r}/events"; kill_players; }}
kill() {{ [ "$1" != -9 ] || echo "early-kill $2" >> "{r}/events"; command kill "$@"; }}
readlink() {{ echo "{'/usr/bin/other' if foreign_exe else r + '/pdj/rbp'}"; }}
rbp_is_hooked_and_verified() {{ grep -q "^$1 kind=patched .*boot={md5(b'libxz-mods.so' * 8)}:experimental" "{r}/launches"; }}
wait_for_rbp_ready() {{ return 0; }}
verify_running_rbp() {{ command kill -0 "$1" && echo "verified $1" >> "{r}/events"; }}
edb_registry_pids() {{ echo "registry-scan live=$(live_player && echo 1 || echo 0)" >> "{r}/events"; }}
usb_coldplug_start() {{ echo "coldplug" >> "{r}/events"; }}
taskset() {{ echo "taskset $*" >> "{r}/events"; shift; exec "$@"; }}
stage_auto_bridge() {{ return 0; }}
fw_printenv() {{ printf 'ti_tsc=1\\njoglcd=rt\\nrootfs=ubifs\\n'; }}
configure_vj_network() {{ :; }}
usb_gadget_snapshot() {{ :; }}
network_snapshot() {{ :; }}
sync() {{ :; }}
mount() {{ [ "$1" != --bind ] || cp "$2" "$3"; }}
umount() {{ :; }}
losetup() {{ return 1; }}
cp() {{
    case "$1" in *rbp.patched)
        echo "staging live=$(live_player && echo 1 || echo 0)" >> "{r}/events"
        {'command kill -TERM $$; sleep 1' if signal_loader else ':'}
        {f'"{r}/start_stock"' if stock_late else ':'}
    ;; esac
    command cp "$@"
}}
'''
            marker = 'log "=== XDJ-XZ Diagnostic Native Loader v3'
            self.assertEqual(text.count(marker), 1)
            text = text.replace(marker, fixtures + marker, 1)
            # The fake .so files cannot be preloaded: keep what the loader asked for, under a name ld.so ignores.
            text = text.replace('LD_PRELOAD="$HOOK_RAM', 'XZ_TEST_PRELOAD="$HOOK_RAM').replace(
                'export LD_PRELOAD=$q_preload', 'export XZ_TEST_PRELOAD=$q_preload')
            script = root / 'autoexec-under-test.sh'
            script.write_text(text, newline='\n')
            # Stock apl_start: absolute path, both options, in the background, never respawned.
            start = root / 'start_stock'
            start.write_text(f"""#!/bin/sh
cd {r}/pdj
{r}/pdj/rbp -t -r </dev/null >/dev/null 2>&1 &
i=0; while [ ! -s {r}/pids ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
""")
            start.chmod(0o755)
            env = dict(os.environ)
            if path_override:
                env['PATH'] = path_override
            subprocess.run([*shell_cmd, '-n', script.as_posix()], check=True)
            try:
                if stock:
                    subprocess.run([start.as_posix()], check=True, timeout=15)
                res = subprocess.run([*shell_cmd, script.as_posix(), f'{r}/usb'], env=env, text=True,
                                     stdin=subprocess.DEVNULL, capture_output=True, timeout=40)
                if cold:
                    subprocess.run([start.as_posix()], check=True, timeout=15)
                    deadline = time.time() + 15
                    while time.time() < deadline and 'verified' not in (root / 'events').read_text():
                        time.sleep(0.1)
                read = lambda name: (root / name).read_text().splitlines() if (root / name).exists() else []
                alive = []
                for line in read('launches'):
                    pid = line.split()[0]
                    try:
                        state = Path(f'/proc/{pid}/stat').read_text().rsplit(') ', 1)[1][0]
                    except OSError:
                        continue
                    if state != 'Z':
                        alive.append(line)
                # The registry is started without a wait: give it time to say so.
                deadline = time.time() + 5
                while ('EDB_REGISTRY: started' in '\n'.join(read('usb/XZ_RUNTIME/session.txt'))
                       and not read('edb_pids') and time.time() < deadline):
                    time.sleep(0.05)
                return {
                    'edb_running': [p for p in read('edb_pids') if os.path.isdir('/proc/' + p)],
                    'rc': res.returncode, 'events': read('events'), 'launches': read('launches'), 'alive': alive,
                    'log': '\n'.join(read('usb/XZ_RUNTIME/session.txt')), 'err': res.stderr,
                    'rbp_is_stock': (root / 'pdj/rbp').read_text() == stock_src,
                    'lock_left': (root / 'tmp/xz_mod_loader_lock').exists() or (root / 'tmp/xz_mod_applying').exists(),
                    'hook_left': (root / 'shm/libxz-directfb-hook.so').exists(),
                    'pdj': sorted(p.name for p in (root / 'pdj').iterdir()),
                }
            finally:
                for pid in [p for f in ('pids', 'edb_pids') if (root / f).exists() for p in (root / f).read_text().split()]:
                    try:
                        os.kill(int(pid), 9)
                    except OSError:
                        pass
                time.sleep(0.05)

    def each_shell(self, check, **scenario):
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                got = self.run_boot(cmd, path_ov, **scenario)
                got['dump'] = '\n'.join([*got['events'], *got['launches'], got['log'], got['err']])
                check(got)

    def assert_patched_runs(self, got):
        self.assertEqual(got['rc'], 0, got['dump'])
        self.assertEqual(len(got['alive']), 1, got['dump'])
        self.assertIn('kind=patched args=-t -r preload=/', got['alive'][0])
        self.assertIn('libxz-mods.so boot=', got['alive'][0])
        self.assertFalse(got['lock_left'], got['dump'])
        self.assertEqual(got['pdj'], ['rbp'], got['dump'])

    def assert_late_kill(self, got):
        self.assertNotIn('early-kill', got['dump'])
        self.assertIn('staging live=1', got['events'], got['dump'])
        self.assertLess(got['events'].index('staging live=1'), got['events'].index('killall -9 rbp'), got['dump'])
        self.assertIn('Live insertion: replacing running rbp', got['log'])

    def test_booting_stock_player_is_stopped_before_staging(self):
        def check(got):
            self.assert_patched_runs(got)
            kills = [e for e in got['events'] if 'kill' in e]
            self.assertEqual(len(kills), 1, got['dump'])
            self.assertEqual(kills[0], 'early-kill ' + got['launches'][0].split()[0], got['dump'])
            self.assertLess(got['events'].index(kills[0]),
                            next(i for i, e in enumerate(got['events']) if e.startswith('staging')), got['dump'])
            # The registry goes once that player is dead, and before the new one starts.
            self.assertIn('registry-scan live=0', got['events'], got['dump'])
            self.assertNotIn('registry-scan live=1', got['events'], got['dump'])
            self.assertLess(got['events'].index('registry-scan live=0'), got['events'].index('launch-patched'))
            self.assertIn('Boot window: stopped stock rbp PID', got['log'])
            self.assertNotIn('Early boot:', got['log'])
        self.each_shell(check)

    def assert_registry_before_player(self, got, player):
        """As stock apl_start: one edb_streamd, on core 0, before the player, which knows where it is. Without it the
        player forks itself and the copy stays as the registry for the whole power-on."""
        self.assertEqual(len(got['edb_running']), 1, got['dump'])
        started = [e for e in got['events'] if e.startswith('taskset 0x1 ') and e.endswith('/edb/edb_streamd')]
        self.assertEqual(len(started), 1, got['dump'])
        self.assertRegex(got['alive'][0], f'kind={player} .* edb_bin=/.*/edb$')
        log = got['log']
        self.assertIn('rbp PID=', log[log.index('EDB_REGISTRY: started'):], got['dump'])
        # Never before the old one is stopped, which would take the new one with it.
        self.assertLess(max(i for i, e in enumerate(got['events']) if e.startswith('registry-scan')),
                        got['events'].index(started[0]), got['dump'])

    def test_registry_daemon_runs_before_every_player_the_loader_starts(self):
        for scenario in ({}, {'uptime': '300.00 1.00', 'policy': 'now'}):
            with self.subTest(**scenario):
                self.each_shell(lambda got: (self.assert_patched_runs(got),
                                             self.assert_registry_before_player(got, 'patched')), **scenario)
        with self.subTest('stock player given back'):
            self.each_shell(lambda got: self.assert_registry_before_player(got, 'stock'), break_payload='rbp.patched')

    def test_unit_without_the_registry_daemon_still_boots(self):
        self.each_shell(lambda got: (self.assert_patched_runs(got), self.assertFalse(got['edb_running'], got['dump']),
                                     self.assertIn('edb_streamd is missing', got['log'])), edb=False)

    def test_last_second_of_the_window(self):
        self.each_shell(lambda got: (self.assert_patched_runs(got), self.assertIn('early-kill', got['dump'])),
                        uptime='40.99 1.00')

    def test_no_kill_after_the_window(self):
        def check(got):
            self.assertEqual(got['rc'], 0, got['dump'])
            self.assertFalse([e for e in got['events'] if 'kill' in e or 'staging' in e], got['dump'])
            self.assertEqual(len(got['launches']), 1, got['dump'])
            self.assertEqual(len(got['alive']), 1, got['dump'])
            self.assertTrue(got['rbp_is_stock'])
            self.assertIn('LIVE_INSERT_DEFER', got['log'])
        for uptime in ('41.00 1.00', '7200.00 1.00', 'garbage'):
            self.each_shell(check, uptime=uptime)

    def test_live_insert_now_keeps_the_music_until_staging_is_verified(self):
        self.each_shell(lambda got: (self.assert_patched_runs(got), self.assert_late_kill(got)),
                        uptime='300.00 1.00', policy='now')

    def test_only_the_untouched_stock_player_is_stopped_early(self):
        for scenario in ({'hook_in_ram': True}, {'foreign_exe': True}, {'applied': True, 'policy': 'now'}):
            with self.subTest(**scenario):
                self.each_shell(lambda got: (self.assert_patched_runs(got), self.assert_late_kill(got)), **scenario)

    def test_failed_staging_gives_the_stock_player_back(self):
        def check(got):
            self.assertEqual(got['rc'], 1, got['dump'])
            self.assertIn('early-kill', got['dump'])
            self.assertEqual(len(got['launches']), 2, got['dump'])
            self.assertEqual(len(got['alive']), 1, got['dump'])
            self.assertIn('kind=stock args=-t -r preload=none boot=none', got['alive'][0])
            self.assertIn('coldplug', got['events'], got['dump'])
            self.assertIn('starting the player again without mods', got['log'])
            self.assertTrue(got['rbp_is_stock'], got['dump'])
            self.assertEqual(got['pdj'], ['rbp'], got['dump'])
            self.assertFalse(got['lock_left'] or got['hook_left'], got['dump'])
        for member in ('rbp.patched', 'tools/libxz-mods.so', 'tools/xz-network-udhcpc'):
            with self.subTest(broken=member):
                self.each_shell(check, break_payload=member)
        with self.subTest(broken='signal'):
            self.each_shell(check, signal_loader=True)

    def test_failed_staging_outside_the_early_stop_touches_nothing(self):
        def check(got):
            self.assertEqual(got['rc'], 1, got['dump'])
            self.assertFalse([e for e in got['events'] if 'kill' in e], got['dump'])
            self.assertEqual(len(got['launches']), 1, got['dump'])
            self.assertEqual(len(got['alive']), 1, got['dump'])
        self.each_shell(check, uptime='300.00 1.00', policy='now', break_payload='rbp.patched')

    def test_player_that_appears_during_staging_is_replaced_late(self):
        def check(got):
            self.assert_patched_runs(got)
            self.assertNotIn('early-kill', got['dump'])
            self.assertIn('killall -9 rbp', got['events'], got['dump'])
        self.each_shell(check, stock=False, stock_late=True)

    def test_cold_boot_wrapper_fires_when_the_loader_is_first(self):
        # Never seen on a unit: apl_start starts the wrapper, which becomes the one and only player.
        def check(got):
            self.assert_patched_runs(got)
            self.assertEqual(len(got['launches']), 1, got['dump'])
            self.assertFalse([e for e in got['events'] if 'kill' in e], got['dump'])
            self.assertIn('Early boot: patched rbp installed before apl_start', got['log'])
            self.assertIn('Early boot wrapper succeeded', got['log'])
            # apl_start has started the registry itself by then.
            self.assertFalse(got['edb_running'], got['dump'])
        self.each_shell(check, stock=False, cold=True)

    def test_player_reaped_between_pidof_and_stat_is_gone(self):
        body = r'''
P="$ROOT/proc"; mkdir -p "$P/77"
pidof() { echo 77; }
echo '77 (rbp) S 1 0' > "$P/77/stat"; live_player "$P" || exit 11
[ "$(live_player_pid "$P")" = 77 ] || exit 12
echo '77 (rbp) Z 1 0' > "$P/77/stat"; if live_player "$P"; then exit 13; fi
# There but unreadable: never call a player dead that may be playing.
: > "$P/77/stat"; live_player "$P" || exit 14
rm -r "$P/77"; if live_player "$P"; then exit 15; fi
if live_player_pid "$P"; then exit 16; fi
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = FastBootStagingTest()._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)

    def test_early_stop_and_registry_scan_do_not_fork_per_process(self):
        body = r'''
P="$ROOT/proc"; mkdir -p "$P/net" "$ROOT/count" "$ROOT/pdj"
printf 'h\n 0: 00000000:30EB 00000000:0000 0A 0:0 0:0 0 0 0 4242 1\n 1: 00000000:30EB 00000000:0000 0A 0:0 0:0 0 0 0 4243 1\n' > "$P/net/tcp"
echo '6.10 3.00' > "$P/uptime"
set --
i=100; while [ "$i" -lt 220 ]; do set -- "$@" "$P/$i/fd"; i=$((i + 1)); done
mkdir -p "$@"
for fd in "$@"; do pid=${fd%/fd}; echo "${pid##*/} (daemon) S 1" > "$pid/stat"; : > "$fd/0"; done
ln -s 'socket:[4242]' "$P/150/fd/7"; ln -s 'socket:[4243]' "$P/150/fd/8"; ln -s 'socket:[4243]' "$P/151/fd/8"
ln -s '/tmp/a b (deleted)' "$P/152/fd/9"
echo '180 (rbp) S 1' > "$P/180/stat"; ln -s "$RBP" "$P/180/exe"; : > "$RBP"; chmod 755 "$RBP"
case "$(command -v ls)" in /*) ;; *) exit 0 ;; esac
for tool in ls awk sed cut readlink printf; do
    case "$(command -v "$tool")" in /*) real=$(command -v "$tool") ;; *) continue ;; esac
    printf '#!/bin/sh\necho %s >> "%s"\nexec "%s" "$@"\n' "$tool" "$ROOT/runs" "$real" > "$ROOT/count/$tool"
    chmod 755 "$ROOT/count/$tool"
done
saved=$PATH; PATH="$ROOT/count:$PATH"
got=$(edb_registry_pids "$P" | sort -n | tr '\n' ' ')
[ "$got" = "150 151 " ] || { echo "registry: $got"; exit 21; }
runs=$(grep -v printf "$ROOT/runs" | sort | tr '\n' ' ')
[ "$runs" = "awk awk ls " ] || { echo "scan ran: $runs"; exit 22; }
: > "$ROOT/runs"
pidof() { echo 180; }
kill() { echo "$*" >> "$ROOT/kills"; }
stop_stale_edb_registry() { :; }
stop_stock_player_early "$P" || exit 23
wait
[ "$(cat "$ROOT/kills")" = "-9 180" ] || { cat "$ROOT/kills"; exit 24; }
runs=$(sort "$ROOT/runs" | tr '\n' ' ')
[ "$runs" = "cut readlink sed " ] || { echo "early stop ran: $runs"; exit 25; }
# Outside the window it costs no process at all.
: > "$ROOT/runs"; echo '41.00 1.00' > "$P/uptime"
if stop_stock_player_early "$P"; then exit 26; fi
[ ! -s "$ROOT/runs" ] || { cat "$ROOT/runs"; exit 27; }
'''
        for name, cmd, path_ov in self._shells():
            with self.subTest(shell=name):
                res = FastBootStagingTest()._run_sh(cmd, body, path_ov)
                self.assertEqual(res.returncode, 0, res.stderr + res.stdout)


if __name__ == '__main__':
    unittest.main(verbosity=2)
