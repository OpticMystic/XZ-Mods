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
            live_player_src = 'live_player() {' + loader.split('live_player() {', 1)[1].split('\n# LIVE_INSERT_BEGIN', 1)[0]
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
        main = LOADER.read_text().split('=== XDJ-XZ Diagnostic Native Loader v3', 1)[1]
        exact = main.index('Exact runtime already applied this boot:')
        defer = main.index('live_insert_should_defer "$PAYLOAD_ROOT" "$APPLIED_FLAG"')
        bridge = main.index('stage_auto_bridge ||')
        net = main.index('\nconfigure_vj_network\n')
        telnet = main.index('\nstart_telnet\n')
        kill = main.index('killall -9 rbp')
        self.assertLess(exact, defer)
        self.assertLess(defer, bridge)
        self.assertLess(defer, net)
        self.assertLess(defer, telnet)
        self.assertLess(defer, kill)


class OtaAutoBridgeHandoffTest(unittest.TestCase):
    """Verify stage_auto_bridge atomic OTA restaging and start_auto_bridge dead-player handoff."""

    @staticmethod
    def _md5(data: bytes) -> str:
        import hashlib
        return hashlib.md5(data).hexdigest()

    def test_stage_and_start_auto_bridge_ota_handoff(self):
        raw = LOADER.read_text(encoding='utf-8')
        rbp_gone = 'rbp_pid_gone() {' + raw.split('rbp_pid_gone() {', 1)[1].split('\nlive_player()', 1)[0]
        block = rbp_gone + '\n' + raw.split('# PRIVATE_AUTO_BRIDGE_BEGIN\n', 1)[1].split('# PRIVATE_AUTO_BRIDGE_END', 1)[0]
        bridge_v2 = b'#!/bin/sh\nexit 0\n'
        ko_data = b'ko-bytes'
        detach_data = b'#!/bin/sh\n"$@" &\n'
        with tempfile.TemporaryDirectory() as root:
            body = (
                f'ROOT="{root}"\nPAYLOAD_ROOT="$ROOT/payload"\nLOG="$ROOT/session.txt"\n'
                'mkdir -p "$PAYLOAD_ROOT/tools/auto-bridge"\n'
                'log() { echo "$1" >> "$LOG"; }\n'
                'file_md5() { md5sum "$1" 2>/dev/null | awk \'{print $1}\'; }\n'
                + block
                .replace('/dev/shm', '$ROOT/shm')
                .replace('/proc', '$ROOT/fakeproc')
                .replace('5d5f74ff16806aad2b2e97bac765808d', self._md5(bridge_v2))
                .replace('5758787588f11479dbcca905f294ea69', self._md5(ko_data))
                .replace('ba080b47a9a12ec4dc11eb37807b0533', self._md5(detach_data))
                + rf"""
AR="$ROOT/shm/xz-auto-4bb9db00a2ab"
FD="$ROOT/shm/xz-four-deck"
mkdir -p "$AR" "$FD" "$ROOT/fakeproc"
printf 'old-v1-bridge' > "$AR/xz-auto-bridge"
printf '%s' 'ko-bytes' > "$PAYLOAD_ROOT/tools/auto-bridge/xz_hub_depth.ko"
printf '#!/bin/sh\nexit 0\n' > "$PAYLOAD_ROOT/tools/auto-bridge/xz-auto-bridge"
printf '#!/bin/sh\n"$@" &\n' > "$PAYLOAD_ROOT/tools/auto-bridge/detach"
stage_auto_bridge || exit 41
[ "$(file_md5 "$AR/xz-auto-bridge")" = "{self._md5(bridge_v2)}" ] || exit 42

mkdir -p "$ROOT/fakeproc/700" "$ROOT/fakeproc/500"
printf '700 (xz-auto-bridge) S 1\n' > "$ROOT/fakeproc/700/stat"
printf '%s\000--run\000500\000' "$AR/xz-auto-bridge" > "$ROOT/fakeproc/700/cmdline"
printf '500 (rbp) S 1\n' > "$ROOT/fakeproc/500/stat"
printf '700\n' > "$FD/bridge.pid"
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

printf '500 (rbp) Z 1\n' > "$ROOT/fakeproc/500/stat"
start_auto_bridge 600 || exit 45
[ -f "$FD/handoff" ] || exit 46
grep -q "requested for native PID=600" "$LOG" || exit 47
"""
            )
            res = subprocess.run([BASH, '-c', body], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr + res.stdout)



if __name__ == '__main__':
    unittest.main(verbosity=2)
